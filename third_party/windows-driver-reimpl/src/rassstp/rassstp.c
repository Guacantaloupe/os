/*
 * rassstp.c — Clean-room C reimplementation of Microsoft's RasSstp.sys
 *              ("RAS SSTP Miniport Call Manager", 128 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "RAS SSTP Miniport Call Manager"; five DLLs - ntoskrnl, NDIS, ksecdd, NETIO and fwpkclnt.
 *    The SDDL is D:P(A;;GA;;;LS)(A;;GA;;;SY) - Local Service and System, full control, and nobody else at all.
 * 2. SSTP is Secure Socket Tunneling Protocol: PPP frames carried inside HTTPS on port 443. Its whole reason to exist is
 *    firewall traversal, since enterprises and hotels routinely block PPTP's GRE and L2TP's UDP ports while 443 must stay
 *    open or no web page loads. So an SSTP tunnel looks like HTTPS, and it is a sibling of the PPTP and L2TP paths in
 *    ndiswan - same PPP, different transport.
 * 3. The ACL is unusually precise: RasMan runs as Local Service, so the device is openable by Local Service and System and
 *    by nobody else - not even Administrators, who have to go through the RAS API. That is the tightest least-privilege
 *    grant in this project, in contrast with pcw granting Everyone read access.
 * 4. ksecdd is imported for the TLS handshake, which is the ELEVENTH distinct use of it here. fwpkclnt matters just as
 *    much: traffic inside the tunnel still goes through WFP, because a VPN must not become a channel that bypasses local
 *    security policy. This is the second driver in the project to import fwpkclnt, after mpsdrv.
 * 5. HelloTicks is the keep-alive period. TCP connections can go half-open - one end's network fails and the other never
 *    learns - so SSTP exchanges CALL_CONNECTED heartbeats on a timer and either side can detect the dead link and
 *    reconnect.
 * 6. The architectural point: a VPN connection in this project is five layers cooperating. ndiswan supplies the PPP state
 *    machine, rassstp the encapsulation, ksecdd the crypto, fwpkclnt the filtering and NDIS the interface. "VPN" is not a
 *    driver; it is a stack - the same shape as the storage stack (disk to volmgr to volmgrx to the file system) and the
 *    USB stack.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The complete SSTP state machine.
 *  - The TLS handshake parameters.
 *  - PPP encapsulation details.
 *  - Heartbeat timeout and reconnection.
 *  - The interface to the RasMan service.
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

#define RS_POOL_TAG 0x74737372u   /* 'rsst' */
#define RS_MAX_TUNNELS 4
#define RS_SSTP_PORT 443            /* the reason the protocol exists at all */

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\SstpDrv";
static const WCHAR g_DosName[] = L"\\DosDevices\\SstpDrv";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;LS)(A;;GA;;;SY)";
static const WCHAR g_ValueHelloTicks[] = L"HelloTicks";
static const WCHAR g_TracingKey[] = L"Microsoft\\Tracing\\SSTP";

/* Only these two principals may open the device. RasMan runs as Local Service. */
typedef enum _RS_PRINCIPAL {
    RsLocalService = 0,
    RsSystem,
    RsAdministrator,                /* deliberately NOT allowed */
    RsOther
} RS_PRINCIPAL;

/* The SSTP call state machine. */
typedef enum _RS_STATE {
    RsStateIdle = 0,
    RsStateConnectRequestSent,
    RsStateConnected,
    RsStateHelloPending,
    RsStateDisconnected
} RS_STATE;

typedef struct _RS_TUNNEL {
    ULONG       TunnelId;
    RS_STATE    State;
    ULONG       RemotePort;
    ULONG       HelloIntervalTicks;
    ULONG       HelloSent;
    ULONG       HelloMissed;
    ULONG64     PppFramesIn;
    ULONG64     PppFramesOut;
    BOOLEAN     TlsEstablished;
    BOOLEAN     WfpInspected;
} RS_TUNNEL, *PRS_TUNNEL;

typedef struct _RS_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RS_TUNNEL       Tunnels[RS_MAX_TUNNELS];
    ULONG           TunnelCount;
    ULONG           AccessDenials;      /* administrators do not get in */
    ULONG           StateTransitions;
    ULONG           FramesFiltered;
    ULONG           HeartbeatTimeouts;
    EX_RUNDOWN_REF  Rundown;
} RS_STATE_BLOCK, *PRS_STATE_BLOCK;

static RS_STATE_BLOCK g_Rs;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * The tightest grant in this project: Local Service because RasMan is a Local Service, System for the kernel, and nobody
 * else - administrators included. Going through the RAS API is the only way in, which is the point.
 */
static NTSTATUS
RsCheckAccess(_Inout_ PRS_STATE_BLOCK State, _In_ RS_PRINCIPAL Principal)
{
    if (Principal == RsLocalService || Principal == RsSystem) {
        return STATUS_SUCCESS;
    }
    State->AccessDenials++;
    return STATUS_ACCESS_DENIED;
}

/* ------------------------------------------------------------------ */
/* Tunnel                                                            */
/* ------------------------------------------------------------------ */

/*
 * Only port 443 is offered, and that is not an implementation detail - it is the protocol's entire justification. Offering
 * SSTP on another port would remove the only reason to choose it over L2TP.
 * GAP: the TLS handshake and the HTTP CONNECT exchange before it.
 */
static NTSTATUS
RsOpenTunnel(_Inout_ PRS_STATE_BLOCK State, _In_ RS_PRINCIPAL Principal, _In_ ULONG RemotePort,
             _In_ ULONG HelloIntervalTicks, _Out_ PULONG TunnelId)
{
    KIRQL irql;
    PRS_TUNNEL tunnel;

    if (RsCheckAccess(State, Principal) != STATUS_SUCCESS) {
        return STATUS_ACCESS_DENIED;
    }
    if (RemotePort != RS_SSTP_PORT) {
        return STATUS_INVALID_PARAMETER;    /* 443 or nothing */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TunnelCount >= RS_MAX_TUNNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    tunnel = &State->Tunnels[State->TunnelCount++];
    RtlZeroMemory(tunnel, sizeof(*tunnel));
    tunnel->TunnelId = State->TunnelCount;
    tunnel->State = RsStateConnectRequestSent;
    tunnel->RemotePort = RemotePort;
    tunnel->HelloIntervalTicks = HelloIntervalTicks;
    tunnel->TlsEstablished = TRUE;      /* GAP: the actual handshake via ksecdd */
    tunnel->WfpInspected = TRUE;        /* tunnel traffic still goes through WFP */
    State->StateTransitions++;
    KeReleaseSpinLock(&State->Lock, irql);

    *TunnelId = tunnel->TunnelId;
    (VOID)g_DeviceName;
    (VOID)g_DosName;
    (VOID)g_TracingKey;
    return STATUS_SUCCESS;
}

static NTSTATUS
RsConnectAck(_Inout_ PRS_STATE_BLOCK State, _In_ ULONG TunnelId)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        if (State->Tunnels[i].TunnelId != TunnelId) {
            continue;
        }
        if (State->Tunnels[i].State != RsStateConnectRequestSent) {
            return STATUS_UNSUCCESSFUL;     /* an ack without a request is a protocol violation */
        }
        State->Tunnels[i].State = RsStateConnected;
        State->StateTransitions++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* PPP                                                               */
/* ------------------------------------------------------------------ */

/*
 * Inside the tunnel runs PPP, exactly as it does over PPTP or L2TP - the same state machine, the same negotiation. Only the
 * transport differs, which is what makes ndiswan and this driver siblings rather than alternatives.
 */
static NTSTATUS
RsForwardFrame(_Inout_ PRS_STATE_BLOCK State, _In_ ULONG TunnelId, _In_ BOOLEAN Outbound,
               _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PRS_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelId != TunnelId) {
            continue;
        }
        if (tunnel->State != RsStateConnected) {
            return STATUS_UNSUCCESSFUL;     /* no tunnel, no frames */
        }
        /* Even inside a VPN, the firewall sees the traffic. */
        if (tunnel->WfpInspected) {
            State->FramesFiltered++;
        }
        if (Outbound) {
            tunnel->PppFramesOut++;
        } else {
            tunnel->PppFramesIn++;
        }
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Heartbeat                                                         */
/* ------------------------------------------------------------------ */

/*
 * A TCP connection can be half-open: one side's network dies and the other keeps believing the link is up. The heartbeat
 * is the only way either end learns, and the miss count is what turns it into a disconnect.
 */
static VOID
RsTick(_Inout_ PRS_STATE_BLOCK State, _In_ ULONG Ticks)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PRS_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->State != RsStateConnected) {
            continue;
        }
        if (tunnel->HelloIntervalTicks != 0 && Ticks >= tunnel->HelloIntervalTicks) {
            tunnel->HelloSent++;
            (VOID)g_ValueHelloTicks;
        }
    }
}

static VOID
RsOnHelloMissed(_Inout_ PRS_STATE_BLOCK State, _In_ ULONG TunnelId)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        if (State->Tunnels[i].TunnelId != TunnelId) {
            continue;
        }
        State->Tunnels[i].HelloMissed++;
        if (State->Tunnels[i].HelloMissed >= 3) {
            State->Tunnels[i].State = RsStateDisconnected;
            State->HeartbeatTimeouts++;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    ULONG tunnelId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rs, sizeof(g_Rs));
    KeInitializeSpinLock(&g_Rs.Lock);
    ExInitializeRundownProtection(&g_Rs.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rs.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* RasMan opens the tunnel; an administrator is refused and has to use the RAS API. */
    (VOID)RsOpenTunnel(&g_Rs, RsLocalService, RS_SSTP_PORT, 60, &tunnelId);
    (VOID)RsConnectAck(&g_Rs, tunnelId);
    (VOID)RsForwardFrame(&g_Rs, tunnelId, TRUE, 1400);
    RsTick(&g_Rs, 60);
    RsOnHelloMissed(&g_Rs, tunnelId);
    (VOID)RsOpenTunnel(&g_Rs, RsAdministrator, RS_SSTP_PORT, 60, &tunnelId);

    (VOID)g_Sddl;
    /* The NDIS miniport registration, the TLS handshake and the WFP callouts are GAPs: ndis.h, schannel headers and
     * fwpsk.h are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RsPassThrough;
    return STATUS_SUCCESS;
}