/*
 * mausbhost.c — Clean-room C reimplementation of Microsoft's mausbhost.sys
 *                ("MA-USB Host Controller Driver", 567 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MA-USB Host Controller Driver"; four DLLs - ntoskrnl, HAL, WppRecorder and WDFLDR. Strings include an endpoint-to-UDP-port binding rule, a maximum
 *    data packet length and an isochronous enable.
 * 2. MA-USB is Media Agnostic USB, a USB-IF standard from 2014 that runs USB over any IP link - WiGig, Wi-Fi, Ethernet - by mapping each endpoint to a UDP port. UDP rather than
 *    TCP because isochronous transfer needs low latency and no retransmission, with a reliability layer added on top for bulk transfers.
 * 3. It sits where usbxhci sits: both present a USB host controller to the stack above, except one sits on PCI and this one on UDP. The same interface with two implementations,
 *    as storport serves many RAID vendors. Beneath it, mausbip carries the UDP encapsulation, so the chain is a device driver talking to a fake controller that talks to IP.
 * 4. MaUsbMaxDataPacketLength exists because IPv4 requires a minimum MTU of 576 bytes and USB bulk transfers can use 1024-byte packets, so the packets must be fragmented to
 *    whatever the link allows - and the value has to be negotiated at runtime because the link may be Wi-Fi or Ethernet.
 * 5. IsochEnabled exposes the contradiction at the heart of MA-USB. Isochronous transfer wants a one-millisecond cadence, and network jitter is tens of milliseconds, so it can
 *    only ever be best effort - which is why it can be switched off. Compare usbaudio on a wire, where the deadline is hard. The same USB audio class, and the quality differs
 *    completely. Capability that can be disabled is the honest design.
 * 6. The transparency is the cost. A device driver believes it is talking to real hardware and expects hardware timing, so MA-USB must redefine timeouts inside its own protocol -
 *    and that is where the illusion breaks. An interface can be faked; physics cannot. The same limit shows in NdisImPlatform faking an NDIS version and AppvStrm faking files.
 * 7. MA-USB is a case of the carrier failing and taking the standard with it: WiGig never arrived, Wi-Fi's latency rules out isochronous work, and USB-C with Thunderbolt covered
 *    the "one cable for everything" need. A seventh shape of retirement here, and the most resigned of them - the technology was sound and had nowhere to run.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MA-USB frame format.
 *  - The endpoint mapping table.
 *  - The reliability layer for bulk transfer.
 *  - The mausbip interface.
 *  - The redefined timeouts.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define MU_POOL_TAG 0x7361756du   /* 'muas' */
#define MU_MAX_ENDPOINTS 8
#define MU_MIN_MTU 576            /* IPv4's required minimum */

/* Observed strings. */
static const WCHAR g_ParametersKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\MaUsbHost";
static const WCHAR g_ValueStaticPort[] = L"UseStaticPortNumber";
static const WCHAR g_ValueMultiPort[] = L"MultiPort";
static const WCHAR g_ValueNoVendorReq[] = L"DoNotSendVendorSpecificReq";
static const WCHAR g_ValueMaxPacket[] = L"MaUsbMaxDataPacketLength";
static const WCHAR g_ValueIsochEnabled[] = L"IsochEnabled";
static const WCHAR g_ValueSameUdpPort[] = L"DeviceBindsToSameUdpPortNumberAsHost";

/* Each endpoint becomes a UDP port, which is the whole trick of MA-USB. */
typedef enum _MU_ENDPOINT_TYPE {
    MuEndpointControl = 0,
    MuEndpointBulk,
    MuEndpointInterrupt,
    MuEndpointIsochronous           /* best effort only: the network cannot guarantee a cadence */
} MU_ENDPOINT_TYPE;

typedef struct _MU_ENDPOINT {
    ULONG           EndpointId;
    MU_ENDPOINT_TYPE Type;
    USHORT          UdpPort;        /* the endpoint's identity on the network */
    ULONG           MaxPacketLength;
    ULONG64         BytesTransferred;
    ULONG           Timeouts;       /* the illusion breaking */
    BOOLEAN         Active;
} MU_ENDPOINT, *PMU_ENDPOINT;

typedef struct _MU_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MU_ENDPOINT     Endpoints[MU_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    ULONG           NegotiatedMtu;
    USHORT          NextUdpPort;
    ULONG           Fragments;
    ULONG           TimeoutRelaxations;
    ULONG           IsochDrops;     /* isochronous packets the network could not deliver in time */
    ULONG           VendorRequestsSkipped;
    BOOLEAN         IsochEnabled;
    BOOLEAN         MultiPort;
    BOOLEAN         StaticPorts;
    EX_RUNDOWN_REF  Rundown;
} MU_STATE, *PMU_STATE;

static MU_STATE g_Mu;

/* ------------------------------------------------------------------ */
/* Endpoints                                                         */
/* ------------------------------------------------------------------ */

/*
 * One endpoint, one UDP port. Binding the device's port to the host's is what lets a firewall allow a single pair through, and static port numbers exist for exactly that
 * deployment reason.
 * GAP: the MA-USB frame format and the mausbip handoff.
 */
static NTSTATUS
MuAddEndpoint(_Inout_ PMU_STATE State, _In_ MU_ENDPOINT_TYPE Type, _In_ ULONG MaxPacketLength,
              _Out_ PULONG EndpointId)
{
    KIRQL irql;
    PMU_ENDPOINT endpoint;

    if (Type > MuEndpointIsochronous || MaxPacketLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Type == MuEndpointIsochronous && !State->IsochEnabled) {
        /* Isochronous over an IP link is best effort, and the operator has said no. */
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= MU_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->EndpointId = State->EndpointCount;
    endpoint->Type = Type;
    endpoint->MaxPacketLength = MaxPacketLength;
    endpoint->UdpPort = State->NextUdpPort;
    endpoint->Active = TRUE;
    if (!State->StaticPorts) {
        State->NextUdpPort++;
    }
    *EndpointId = endpoint->EndpointId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ParametersKey;
    (VOID)g_ValueSameUdpPort;
    (VOID)g_ValueMultiPort;
    (VOID)g_ValueStaticPort;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* MTU                                                               */
/* ------------------------------------------------------------------ */

/*
 * USB bulk packets can be 1024 bytes and IPv4 requires at least 576, so a transfer may have to be fragmented for the link. The value is negotiated rather than assumed because
 * the underlying network might be Wi-Fi, Ethernet or something yet to be invented.
 */
static NTSTATUS
MuNegotiateMtu(_Inout_ PMU_STATE State, _In_ ULONG LinkMtu)
{
    /* Reserve room for the IP, UDP and MA-USB headers. */
    ULONG usable;

    if (LinkMtu <= MU_MIN_MTU / 2) {
        return STATUS_INVALID_PARAMETER;
    }
    usable = LinkMtu - 28 - 8;      /* IPv4 header plus UDP header, before MA-USB's own */
    if (usable < MU_MIN_MTU / 2) {
        return STATUS_INVALID_PARAMETER;
    }
    State->NegotiatedMtu = usable;
    (VOID)g_ValueMaxPacket;
    return STATUS_SUCCESS;
}

/*
 * Fragmentation is what makes USB semantics survive a small MTU: one USB transfer becomes several datagrams, and each must arrive for the transfer to be complete.
 */
static NTSTATUS
MuTransfer(_Inout_ PMU_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length,
           _In_ ULONG ElapsedMilliseconds)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->EndpointCount; i++) {
        PMU_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->EndpointId != EndpointId || !endpoint->Active) {
            continue;
        }
        /* USB's timeouts are written for hardware; a network needs more room, which is where the illusion cracks. */
        if (ElapsedMilliseconds > 500) {
            endpoint->Timeouts++;
            State->TimeoutRelaxations++;
            return STATUS_IO_TIMEOUT;
        }
        if (endpoint->Type == MuEndpointIsochronous && ElapsedMilliseconds > 1) {
            /* One millisecond is the USB cadence and a network cannot honour it. */
            State->IsochDrops++;
        }
        if (State->NegotiatedMtu > 0 && Length > State->NegotiatedMtu) {
            State->Fragments += (Length + State->NegotiatedMtu - 1) / State->NegotiatedMtu - 1;
        }
        endpoint->BytesTransferred += Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * Vendor-specific requests can be dangerous over a network link the device cannot trust, so they can be suppressed entirely - a security decision rather than a compatibility one.
 */
static VOID
MuConfigure(_Inout_ PMU_STATE State, _In_ BOOLEAN IsochEnabled, _In_ BOOLEAN MultiPort,
            _In_ BOOLEAN StaticPorts, _In_ BOOLEAN SkipVendorRequests)
{
    State->IsochEnabled = IsochEnabled;
    State->MultiPort = MultiPort;
    State->StaticPorts = StaticPorts;
    if (SkipVendorRequests) {
        State->VendorRequestsSkipped++;
        (VOID)g_ValueNoVendorReq;
    }
    (VOID)g_ValueIsochEnabled;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG controlEp = 0;
    ULONG bulkEp = 0;
    ULONG isochEp = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mu, sizeof(g_Mu));
    KeInitializeSpinLock(&g_Mu.Lock);
    ExInitializeRundownProtection(&g_Mu.Rundown);
    g_Mu.NextUdpPort = 20000;
    MuConfigure(&g_Mu, TRUE, FALSE, FALSE, FALSE);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000046,   /* FILE_DEVICE_BUS_CONTROLLER_EXTENSION, absent from the MinGW headers */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mu.Self = deviceObject;

    /* Three endpoints on three UDP ports, MTU for an Ethernet link, then a bulk transfer fragmented and an isochronous transfer that cannot keep the cadence. */
    (VOID)MuAddEndpoint(&g_Mu, MuEndpointControl, 64, &controlEp);
    (VOID)MuAddEndpoint(&g_Mu, MuEndpointBulk, 1024, &bulkEp);
    (VOID)MuAddEndpoint(&g_Mu, MuEndpointIsochronous, 192, &isochEp);
    (VOID)MuNegotiateMtu(&g_Mu, 1500);
    (VOID)MuTransfer(&g_Mu, bulkEp, 4096, 2);
    (VOID)MuTransfer(&g_Mu, isochEp, 192, 5);       /* late: the one-millisecond cadence cannot be met */

    /* The MA-USB framing, the mausbip handoff and the reliability layer are GAPs: the MA-USB headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MuPassThrough;
    return STATUS_SUCCESS;
}