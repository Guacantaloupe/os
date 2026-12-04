/*
 * megasas2i.c — Clean-room C reimplementation of the Avago megasas2i.sys
 *                ("MEGASAS2i RAID Controller Driver for Windows" 6.714.22.00)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MEGASAS2i RAID Controller Driver for Windows"; vendor
 *    Avago Technologies; version 6.714.22.00; two DLLs - ntoskrnl and storport. Its
 *    internal name is megasas2.sys.
 * 2. This is the SAME driver as percsas3i analysed one round ago, under a different
 *    brand. percsas3i is Dell's name (PERC is their PowerEdge RAID Controller line)
 *    while megasas2i is the generic one; the code is shared and the install differs by
 *    INF. The version is newer - 6.714 against 6.604 - so this build covers the later
 *    SAS-3 controllers.
 * 3. The single substantive string settles it: ScsiMiniPort. That is the service group
 *    a StorPort miniport registers under, so the string table itself confirms what the
 *    imports implied last round - a plain miniport with nothing bolted on.
 * 4. That Windows ships several brand copies of one driver is worth recording: an OEM
 *    wants its own name in Device Manager, so the same code appears twice with
 *    different INFs and version numbers.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What the two builds differ in beyond version.
 *  - Whether 6.714 introduced a new command frame format.
 *  - Interrupt coalescing differences.
 *  - The supported device id list.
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

#define MG_POOL_TAG 0x3263616du   /* 'mac2' */
#define MG_MAX_COMMANDS 64
#define MG_MAX_LD 8

/* The one substantive string: the service group a StorPort miniport registers under. */
static const WCHAR g_ServiceGroup[] = L"ScsiMiniPort";

/* Link rates, in the order the controller generations appeared. */
typedef enum _MG_LINK_RATE {
    MgRate3Gbps = 0,
    MgRate6Gbps,
    MgRate12Gbps
} MG_LINK_RATE;

typedef struct _MG_COMPLETION_QUEUE {
    ULONG   ProducerIndex;
    ULONG   ConsumerIndex;
    ULONG   Depth;
} MG_COMPLETION_QUEUE, *PMG_COMPLETION_QUEUE;

typedef struct _MG_LOGICAL_DRIVE {
    ULONG       TargetId;
    ULONG       RaidLevel;
    ULONG64     SizeInSectors;
    ULONG       State;
    BOOLEAN     Present;
} MG_LOGICAL_DRIVE, *PMG_LOGICAL_DRIVE;

typedef struct _MG_COMMAND {
    ULONG   CommandId;
    ULONG   Opcode;
    ULONG   TargetId;
    ULONG64 Lba;
    BOOLEAN InUse;
} MG_COMMAND, *PMG_COMMAND;

typedef struct _MG_STATE {
    PDEVICE_OBJECT          Self;
    KSPIN_LOCK              Lock;
    MG_COMPLETION_QUEUE     Queue;
    MG_COMMAND              Commands[MG_MAX_COMMANDS];
    ULONG                   CommandCount;
    MG_LOGICAL_DRIVE        Drives[MG_MAX_LD];
    ULONG                   DriveCount;
    MG_LINK_RATE            LinkRate;
    ULONG                   Interrupts;
    BOOLEAN                 HwInitialized;
    EX_RUNDOWN_REF          Rundown;
} MG_STATE, *PMG_STATE;

static MG_STATE g_Mg;

/* ------------------------------------------------------------------ */
/* Initialisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * This generation negotiates a higher link rate than the 6.604 build: 12 Gbps SAS is
 * what the newer controllers add. The rest of the bring-up is identical.
 * GAP: the rate negotiation sequence.
 */
static NTSTATUS
MgHwInitialize(_Inout_ PMG_STATE State)
{
    State->Queue.Depth = MG_MAX_COMMANDS;
    State->Queue.ProducerIndex = 0;
    State->Queue.ConsumerIndex = 0;
    State->LinkRate = MgRate12Gbps;
    State->HwInitialized = TRUE;

    (VOID)g_ServiceGroup;
    return STATUS_SUCCESS;
}

static NTSTATUS
MgAddDrive(_Inout_ PMG_STATE State, _In_ ULONG TargetId, _In_ ULONG RaidLevel,
           _In_ ULONG64 SizeInSectors, _In_ ULONG DriveState)
{
    KIRQL irql;
    PMG_LOGICAL_DRIVE drive;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DriveCount >= MG_MAX_LD) {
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
/* I/O                                                               */
/* ------------------------------------------------------------------ */

static NTSTATUS
MgStartIo(_Inout_ PMG_STATE State, _In_ ULONG Opcode, _In_ ULONG TargetId, _In_ ULONG64 Lba,
          _Out_ PULONG CommandId)
{
    KIRQL irql;
    PMG_COMMAND command;

    if (!State->HwInitialized) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CommandCount >= MG_MAX_COMMANDS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    command = &State->Commands[State->CommandCount++];
    RtlZeroMemory(command, sizeof(*command));
    command->CommandId = State->CommandCount;
    command->Opcode = Opcode;
    command->TargetId = TargetId;
    command->Lba = Lba;
    command->InUse = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *CommandId = command->CommandId;
    return STATUS_SUCCESS;
}

/*
 * Same completion ring as percsas3i: the controller advances the producer, the driver
 * advances the consumer, and the ring wraps.
 */
static ULONG
MgDrainCompletions(_Inout_ PMG_STATE State)
{
    ULONG completed = 0;

    while (State->Queue.ConsumerIndex != State->Queue.ProducerIndex) {
        State->Queue.ConsumerIndex++;
        if (State->Queue.ConsumerIndex >= State->Queue.Depth) {
            State->Queue.ConsumerIndex = 0;
        }
        completed++;
    }
    return completed;
}

static VOID
MgInterrupt(_Inout_ PMG_STATE State)
{
    State->Interrupts++;
    /* GAP: acknowledge the controller, then drain the ring. */
    (VOID)MgDrainCompletions(State);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MgPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Mg, sizeof(g_Mg));
    KeInitializeSpinLock(&g_Mg.Lock);
    ExInitializeRundownProtection(&g_Mg.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mg.Self = deviceObject;

    (VOID)MgHwInitialize(&g_Mg);
    (VOID)MgAddDrive(&g_Mg, 0, 6, 8589934592ULL, 0);   /* RAID 6, 4 TiB */
    (VOID)MgStartIo(&g_Mg, 0x2A /* WRITE(10) */, 0, 1024, &commandId);

    g_Mg.Queue.ProducerIndex = 1;
    MgInterrupt(&g_Mg);

    /* StorPort owns the device object and the SRB path; the miniport callback
     * registration is recorded rather than stubbed, since storport.h is not in this
     * header set. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MgPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MgPassThrough;
    return STATUS_SUCCESS;
}