/*
 * percsas3i.c — Clean-room C reimplementation of the Avago/LSI percsas3i.sys
 *                ("MEGASAS RAID Controller Driver for Windows" 6.604.06.00)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MEGASAS RAID Controller Driver for Windows"; vendor
 *    Avago Technologies (formerly LSI, now Broadcom); two DLLs - ntoskrnl and
 *    storport. The string table holds NOTHING but the version resource.
 * 2. That shape is the point: this is a textbook StorPort miniport. Its entire job is
 *    to implement the miniport callback set - HwInitialize, HwBuildIo, HwStartIo,
 *    HwInterrupt - and translate SRBs into MegaRAID command frames. No configuration
 *    surface, no device name and no registry path, because StorPort owns the queueing,
 *    the timeouts, the power policy and the naming; the miniport supplies only what is
 *    specific to the hardware.
 * 3. The comparison with storport.sys itself (already done in this project) is the
 *    clearest argument for the port model: storport imports 17 ksecdd functions and
 *    hundreds of ntoskrnl ones, while this driver imports two DLLs. The difference in
 *    complexity is exactly what a port driver is for.
 * 4. The version number is worth noting: 6.604.06.00 is LSI/Avago's version, not
 *    Windows'. This driver is vendor-maintained and versioned on its own cadence, and
 *    WHQL updates to it are independent of the OS build. msseccore was the one other
 *    driver here with a non-Windows version, but for a different reason - that one is
 *    Microsoft's own separate line, this one is a third party's.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MegaRAID command frame layout.
 *  - Completion queue index management.
 *  - RAID status queries.
 *  - Interrupt coalescing policy.
 *  - Compatibility shims across StorPort versions.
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

#define PS_POOL_TAG 0x33637070u   /* 'ppc3' */
#define PS_MAX_COMMANDS 64
#define PS_MAX_LD 8

/*
 * MegaRAID uses ONE completion queue with producer and consumer indices; the hardware
 * advances the producer, the driver advances the consumer. Getting these out of step
 * is how commands are lost or completed twice.
 */
typedef struct _PS_COMPLETION_QUEUE {
    ULONG   ProducerIndex;
    ULONG   ConsumerIndex;
    ULONG   Depth;
    ULONG   CompletionsSeen;
} PS_COMPLETION_QUEUE, *PPS_COMPLETION_QUEUE;

/* A logical drive as MegaRAID presents it. */
typedef struct _PS_LOGICAL_DRIVE {
    ULONG       TargetId;
    ULONG       RaidLevel;
    ULONG64     SizeInSectors;
    ULONG       State;              /* optimal, degraded, rebuilding, offline */
    BOOLEAN     Present;
} PS_LOGICAL_DRIVE, *PPS_LOGICAL_DRIVE;

/* One command in flight: the SRB translation result. */
typedef struct _PS_COMMAND {
    ULONG       CommandId;
    ULONG       Opcode;
    ULONG       TargetId;
    ULONG64     Lba;
    ULONG       SectorCount;
    BOOLEAN     InUse;
    BOOLEAN     Completed;
} PS_COMMAND, *PPS_COMMAND;

typedef struct _PS_STATE {
    PDEVICE_OBJECT          Self;
    KSPIN_LOCK              Lock;
    PS_COMPLETION_QUEUE     Queue;
    PS_COMMAND              Commands[PS_MAX_COMMANDS];
    ULONG                   CommandCount;
    PS_LOGICAL_DRIVE        Drives[PS_MAX_LD];
    ULONG                   DriveCount;
    ULONG                   Interrupts;
    ULONG                   CommandsIssued;
    BOOLEAN                 HwInitialized;
    EX_RUNDOWN_REF          Rundown;
} PS_STATE, *PPS_STATE;

static PS_STATE g_Ps;

/* ------------------------------------------------------------------ */
/* HwInitialize                                                      */
/* ------------------------------------------------------------------ */

/*
 * Initialisation resets the controller, discovers the logical drives and sizes the
 * completion queue. Everything else assumes this happened.
 * GAP: the controller reset sequence and capability read.
 */
static NTSTATUS
PsHwInitialize(_Inout_ PPS_STATE State)
{
    State->Queue.Depth = PS_MAX_COMMANDS;
    State->Queue.ProducerIndex = 0;
    State->Queue.ConsumerIndex = 0;
    State->HwInitialized = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
PsAddDrive(_Inout_ PPS_STATE State, _In_ ULONG TargetId, _In_ ULONG RaidLevel,
           _In_ ULONG64 SizeInSectors, _In_ ULONG DriveState)
{
    KIRQL irql;
    PPS_LOGICAL_DRIVE drive;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= PS_MAX_LD) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    drive = &State->Drives[State->DriveCount++];
    RtlZeroMemory(drive, sizeof(*drive));
    drive->TargetId = TargetId;
    drive->RaidLevel = RaidLevel;
    drive->SizeInSectors = SizeInSectors;
    drive->State = DriveState;
    drive->Present = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwStartIo                                                         */
/* ------------------------------------------------------------------ */

/*
 * An SRB becomes a MegaRAID command. Note there is no queue management here beyond
 * finding a free slot - StorPort already did the queueing.
 * GAP: the actual command frame write and the doorbell.
 */
static NTSTATUS
PsStartIo(_Inout_ PPS_STATE State, _In_ ULONG Opcode, _In_ ULONG TargetId, _In_ ULONG64 Lba,
          _In_ ULONG SectorCount, _Out_ PULONG CommandId)
{
    KIRQL irql;
    PPS_COMMAND command = NULL;
    ULONG i;

    if (!State->HwInitialized) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->CommandCount; i++) {
        if (!State->Commands[i].InUse) {
            command = &State->Commands[i];
            break;
        }
    }
    if (command == NULL) {
        if (State->CommandCount >= PS_MAX_COMMANDS) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        command = &State->Commands[State->CommandCount++];
    }
    RtlZeroMemory(command, sizeof(*command));
    command->CommandId = State->CommandCount;
    command->Opcode = Opcode;
    command->TargetId = TargetId;
    command->Lba = Lba;
    command->SectorCount = SectorCount;
    command->InUse = TRUE;
    State->CommandsIssued++;
    KeReleaseSpinLock(&State->Lock, irql);

    *CommandId = command->CommandId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HwInterrupt / completion                                          */
/* ------------------------------------------------------------------ */

/*
 * The interrupt handler walks the completion queue from the consumer index to the
 * producer index. A gap between them means the controller finished several commands;
 * equal indices mean this interrupt is spurious.
 * GAP: the actual ISR acknowledgement order.
 */
static ULONG
PsDrainCompletions(_Inout_ PPS_STATE State)
{
    ULONG completed = 0;

    while (State->Queue.ConsumerIndex != State->Queue.ProducerIndex) {
        State->Queue.ConsumerIndex++;
        if (State->Queue.ConsumerIndex >= State->Queue.Depth) {
            State->Queue.ConsumerIndex = 0;     /* the ring wraps */
        }
        State->Queue.CompletionsSeen++;
        completed++;
    }
    return completed;
}

static VOID
PsInterrupt(_Inout_ PPS_STATE State)
{
    State->Interrupts++;
    /* GAP: acknowledge the controller first, then drain. */
    (VOID)PsDrainCompletions(State);
}

/* ------------------------------------------------------------------ */
/* RAID status                                                       */
/* ------------------------------------------------------------------ */

/*
 * A degraded or rebuilding array still serves I/O, so the miniport keeps it present
 * and reports the state upward rather than failing the device.
 */
static ULONG
PsArrayState(_In_ PPS_STATE State)
{
    ULONG i;
    ULONG worst = 0;                /* 0 = optimal */

    for (i = 0; i < State->DriveCount; i++) {
        if (State->Drives[i].State > worst) {
            worst = State->Drives[i].State;
        }
    }
    (VOID)g_Ps;
    return worst;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG commandId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ps, sizeof(g_Ps));
    KeInitializeSpinLock(&g_Ps.Lock);
    ExInitializeRundownProtection(&g_Ps.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ps.Self = deviceObject;

    (VOID)PsHwInitialize(&g_Ps);
    /* One RAID 5 array, 2 TiB of 512-byte sectors. */
    (VOID)PsAddDrive(&g_Ps, 0, 5, 4294967296ULL, 0);
    (VOID)PsStartIo(&g_Ps, 0x28 /* READ(10) */, 0, 0, 8, &commandId);

    /* The controller signalled completion of that command. */
    g_Ps.Queue.ProducerIndex = 1;
    PsInterrupt(&g_Ps);
    (VOID)PsArrayState(&g_Ps);

    /* StorPort owns the device object, the queue and the SRB path; the miniport
     * callback registration is recorded rather than stubbed, because storport.h is
     * not in this header set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PsPassThrough;
    return STATUS_SUCCESS;
}