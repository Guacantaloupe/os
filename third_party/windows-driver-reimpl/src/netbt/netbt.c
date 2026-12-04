/*
 * netbt.c — Clean-room C reimplementation of Microsoft's netbt.sys
 *             ("MBT Transport driver", 352 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MBT Transport driver", while the file name says netbt - NetBIOS over TCP/IP. Four DLLs: ntoskrnl, TDI, NETIO and NDIS.
 * 2. That import set is the unusual part: this driver is a TDI transport upward AND an NDIS client downward, with NETIO gluing them. TDI is Windows NT's original network API and
 *    NDIS is the modern one, so this is the only driver in the project straddling both network generations at once - architectural compatibility rather than the interface-level
 *    kind serial.sys or amdppm carries.
 * 3. NetBIOS provides three services - name resolution on 137 over UDP, datagrams on 138 and sessions on 139 over TCP - and this driver does all three. It is the shared floor
 *    beneath bowser's browse lists and mrxsmb's NetBT transport.
 * 4. Name resolution now has all seven mechanisms documented here: DNS, LLMNR, mDNS, WINS, broadcast, LMHOSTS and Hosts, in four tiers of precedence. That complexity is itself
 *    the evidence that cross-subnet naming was never solved once: NetBIOS names are fifteen characters case-insensitive and DNS names are 255 case-sensitive, and the two systems
 *    were never unified. It is why mrxsmb still has a NetBT transport.
 * 5. EnableNagling is a second Nagle at the NetBIOS layer, even though TCP already has one, because the session layer adds its own header and session overhead that small SMB
 *    requests pay repeatedly - each layer optimising away its own cost. SingleResponse suppresses duplicate answers, which matters on a multi-homed host, as DAD does for
 *    addresses.
 * 6. NetbiosOptions is the node type: broadcast only, WINS only, broadcast then WINS, or WINS then broadcast, with the hybrid default because WINS is routable and fast while
 *    broadcast works without a server but never leaves the subnet. DhcpNetbiosOptions lets DHCP set it centrally, which is what makes it manageable in an enterprise.
 * 7. And the reason all of this survives in 2024 despite being insecure, fifteen characters and unroutable, with WINS officially deprecated, is a triple lock: applications that
 *    hard-code \\SERVER\SHARE, NAS boxes that only speak NetBIOS, and bowser depending on its datagrams. Three layers each hold it in place. Unlike rdyboost, whose premise
 *    disappeared, NetBIOS's premise is still alive - which is exactly why this one cannot die.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - NetBIOS name encoding, including the service-type byte.
 *  - Name registration and conflict detection.
 *  - The WINS protocol.
 *  - Session management.
 *  - Datagram dispatch.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DUPLICATE_NAME
#define STATUS_DUPLICATE_NAME ((NTSTATUS)0xC00000BDL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NB_POOL_TAG 0x74626e6eu   /* 'nnbt' */
#define NB_MAX_NAMES 8
#define NB_NAME_LEN 16            /* fifteen characters plus the service-type byte */

/* Observed strings. */
static const WCHAR g_ParametersKey[] = L"Parameters";
static const WCHAR g_LinkageKey[] = L"Linkage";
static const WCHAR g_TransportBindName[] = L"TransportBindName";
static const WCHAR g_InterfacesKey[] = L"Parameters\\Interfaces\\";
static const WCHAR g_ValueRasFlags[] = L"RASFlags";
static const WCHAR g_ValueNagling[] = L"EnableNagling";
static const WCHAR g_ValueNetbiosOptions[] = L"NetbiosOptions";
static const WCHAR g_ValueDhcpNetbiosOptions[] = L"DhcpNetbiosOptions";
static const WCHAR g_ValueEnableProxy[] = L"EnableProxy";
static const WCHAR g_ValueMaxPreload[] = L"MaxPreloadEntries";
static const WCHAR g_ValueSingleResponse[] = L"SingleResponse";
static const WCHAR g_ValueDatabasePath[] = L"DataBasePath";

/* The four node types, and why the hybrid default wins: WINS is routable, broadcast needs no server. */
typedef enum _NB_NODE_TYPE {
    NbNodeBroadcast = 0,            /* B: broadcast only, never leaves the subnet */
    NbNodePointToPoint,             /* P: WINS only, needs a server */
    NbNodeMixed,                    /* M: broadcast then WINS */
    NbNodeHybrid                    /* H: WINS then broadcast, the default */
} NB_NODE_TYPE;

/* A registered NetBIOS name; the last byte is the service type, which is why the length is sixteen. */
typedef struct _NB_NAME {
    UCHAR       Name[NB_NAME_LEN];
    ULONG       NameId;
    ULONG       Registered;
    ULONG       Conflicts;
    BOOLEAN     GroupName;          /* a group name may be shared */
    BOOLEAN     Owned;
} NB_NAME, *PNB_NAME;

typedef struct _NB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NB_NAME         Names[NB_MAX_NAMES];
    ULONG           NameCount;
    NB_NODE_TYPE    NodeType;
    ULONG           BroadcastQueries;
    ULONG           WinsQueries;
    ULONG           ProxyRegistrations;
    ULONG           DuplicateResponsesSuppressed;
    ULONG           CoalescedSends;     /* the NetBIOS-layer Nagle */
    ULONG           SessionMessages;
    ULONG           Datagrams;
    BOOLEAN         NaglingEnabled;
    BOOLEAN         ProxyEnabled;
    BOOLEAN         SingleResponse;
    EX_RUNDOWN_REF  Rundown;
} NB_STATE, *PNB_STATE;

static NB_STATE g_Nb;

/* ------------------------------------------------------------------ */
/* Names                                                             */
/* ------------------------------------------------------------------ */

/*
 * A NetBIOS name is fifteen characters plus a sixteenth byte naming the service, which is why a machine answers to several names at once - one per service. A group name may be
 * shared; a unique name must be exclusive, and a conflict means somebody else already owns it.
 * GAP: the on-the-wire encoding and the WINS registration exchange.
 */
static NTSTATUS
NbRegisterName(_Inout_ PNB_STATE State, _In_ PCSTR Name15, _In_ UCHAR ServiceType,
               _In_ BOOLEAN GroupName, _Out_ PULONG NameId)
{
    KIRQL irql;
    PNB_NAME name;
    ULONG len = 0;

    if (Name15 == NULL || ServiceType == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    while (Name15[len] != '\0' && len < NB_NAME_LEN - 1) {
        len++;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    /* A unique name that already exists is a conflict, and only a group name may be shared. */
    for (ULONG i = 0; i < State->NameCount; i++) {
        if (!State->Names[i].GroupName && State->Names[i].Owned &&
            State->Names[i].Name[NB_NAME_LEN - 1] == ServiceType &&
            RtlEqualMemory(State->Names[i].Name, Name15, len)) {
            State->Names[i].Conflicts++;
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_DUPLICATE_NAME;
        }
    }
    if (State->NameCount >= NB_MAX_NAMES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    name = &State->Names[State->NameCount++];
    RtlZeroMemory(name, sizeof(*name));
    RtlCopyMemory(name->Name, Name15, len);
    name->Name[NB_NAME_LEN - 1] = ServiceType;    /* which service this name answers for */
    name->NameId = State->NameCount;
    name->Registered++;
    name->GroupName = GroupName;
    name->Owned = TRUE;
    *NameId = name->NameId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ParametersKey;
    (VOID)g_LinkageKey;
    (VOID)g_TransportBindName;
    (VOID)g_ValueRasFlags;
    (VOID)g_ValueMaxPreload;
    (VOID)g_ValueDatabasePath;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Resolution                                                        */
/* ------------------------------------------------------------------ */

/*
 * The node type decides the order, and the hybrid default exists because WINS is routable and fast while broadcast works with no server at all but never crosses a subnet. DHCP
 * can set the type, which is what makes it manageable centrally.
 */
static NTSTATUS
NbResolveName(_Inout_ PNB_STATE State, _In_ PCSTR Name15, _In_ BOOLEAN WinsResponded,
              _In_ BOOLEAN BroadcastAnswered, _Out_ PBOOLEAN Resolved)
{
    *Resolved = FALSE;

    switch (State->NodeType) {
    case NbNodeBroadcast:
        State->BroadcastQueries++;
        break;
    case NbNodePointToPoint:
        State->WinsQueries++;
        break;
    case NbNodeMixed:
        /* Broadcast first: fast on the local subnet, then ask the server. */
        State->BroadcastQueries++;
        if (!BroadcastAnswered) {
            State->WinsQueries++;
        }
        break;
    case NbNodeHybrid:
    default:
        /* The default: ask WINS first, because it can answer across subnets. */
        State->WinsQueries++;
        if (!WinsResponded) {
            State->BroadcastQueries++;
        }
        break;
    }

    if (WinsResponded || BroadcastAnswered) {
        *Resolved = TRUE;
    }
    (VOID)g_ValueNetbiosOptions;
    (VOID)g_ValueDhcpNetbiosOptions;
    (VOID)Name15;
    return *Resolved ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/*
 * The WINS proxy registers names on behalf of machines that cannot - the mechanism that lets a broadcast-only machine be reached across subnets.
 */
static NTSTATUS
NbProxyRegister(_Inout_ PNB_STATE State, _In_ ULONG NameId)
{
    ULONG i;

    if (!State->ProxyEnabled) {
        return STATUS_UNSUCCESSFUL;
    }
    for (i = 0; i < State->NameCount; i++) {
        if (State->Names[i].NameId != NameId) {
            continue;
        }
        State->ProxyRegistrations++;
        State->Names[i].Registered++;
        (VOID)g_ValueEnableProxy;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Transport                                                         */
/* ------------------------------------------------------------------ */

/*
 * Three services on three ports: names on 137, datagrams on 138 and sessions on 139 - and the datagrams are what bowser's browse list is built from.
 */
static NTSTATUS
NbSendSession(_Inout_ PNB_STATE State, _In_ ULONG Length, _In_ BOOLEAN SmallRequest)
{
    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (SmallRequest && State->NaglingEnabled) {
        /* Coalesce at this layer too: the NetBIOS header is paid per message, so several small SMB requests are worth combining even though TCP already has Nagle. */
        State->CoalescedSends++;
        (VOID)g_ValueNagling;
    }
    State->SessionMessages++;
    return STATUS_SUCCESS;
}

static NTSTATUS
NbSendDatagram(_Inout_ PNB_STATE State, _In_ BOOLEAN MultiHomed)
{
    if (MultiHomed && State->SingleResponse) {
        /* One answer only: a host with several interfaces would otherwise reply once per interface. */
        State->DuplicateResponsesSuppressed++;
        (VOID)g_ValueSingleResponse;
    }
    State->Datagrams++;
    return STATUS_SUCCESS;
}

static VOID
NbConfigure(_Inout_ PNB_STATE State, _In_ NB_NODE_TYPE NodeType, _In_ BOOLEAN Nagling,
            _In_ BOOLEAN Proxy, _In_ BOOLEAN SingleResponse)
{
    State->NodeType = NodeType;
    State->NaglingEnabled = Nagling;
    State->ProxyEnabled = Proxy;
    State->SingleResponse = SingleResponse;
    (VOID)g_InterfacesKey;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
NbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG nameId = 0;
    BOOLEAN resolved = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nb, sizeof(g_Nb));
    KeInitializeSpinLock(&g_Nb.Lock);
    ExInitializeRundownProtection(&g_Nb.Rundown);
    NbConfigure(&g_Nb, NbNodeHybrid, TRUE, TRUE, TRUE);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_TRANSPORT,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nb.Self = deviceObject;

    /* A workstation name and a server name registered, WINS answers a query, a small SMB request is coalesced and a datagram is sent from one of several interfaces. */
    (VOID)NbRegisterName(&g_Nb, "WORKSTATION    ", 0x00, FALSE, &nameId);
    (VOID)NbRegisterName(&g_Nb, "SERVER         ", 0x20, FALSE, &nameId);
    (VOID)NbResolveName(&g_Nb, "SERVER         ", TRUE, FALSE, &resolved);
    (VOID)NbProxyRegister(&g_Nb, 2);
    (VOID)NbSendSession(&g_Nb, 64, TRUE);
    (VOID)NbSendDatagram(&g_Nb, TRUE);

    /* The NetBIOS encoding, the WINS exchange and session management are GAPs: the NetBIOS headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NbPassThrough;
    return STATUS_SUCCESS;
}