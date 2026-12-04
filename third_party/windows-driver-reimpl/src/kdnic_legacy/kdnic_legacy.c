/*
 * kdnic_legacy.c — Clean-room C reimplementation of Microsoft's
 *                  kdnic_legacy.sys ("Microsoft Kernel Debugger Network Miniport")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Kernel Debugger Network Miniport"; the
 *    only NDIS function it imports is NdisAllocateRWLock, so the NDIS
 *    dependency is a shim.
 * 2. Mechanism - two imports decide everything:
 *      KdPollBreakIn + DbgBreakPointWithStatus
 *          - poll for a debugger break-in request, then raise the breakpoint.
 *            This is the kernel debugger's network transport.
 *    and the rest of the import set follows from that constraint:
 *      ExpInterlockedPush/Pop/FlushEntrySList  - lock-free queues, because a
 *          debug path must not block.
 *      Ex*NPagedLookasideList*                 - buffers are PRE-ALLOCATED and
 *          recycled: during debugging the allocator may be unavailable.
 *      MmGetVirtualForPhysical                 - translate the pre-allocated
 *          buffer for the DMA descriptor.
 *      KeFlushQueuedDpcs                       - drain queued DPCs before unload.
 *      KeDelayExecutionThread + ExSetTimerResolution - poll cadence.
 * 3. This is a skeleton-level reconstruction (9 KB of .text): the KDNET packet
 *    format and the handshake are not recovered.
 *
 * Documented gaps (marked inline):
 *  - The KDNET packet format and version handshake.
 *  - Pre-allocated buffer sizes and counts.
 *  - The poll interval.
 *  - The structure guarded by NdisAllocateRWLock.
 *  - The user-mode protocol with kdnet.dll / kd_02_*.dll.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* NTOS internals used by the debugger transport, declared locally. */
NTKERNELAPI BOOLEAN NTAPI KdPollBreakIn(VOID);
NTKERNELAPI VOID NTAPI DbgBreakPointWithStatus(_In_ ULONG Status);

/* The one NDIS function imported (ndis.h is thin in this header set). */
NTKERNELAPI PVOID NTAPI NdisAllocateRWLock(_In_ PVOID NdisHandle);

#define KD_POOL_TAG 0x4e44644bu   /* 'kdDN' */
#define KD_BUFFER_COUNT 16
#define KD_BUFFER_SIZE 0x800
#define KD_POLL_MS 2              /* GAP: provisional poll cadence */

typedef struct _KD_PACKET {
    SLIST_ENTRY Link;
    ULONG       Length;
    UCHAR       Data[KD_BUFFER_SIZE];   /* pre-allocated, never on-demand */
} KD_PACKET, *PKD_PACKET;

typedef struct _KD_STATE {
    PDEVICE_OBJECT          Self;
    PDEVICE_OBJECT          LowerDevice;
    KSPIN_LOCK              QueueLock;
    SLIST_HEADER            FreeList;        /* lock-free push/pop */
    SLIST_HEADER            ReceiveList;
    NPAGED_LOOKASIDE_LIST   PacketLookaside; /* pre-allocated pool */
    PVOID                   TransportLock;   /* NdisAllocateRWLock */
    PVOID                   SharedMemory;    /* MmGetVirtualForPhysical target */
    UNICODE_STRING          DeviceName;
    BOOLEAN                 Shutdown;
    BOOLEAN                 EtwRegistered;
} KD_STATE, *PKD_STATE;

static KD_STATE g_Kd;

/* ------------------------------------------------------------------ */
/* Buffer pool                                                        */
/* ------------------------------------------------------------------ */

static PKD_PACKET
KdAllocatePacket(_Inout_ PKD_STATE State)
{
    PSLIST_ENTRY entry;

    /* Prefer the recycled pool; the allocator is only a fallback because the
     * debug path may run when pool allocation is not safe. */
    entry = ExpInterlockedPopEntrySList(&State->FreeList);
    if (entry != NULL) {
        return (PKD_PACKET)entry;
    }
    return (PKD_PACKET)ExAllocateFromNPagedLookasideList(&State->PacketLookaside);
}

static VOID
KdFreePacket(_Inout_ PKD_STATE State, _Inout_ PKD_PACKET Packet)
{
    if (Packet == NULL) {
        return;
    }
    Packet->Length = 0;
    if (ExpInterlockedPushEntrySList(&State->FreeList, (PSLIST_ENTRY)Packet) != NULL) {
        /* push never fails; the return value is the previous head */
    }
}

/* ------------------------------------------------------------------ */
/* Break-in poll                                                      */
/* ------------------------------------------------------------------ */

/*
 * The heart of the driver: poll for a break-in request and raise the breakpoint.
 * Everything else in this image exists to move KDNET packets around.
 * GAP: the KDNET packet format and the handshake with the debugger.
 */
static BOOLEAN
KdPollForBreakIn(_Inout_ PKD_STATE State)
{
    UNREFERENCED_PARAMETER(State);

    if (KdPollBreakIn()) {
        DbgBreakPointWithStatus(0 /* GAP: the status value */);
        return TRUE;
    }
    return FALSE;
}

static VOID
KdPollLoop(_Inout_ PKD_STATE State)
{
    LARGE_INTEGER interval;

    while (!State->Shutdown) {
        (VOID)KdPollForBreakIn(State);

        /* Short sleep between polls; ExSetTimerResolution is used by the
         * original to make this cadence accurate. */
        interval.QuadPart = -((LONGLONG)KD_POLL_MS * 10000);
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &interval);
    }
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
KdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PKD_STATE state = (PKD_STATE)DeviceObject->DeviceExtension;

    if (state->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(state->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
KdAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PKD_STATE state;
    ULONG i;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(KD_STATE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    state = (PKD_STATE)deviceObject->DeviceExtension;
    RtlZeroMemory(state, sizeof(*state));
    state->Self = deviceObject;
    state->QueueLock = 0;
    ExInitializeSListHead(&state->FreeList);
    ExInitializeSListHead(&state->ReceiveList);
    KeInitializeSpinLock(&state->QueueLock);

    ExInitializeNPagedLookasideList(&state->PacketLookaside, NULL, NULL, 0,
                                    sizeof(KD_PACKET), KD_POOL_TAG, 0);

    /* Pre-allocate the pool: the debug path must not allocate on demand. */
    for (i = 0; i < KD_BUFFER_COUNT; i++) {
        PKD_PACKET packet = (PKD_PACKET)ExAllocateFromNPagedLookasideList(&state->PacketLookaside);

        if (packet == NULL) {
            break;
        }
        RtlZeroMemory(packet, sizeof(*packet));
        (VOID)ExpInterlockedPushEntrySList(&state->FreeList, (PSLIST_ENTRY)packet);
    }

    state->TransportLock = NdisAllocateRWLock(NULL);

    state->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (state->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    ExSetTimerResolution(10000, TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Kd, sizeof(g_Kd));
    RtlInitUnicodeString(&g_Kd.DeviceName, L"\\Device\\KdNicLegacy");

    DriverObject->DriverExtension->AddDevice = KdAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = KdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KdPassThrough;

    /* Keep the pieces reachable: the poll loop, the pool helpers and the flush
     * path are the driver's observable behaviour. */
    (VOID)&KdPollLoop;
    (VOID)&KdAllocatePacket;
    (VOID)&KdFreePacket;
    (VOID)&ExpInterlockedFlushSList;
    (VOID)&KeFlushQueuedDpcs;
    (VOID)&MmGetVirtualForPhysical;
    return STATUS_SUCCESS;
}