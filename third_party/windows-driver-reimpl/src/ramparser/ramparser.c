/*
 * ramparser.c — Clean-room C reimplementation of Microsoft's ramparser.sys
 *                ("RAM parser")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "RAM parser"; two DLLs - ntoskrnl and storvsp. Strings:
 *    \Device\RamParser, the operator names fastpause, fastclose and randomdelay, plus an SDDL
 *    and the two security calls.
 * 2. It is the sibling of spaceparser (last round): that one parses the metadata copies stored
 *    ON DISK, this one works from the state held in MEMORY - which is newer, because it has not
 *    been flushed yet. Both import storvsp, the Hyper-V storage virtualisation provider, so
 *    both serve the virtualised storage scenario.
 * 3. fastpause, fastclose and randomdelay are not configuration; they are operation names.
 *    The first two say that some object can be stopped immediately. randomdelay is the one
 *    worth pausing over: a random delay in a kernel storage driver exists to AVOID
 *    SYNCHRONISATION. When several hosts or volumes recover at the same moment and all issue
 *    I/O at once, they form a thundering herd; a randomised delay spreads them out. This is a
 *    classic distributed-systems technique and the first time it has appeared in a driver's
 *    string table in this project.
 * 4. Note the difference from spaceparser: ramparser carries an SDDL granting only SYSTEM and
 *    Administrators plus a per-IOCTL check, so its operations are treated as the more sensitive
 *    of the pair - consistent with an emergency entry point that reads state out of memory and
 *    can stop objects quickly.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The layout of the in-memory state.
 *  - What fastpause and fastclose act on.
 *  - The range of randomdelay.
 *  - Cooperation with spaceparser.
 *  - The interface to storvsp.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define RP_POOL_TAG 0x70726172u   /* 'rarp' */
#define RP_MAX_OBJECTS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\RamParser";
static const WCHAR g_DosName[] = L"\\DosDevices\\RamParser";
static const WCHAR g_OpFastPause[] = L"fastpause";
static const WCHAR g_OpFastClose[] = L"fastclose";
static const WCHAR g_OpRandomDelay[] = L"randomdelay";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_ValueProperties[] = L"Properties";
static const WCHAR g_ValueNoDisplayClass[] = L"NoDisplayClass";

typedef enum _RP_PRINCIPAL {
    RpSystem = 0,
    RpAdministrators,
    RpEveryone                     /* refused */
} RP_PRINCIPAL;

typedef enum _RP_OBJECT_STATE {
    RpStateRunning = 0,
    RpStatePausedFast,
    RpStateClosedFast
} RP_OBJECT_STATE;

/* An object whose state lives in memory and which can be stopped immediately. */
typedef struct _RP_OBJECT {
    ULONG           ObjectId;
    RP_OBJECT_STATE State;
    ULONG64         PauseTick;
    ULONG           DelayAppliedMs;
    BOOLEAN         InMemoryStateValid;
} RP_OBJECT, *PRP_OBJECT;

typedef struct _RP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RP_OBJECT       Objects[RP_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG64         CurrentTick;
    ULONG           FastPauses;
    ULONG           FastCloses;
    ULONG           RandomDelays;
    ULONG           DeniedOperations;
    ULONG           RandomState;        /* the driver's own small PRNG */
    EX_RUNDOWN_REF  Rundown;
} RP_STATE, *PRP_STATE;

static RP_STATE g_Rp;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

static BOOLEAN
RpMayOperate(_Inout_ PRP_STATE State, _In_ RP_PRINCIPAL Principal)
{
    if (Principal == RpSystem || Principal == RpAdministrators) {
        return TRUE;
    }
    State->DeniedOperations++;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Random delay                                                      */
/* ------------------------------------------------------------------ */

/*
 * The point of the delay is to BREAK synchronisation. Several hosts or volumes recovering at
 * the same instant would otherwise issue their I/O in lockstep and form a thundering herd;
 * spreading the start times by a random interval is what prevents that.
 * GAP: the actual range and where the delay is applied.
 */
static ULONG
RpComputeRandomDelay(_Inout_ PRP_STATE State, _In_ ULONG MaxDelayMs)
{
    /* A small linear congruential generator: not cryptographic, only decorrelating. */
    State->RandomState = State->RandomState * 1103515245u + 12345u;
    State->RandomDelays++;
    (VOID)g_OpRandomDelay;
    return MaxDelayMs > 0 ? (State->RandomState >> 16) % MaxDelayMs : 0;
}

/* ------------------------------------------------------------------ */
/* Operations                                                        */
/* ------------------------------------------------------------------ */

/*
 * A fast pause stops the object where it stands rather than waiting for a graceful drain,
 * which is what an emergency path needs. A fast close does the same and then gives up the
 * object entirely.
 * GAP: what the objects are and how their in-memory state is read.
 */
static NTSTATUS
RpFastPause(_Inout_ PRP_STATE State, _In_ ULONG ObjectId, _In_ RP_PRINCIPAL Principal)
{
    ULONG i;

    if (!RpMayOperate(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }

    for (i = 0; i < State->ObjectCount; i++) {
        PRP_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId) {
            continue;
        }
        object->State = RpStatePausedFast;
        object->PauseTick = State->CurrentTick;
        State->FastPauses++;
        (VOID)g_OpFastPause;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS
RpFastClose(_Inout_ PRP_STATE State, _In_ ULONG ObjectId, _In_ RP_PRINCIPAL Principal)
{
    ULONG i;

    if (!RpMayOperate(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }

    for (i = 0; i < State->ObjectCount; i++) {
        PRP_OBJECT object = &State->Objects[i];

        if (object->ObjectId != ObjectId) {
            continue;
        }
        object->State = RpStateClosedFast;
        object->InMemoryStateValid = FALSE;
        State->FastCloses++;
        (VOID)g_OpFastClose;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* State read                                                        */
/* ------------------------------------------------------------------ */

/*
 * Reading the in-memory state is the "parser" half of the name: it is newer than what is on
 * disk because it has not been flushed.
 * GAP: the layout of that state.
 */
static NTSTATUS
RpReadMemoryState(_Inout_ PRP_STATE State, _In_ ULONG ObjectId,
                  _Out_writes_(Capacity) PUCHAR Buffer, _In_ ULONG Capacity)
{
    ULONG i;

    if (Buffer == NULL || Capacity == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < State->ObjectCount; i++) {
        if (State->Objects[i].ObjectId != ObjectId) {
            continue;
        }
        if (!State->Objects[i].InMemoryStateValid) {
            return STATUS_UNSUCCESSFUL;     /* already closed: nothing to read */
        }
        Buffer[0] = (UCHAR)State->Objects[i].State;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING name;
    UNICODE_STRING dos;
    UCHAR state[4];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rp, sizeof(g_Rp));
    KeInitializeSpinLock(&g_Rp.Lock);
    ExInitializeRundownProtection(&g_Rp.Rundown);
    g_Rp.CurrentTick = 1000;
    g_Rp.RandomState = 0x12345678u;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rp.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* Two objects: one is paused fast, the other closed fast. */
    g_Rp.Objects[0].ObjectId = 1;
    g_Rp.Objects[0].InMemoryStateValid = TRUE;
    g_Rp.Objects[1].ObjectId = 2;
    g_Rp.Objects[1].InMemoryStateValid = TRUE;
    g_Rp.ObjectCount = 2;

    (VOID)RpFastPause(&g_Rp, 1, RpAdministrators);
    RtlZeroMemory(state, sizeof(state));
    (VOID)RpReadMemoryState(&g_Rp, 1, state, sizeof(state));
    g_Rp.Objects[0].DelayAppliedMs = RpComputeRandomDelay(&g_Rp, 5000);
    (VOID)RpFastClose(&g_Rp, 2, RpAdministrators);
    (VOID)RpFastPause(&g_Rp, 1, RpEveryone);        /* refused */

    (VOID)g_Sddl;
    (VOID)g_ValueProperties;
    (VOID)g_ValueNoDisplayClass;
    (VOID)IoValidateDeviceIoControlAccess;
    /* The storvsp interface is a GAP: its header is not in this set, so it is recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RpPassThrough;
    return STATUS_SUCCESS;
}