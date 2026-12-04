/*
 * vwifimp.c — Clean-room C reimplementation of Microsoft's vwifimp.sys
 *               ("Virtual WiFi Miniport Driver", 88 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: an NDIS miniport that also imports vwififlt, the Virtual WiFi filter. Twenty-six Unicode strings, most of them cached network settings: NetCfgInstanceId,
 *    DhcpDefaultGateway, LastIPv4, LastIPv6, LastGWv4, LastGWv6, LastDNSv4, LastDNSv6.
 * 2. The pair is the mechanism: vwififlt intercepts on the real adapter and vwifimp presents what it intercepts as an independent network card. One physical radio becomes two logical
 *    adapters, which is what Mobile Hotspot and Wi-Fi Direct need.
 * 3. The Last* strings exist because a virtual adapter is short-lived - it exists only while the hotspot is on - and it must nonetheless inherit the physical adapter gateway and
 *    DNS settings to work. So the driver keeps the last known good configuration and replays it when the virtual adapter is rebuilt.
 * 4. A full hotspot path uses four drivers from this project: vwififlt, this one, ICS (one of the two NATs, IPNAT or winnat), and the real radio miniport. Worth recording because it
 *    is the first time the chain appears complete here.
 * 5. Eighty-eight kilobytes for a card with no hardware is NDIS interface cost: InitializeEx, HaltEx, ResetEx, send and return paths, OID query and set, power states, statistics.
 *    The same shape as the fifty-eight kilobytes KMDF demanded for a pure proxy - the frameworks interface is larger than the implementation.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The vwififlt protocol.
 *  - Virtual adapter creation and destruction.
 *  - When configuration inheritance happens.
 *  - Wi-Fi Direct role negotiation.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VW_POOL_TAG 0x6d697677u   /* 'vwim' */
#define VW_MAX_PEERS 4

/* Observed strings: the identity and the cached configuration. */
static const WCHAR g_NetCfgInstanceId[] = L"NetCfgInstanceId";
static const WCHAR g_DhcpDefaultGateway[] = L"DhcpDefaultGateway";
static const WCHAR g_LastIPv4[] = L"LastIPv4";
static const WCHAR g_LastIPv6[] = L"LastIPv6";
static const WCHAR g_LastGwV4[] = L"LastGWv4";
static const WCHAR g_LastGwV6[] = L"LastGWv6";
static const WCHAR g_LastDnsV4[] = L"LastDNSv4";
static const WCHAR g_LastDnsV6[] = L"LastDNSv6";
static const char g_SymInvalidIp[] = "MbbInvalidIP";
static const char g_SymSubnet[] = "SubnetAddrOrPrefixLen";

/* The configuration a short-lived virtual adapter inherits from the physical one. */
typedef struct _VW_CONFIG {
    ULONG       Ipv4;
    ULONG       GwV4;
    ULONG       DnsV4;
    ULONG64     Ipv6Prefix;         /* abstracted: the v6 side is a prefix plus interface id */
    ULONG       PrefixLength;
    ULONG       DnsV6;
    BOOLEAN     FromDhcp;
    BOOLEAN     Valid;
} VW_CONFIG, *PVW_CONFIG;

/* A peer on the virtual adapter - the hotspot client. */
typedef struct _VW_PEER {
    ULONG       PeerId;
    ULONG       Address;
    ULONG64     BytesSent;
    ULONG64     BytesReceived;
    BOOLEAN     Associated;
} VW_PEER, *PVW_PEER;

typedef struct _VW_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VW_CONFIG       Cached;         /* replayed when the adapter is rebuilt */
    VW_PEER         Peers[VW_MAX_PEERS];
    ULONG           PeerCount;
    ULONG           AdapterCreations;
    ULONG           CacheReplays;
    ULONG           CacheMisses;
    ULONG           ConfigQueries;
    ULONG           OidRequests;
    BOOLEAN         Up;
    EX_RUNDOWN_REF  Rundown;
} VW_STATE, *PVW_STATE;

static VW_STATE g_Vw;

/* ------------------------------------------------------------------ */
/* Configuration cache                                               */
/* ------------------------------------------------------------------ */

/*
 * A virtual adapter exists only while the hotspot is on, so it cannot assume the network settings are still there. The last known good configuration is cached and replayed -
 * otherwise the virtual card would come up with no gateway and no DNS.
 * GAP: the vwififlt protocol and the inheritance timing.
 */
static NTSTATUS
VwSaveConfiguration(_Inout_ PVW_STATE State, _In_ ULONG Ipv4, _In_ ULONG GwV4, _In_ ULONG DnsV4,
                    _In_ BOOLEAN FromDhcp)
{
    KIRQL irql;

    if (Ipv4 == 0) {
        /* No address means nothing worth caching. */
        State->CacheMisses++;
        (VOID)g_SymInvalidIp;
        return STATUS_INVALID_PARAMETER;
    }
    if (GwV4 == 0) {
        /* A gateway is required: a hotspot with no route out is useless to its clients. */
        State->CacheMisses++;
        (VOID)g_SymInvalidIp;
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    State->Cached.Ipv4 = Ipv4;
    State->Cached.GwV4 = GwV4;
    State->Cached.DnsV4 = DnsV4;
    State->Cached.FromDhcp = FromDhcp;
    State->Cached.Valid = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_LastIPv4;
    (VOID)g_LastIPv6;
    (VOID)g_LastGwV6;
    (VOID)g_LastDnsV6;
    (VOID)g_LastGwV4;
    (VOID)g_LastDnsV4;
    (VOID)g_DhcpDefaultGateway;
    (VOID)g_SymSubnet;
    return STATUS_SUCCESS;
}

/*
 * Replay happens when the virtual adapter is created, which is the only moment the configuration is needed - and it is the whole reason the cache exists.
 */
static NTSTATUS
VwReplayConfiguration(_Inout_ PVW_STATE State, _Out_ PULONG Ipv4, _Out_ PULONG GwV4)
{
    if (!State->Cached.Valid) {
        /* Nothing to replay: the adapter comes up unconfigured. */
        State->CacheMisses++;
        return STATUS_UNSUCCESSFUL;
    }
    *Ipv4 = State->Cached.Ipv4;
    *GwV4 = State->Cached.GwV4;
    State->CacheReplays++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Adapter                                                           */
/* ------------------------------------------------------------------ */

/*
 * Creating the adapter is what makes one physical radio look like two cards; the filter driver decides what traffic reaches it.
 */
static NTSTATUS
VwCreateAdapter(_Inout_ PVW_STATE State, _Out_ PULONG AdapterId)
{
    if (!State->Cached.Valid) {
        /* Refuse rather than bring up a card that cannot route. */
        return STATUS_UNSUCCESSFUL;
    }
    State->AdapterCreations++;
    State->Up = TRUE;
    *AdapterId = State->AdapterCreations;
    (VOID)g_NetCfgInstanceId;
    return STATUS_SUCCESS;
}

static VOID
VwHaltAdapter(_Inout_ PVW_STATE State)
{
    /* The configuration survives the halt; that is the point of caching it. */
    State->Up = FALSE;
    for (ULONG i = 0; i < State->PeerCount; i++) {
        State->Peers[i].Associated = FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Peers and traffic                                                 */
/* ------------------------------------------------------------------ */

static NTSTATUS
VwAssociatePeer(_Inout_ PVW_STATE State, _In_ ULONG Address, _Out_ PULONG PeerId)
{
    KIRQL irql;

    if (!State->Up) {
        return STATUS_DEVICE_NOT_CONNECTED;     /* no adapter, nowhere to associate */
    }
    if (Address == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PeerCount >= VW_MAX_PEERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Peers[State->PeerCount].PeerId = State->PeerCount;
    State->Peers[State->PeerCount].Address = Address;
    State->Peers[State->PeerCount].Associated = TRUE;
    *PeerId = State->PeerCount;
    State->PeerCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * OID requests are what NDIS asks of any miniport, hardware or not - which is where the eighty-eight kilobytes go.
 */
static NTSTATUS
VwHandleOid(_Inout_ PVW_STATE State, _In_ ULONG Oid, _In_ BOOLEAN Set, _In_ ULONG Value)
{
    State->OidRequests++;
    State->ConfigQueries++;
    if (!State->Up && Oid != 0) {
        /* Queries against a halted adapter fail rather than return stale data. */
        return STATUS_DEVICE_NOT_CONNECTED;
    }
    if (Set && !State->Cached.Valid) {
        /* A set before any configuration is known cannot be validated against anything. */
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)Value;
    return STATUS_SUCCESS;
}

static NTSTATUS
VwSendToPeer(_Inout_ PVW_STATE State, _In_ ULONG PeerId, _In_ ULONG64 Length)
{
    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (PeerId >= State->PeerCount || !State->Peers[PeerId].Associated) {
        return STATUS_DEVICE_NOT_CONNECTED;
    }
    State->Peers[PeerId].BytesSent += Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */
static NTSTATUS NTAPI
VwPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG adapterId = 0;
    ULONG peerId = 0;
    ULONG ipv4 = 0;
    ULONG gw = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vw, sizeof(g_Vw));
    KeInitializeSpinLock(&g_Vw.Lock);
    ExInitializeRundownProtection(&g_Vw.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vw.Self = deviceObject;

    /* The physical configuration cached, the adapter created from it, a peer associated, a send, then a halt and a replay from the cache. */
    (VOID)VwSaveConfiguration(&g_Vw, 0xC0A80102, 0xC0A80101, 0xC0A80101, TRUE);
    (VOID)VwCreateAdapter(&g_Vw, &adapterId);
    (VOID)VwAssociatePeer(&g_Vw, 0xC0A80D02, &peerId);
    (VOID)VwSendToPeer(&g_Vw, peerId, 1500);
    (VOID)VwHandleOid(&g_Vw, 1, FALSE, 0);
    VwHaltAdapter(&g_Vw);
    (VOID)VwReplayConfiguration(&g_Vw, &ipv4, &gw);

    /* The vwififlt protocol, the adapter lifecycle and Wi-Fi Direct role negotiation are GAPs: the interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VwPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VwPassThrough;
    return STATUS_SUCCESS;
}
