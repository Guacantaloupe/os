/*
 * mrxsmb.c — Clean-room C reimplementation of Microsoft's mrxsmb.sys
 *          ("Windows NT SMB Minirdr", 927 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows NT SMB Minirdr"; EIGHT imports - ntoskrnl, HAL, rdbss, ksecdd, TDI, NETIO, msrpc and fwpkclnt - the most of any file system driver
 *    here. Strings name three transports, the NetBIOS *SMBSERVER name, and BindingPriority.
 * 2. Three device prefixes are three transports: NetBT for NetBIOS over TCP on port 139, Tcpip for direct SMB on 445, and Tcpip6 for IPv6. SMB began life on NetBIOS,
 *    so the client must still speak the legacy path while preferring the modern one - protocol evolution leaving sediment, like bowser's browse service.
 * 3. fwpkclnt means the client consults the firewall before connecting: whether a share may be reached is WFP's decision, so even a file system client asks. Six
 *    drivers here now import fwpkclnt, which is the real lesson - WFP is on the path of all network traffic, not merely the property of a firewall product.
 * 4. *SMBSERVER, padded with spaces to NetBIOS's fixed sixteen bytes, is the reserved name used to reach an SMB service by address without resolving a name. The
 *    escape hatch of the NetBIOS naming system, and proof that even on port 445 the name layer keeps its NetBIOS ancestry.
 * 5. BindingPriority decides which transport goes first, because the right answer differs by environment - an IPv6-only network wants Tcpip6 while old servers need
 *    NetBT. MultichannelConstraint limits which paths SMB 3 may use, since mixing adapters of different speeds slows things down rather than speeding them up -
 *    and its presence in the SMB 1 driver is the strongest evidence that this driver is the shared base for all SMB versions.
 * 6. The four corners of SMB are now complete: this driver for the SMB 1 client and the shared base, mrxsmb20 for SMB 2-3.1.1 clients, srvnet for the server
 *    transport and srv2 for the SMB 2+ server - about 2.7 MB in total, with a clean structure of base plus protocol.
 * 7. And note the proportions: 927 KB here against mrxsmb20's 391 KB, although SMB 1's protocol is the simpler one. The reason is that this driver carries all the
 *    shared infrastructure - three transports, name resolution, connection management, RPC pipes - while mrxsmb20 implements only the protocol. A thick base
 *    under a thin protocol, which is exactly why retiring SMB 1 is hard: removing mrxsmb would take SMB 2 and 3's foundation with it. The quantification of the
 *    technical-debt claim made two rounds ago.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SMB 1 command set.
 *  - Transport selection logic.
 *  - Name resolution.
 *  - The rdbss interface.
 *  - RPC pipes.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define MX_POOL_TAG 0x786d7273u   /* 'srmx' */
#define MX_MAX_TRANSPORTS 3
#define MX_MAX_CONNECTIONS 8

/* Observed strings. */
static const WCHAR g_NetBtPrefix[] = L"\\Device\\NetBT_";
static const WCHAR g_TcpipPrefix[] = L"\\Device\\Tcpip_";
static const WCHAR g_Tcpip6Prefix[] = L"\\Device\\Tcpip6_";
static const WCHAR g_SmbServerName[] = L"*SMBSERVER      ";   /* NetBIOS names are 16 bytes, space padded */
static const WCHAR g_LinkageKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\LanmanWorkStation\\Linkage";
static const WCHAR g_ValueBindingPriority[] = L"BindingPriority";
static const WCHAR g_ValueMultichannel[] = L"\\MultichannelConstraint";
static const WCHAR g_ParametersKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\MRxSmb\\Parameters";
static const WCHAR g_DatagramReceiver[] = L"\\Device\\LanmanDatagramReceiver";

/* SMB 1 can run over three transports, in this preference order by default. */
typedef enum _MX_TRANSPORT {
    MxTransportTcp = 0,             /* port 445, direct */
    MxTransportTcp6,                /* port 445 over IPv6 */
    MxTransportNetBt                /* port 139, NetBIOS over TCP: the legacy path */
} MX_TRANSPORT;

typedef struct _MX_CONNECTION {
    ULONG           ConnectionId;
    MX_TRANSPORT    Transport;
    ULONG           Port;
    ULONG           Sessions;
    ULONG           FirewallChecks;
    ULONG           FirewallDenials;
    ULONG           Requests;
    BOOLEAN         MultichannelAllowed;
    BOOLEAN         Established;
} MX_CONNECTION, *PMX_CONNECTION;

typedef struct _MX_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MX_CONNECTION   Connections[MX_MAX_CONNECTIONS];
    ULONG           ConnectionCount;
    ULONG           TransportPriority[MX_MAX_TRANSPORTS];
    ULONG           Negotiations;
    ULONG           LegacyNetBtConnects;   /* every one of these is a server without 445 */
    ULONG           NameLookups;
    ULONG           RpcPipesOpened;
    BOOLEAN         MultichannelConstrained;
    EX_RUNDOWN_REF  Rundown;
} MX_STATE, *PMX_STATE;

static MX_STATE g_Mx;

/* ------------------------------------------------------------------ */
/* Transport selection                                               */
/* ------------------------------------------------------------------ */

/*
 * The default order is direct TCP first, IPv6 second, NetBT last - but BindingPriority can reorder them, because an IPv6-only network wants the opposite and an
 * old server needs port 139 and nothing else.
 * GAP: the TDI open against each transport device and the binding enumeration.
 */
static MX_TRANSPORT
MxChooseTransport(_Inout_ PMX_STATE State, _In_ BOOLEAN ServerSupports445, _In_ ULONG Index)
{
    ULONG i;

    State->Negotiations++;

    if (!ServerSupports445) {
        /* No port 445: there is nothing to choose. */
        State->LegacyNetBtConnects++;
        (VOID)g_NetBtPrefix;
        return MxTransportNetBt;
    }

    /* Respect the configured priority where it names a usable transport. */
    for (i = 0; i < MX_MAX_TRANSPORTS; i++) {
        if (State->TransportPriority[i] == (ULONG)Index) {
            (VOID)g_TcpipPrefix;
            (VOID)g_Tcpip6Prefix;
            (VOID)g_ValueBindingPriority;
            (VOID)g_LinkageKey;
            return (MX_TRANSPORT)State->TransportPriority[i];
        }
    }
    return MxTransportTcp;
}

static NTSTATUS
MxConnect(_Inout_ PMX_STATE State, _In_ MX_TRANSPORT Transport, _In_ BOOLEAN FirewallPermits,
          _Out_ PULONG ConnectionId)
{
    KIRQL irql;
    PMX_CONNECTION connection;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ConnectionCount >= MX_MAX_CONNECTIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    connection = &State->Connections[State->ConnectionCount++];
    RtlZeroMemory(connection, sizeof(*connection));
    connection->ConnectionId = State->ConnectionCount;
    connection->Transport = Transport;
    connection->Port = (Transport == MxTransportNetBt) ? 139 : 445;
    /* Even a file system client asks the firewall before it connects. */
    connection->FirewallChecks++;
    if (!FirewallPermits) {
        connection->FirewallDenials++;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_ACCESS_DENIED;
    }
    connection->Established = TRUE;
    connection->MultichannelAllowed = !State->MultichannelConstrained;
    *ConnectionId = connection->ConnectionId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Name resolution                                                   */
/* ------------------------------------------------------------------ */

/*
 * The NetBIOS name layer survives even on port 445: *SMBSERVER is the reserved sixteen-byte padded name that means "the SMB service at this address", used when
 * there is no name to resolve.
 */
static NTSTATUS
MxResolveServer(_Inout_ PMX_STATE State, _In_ BOOLEAN NameKnown, _Out_ PBOOLEAN UsedReservedName)
{
    State->NameLookups++;

    if (NameKnown) {
        *UsedReservedName = FALSE;
        return STATUS_SUCCESS;
    }
    *UsedReservedName = TRUE;
    (VOID)g_SmbServerName;
    (VOID)g_DatagramReceiver;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Session                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
MxOpenSession(_Inout_ PMX_STATE State, _In_ ULONG ConnectionId)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId != ConnectionId) {
            continue;
        }
        if (!State->Connections[i].Established) {
            return STATUS_UNSUCCESSFUL;
        }
        State->Connections[i].Sessions++;
        State->Connections[i].Requests++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Named pipes ride SMB, which is why msrpc is imported: RPC over a share's \pipe\ name is how much of Windows' remote administration works.
 */
static NTSTATUS
MxOpenRpcPipe(_Inout_ PMX_STATE State, _In_ ULONG ConnectionId)
{
    ULONG i;

    for (i = 0; i < State->ConnectionCount; i++) {
        if (State->Connections[i].ConnectionId != ConnectionId) {
            continue;
        }
        if (!State->Connections[i].Established) {
            return STATUS_UNSUCCESSFUL;
        }
        State->RpcPipesOpened++;
        (VOID)g_ParametersKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
MxSetMultichannelConstraint(_Inout_ PMX_STATE State, _In_ BOOLEAN Constrained)
{
    /* Mixing adapters of different speeds slows SMB 3 down, so paths can be constrained. */
    State->MultichannelConstrained = Constrained;
    (VOID)g_ValueMultichannel;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
MxPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG connectionId = 0;
    BOOLEAN reservedName = FALSE;
    MX_TRANSPORT transport;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mx, sizeof(g_Mx));
    KeInitializeSpinLock(&g_Mx.Lock);
    ExInitializeRundownProtection(&g_Mx.Rundown);
    /* Direct TCP first, IPv6 second, NetBT last. */
    g_Mx.TransportPriority[0] = (ULONG)MxTransportTcp;
    g_Mx.TransportPriority[1] = (ULONG)MxTransportTcp6;
    g_Mx.TransportPriority[2] = (ULONG)MxTransportNetBt;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mx.Self = deviceObject;

    /* A modern server over TCP with the firewall permitting, a name resolved from an address, then an RPC pipe opened on the session. */
    transport = MxChooseTransport(&g_Mx, TRUE, 0);
    (VOID)MxConnect(&g_Mx, transport, TRUE, &connectionId);
    (VOID)MxResolveServer(&g_Mx, FALSE, &reservedName);   /* *SMBSERVER */
    (VOID)MxOpenSession(&g_Mx, connectionId);
    (VOID)MxOpenRpcPipe(&g_Mx, connectionId);
    MxSetMultichannelConstraint(&g_Mx, TRUE);

    /* A server without port 445 forces the legacy path. */
    (VOID)MxChooseTransport(&g_Mx, FALSE, 0);

    /* The TDI opens, the SMB1 command set and the rdbss interface are GAPs: the SMB headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MxPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MxPassThrough;
    return STATUS_SUCCESS;
}