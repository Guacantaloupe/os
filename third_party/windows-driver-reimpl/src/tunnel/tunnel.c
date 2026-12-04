/*
 * tunnel.c — Clean-room C reimplementation of Microsoft's tunnel.sys
 *             ("Microsoft Tunnel Interface Driver", 164 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Tunnel Interface Driver"; four DLLs - ntoskrnl, NDIS, NETIO and fwpkclnt. Strings are
 *    dominated by Teredo: \Device\TeredoTun, the Teredo Tunnel Sublayer, the Teredo flow-established callout, and two SDDLs
 *    whose only principals are service sids.
 * 2. Teredo carries IPv6 inside IPv4 UDP on port 3544, which is what lets a machine behind a NAT still get IPv6 connectivity -
 *    UDP passes outbound through NAT where a bare protocol-41 tunnel does not. Windows has three transition technologies
 *    (6to4, ISATAP, Teredo) and this one driver implements the tunnel interface for them, but only Teredo is still named in
 *    the strings, which is the same verdict as EhStorClass's standards war: the one that solves the real problem wins.
 * 3. The SDDLs are the narrowest kind, seen for the second and third time here after wtd: not SYSTEM, not administrators, not
 *    Everyone, just one or two specific services with read-write. That is proportionate, because tunnel configuration changes
 *    the machine's IPv6 addresses and routes - anyone who can change it can hijack IPv6 traffic.
 * 4. The Teredo flow-established callout and the fwpkclnt import say the same thing rassstp says: traffic inside the tunnel
 *    still goes through the firewall, because a tunnel must never become a channel that bypasses local policy. That principle
 *    is now enforced by four drivers here.
 * 5. Teredo's own precondition is NAT type detection. A cone NAT lets the UDP hole punch succeed; a symmetric NAT assigns a
 *    different port per destination and the punch fails, so the client asks a Teredo server what source address and port it
 *    observed and compares. Learning your own position in the network before choosing a strategy - the same instinct as
 *    qWave's path probe and cad's power forecast.
 * 6. The history is worth recording because it gives the FOURTH reason a technology gets retired. Teredo dates from 2006 and
 *    existed to run IPv6 in an IPv4 world; now IPv6 is often native, a tunnel only adds overhead, and Windows has not enabled
 *    Teredo by default since Windows 10. Unlike bowser (replaced), sbp2port (abandoned for security) and nvraid (hardware
 *    gone), this one's job was finished by something more fundamental - native support. A transition technology's success is
 *    measured by its own obsolescence.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full Teredo protocol.
 *  - NAT type detection.
 *  - Encapsulation and decapsulation.
 *  - The WFP sublayer and callout wiring.
 *  - How much of 6to4 and ISATAP remains.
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

#define TN_POOL_TAG 0x6c6e7574u   /* 'tunl' */
#define TN_MAX_CLIENTS 4
#define TN_TEREDO_PORT 3544         /* the port that gets through NAT */

/* Observed strings. */
static const WCHAR g_TeredoDevice[] = L"\\Device\\TeredoTun";
static const WCHAR g_TeredoGlobal[] = L"\\GLOBAL??\\TeredoTun";
static const WCHAR g_ControlDevice[] = L"\\DosDevices\\TunnelControl";
static const WCHAR g_TeredoSublayer[] = L"Teredo Tunnel Sublayer";
static const WCHAR g_TeredoCallout[] = L"Teredo Flow-Established Callout";
static const WCHAR g_TeredoProvider[] = L"Microsoft Windows Teredo tunnel driver provider";
/* Only specific services: tunnel configuration changes IPv6 routing, so nobody else may touch it. */
static const WCHAR g_TeredoSddl[] =
    L"D:P(A;;GRGW;;;S-1-5-80-62724632-2456781206-3863850748-1496050881-1042387526)"
    L"(A;;GRGW;;;S-1-5-80-1352715831-1104254428-97934242-2131353953-1898040052)";

/* What the NAT in front of us allows, which decides whether Teredo can work at all. */
typedef enum _TN_NAT {
    TnNatUnknown = 0,
    TnNatCone,                      /* hole punching works */
    TnNatSymmetric                  /* a different port per destination: punching fails */
} TN_NAT;

typedef struct _TN_CLIENT {
    ULONG       ClientId;
    TN_NAT      NatType;
    ULONG       ServerAddressV4;
    ULONG       MappedPort;         /* what the server saw, which is how NAT type is learned */
    ULONG64     PacketsIn;
    ULONG64     PacketsOut;
    ULONG       PunchFailures;
    BOOLEAN     Operational;
    BOOLEAN     WfpInspected;
} TN_CLIENT, *PTN_CLIENT;

typedef struct _TN_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TN_CLIENT       Clients[TN_MAX_CLIENTS];
    ULONG           ClientCount;
    ULONG           Detections;
    ULONG           EncapErrors;
    ULONG           FramesFiltered;
    BOOLEAN         SublayerAdded;
    EX_RUNDOWN_REF  Rundown;
} TN_STATE, *PTN_STATE;

static TN_STATE g_Tn;

/* ------------------------------------------------------------------ */
/* NAT detection                                                     */
/* ------------------------------------------------------------------ */

/*
 * Teredo's precondition. The client sends a request to the Teredo server from a locally known port; if the server reports back the
 * SAME address and port, the NAT is cone-shaped and punching will work. If the mapped port differs, the NAT is symmetric and no
 * amount of punching helps - so the honest answer is "this will not work", not a slow failure later.
 * GAP: the server exchange.
 */
static NTSTATUS
TnDetectNat(_Inout_ PTN_STATE State, _In_ ULONG ClientId, _In_ ULONG LocalPort,
            _In_ ULONG ServerReportedPort)
{
    ULONG i;

    for (i = 0; i < State->ClientCount; i++) {
        PTN_CLIENT client = &State->Clients[i];

        if (client->ClientId != ClientId) {
            continue;
        }
        State->Detections++;
        client->MappedPort = ServerReportedPort;

        if (ServerReportedPort == LocalPort) {
            client->NatType = TnNatCone;
            client->Operational = TRUE;
            return STATUS_SUCCESS;
        }
        client->NatType = TnNatSymmetric;
        client->Operational = FALSE;        /* say so now rather than fail slowly later */
        (VOID)g_TeredoProvider;
        return STATUS_NOT_SUPPORTED;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Encapsulation                                                     */
/* ------------------------------------------------------------------ */

/*
 * IPv6 goes inside UDP on 3544: the outer header is IPv4 for the NAT to chew on, and the inner packet is untouched IPv6. Headroom
 * matters - the tunnel steals bytes from the path MTU, so a full-size inner packet can exceed the outer limit and must be refused
 * rather than silently fragmented by someone downstream.
 * GAP: the Teredo header and the IPv6 encapsulation.
 */
static NTSTATUS
TnEncapsulate(_Inout_ PTN_STATE State, _In_ ULONG ClientId, _In_ ULONG InnerLength,
              _In_ ULONG PathMtu)
{
    ULONG i;
    /* IPv4 + UDP + Teredo header, which is what the tunnel costs. */
    const ULONG overhead = 20 + 8 + 8;

    for (i = 0; i < State->ClientCount; i++) {
        PTN_CLIENT client = &State->Clients[i];

        if (client->ClientId != ClientId) {
            continue;
        }
        if (!client->Operational) {
            return STATUS_UNSUCCESSFUL;     /* no working NAT, no tunnel */
        }
        if (InnerLength + overhead > PathMtu) {
            State->EncapErrors++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* the tunnel cannot carry this packet */
        }
        client->PacketsOut++;
        /* Even inside the tunnel, the firewall sees it. */
        if (client->WfpInspected) {
            State->FramesFiltered++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
TnDecapsulate(_Inout_ PTN_STATE State, _In_ ULONG ClientId, _In_ ULONG OuterLength)
{
    ULONG i;

    for (i = 0; i < State->ClientCount; i++) {
        PTN_CLIENT client = &State->Clients[i];

        if (client->ClientId != ClientId) {
            continue;
        }
        if (!client->Operational) {
            return STATUS_UNSUCCESSFUL;
        }
        if (OuterLength <= 36) {
            return STATUS_INVALID_PARAMETER;    /* shorter than the tunnel overhead: not a tunnel packet */
        }
        client->PacketsIn++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* WFP                                                               */
/* ------------------------------------------------------------------ */

/*
 * The sublayer orders this driver's callouts relative to everyone else's, and the flow-established callout is what lets the
 * firewall see a Teredo connection as a connection - the same requirement rassstp meets for SSTP. A tunnel must never be a way
 * around local policy.
 */
static NTSTATUS
TnRegisterWfp(_Inout_ PTN_STATE State)
{
    State->SublayerAdded = TRUE;
    (VOID)g_TeredoSublayer;
    (VOID)g_TeredoCallout;
    (VOID)g_TeredoSddl;
    (VOID)g_TeredoDevice;
    (VOID)g_TeredoGlobal;
    (VOID)g_ControlDevice;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Clients                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
TnAddClient(_Inout_ PTN_STATE State, _In_ ULONG ServerAddressV4, _Out_ PULONG ClientId)
{
    KIRQL irql;
    PTN_CLIENT client;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ClientCount >= TN_MAX_CLIENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    client = &State->Clients[State->ClientCount++];
    RtlZeroMemory(client, sizeof(*client));
    client->ClientId = State->ClientCount;
    client->ServerAddressV4 = ServerAddressV4;
    client->WfpInspected = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *ClientId = client->ClientId;
    (VOID)TN_TEREDO_PORT;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TnPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG clientId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Tn, sizeof(g_Tn));
    KeInitializeSpinLock(&g_Tn.Lock);
    ExInitializeRundownProtection(&g_Tn.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_TeredoDevice);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tn.Self = deviceObject;
    (VOID)TnRegisterWfp(&g_Tn);

    /* Behind a cone NAT: local port 50000 maps to 50000, so punching works and packets flow. */
    (VOID)TnAddClient(&g_Tn, 0x0A000001, &clientId);
    (VOID)TnDetectNat(&g_Tn, clientId, 50000, 50000);
    (VOID)TnEncapsulate(&g_Tn, clientId, 1280, 1500);
    (VOID)TnDecapsulate(&g_Tn, clientId, 1280 + 36);

    /* The NDIS interface, the WFP callouts and the Teredo server protocol are GAPs: ndis.h, fwpsk.h and the Teredo headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TnPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TnPassThrough;
    return STATUS_SUCCESS;
}