/*
 * storvsc.c — Clean-room C reimplementation of Microsoft's storvsc.sys
 *             ("Storage VSC Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage VSC Driver"; imports come from ntoskrnl,
 *    vmbkmcl.sys and storport.sys.
 * 2. Mechanism:
 *      storport.sys - only six services: StorPortInitialize, Notification,
 *          LogError, StallExecution, GetPhysicalAddress, ExtendedFunction.
 *          Note what is absent: no StorPortBusy/Ready/SynchronizeAccess, so the
 *          queue is left to StorPort defaults, unlike HpSAMD which gates it by
 *          hand. This is the ninth storage miniport in the project and the only
 *          one whose transport is VMBus rather than PCI.
 *      vmbkmcl.sys, the storage subset - VmbChannelAllocateForStorage,
 *          VmbChannelCreateGpadl, VmbPacketSendWithExternalMdl,
 *          VmbChannelSendSynchronousRequest, VmbPacketSetCompletionRoutine,
 *          VmbChannelInitSetBounceBufferSizes, InitSetMaximumPacketSize,
 *          ClientChannelInitSetRingBufferPageCount, GetSystemAddressForGpadl.
 *          GPADL is the heart of it: the SRB data buffer is shared with the host
 *          as guest physical pages rather than copied.
 *      KeWaitForMultipleObjects + PsCreateSystemThread - a worker thread drives
 *          channel events.
 *      qsort - the multi-channel selection sorts candidate channels.
 *      KeBugCheckEx - unrecoverable path.
 *      the seven Wil entries - ninth driver in this project to use them.
 *    Strings give the configuration surface: ChannelCount, ChannelMask,
 *    MaximumTransferSize, MultiPhaseResumeEnabled, and the Parameters\Device key.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - GPADL granularity and reuse.
 *  - The multi-channel selection key used with qsort.
 *  - The VSC protocol messages (SCSI command encapsulation).
 *  - The MultiPhaseResumeEnabled state machine.
 *  - What the two exports are for.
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

/* vmbkmcl.sys storage API: declared locally, channel objects stay opaque. */
typedef PVOID SV_CHANNEL;
typedef PVOID SV_PACKET;
typedef ULONGLONG SV_GPADL;

NTKERNELAPI NTSTATUS NTAPI VmbChannelAllocateForStorage(_In_ ULONG Flags,
                                                        _Out_ SV_CHANNEL *Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelInitSetRingBufferPageCount(_In_ SV_CHANNEL Channel,
                                                               _In_ ULONG PageCount);
NTKERNELAPI NTSTATUS NTAPI VmbChannelEnable(_In_ SV_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelDisable(_In_ SV_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelCleanup(_In_ SV_CHANNEL Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelCreateGpadl(_In_ SV_CHANNEL Channel,
                                                 _In_ PVOID Buffer,
                                                 _In_ ULONG Length,
                                                 _Out_ SV_GPADL *Gpadl);
NTKERNELAPI VOID NTAPI VmbChannelDeleteGpadl(_In_ SV_CHANNEL Channel, _In_ SV_GPADL Gpadl);
NTKERNELAPI NTSTATUS NTAPI VmbPacketSendWithExternalMdl(_In_ SV_CHANNEL Channel,
                                                        _In_ PVOID Mdl,
                                                        _In_ ULONG Length);
NTKERNELAPI NTSTATUS NTAPI VmbChannelSendSynchronousRequest(_In_ SV_CHANNEL Channel,
                                                            _In_ PVOID Request,
                                                            _In_ ULONG RequestLength,
                                                            _Out_ PVOID Response,
                                                            _Inout_ PULONG ResponseLength);

/* StorPort interface, declared locally (no storport.h in this header set). */
typedef struct _SV_ADAPTER SV_ADAPTER, *PSV_ADAPTER;

typedef struct _SV_HW_INIT_DATA {
    ULONG    HwInitializationDataSize;
    ULONG    AdapterInterfaceType;
    ULONG    HwInitReserved[2];
    NTSTATUS (NTAPI *HwInitialize)(_In_ PSV_ADAPTER Adapter);
    BOOLEAN  (NTAPI *HwStartIo)(_In_ PSV_ADAPTER Adapter, _In_ PVOID Srb);
    NTSTATUS (NTAPI *HwFindAdapter)(_In_ PSV_ADAPTER Adapter, _In_ PVOID Context,
                                   _In_ PVOID BusInformation, _In_ PVOID ArgumentString,
                                   _Out_ PULONG Again);
    BOOLEAN  (NTAPI *HwResetBus)(_In_ PSV_ADAPTER Adapter, _In_ ULONG PathId);
    ULONG    AdapterState;
    ULONG    Reserved[8];
} SV_HW_INIT_DATA, *PSV_HW_INIT_DATA;

NTKERNELAPI NTSTATUS NTAPI StorPortInitialize(_In_ PDRIVER_OBJECT DriverObject,
                                             _In_ PUNICODE_STRING RegistryPath,
                                             _In_ PSV_HW_INIT_DATA HwInitializationData);
NTKERNELAPI VOID NTAPI StorPortNotification(_In_ ULONG NotificationType,
                                            _In_ PSV_ADAPTER Adapter,
                                            _In_ PVOID Argument, ...);

#define SV_POOL_TAG 0x53767353u   /* 'SsvS' */
#define SV_MAX_CHANNELS 8

struct _SV_ADAPTER {
    PVOID           Registers;
    SV_CHANNEL      Channels[SV_MAX_CHANNELS];
    ULONG           ChannelCount;
    ULONG           ChannelMask;
    ULONG           MaximumTransferSize;
    PDEVICE_OBJECT  DeviceObject;
    ULONG           PathId;
    BOOLEAN         MultiPhaseResume;
    HANDLE          WorkerHandle;
};

static SV_ADAPTER g_Sv;

/* ------------------------------------------------------------------ */
/* Channel setup                                                      */
/* ------------------------------------------------------------------ */

/*
 * One VMBus channel per configured channel, honouring ChannelCount/ChannelMask.
 * GAP: the selection order the original derives with qsort.
 */
static NTSTATUS
SvOpenChannels(_Inout_ PSV_ADAPTER Adapter)
{
    ULONG i;
    NTSTATUS status = STATUS_SUCCESS;

    if (Adapter->ChannelCount == 0 || Adapter->ChannelCount > SV_MAX_CHANNELS) {
        Adapter->ChannelCount = 1;
    }

    for (i = 0; i < Adapter->ChannelCount; i++) {
        SV_CHANNEL channel = NULL;

        if ((Adapter->ChannelMask != 0) && ((Adapter->ChannelMask & (1u << i)) == 0)) {
            continue;
        }
        status = VmbChannelAllocateForStorage(0, &channel);
        if (!NT_SUCCESS(status)) {
            break;
        }
        (VOID)VmbChannelInitSetRingBufferPageCount(channel, 0x10);
        if (!NT_SUCCESS(VmbChannelEnable(channel))) {
            (VOID)VmbChannelCleanup(channel);
            break;
        }
        Adapter->Channels[i] = channel;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* SRB path: share the buffer with the host via GPADL                 */
/* ------------------------------------------------------------------ */

/*
 * The data buffer is not copied: a GPADL describes the guest physical pages and
 * the packet carries that descriptor.
 * GAP: GPADL granularity, reuse and the VSC message layout.
 */
static BOOLEAN
SvSendSrb(_Inout_ PSV_ADAPTER Adapter, _In_ PVOID Srb)
{
    SV_CHANNEL channel;
    SV_GPADL gpadl = 0;
    NTSTATUS status;

    if (Adapter->ChannelCount == 0 || Adapter->Channels[0] == NULL) {
        return FALSE;
    }
    channel = Adapter->Channels[0];

    /* GAP: the SRB data buffer and length are extracted from the SRB here. */
    status = VmbChannelCreateGpadl(channel, NULL, 0, &gpadl);
    if (!NT_SUCCESS(status)) {
        return FALSE;
    }

    /* GAP: build the VSC request and send it with the GPADL attached. */
    (VOID)VmbPacketSendWithExternalMdl;

    VmbChannelDeleteGpadl(channel, gpadl);
    StorPortNotification(0 /* RequestComplete */, Adapter, Srb);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Worker thread                                                      */
/* ------------------------------------------------------------------ */

static VOID
SvWorkerThread(_In_ PVOID StartContext)
{
    PSV_ADAPTER adapter = (PSV_ADAPTER)StartContext;

    for (;;) {
        PVOID waits[1];
        LARGE_INTEGER timeout;

        if (adapter == NULL || adapter->ChannelCount == 0) {
            break;
        }
        /* GAP: wait on the channel state-change event and the stop event. */
        waits[0] = &adapter->MultiPhaseResume;
        timeout.QuadPart = -10000000LL;
        if (KeWaitForMultipleObjects(1, waits, WaitAny, Executive, KernelMode,
                                     FALSE, &timeout, NULL) == STATUS_WAIT_0) {
            break;
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ------------------------------------------------------------------ */
/* Miniport callbacks                                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SvFindAdapter(_In_ PSV_ADAPTER Adapter, _In_ PVOID Context, _In_ PVOID BusInformation,
              _In_ PVOID ArgumentString, _Out_ PULONG Again)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);

    *Again = 0;
    Adapter->ChannelCount = 1;
    Adapter->ChannelMask = 0;
    Adapter->MaximumTransferSize = 0x10000;
    (VOID)SvOpenChannels(Adapter);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
SvHwInitialize(_In_ PSV_ADAPTER Adapter)
{
    (VOID)Adapter;
    return STATUS_SUCCESS;
}

static BOOLEAN NTAPI
SvHwStartIo(_In_ PSV_ADAPTER Adapter, _In_ PVOID Srb)
{
    return SvSendSrb(Adapter, Srb);
}

static BOOLEAN NTAPI
SvHwResetBus(_In_ PSV_ADAPTER Adapter, _In_ ULONG PathId)
{
    UNREFERENCED_PARAMETER(PathId);
    (VOID)Adapter;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    static SV_HW_INIT_DATA hwInitData;

    RtlZeroMemory(&g_Sv, sizeof(g_Sv));
    RtlZeroMemory(&hwInitData, sizeof(hwInitData));
    hwInitData.HwInitializationDataSize = sizeof(SV_HW_INIT_DATA);
    hwInitData.AdapterInterfaceType = 4;            /* PCIBus, as declared */
    hwInitData.HwInitialize = SvHwInitialize;
    hwInitData.HwStartIo = SvHwStartIo;
    hwInitData.HwFindAdapter = SvFindAdapter;
    hwInitData.HwResetBus = SvHwResetBus;

    (VOID)&SvWorkerThread;
    (VOID)VmbChannelSendSynchronousRequest;
    return StorPortInitialize(DriverObject, RegistryPath, &hwInitData);
}