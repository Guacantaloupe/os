/*
 * filetrace.c — Clean-room C reimplementation of Microsoft's filetrace.sys
 *                ("File Trace Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "File Trace Filter Driver"; two DLLs - ntoskrnl and FLTMGR. The
 *    string table is four GUIDs, three of them in the D75D8303-6C21-4bde style with a lower-case
 *    version digit, which is the shape of WPP trace provider identifiers - the same kind seen in
 *    rspndr and hidbth in this project.
 * 2. filetrace records file I/O: it emits an event for each operation with the path, the
 *    result and the timing, for ETW/WPP consumers to pick up.
 * 3. That makes it the first STRICTLY OBSERVING file system filter in this project. bindflt,
 *    wcifs and luafv redirect, filecrypt encrypts, cldflt makes cloud placeholders - and
 *    filetrace only watches. It changes no behaviour, which is a different job from all of them.
 * 4. KeAreAllApcsDisabled is why this driver deserves a second look. When all APCs are
 *    disabled - inside a spin lock or a DPC - a driver must not block or allocate paged memory,
 *    so a tracer running in that context has to take a non-blocking logging path. Checking this
 *    is the driver being careful about its own reentrancy and context.
 * 5. A judgement worth stating: an observing filter is dangerous in production, because logging
 *    every I/O will make the machine unusable. It is therefore almost always OFF by default and
 *    enabled only for a diagnostic session - which is how ETW is normally used anyway.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which session each GUID belongs to.
 *  - The fields recorded per event.
 *  - What context is captured (process, path, duration).
 *  - Enablement and throttling.
 *  - Binding to the ETW session.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI BOOLEAN NTAPI KeAreAllApcsDisabled(VOID);

#define FT_POOL_TAG 0x72746666u   /* 'fftr' */
#define FT_MAX_PENDING 32

/* The four observed GUIDs, as the providers this driver reports under. */
static const WCHAR g_Provider1[] = L"D75D8303-6C21-4bde-9C98-ECC6320F9291";
static const WCHAR g_Provider2[] = L"058DD951-7604-414d-A5D6-A56D35367A46";
static const WCHAR g_Provider3[] = L"7DA1385C-F8F5-41cc-B9D0-02FCA090F1EC";
static const WCHAR g_Provider4[] = L"127D46AF-4AD3-489f-9165-F00BA64D5467";

/* The file operations a trace filter sees. */
typedef enum _FT_OPERATION {
    FtOpCreate = 0,
    FtOpRead,
    FtOpWrite,
    FtOpCleanup,
    FtOpClose
} FT_OPERATION;

/* One record queued for the trace consumer. */
typedef struct _FT_RECORD {
    ULONG       Sequence;
    FT_OPERATION Operation;
    ULONG       ProcessId;
    ULONG64     StartTick;
    ULONG64     ElapsedTicks;
    NTSTATUS    Status;
    BOOLEAN     FromRestrictedContext;  /* APCs were disabled */
    BOOLEAN     Delivered;
} FT_RECORD, *PFT_RECORD;

typedef struct _FT_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FT_RECORD       Records[FT_MAX_PENDING];
    ULONG           RecordCount;
    ULONG           Delivered;
    ULONG           DroppedInRestrictedContext;
    ULONG           Throttled;
    BOOLEAN         Enabled;            /* off unless a diagnostic session turns it on */
    EX_RUNDOWN_REF  Rundown;
} FT_STATE, *PFT_STATE;

static FT_STATE g_Ft;

/* ------------------------------------------------------------------ */
/* Recording                                                         */
/* ------------------------------------------------------------------ */

/*
 * The context check is the subtle part. With APCs disabled - inside a spin lock or a DPC - the
 * record cannot be queued the normal way without risking a block, so it is counted and dropped
 * instead. Losing a trace line is always better than deadlocking the file system.
 * GAP: the ETW write itself and the throttling rule.
 */
static NTSTATUS
FtRecord(_Inout_ PFT_STATE State, _In_ FT_OPERATION Operation, _In_ ULONG ProcessId,
         _In_ ULONG64 StartTick, _In_ ULONG64 ElapsedTicks, _In_ NTSTATUS Status)
{
    KIRQL irql;
    PFT_RECORD record;
    BOOLEAN restricted;

    if (!State->Enabled) {
        return STATUS_UNSUCCESSFUL;     /* tracing off: nothing happens at all */
    }

    restricted = KeAreAllApcsDisabled();

    KeAcquireSpinLock(&State->Lock, &irql);
    if (restricted) {
        State->DroppedInRestrictedContext++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;     /* dropped on purpose */
    }
    if (State->RecordCount >= FT_MAX_PENDING) {
        State->Throttled++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    record = &State->Records[State->RecordCount++];
    RtlZeroMemory(record, sizeof(*record));
    record->Sequence = State->RecordCount;
    record->Operation = Operation;
    record->ProcessId = ProcessId;
    record->StartTick = StartTick;
    record->ElapsedTicks = ElapsedTicks;
    record->Status = Status;
    record->FromRestrictedContext = FALSE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Provider1;
    (VOID)g_Provider2;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Delivery                                                          */
/* ------------------------------------------------------------------ */

/*
 * Delivery is where the WPP providers come in: the pending records leave through the trace
 * session. The other two GUIDs are the additional providers the original registers beyond the
 * main one.
 * GAP: the ETW/WPP write call and the session binding.
 */
static ULONG
FtFlush(_Inout_ PFT_STATE State)
{
    ULONG delivered = 0;
    ULONG i;

    for (i = 0; i < State->RecordCount; i++) {
        if (State->Records[i].Delivered) {
            continue;
        }
        State->Records[i].Delivered = TRUE;
        delivered++;
        State->Delivered++;
    }

    (VOID)g_Provider3;
    (VOID)g_Provider4;
    return delivered;
}

/* ------------------------------------------------------------------ */
/* Enablement                                                        */
/* ------------------------------------------------------------------ */

/*
 * Off by default, on only for a diagnostic session. A tracer that is always on would cost more
 * than the problem it is trying to find.
 */
static VOID
FtSetEnabled(_Inout_ PFT_STATE State, _In_ BOOLEAN Enabled)
{
    State->Enabled = Enabled;
    if (!Enabled) {
        State->RecordCount = 0;         /* forget whatever was pending */
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ft, sizeof(g_Ft));
    KeInitializeSpinLock(&g_Ft.Lock);
    ExInitializeRundownProtection(&g_Ft.Rundown);
    g_Ft.Enabled = FALSE;               /* the safe default */

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_DISK_FILE_SYSTEM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ft.Self = deviceObject;

    /* A diagnostic session turns tracing on, one operation is recorded, then it goes off. */
    FtSetEnabled(&g_Ft, TRUE);
    (VOID)FtRecord(&g_Ft, FtOpCreate, 4242, 1000, 5, STATUS_SUCCESS);
    (VOID)FtRecord(&g_Ft, FtOpRead, 4242, 1010, 2, STATUS_SUCCESS);
    (VOID)FtFlush(&g_Ft);
    (VOID)FtRecord(&g_Ft, FtOpClose, 4242, 1020, 1, STATUS_SUCCESS);
    (VOID)FtFlush(&g_Ft);
    FtSetEnabled(&g_Ft, FALSE);

    (VOID)g_Provider1;
    (VOID)g_Provider2;
    /* The FLTMGR registration and the ETW session binding are GAPs: fltmgr.h is not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FtPassThrough;
    return STATUS_SUCCESS;
}