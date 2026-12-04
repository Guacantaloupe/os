/*
 * rasl2tp.c — Clean-room C reimplementation of Microsoft's rasl2tp.sys
 *               ("RAS L2TP mini-port/call-manager driver", 144 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "RAS L2TP mini-port/call-manager driver"; four DLLs - ntoskrnl, NDIS, cng and NETIO.
 * 2. It is the sibling of rassstp (round 275): both carry PPP, both use the same state machine from ndiswan, and they
 *    differ in encapsulation and crypto - L2TP over IPsec on UDP 1701 against SSTP over TLS on TCP 443. Windows keeps both
 *    because network environments differ so much that no single tunnel works everywhere: PPTP is fastest and least secure,
 *    L2TP/IPsec is the enterprise standard, and SSTP traverses best because 443 must stay open.
 * 3. cng rather than ksecdd is the first such case here, and the split is a useful criterion: ksecdd supplies certificate
 *    validation, hashing and key storage, which is what a TLS handshake needs and why SSTP imports it; cng supplies the
 *    cipher algorithms themselves, which is what L2TP's key management needs while IPsec does the bulk encryption.
 * 4. InitialSendTimeoutMs, MaxSendTimeoutMs, MaxRetransmits, HelloMs and MaxAckDelayMs are a TCP-shaped reliability layer -
 *    initial timeout, exponential backoff ceiling, retransmit cap, keep-alive and delayed acknowledgement - built because
 *    L2TP runs over UDP, which promises nothing, while its CONTROL messages must arrive. Building reliability on top of an
 *    unreliable transport is exactly what QUIC does, fifteen years later.
 * 5. MaxAckDelayMs deserves its own note: a delayed acknowledgement waits briefly in the hope of hitching a ride on reverse
 *    traffic, cutting the number of ACK packets at the risk of triggering a needless retransmission. That is TCP's
 *    delayed-ACK trade exactly, and finding it in a non-TCP protocol is the point - reliable-transport techniques belong to
 *    the problem, not to any one protocol.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The L2TP control message format.
 *  - The retransmission state machine.
 *  - Coordination with IPsec.
 *  - PPP encapsulation.
 *  - Keep-alive and dead-peer detection.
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

#define LT_POOL_TAG 0x32747372u   /* 'rst2' */
#define LT_MAX_TUNNELS 4
#define LT_L2TP_PORT 1701           /* plus IPsec's 500 and 4500 */

/* Observed strings: the reliability layer's five knobs. */
static const WCHAR g_ValueInitialSendTimeout[] = L"InitialSendTimeoutMs";
static const WCHAR g_ValueMaxSendTimeout[] = L"MaxSendTimeoutMs";
static const WCHAR g_ValueMaxRetransmits[] = L"MaxRetransmits";
static const WCHAR g_ValueHello[] = L"HelloMs";
static const WCHAR g_ValueMaxAckDelay[] = L"MaxAckDelayMs";

/* The control channel's state, which is what the reliability exists for. */
typedef enum _LT_STATE {
    LtStateIdle = 0,
    LtStateSccrqSent,               /* Start-Control-Connection-Request */
    LtStateEstablished,
    LtStateStopping
} LT_STATE;

typedef struct _LT_TUNNEL {
    ULONG       TunnelId;
    USHORT      RemotePort;
    LT_STATE    State;
    ULONG       SendTimeoutMs;
    ULONG       Retransmits;
    ULONG       AcksDeferred;
    ULONG       HellosSent;
    ULONG64     PppFrames;
    BOOLEAN     IpsecProtected;
} LT_TUNNEL, *PLT_TUNNEL;

typedef struct _LT_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LT_TUNNEL       Tunnels[LT_MAX_TUNNELS];
    ULONG           TunnelCount;
    ULONG           InitialTimeoutMs;
    ULONG           MaxTimeoutMs;
    ULONG           MaxRetransmits;
    ULONG           HelloMs;
    ULONG           MaxAckDelayMs;
    ULONG           Timeouts;
    ULONG           Abandoned;
    ULONG           CngOperations;
    BOOLEAN         Registered;
    EX_RUNDOWN_REF  Rundown;
} LT_STATE_BLOCK, *PLT_STATE_BLOCK;

static LT_STATE_BLOCK g_Lt;

/* ------------------------------------------------------------------ */
/* Tunnels                                                           */
/* ------------------------------------------------------------------ */

/*
 * Only the L2TP port is offered, and IPsec rides alongside - the pair 1701 for L2TP and 500/4500 for IKE - which is why
 * L2TP tunnels need TWO holes in a firewall while SSTP needs one.
 * GAP: the SCCRQ/ICRQ exchange and the IPsec association.
 */
static NTSTATUS
LtOpenTunnel(_Inout_ PLT_STATE_BLOCK State, _In_ USHORT RemotePort, _Out_ PULONG TunnelId)
{
    KIRQL irql;
    PLT_TUNNEL tunnel;

    if (RemotePort != LT_L2TP_PORT) {
        return STATUS_INVALID_PARAMETER;    /* 1701 or nothing */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->TunnelCount >= LT_MAX_TUNNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    tunnel = &State->Tunnels[State->TunnelCount++];
    RtlZeroMemory(tunnel, sizeof(*tunnel));
    tunnel->TunnelId = State->TunnelCount;
    tunnel->RemotePort = RemotePort;
    tunnel->State = LtStateSccrqSent;
    tunnel->SendTimeoutMs = State->InitialTimeoutMs;
    tunnel->IpsecProtected = TRUE;          /* GAP: the real association via cng */
    KeReleaseSpinLock(&State->Lock, irql);

    *TunnelId = tunnel->TunnelId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reliability                                                       */
/* ------------------------------------------------------------------ */

/*
 * This is a TCP-shaped retransmission ladder built over UDP: start at the initial timeout, double up to the ceiling, and
 * give up after the configured number of tries. UDP promises nothing, but the control messages must arrive.
 * GAP: the actual send and the sequence numbering.
 */
static NTSTATUS
LtOnSendTimeout(_Inout_ PLT_STATE_BLOCK State, _In_ ULONG TunnelId)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PLT_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelId != TunnelId) {
            continue;
        }
        State->Timeouts++;
        if (tunnel->Retransmits >= State->MaxRetransmits) {
            tunnel->State = LtStateStopping;
            State->Abandoned++;             /* hanging is worse than failing */
            (VOID)g_ValueMaxRetransmits;
            return STATUS_IO_TIMEOUT;
        }
        tunnel->Retransmits++;
        /* Exponential backoff, capped. */
        tunnel->SendTimeoutMs = tunnel->SendTimeoutMs * 2;
        if (tunnel->SendTimeoutMs > State->MaxTimeoutMs) {
            tunnel->SendTimeoutMs = State->MaxTimeoutMs;
        }
        (VOID)g_ValueInitialSendTimeout;
        (VOID)g_ValueMaxSendTimeout;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * The delayed acknowledgement: wait briefly in case reverse traffic can carry the ACK, but no longer than the ceiling or
 * the peer's retransmission timer fires first and re-sends data that was already received.
 */
static VOID
LtOnDataReceived(_Inout_ PLT_STATE_BLOCK State, _In_ ULONG TunnelId, _In_ BOOLEAN ReverseDirectionActive)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PLT_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelId != TunnelId) {
            continue;
        }
        if (ReverseDirectionActive) {
            tunnel->AcksDeferred++;         /* the ACK rides along */
        } else {
            /* GAP: send the ACK now, or after MaxAckDelayMs. */
            (VOID)g_ValueMaxAckDelay;
            (VOID)State->MaxAckDelayMs;
        }
        return;
    }
}

/*
 * Keep-alive at the agreed interval, because UDP has no notion of a closed connection: without HELLO, a dead peer looks
 * exactly like a quiet one.
 */
static VOID
LtTick(_Inout_ PLT_STATE_BLOCK State, _In_ ULONG ElapsedMs)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PLT_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->State != LtStateEstablished) {
            continue;
        }
        if (State->HelloMs != 0 && ElapsedMs >= State->HelloMs) {
            tunnel->HellosSent++;
            (VOID)g_ValueHello;
        }
    }
}

static NTSTATUS
LtOnControlAck(_Inout_ PLT_STATE_BLOCK State, _In_ ULONG TunnelId)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PLT_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelId != TunnelId) {
            continue;
        }
        if (tunnel->State != LtStateSccrqSent) {
            return STATUS_UNSUCCESSFUL;     /* an ack with no request outstanding */
        }
        tunnel->State = LtStateEstablished;
        tunnel->Retransmits = 0;
        tunnel->SendTimeoutMs = State->InitialTimeoutMs;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* PPP                                                               */
/* ------------------------------------------------------------------ */

/*
 * PPP runs over the tunnel exactly as it does over SSTP or the built-in PPTP, which is why ndiswan's state machine is shared
 * and only the encapsulation differs.
 */
static NTSTATUS
LtForwardFrame(_Inout_ PLT_STATE_BLOCK State, _In_ ULONG TunnelId, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->TunnelCount; i++) {
        PLT_TUNNEL tunnel = &State->Tunnels[i];

        if (tunnel->TunnelId != TunnelId) {
            continue;
        }
        if (tunnel->State != LtStateEstablished) {
            return STATUS_UNSUCCESSFUL;
        }
        tunnel->PppFrames++;
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

static VOID
LtLoadParameters(_Inout_ PLT_STATE_BLOCK State)
{
    State->InitialTimeoutMs = 1000;
    State->MaxTimeoutMs = 8000;
    State->MaxRetransmits = 5;
    State->HelloMs = 60000;
    State->MaxAckDelayMs = 200;
    State->Registered = TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LtPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG tunnelId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lt, sizeof(g_Lt));
    KeInitializeSpinLock(&g_Lt.Lock);
    ExInitializeRundownProtection(&g_Lt.Rundown);
    LtLoadParameters(&g_Lt);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Lt.Self = deviceObject;

    /* A tunnel established after one retry, then a PPP frame, then a keep-alive. */
    (VOID)LtOpenTunnel(&g_Lt, LT_L2TP_PORT, &tunnelId);
    (VOID)LtOnSendTimeout(&g_Lt, tunnelId);     /* first retry, timeout doubles */
    (VOID)LtOnControlAck(&g_Lt, tunnelId);
    (VOID)LtForwardFrame(&g_Lt, tunnelId, 1400);
    LtOnDataReceived(&g_Lt, tunnelId, TRUE);
    LtTick(&g_Lt, 60000);

    /* The NDIS miniport registration, the IPsec association and the cng calls are GAPs: ndis.h, the IPsec headers and the
     * BCrypt headers are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LtPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LtPassThrough;
    return STATUS_SUCCESS;
}