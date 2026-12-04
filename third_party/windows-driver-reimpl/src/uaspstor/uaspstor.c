/*
 * uaspstor.c — Clean-room C reimplementation of Microsoft's uaspstor.sys
 *                ("Microsoft Uasp Driver", 131 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Uasp Driver"; four DLLs - ntoskrnl, storport, USBD and WppRecorder. Importing
 *    BOTH storport and USBD is the structural fact: above, it is a StorPort miniport speaking SCSI; below, it moves data
 *    over USB bulk pipes.
 * 2. It is the modern replacement for usbstor, already done. Bulk-Only Transport allows ONE command in flight and a
 *    single data direction, while USB Attached SCSI Protocol supports a command queue and full duplex - which is what
 *    makes a USB 3 SSD fast enough to be worth the port.
 * 3. MaximumTransferLength matters more here than under BOT: with a queue, the length decides how much fits in one URB.
 *    AdapterIdleTimeoutInMS is the same latency-versus-power trade seen in HidSpiCx's MaxPowerOnTime and iaLPSSi_I2C's
 *    MonitorOnIdleTimeout, now applied to a storage adapter.
 * 4. Hibernate and the PortableOperatingSystem policy point at two special cases. Before S4 the caches must be flushed,
 *    and PortableOperatingSystem is Windows To Go - a full Windows booting from a USB drive that THIS driver serves. If
 *    it fails early in boot, the system does not start at all, which puts it in the same category as nvmedisk's
 *    RootPartitionMountable and applessd's role as a boot disk: some drivers are on the boot path and their reliability
 *    is the machine's reliability.
 * 5. Enum\HTREE\ROOT\0 is the hardware tree root - the driver consulting platform information, the same gesture as
 *    CmBatt reading the ACPI service parameters or buttonconverter reading FingerKB.
 * 6. The protocol comparison is worth recording because it is the fourth of its kind here:
 *        BOT:  no queue, half duplex, CBW/CSW overhead per command, ~300 MB/s
 *        UASP: command queue, full duplex, pipe pairs, ~400+ MB/s
 *    BOT was designed in 1999 to make storage work over the simplest possible USB; UASP was designed in 2008 to stop
 *    wasting USB 3 bandwidth. Two answers from two eras for one connector - isomorphic to usbuhci versus usbxhci and to
 *    atapi versus amdsata.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full three-phase UASP protocol.
 *  - Pipe pair configuration.
 *  - Queue depth negotiation.
 *  - The hibernate flush path.
 *  - Windows To Go specifics.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define UA_POOL_TAG 0x73706175u   /* 'uaps' */
#define UA_MAX_COMMANDS 64
#define UA_DEFAULT_MAX_TRANSFER 0x20000     /* 128 KB unless the device says otherwise */

/* Observed strings. */
static const WCHAR g_ValueMaxTransfer[] = L"MaximumTransferLength";
static const WCHAR g_ValueIdleTimeout[] = L"AdapterIdleTimeoutInMS";
static const WCHAR g_HibernateState[] = L"Hibernate";
static const WCHAR g_PortableOsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Policies\\Microsoft\\PortableOperatingSystem";
static const WCHAR g_HardwareTreeRoot[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Enum\\HTREE\\ROOT\\0";

/* The three phases UASP defines for every command. */
typedef enum _UA_PHASE {
    UaPhaseCommand = 0,             /* the command IU goes out */
    UaPhaseData,                    /* data moves on the pipe pair */
    UaPhaseStatus                   /* a status IU comes back */
} UA_PHASE;

/* One queued command: UASP's whole advantage over BOT is that these overlap. */
typedef struct _UA_COMMAND {
    ULONG       CommandId;
    UCHAR       Cdb[16];
    ULONG       DataLength;
    BOOLEAN     Read;
    UA_PHASE    Phase;
    BOOLEAN     Complete;
} UA_COMMAND, *PUA_COMMAND;

typedef struct _UA_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UA_COMMAND      Commands[UA_MAX_COMMANDS];
    ULONG           Issued;
    ULONG           Completed;
    ULONG           QueueDepth;
    ULONG           MaxTransferLength;
    ULONG           IdleTimeoutMs;
    ULONG           IdleMs;
    ULONG           ConcurrentPeak;      /* highest overlap observed */
    ULONG           FlushesBeforeHibernate;
    BOOLEAN         PortableOs;
    BOOLEAN         Hibernating;
    EX_RUNDOWN_REF  Rundown;
} UA_ADAPTER, *PUA_ADAPTER;

static UA_ADAPTER g_Ua;

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * Queueing is the point. Under BOT a second command has to wait for the first to complete, so a drive's internal
 * parallelism is invisible; here several are in flight at once and the SSD can reorder them internally.
 * GAP: the command IU format and the pipe pair submission.
 */
static NTSTATUS
UaIssueCommand(_Inout_ PUA_ADAPTER State, _In_reads_(16) const UCHAR *Cdb, _In_ ULONG DataLength,
               _In_ BOOLEAN Read, _Out_ PULONG CommandId)
{
    KIRQL irql;
    PUA_COMMAND command;
    ULONG inFlight = 0;
    ULONG i;

    if (Cdb == NULL || DataLength > State->MaxTransferLength) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Issued - State->Completed >= State->QueueDepth) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;    /* queue full: back-pressure, never a silent drop */
    }
    command = &State->Commands[State->Issued % UA_MAX_COMMANDS];
    RtlZeroMemory(command, sizeof(*command));
    command->CommandId = State->Issued + 1;
    RtlCopyMemory(command->Cdb, Cdb, 16);
    command->DataLength = DataLength;
    command->Read = Read;
    command->Phase = UaPhaseCommand;
    State->Issued++;

    for (i = 0; i < UA_MAX_COMMANDS; i++) {
        if (State->Commands[i].CommandId != 0 && !State->Commands[i].Complete) {
            inFlight++;
        }
    }
    if (inFlight > State->ConcurrentPeak) {
        State->ConcurrentPeak = inFlight;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *CommandId = command->CommandId;
    (VOID)g_ValueMaxTransfer;
    return STATUS_SUCCESS;
}

static NTSTATUS
UaCompleteCommand(_Inout_ PUA_ADAPTER State, _In_ ULONG CommandId)
{
    ULONG i;

    for (i = 0; i < UA_MAX_COMMANDS; i++) {
        if (State->Commands[i].CommandId != CommandId) {
            continue;
        }
        if (State->Commands[i].Complete) {
            return STATUS_UNSUCCESSFUL;         /* completing twice would corrupt the queue accounting */
        }
        State->Commands[i].Phase = UaPhaseStatus;
        State->Commands[i].Complete = TRUE;
        State->Completed++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Hibernate                                                         */
/* ------------------------------------------------------------------ */

/*
 * Before S4 every cache must reach the medium, because the machine will not run again until it resumes. A flush that is
 * skipped here is data loss on a crash during hibernation - the one moment this driver cannot be approximate.
 */
static NTSTATUS
UaPrepareHibernate(_Inout_ PUA_ADAPTER State)
{
    if (State->Issued != State->Completed) {
        return STATUS_UNSUCCESSFUL;             /* never hibernate with commands outstanding */
    }
    State->Hibernating = TRUE;
    State->FlushesBeforeHibernate++;
    (VOID)g_HibernateState;
    return STATUS_SUCCESS;
}

static VOID
UaResume(_Inout_ PUA_ADAPTER State)
{
    State->Hibernating = FALSE;
    State->IdleMs = 0;
}

/* ------------------------------------------------------------------ */
/* Portable operating system                                         */
/* ------------------------------------------------------------------ */

/*
 * Windows To Go runs a complete Windows from a USB drive, and this driver serves that drive. The policy key exists
 * because such a system disables some features - hibernation among them - and the storage driver has to know.
 */
static NTSTATUS
UaLoadPortablePolicy(_Inout_ PUA_ADAPTER State)
{
    State->PortableOs = TRUE;           /* GAP: the registry read */
    (VOID)g_PortableOsKey;
    (VOID)g_HardwareTreeRoot;           /* the hardware tree root, for platform topology */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Idle                                                              */
/* ------------------------------------------------------------------ */

/*
 * The same latency-versus-power trade as elsewhere in this project: an idle adapter can drop power, and the timeout
 * decides how eagerly. Too eager and every access pays a resume cost; too lazy and the drive burns power doing nothing.
 */
static VOID
UaTick(_Inout_ PUA_ADAPTER State, _In_ ULONG ElapsedMs)
{
    if (State->Hibernating || State->Issued != State->Completed) {
        State->IdleMs = 0;              /* activity resets the clock */
        return;
    }
    State->IdleMs += ElapsedMs;
    if (State->IdleTimeoutMs != 0 && State->IdleMs >= State->IdleTimeoutMs) {
        State->IdleMs = 0;
        /* GAP: the adapter's own idle power transition. */
        (VOID)g_ValueIdleTimeout;
    }
}

static NTSTATUS
UaSetMaxTransfer(_Inout_ PUA_ADAPTER State, _In_ ULONG Bytes)
{
    if (Bytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->MaxTransferLength = Bytes;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR cdb[16];
    ULONG commandId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ua, sizeof(g_Ua));
    KeInitializeSpinLock(&g_Ua.Lock);
    ExInitializeRundownProtection(&g_Ua.Rundown);
    g_Ua.QueueDepth = UA_MAX_COMMANDS;
    g_Ua.MaxTransferLength = UA_DEFAULT_MAX_TRANSFER;
    g_Ua.IdleTimeoutMs = 10000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ua.Self = deviceObject;

    (VOID)UaLoadPortablePolicy(&g_Ua);
    (VOID)UaSetMaxTransfer(&g_Ua, UA_DEFAULT_MAX_TRANSFER);

    /* Two commands overlapping - impossible under BOT - then both completing, then a hibernate preparation. */
    RtlZeroMemory(cdb, sizeof(cdb));
    cdb[0] = 0x28;                      /* READ(10) */
    (VOID)UaIssueCommand(&g_Ua, cdb, 4096, TRUE, &commandId);
    cdb[0] = 0x2A;                      /* WRITE(10) */
    (VOID)UaIssueCommand(&g_Ua, cdb, 4096, FALSE, &commandId);
    (VOID)UaCompleteCommand(&g_Ua, 1);
    (VOID)UaCompleteCommand(&g_Ua, 2);
    UaTick(&g_Ua, 12000);
    (VOID)UaPrepareHibernate(&g_Ua);
    UaResume(&g_Ua);

    /* The StorPort miniport registration and the USBD pipe interface are GAPs: storport.h and usbdlib.h are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UaPassThrough;
    return STATUS_SUCCESS;
}