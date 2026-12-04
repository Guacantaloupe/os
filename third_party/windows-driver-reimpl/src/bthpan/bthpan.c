/*
 * bthpan.c — Clean-room C reimplementation of Microsoft's bthpan.sys
 *              ("Bluetooth Personal Area Networking", 160 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth Personal Area Networking"; two DLLs - ntoskrnl and NDIS, so it presents a network
 *    interface. Strings include "Network Access Point Service", the SDP fields ServiceName, ServiceDesc and ServiceLangT,
 *    MiniportName and StartUpRole.
 * 2. Bluetooth PAN defines three roles - NAP provides network access and is the equivalent of a router, GN forms an ad-hoc
 *    group with no outside network, and PANU is the client attaching to either. The string "Network Access Point Service"
 *    names NAP directly, which is what makes Bluetooth tethering work: a phone shares its connection and the PC grows a
 *    "Bluetooth Device (Personal Area Network)" adapter.
 * 3. That makes it the fifth virtual network interface in this project, after netvsc for Hyper-V, wanarp for dial-up,
 *    l2bridge for bridging and vwififlt for virtual Wi-Fi. Five things that look like network cards and are not.
 * 4. ServiceName, ServiceDesc and ServiceLangT are SDP record fields, and SDP is how Bluetooth devices learn what each other
 *    can do. So this driver ADVERTISES a NAP service while bthhfenum (round 198) DISCOVERS HFP services - two sides of the
 *    same mechanism, one speaking, one listening.
 * 5. BNEP is the mechanism: it encapsulates ethernet frames inside an L2CAP channel, so a PAN link behaves exactly like an
 *    ethernet segment and ARP, DHCP and IP all work unchanged. A new medium dressed as an old one, which puts it in this
 *    project's disguise family alongside bthmodem (RFCOMM as a COM port) and afunix (IPC as a socket) - six members now.
 * 6. The security point matters for a driver that can offer network access: a NAP exposes your connection to any nearby
 *    device that pairs successfully, and Bluetooth PAN was one of the paths used by bluejacking and bluesnarfing. Pairing
 *    and authorisation must be strict, and the safe default start-up role is PANU, the client, because serving is the larger
 *    exposure.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The BNEP frame format.
 *  - PAN connection establishment.
 *  - The full SDP record.
 *  - Role switching.
 *  - The interface to bthport.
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

#define BP_POOL_TAG 0x6e617074u   /* 'tpan' */
#define BP_MAX_PEERS 4
#define BP_MAX_FRAME 1514          /* the ethernet frame size BNEP carries */

/* Observed strings. */
static const WCHAR g_NapServiceName[] = L"Network Access Point Service";
static const WCHAR g_ValueServiceName[] = L"ServiceName";
static const WCHAR g_ValueServiceDesc[] = L"ServiceDesc";
static const WCHAR g_ValueServiceLang[] = L"ServiceLangT";
static const WCHAR g_ValueMiniportName[] = L"MiniportName";
static const WCHAR g_ValueStartUpRole[] = L"StartUpRole";
static const WCHAR g_ConfigKey[] = L"\\Registry\\MACHINE\\System\\CurrentControlSet\\Services\\BthPan";

/* The three roles PAN defines. */
typedef enum _BP_ROLE {
    BpRolePanu = 0,                 /* client: the safe default */
    BpRoleNap,                      /* provides network access: the larger exposure */
    BpRoleGn                        /* ad-hoc group, no outside network */
} BP_ROLE;

/* A connected peer. */
typedef struct _BP_PEER {
    ULONG       PeerIndex;
    ULONG64     RemoteAddress;      /* the Bluetooth device address */
    BP_ROLE     PeerRole;
    ULONG64     FramesIn;
    ULONG64     FramesOut;
    ULONG       OversizeFrames;     /* larger than an ethernet frame: BNEP cannot carry them */
    BOOLEAN     Connected;
    BOOLEAN     SdpAdvertised;
} BP_PEER, *PBP_PEER;

typedef struct _BP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    BP_PEER         Peers[BP_MAX_PEERS];
    ULONG           PeerCount;
    BP_ROLE         StartUpRole;
    WCHAR           MiniportName[64];
    ULONG           Connections;
    ULONG           Disconnections;
    ULONG           FramesDropped;
    BOOLEAN         MiniportReady;
    EX_RUNDOWN_REF  Rundown;
} BP_STATE, *PBP_STATE;

static BP_STATE g_Bp;

/* ------------------------------------------------------------------ */
/* SDP                                                               */
/* ------------------------------------------------------------------ */

/*
 * Advertising the service is what makes this machine findable as a NAP. Without the SDP record a peer would connect at the
 * L2CAP level and have no idea what to do next - discovery precedes use in Bluetooth.
 * GAP: the SDP record encoding and the attribute server.
 */
static NTSTATUS
BpAdvertiseService(_Inout_ PBP_STATE State, _In_ ULONG PeerIndex)
{
    ULONG i;

    for (i = 0; i < State->PeerCount; i++) {
        if (State->Peers[i].PeerIndex != PeerIndex) {
            continue;
        }
        if (State->StartUpRole != BpRoleNap) {
            return STATUS_UNSUCCESSFUL;     /* only a NAP advertises network access */
        }
        State->Peers[i].SdpAdvertised = TRUE;
        (VOID)g_NapServiceName;
        (VOID)g_ValueServiceName;
        (VOID)g_ValueServiceDesc;
        (VOID)g_ValueServiceLang;
        (VOID)g_ConfigKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* BNEP                                                              */
/* ------------------------------------------------------------------ */

/*
 * BNEP carries ethernet frames inside L2CAP, which is why PAN behaves exactly like an ethernet segment - ARP, DHCP and IP all
 * work unchanged. The size limit is ethernet's, and a frame larger than that cannot be carried at all, so it is dropped and
 * counted rather than truncated.
 * GAP: the BNEP header and the L2CAP channel.
 */
static NTSTATUS
BpTransmit(_Inout_ PBP_STATE State, _In_ ULONG PeerIndex, _In_ ULONG FrameLength)
{
    ULONG i;

    if (FrameLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PeerCount; i++) {
        PBP_PEER peer = &State->Peers[i];

        if (peer->PeerIndex != PeerIndex || !peer->Connected) {
            continue;
        }
        if (FrameLength > BP_MAX_FRAME) {
            peer->OversizeFrames++;
            State->FramesDropped++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* never truncate: a short frame is a corrupt frame */
        }
        peer->FramesOut++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
BpReceive(_Inout_ PBP_STATE State, _In_ ULONG PeerIndex, _In_ ULONG FrameLength)
{
    ULONG i;

    for (i = 0; i < State->PeerCount; i++) {
        PBP_PEER peer = &State->Peers[i];

        if (peer->PeerIndex != PeerIndex || !peer->Connected) {
            continue;
        }
        if (FrameLength > BP_MAX_FRAME) {
            peer->OversizeFrames++;
            State->FramesDropped++;
            return STATUS_INVALID_PARAMETER;
        }
        peer->FramesIn++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Connections                                                       */
/* ------------------------------------------------------------------ */

/*
 * A PAN connection is point to point and short lived: a phone shares its connection for an hour, then leaves. Every connection
 * brings up the miniport and every disconnection takes it down, because an adapter with no link behind it is a lie.
 */
static NTSTATUS
BpConnect(_Inout_ PBP_STATE State, _In_ ULONG64 RemoteAddress, _In_ BP_ROLE PeerRole,
          _Out_ PULONG PeerIndex)
{
    KIRQL irql;
    PBP_PEER peer;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PeerCount >= BP_MAX_PEERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    peer = &State->Peers[State->PeerCount++];
    RtlZeroMemory(peer, sizeof(*peer));
    peer->PeerIndex = State->PeerCount;
    peer->RemoteAddress = RemoteAddress;
    peer->PeerRole = PeerRole;
    peer->Connected = TRUE;
    State->Connections++;
    KeReleaseSpinLock(&State->Lock, irql);

    *PeerIndex = peer->PeerIndex;
    return STATUS_SUCCESS;
}

static VOID
BpDisconnect(_Inout_ PBP_STATE State, _In_ ULONG PeerIndex)
{
    ULONG i;

    for (i = 0; i < State->PeerCount; i++) {
        if (State->Peers[i].PeerIndex != PeerIndex) {
            continue;
        }
        State->Peers[i].Connected = FALSE;
        State->Peers[i].SdpAdvertised = FALSE;
        State->Disconnections++;
        /* An adapter with no link behind it is a lie: take it down. */
        State->MiniportReady = FALSE;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * The default start-up role is PANU, the client, because offering network access is the larger attack surface - and Bluetooth
 * PAN was one of the paths used by bluejacking and bluesnarfing, so serving has to be a choice, not a default.
 */
static VOID
BpLoadConfiguration(_Inout_ PBP_STATE State)
{
    State->StartUpRole = BpRolePanu;
    /* GAP: the registry read; the name is what the user sees in Network Connections. */
    RtlCopyMemory(State->MiniportName, L"Bluetooth Network Connection", sizeof(L"Bluetooth Network Connection"));
    (VOID)g_ValueStartUpRole;
    (VOID)g_ValueMiniportName;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG peerIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bp, sizeof(g_Bp));
    KeInitializeSpinLock(&g_Bp.Lock);
    ExInitializeRundownProtection(&g_Bp.Rundown);
    BpLoadConfiguration(&g_Bp);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bp.Self = deviceObject;

    /* A phone acting as NAP connects to us as PANU: BNEP frames flow, the link is later dropped. */
    (VOID)BpConnect(&g_Bp, 0x001122334455ULL, BpRoleNap, &peerIndex);
    g_Bp.MiniportReady = TRUE;
    (VOID)BpTransmit(&g_Bp, peerIndex, 1514);
    (VOID)BpReceive(&g_Bp, peerIndex, 64);
    (VOID)BpAdvertiseService(&g_Bp, peerIndex);    /* refused: we are a PANU, not a NAP */
    BpDisconnect(&g_Bp, peerIndex);

    /* The NDIS miniport registration and the BNEP/L2CAP interfaces are GAPs: ndis.h and the Bluetooth headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BpPassThrough;
    return STATUS_SUCCESS;
}