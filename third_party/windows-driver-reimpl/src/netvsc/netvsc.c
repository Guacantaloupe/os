/*
 * netvsc.c — Clean-room C reimplementation of Microsoft's netvsc.sys
 *            ("Virtual NDIS Miniport")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual NDIS Miniport"; INF wnetvsc.inf, class Net
 *    (a second package, wnetvsc_vfpp.inf, is class NetTrans). Six imported DLLs:
 *    ntoskrnl (80), NDIS (67), WppRecorder (7), vmbkmcl (32), WDFLDR (5), NETIO
 *    (4 NMR entry points).
 * 2. Mechanism - the largest driver in this project, so only the trunk is
 *    reproduced here:
 *      NDIS (67)      - a full miniport: NdisMRegisterMiniportDriver,
 *                       NdisMSendNetBufferListsComplete /
 *                       NdisMIndicateReceiveNetBufferLists for NBL traffic,
 *                       NdisAllocateNetBufferListPool, the OID paths,
 *                       NdisGetRssProcessorInformation + NdisGroupMaxProcessorCount
 *                       for RSS, NdisOpenNDKAdapter for Network Direct, and
 *                       NdisMAllocatePort.
 *      vmbkmcl (32)   - the network subset: VmbChannelCreateGpadl /
 *                       GetSystemAddressForGpadl (a SHARED ring, no copies),
 *                       bounce buffers, poll-ring mode, packet completion.
 *      NETIO (4)      - NmrRegisterClient / NmrClientAttachProvider, so this
 *                       driver is ALSO an NMR client.
 *      ntoskrnl      - notably the cache-aware rundown protection and its
 *                      acquire/release pair: the cache-aware variant,
 *                      which is what a per-packet hot path wants. MmMapIoSpaceEx
 *                       is here for the SR-IOV virtual-function proxy.
 *    Strings name the whole configuration surface: *RSSProfile, *NumRssQueues,
 *    Strings name the whole configuration surface: RSSProfile, NumRssQueues,
 *    *PacketDirect, RndisMsgTimeoutMS, HyperVNetworkAdapterName,
 *    ForwardingOptimization, and the counters PacketTracking/NblTracking/DpcBudget.
 * 3. Skeleton-level: 246 KB of .text; the RNDIS messages and ring layout are
 *    gaps.
 *
 * Documented gaps (marked inline):
 *  - The RNDIS message formats.
 *  - Ring sectioning and completion semantics.
 *  - The RSS indirect table configuration.
 *  - The VFPP virtual-function switch timing.
 *  - The NDK provider interface.
 *  - The counters.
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
NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(_In_ PHYSICAL_ADDRESS PhysicalAddress,
                                       _In_ SIZE_T NumberOfBytes,
                                       _In_ ULONG Protect);
NTKERNELAPI NTSTATUS NTAPI NmrRegisterClient(_In_ PVOID ClientCharacteristics,
                                              _In_ PVOID ClientContext,
                                              _Out_ PVOID *NmrClientHandle);

/* vmbkmcl.sys network subset: channel/packet stay opaque. */
typedef PVOID NV_CHANNEL;
typedef PVOID NV_GPADL;

NTKERNELAPI NTSTATUS NTAPI VmbChannelAllocate(_In_ ULONG Flags, _Out_ NV_CHANNEL *Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelCreateGpadl(_In_ NV_CHANNEL Channel, _In_ PVOID Buffer,
                                                 _In_ ULONG Length, _Out_ NV_GPADL *Gpadl);
NTKERNELAPI PVOID NTAPI VmbChannelGetSystemAddressForGpadl(_In_ NV_CHANNEL Channel,
                                                           _In_ NV_GPADL Gpadl);
NTKERNELAPI NTSTATUS NTAPI VmbChannelEnable(_In_ NV_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelDisable(_In_ NV_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelCleanup(_In_ NV_CHANNEL Channel);

/* NDIS entry points used by the skeleton. */
typedef struct _NV_MINIPORT_ADAPTER_HANDLE { ULONG Placeholder; } NV_ADAPTER, *PNV_ADAPTER;

NTKERNELAPI NTSTATUS NTAPI NdisMRegisterMiniportDriver(_In_ PDRIVER_OBJECT DriverObject,
                                                       _In_ PUNICODE_STRING RegistryPath,
                                                       _In_ PVOID MiniportDriverContext,
                                                       _In_ PVOID MiniportDriverCharacteristics,
                                                       _Out_ PVOID *NdisMiniportDriverHandle);
NTKERNELAPI VOID NTAPI NdisMDeregisterMiniportDriver(_In_ PVOID NdisMiniportDriverHandle);
NTKERNELAPI VOID NTAPI NdisMSendNetBufferListsComplete(_In_ PNV_ADAPTER Adapter,
                                                       _In_ PVOID NetBufferList,
                                                       _In_ ULONG SendCompleteFlags);
NTKERNELAPI VOID NTAPI NdisMIndicateReceiveNetBufferLists(_In_ PNV_ADAPTER Adapter,
                                                          _In_ PVOID NetBufferList,
                                                          _In_ ULONG PortNumber,
                                                          _In_ ULONG NumberOfNetBufferLists,
                                                          _In_ ULONG ReceiveFlags);


#define NV_POOL_TAG 0x5376744eu   /* 'NtvS' */
#define NV_MAX_QUEUES 16

/* Observed strings and parameter names. */
static const WCHAR g_ParametersKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\NetVsc\\Parameters";
static const WCHAR g_DeviceName[] = L"\\Device\\VPCIVSC";
static const WCHAR g_LinkName[] = L"\\DosDevices\\NetVsc";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
static const WCHAR g_ValueNumRssQueues[] = L"*NumRssQueues";
static const WCHAR g_ValueRssProfile[] = L"*RSSProfile";
static const WCHAR g_ValueJumbo[] = L"*JumboPacket";
static const WCHAR g_ValueNetworkDirect[] = L"*NetworkDirect";
static const WCHAR g_ValueRndisTimeout[] = L"RndisMsgTimeoutMS";

typedef struct _NV_QUEUE {
    ULONG       QueueId;
    ULONG       ProcessorIndex;
    BOOLEAN     Active;
} NV_QUEUE, *PNV_QUEUE;

typedef struct _NV_ADAPTER_CTX {
    PDEVICE_OBJECT  Self;
    NV_CHANNEL      Channel;
    NV_GPADL        RingGpadl;
    PVOID           RingAddress;        /* GetSystemAddressForGpadl */
    PVOID           Rundown;            /* cache-aware, not EX_RUNDOWN_REF */
    NV_QUEUE        Queues[NV_MAX_QUEUES];
    ULONG           QueueCount;
    ULONG           NumRssQueues;
    ULONG           JumboPacket;
    BOOLEAN         NetworkDirectEnabled;
} NV_ADAPTER_CTX, *PNV_ADAPTER_CTX;

static NV_ADAPTER_CTX g_Nv;

/* ------------------------------------------------------------------ */
/* Shared ring over GPADL                                             */
/* ------------------------------------------------------------------ */

/*
 * The ring is shared with the host as guest physical pages rather than copied;
 * that is why the GPADL imports exist at all.
 * GAP: the ring sectioning and completion semantics.
 */
static NTSTATUS
NvCreateRing(_Inout_ PNV_ADAPTER_CTX Context, _In_ ULONG Length)
{
    NTSTATUS status;

    status = VmbChannelCreateGpadl(Context->Channel, NULL, Length, &Context->RingGpadl);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    Context->RingAddress = VmbChannelGetSystemAddressForGpadl(Context->Channel,
                                                              Context->RingGpadl);
    return (Context->RingAddress != NULL) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* RSS                                                                */
/* ------------------------------------------------------------------ */

/*
 * Queue count comes from *NumRssQueues; the profile string selects how the
 * processors are assigned.
 * GAP: the indirect table configuration.
 */
static VOID
NvConfigureRss(_Inout_ PNV_ADAPTER_CTX Context)
{
    ULONG i;
    ULONG active = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);

    if (Context->NumRssQueues == 0 || Context->NumRssQueues > NV_MAX_QUEUES) {
        Context->NumRssQueues = 1;
    }
    if (Context->NumRssQueues > active) {
        Context->NumRssQueues = active;
    }

    Context->QueueCount = Context->NumRssQueues;
    for (i = 0; i < Context->QueueCount; i++) {
        Context->Queues[i].QueueId = i;
        Context->Queues[i].ProcessorIndex = i % active;
        Context->Queues[i].Active = TRUE;
    }
}

/* ------------------------------------------------------------------ */
/* Send / receive                                                     */
/* ------------------------------------------------------------------ */

/*
 * The NBL paths. Note the cache-aware rundown is held around the ring access,
 * which is what the ntoskrnl imports say.
 * GAP: the RNDIS message wrapping.
 */
static VOID
NvSendNetBufferLists(_Inout_ PNV_ADAPTER_CTX Context, _In_ PVOID NetBufferList,
                     _In_ ULONG NumberOfNetBufferLists)
{
    if (!ExAcquireRundownProtectionCacheAware(Context->Rundown)) {
        return;
    }

    /* GAP: wrap each NBL in an RNDIS message and hand it to the channel. */

    ExReleaseRundownProtectionCacheAware(Context->Rundown);
    NdisMSendNetBufferListsComplete((PNV_ADAPTER)Context, NetBufferList, 0);
    UNREFERENCED_PARAMETER(NumberOfNetBufferLists);
}

static VOID
NvIndicateReceive(_Inout_ PNV_ADAPTER_CTX Context, _In_ PVOID NetBufferList,
                  _In_ ULONG NumberOfNetBufferLists)
{
    if (!ExAcquireRundownProtectionCacheAware(Context->Rundown)) {
        return;
    }

    NdisMIndicateReceiveNetBufferLists((PNV_ADAPTER)Context, NetBufferList, 0,
                                       NumberOfNetBufferLists, 0);

    ExReleaseRundownProtectionCacheAware(Context->Rundown);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING link;
    PVOID ndisHandle = NULL;
    NTSTATUS status;

    RtlZeroMemory(&g_Nv, sizeof(g_Nv));
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_LinkName);

    /* Heartbeat + control device. */
    status = IoCreateDevice(DriverObject, sizeof(NV_ADAPTER_CTX), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nv.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&link, &name);

    /* Cache-aware rundown for the per-packet hot path. */
    g_Nv.Rundown = ExAllocateCacheAwareRundownProtection(POOL_FLAG_NON_PAGED, NV_POOL_TAG);

    status = VmbChannelAllocate(0, &g_Nv.Channel);
    if (NT_SUCCESS(status)) {
        (VOID)VmbChannelEnable(g_Nv.Channel);
        (VOID)NvCreateRing(&g_Nv, 0x10000);
    }

    /* GAP: *NumRssQueues / *RSSProfile come from the Parameters key. */
    g_Nv.NumRssQueues = 1;
    NvConfigureRss(&g_Nv);

    /* Register as an NDIS miniport; the characteristics block is a gap. */
    (VOID)NdisMRegisterMiniportDriver(DriverObject, RegistryPath, &g_Nv, NULL, &ndisHandle);

    (VOID)g_ParametersKey;
    (VOID)g_Sddl;
    (VOID)g_ValueNumRssQueues;
    (VOID)g_ValueRssProfile;
    (VOID)g_ValueJumbo;
    (VOID)g_ValueNetworkDirect;
    (VOID)g_ValueRndisTimeout;
    (VOID)&NvSendNetBufferLists;
    (VOID)&NvIndicateReceive;
    (VOID)NmrRegisterClient;
    (VOID)MmMapIoSpaceEx;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NvPassThrough;
    return STATUS_SUCCESS;
}
