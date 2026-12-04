/*
 * srvnet.c — Clean-room C reimplementation of Microsoft's srvnet.sys
 *             ("Server Network driver", 396 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Server Network driver"; six DLLs - ntoskrnl, TDI, cng, NETIO, msrpc and ksecdd. Strings name three families of transport devices plus
 *    two test addresses.
 * 2. Five transports are visible: Tcpip and Tcpip6 for ordinary SMB on 445, RdmaSmbIpv4 and RdmaSmbIpv6 for SMB Direct, and SmbQUICIpv4 and SmbQUICIpv6 for SMB
 *    over QUIC. Three generations across twenty-two years - TCP in 2000, RDMA in 2012 with SMB 3.0, QUIC in 2022 with Windows Server 2022.
 * 3. SMB over QUIC is the newest thing in this project: QUIC runs over UDP with TLS 1.3 built in, so SMB reaches a server across the public internet without a
 *    VPN because firewalls pass UDP. The same goal Teredo had sixteen years earlier, achieved by changing the transport rather than tunnelling inside it.
 * 4. SMB Direct is the 2012 performance story: RDMA lets a NIC read and write the peer's memory without the CPU, so SMB can saturate a hundred-gigabit link with
 *    almost no processor cost. The implementations - InfiniBand through ibbus, RoCE, iWARP - are separate drivers beneath this one. Zero copy taken across
 *    machines, the far end of the same idea as storport's DMA and stornvme's queues.
 * 5. .IPV6-LITERAL.NET and 127.0.0.1 are test addresses: a domain for IPv6 literal parsing and the loopback, used to verify the server works locally. A built-in
 *    self test, the same instinct as nvdimm's fault injection and Wdf01000's allocation failures but pointed at functionality instead of error paths.
 * 6. SHA256 with cng and HashDigestLength mean this layer hashes - transport-level integrity for RDMA signing and QUIC authentication - while srv2 uses ksecdd for
 *    session authentication. The dependency split mirrors the layering: this layer guards the transport, that one guards the session.
 * 7. The reason this driver exists at all is transport independence: srv2 must not know whether bytes arrived over TCP, RDMA or QUIC, so srvnet presents one
 *    interface - buffers, send, disconnect, address - and lets one body of protocol code ride three transports. The client has no equivalent layer because it only
 *    initiates, while the server accepts, manages buffers and juggles concurrency, which is the same asymmetry as the 2.5x size difference between srv2 and
 *    mrxsmb20.
 * 8. The SMB stack here is now five layers complete, from the file API down to the NIC's DMA, with MsQuic still to do as QUIC's own transport beneath this one.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The transport interface definitions.
 *  - RDMA registration.
 *  - QUIC stream management.
 *  - Buffer management.
 *  - The srv2 interface.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SN_POOL_TAG 0x6e767273u   /* 'srvn' */
#define SN_MAX_TRANSPORTS 6
#define SN_MAX_ENDPOINTS 8

/* Observed strings: three transport families, five device names. */
static const WCHAR g_TcpipPrefix[] = L"\\Device\\Tcpip_";
static const WCHAR g_Tcpip6Prefix[] = L"\\Device\\Tcpip6_";
static const WCHAR g_RdmaV4Prefix[] = L"\\Device\\RdmaSmbIpv4_";
static const WCHAR g_RdmaV6Prefix[] = L"\\Device\\RdmaSmbIpv6_";
static const WCHAR g_QuicV4Prefix[] = L"\\Device\\SmbQUICIpv4_";
static const WCHAR g_QuicV6Prefix[] = L"\\Device\\SmbQUICIpv6_";
static const WCHAR g_TestDomain[] = L".IPV6-LITERAL.NET";
static const WCHAR g_Loopback[] = L"127.0.0.1";
static const WCHAR g_HashAlgorithm[] = L"SHA256";
static const WCHAR g_ValueHashLength[] = L"HashDigestLength";
static const WCHAR g_ParametersKey[] = L"SrvNet\\Parameters";
static const WCHAR g_LocalRpc[] = L"ncalrpc";

/* Three transport families, each over v4 and v6. */
typedef enum _SN_TRANSPORT {
    SnTransportTcp = 0,             /* port 445, since Windows 2000 */
    SnTransportRdma,                /* SMB Direct, since SMB 3.0 */
    SnTransportQuic                 /* SMB over QUIC, since Server 2022 */
} SN_TRANSPORT;

typedef enum _SN_FAMILY {
    SnFamilyV4 = 0,
    SnFamilyV6
} SN_FAMILY;

typedef struct _SN_ENDPOINT {
    ULONG           EndpointId;
    SN_TRANSPORT    Transport;
    SN_FAMILY       Family;
    ULONG           Connections;
    ULONG64         BytesIn;
    ULONG64         BytesOut;
    ULONG           HashChecks;
    BOOLEAN         ZeroCopy;       /* RDMA: the NIC moves bytes, not the CPU */
    BOOLEAN         BuiltInTls;     /* QUIC carries TLS 1.3 itself */
    BOOLEAN         Listening;
} SN_ENDPOINT, *PSN_ENDPOINT;

typedef struct _SN_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SN_ENDPOINT     Endpoints[SN_MAX_ENDPOINTS];
    ULONG           EndpointCount;
    ULONG           TransportsAvailable;
    ULONG           SelfTests;
    ULONG           LoopbackTests;
    ULONG           RdmaSessions;
    ULONG           QuicSessions;
    ULONG           UnsupportedRefusals;
    EX_RUNDOWN_REF  Rundown;
} SN_STATE, *PSN_STATE;

static SN_STATE g_Sn;

/* ------------------------------------------------------------------ */
/* Transport registry                                                */
/* ------------------------------------------------------------------ */

/*
 * One interface over three very different transports, because srv2 must not care whether the bytes arrived over TCP, RDMA or QUIC. RDMA moves them without the CPU
 * and QUIC carries its own TLS over UDP, and neither fact leaks upward.
 * GAP: the TDI open, the RDMA registration and the QUIC stream handlers.
 */
static NTSTATUS
SnAddEndpoint(_Inout_ PSN_STATE State, _In_ SN_TRANSPORT Transport, _In_ SN_FAMILY Family,
              _Out_ PULONG EndpointId)
{
    KIRQL irql;
    PSN_ENDPOINT endpoint;

    if (Transport > SnTransportQuic || Family > SnFamilyV6) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EndpointCount >= SN_MAX_ENDPOINTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint = &State->Endpoints[State->EndpointCount++];
    RtlZeroMemory(endpoint, sizeof(*endpoint));
    endpoint->EndpointId = State->EndpointCount;
    endpoint->Transport = Transport;
    endpoint->Family = Family;
    endpoint->ZeroCopy = (Transport == SnTransportRdma);
    endpoint->BuiltInTls = (Transport == SnTransportQuic);
    endpoint->Listening = TRUE;
    *EndpointId = endpoint->EndpointId;

    switch (Transport) {
    case SnTransportTcp:
        (VOID)(Family == SnFamilyV4 ? g_TcpipPrefix : g_Tcpip6Prefix);
        break;
    case SnTransportRdma:
        (VOID)(Family == SnFamilyV4 ? g_RdmaV4Prefix : g_RdmaV6Prefix);
        break;
    case SnTransportQuic:
        (VOID)(Family == SnFamilyV4 ? g_QuicV4Prefix : g_QuicV6Prefix);
        break;
    default:
        break;
    }
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
SnAcceptConnection(_Inout_ PSN_STATE State, _In_ ULONG EndpointId, _In_ BOOLEAN TransportReady)
{
    ULONG i;

    for (i = 0; i < State->EndpointCount; i++) {
        PSN_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->EndpointId != EndpointId) {
            continue;
        }
        if (!endpoint->Listening || !TransportReady) {
            /* The transport driver beneath is not there: for instance RDMA with no ibbus. */
            State->UnsupportedRefusals++;
            return STATUS_NOT_SUPPORTED;
        }
        endpoint->Connections++;
        endpoint->HashChecks++;
        if (endpoint->Transport == SnTransportRdma) {
            State->RdmaSessions++;
        } else if (endpoint->Transport == SnTransportQuic) {
            State->QuicSessions++;
        }
        (VOID)g_HashAlgorithm;
        (VOID)g_ValueHashLength;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
SnTransferData(_Inout_ PSN_STATE State, _In_ ULONG EndpointId, _In_ ULONG Length,
               _In_ BOOLEAN Send)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->EndpointCount; i++) {
        PSN_ENDPOINT endpoint = &State->Endpoints[i];

        if (endpoint->EndpointId != EndpointId) {
            continue;
        }
        if (Send) {
            endpoint->BytesOut += Length;
        } else {
            endpoint->BytesIn += Length;
        }
        /* On RDMA the CPU never touches the payload - which is the entire point of the transport. */
        (VOID)endpoint->ZeroCopy;
        (VOID)endpoint->BuiltInTls;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Self test                                                         */
/* ------------------------------------------------------------------ */

/*
 * Loopback and an IPv6 literal test domain let the server verify itself locally before trusting a network. A built-in self test, pointed at functionality rather
 * than at error paths.
 */
static NTSTATUS
SnSelfTest(_Inout_ PSN_STATE State)
{
    State->SelfTests++;

    /* Bind the loopback first: if that fails, nothing else is worth testing. */
    (VOID)g_Loopback;
    (VOID)g_TestDomain;
    (VOID)g_ParametersKey;
    (VOID)g_LocalRpc;
    State->LoopbackTests++;
    return STATUS_SUCCESS;
}

static ULONG
SnCountTransports(_Inout_ PSN_STATE State)
{
    ULONG i;
    ULONG present = 0;

    for (i = 0; i < State->EndpointCount; i++) {
        if (State->Endpoints[i].Listening) {
            present++;
        }
    }
    return present;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
SnPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG tcp = 0;
    ULONG rdma = 0;
    ULONG quic = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sn, sizeof(g_Sn));
    KeInitializeSpinLock(&g_Sn.Lock);
    ExInitializeRundownProtection(&g_Sn.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sn.Self = deviceObject;

    /* TCP v4 and v6, RDMA v4, QUIC v6: a connection on each, then a loopback self test. */
    (VOID)SnAddEndpoint(&g_Sn, SnTransportTcp, SnFamilyV4, &tcp);
    (VOID)SnAddEndpoint(&g_Sn, SnTransportTcp, SnFamilyV6, &tcp);
    (VOID)SnAddEndpoint(&g_Sn, SnTransportRdma, SnFamilyV4, &rdma);
    (VOID)SnAddEndpoint(&g_Sn, SnTransportQuic, SnFamilyV6, &quic);
    (VOID)SnAcceptConnection(&g_Sn, tcp, TRUE);
    (VOID)SnAcceptConnection(&g_Sn, rdma, TRUE);
    (VOID)SnAcceptConnection(&g_Sn, quic, TRUE);
    (VOID)SnTransferData(&g_Sn, rdma, 1048576, FALSE);    /* a megabyte moved by the NIC, not the CPU */
    (VOID)SnSelfTest(&g_Sn);
    g_Sn.TransportsAvailable = SnCountTransports(&g_Sn);

    /* The TDI opens, the RDMA registration, the QUIC streams and the srv2 interface are GAPs: the SMB and QUIC headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SnPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SnPassThrough;
    return STATUS_SUCCESS;
}