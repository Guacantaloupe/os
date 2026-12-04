/*
 * raspppoe.c — Clean-room C reimplementation of Microsoft's raspppoe.sys
 *               ("RAS PPPoE mini-port/call-manager driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "RAS PPPoE mini-port/call-manager driver"; three DLLs
 *    - ntoskrnl, NDIS and NETIO.
 * 2. The description is precise on two counts. PPPoE (PPP over Ethernet) is the
 *    broadband dial-up standard: PPP frames wrapped in ethernet, with a DISCOVERY
 *    phase (PADI, PADO, PADR, PADS) to find the access concentrator before the
 *    SESSION phase runs PPP. So this driver is:
 *      a mini-port - it exposes one WAN link to NDIS, on top of which ndiswan runs
 *          the PPP framing (done two rounds ago).
 *      a call manager - it owns the PPPoE discovery and call setup.
 * 3. The strings are all timeouts and windows, and the timeouts are not optional:
 *      SendTimeout / RecvTimeout - PADI is a broadcast and can be lost, so the
 *          discovery phase MUST retransmit; without a timeout it would hang forever.
 *      MaxTimeouts - the point at which retrying is abandoned.
 *      SendWindowSize - how many requests may be outstanding.
 *      fAcceptAnyService - relax the service-name match. Most ISPs use an empty
 *          service name, but a non-standard concentrator may not; this switch
 *          accepts anything. Note the Hungarian "f" prefix for flag - this driver
 *          carries code style from the NT4/2000 era.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The PPPoE packet structure and tag layout.
 *  - Session id allocation and validation.
 *  - MTU/MRU negotiation (PPPoE costs 8 bytes, so the MTU is 1492).
 *  - The interface to ndiswan.
 *  - The retransmit backoff.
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

#define PP_POOL_TAG 0x6f707072u   /* 'rppo' */

/* PPPoE costs 6 bytes of PPPoE header plus 2 of PPP protocol id = 8. */
#define PP_OVERHEAD 8
#define PP_DEFAULT_MTU 1500
#define PP_PPPOE_MTU (PP_DEFAULT_MTU - PP_OVERHEAD)     /* 1492 */

/* Observed strings. */
static const WCHAR g_ValueSendTimeout[] = L"SendTimeout";
static const WCHAR g_ValueRecvTimeout[] = L"RecvTimeout";
static const WCHAR g_ValueMaxTimeouts[] = L"MaxTimeouts";
static const WCHAR g_ValueSendWindow[] = L"SendWindowSize";
static const WCHAR g_ValueAcceptAnyService[] = L"fAcceptAnyService";

/* The ethernet frame types PPPoE uses. */
#define PP_ETH_P_DISCOVERY 0x8863
#define PP_ETH_P_SESSION   0x8864

/* The four discovery messages, in the order they occur. */
typedef enum _PP_DISCOVERY {
    PpPadi = 0x09,              /* PPPoE Active Discovery Initiation */
    PpPado = 0x07,              /* ... Offer */
    PpPadr = 0x19,              /* ... Request */
    PpPads = 0x65               /* ... Session-confirmation */
} PP_DISCOVERY;

typedef enum _PP_STATE {
    PpStateDown = 0,
    PpStateDiscovering,         /* sending PADI, waiting for PADO */
    PpStateRequesting,          /* sent PADR, waiting for PADS */
    PpStateSession,             /* session id assigned */
    PpStateFailed
} PP_STATE;

typedef struct _PP_LINK {
    PP_STATE    State;
    USHORT      SessionId;
    ULONG       SendTimeoutMs;
    ULONG       RecvTimeoutMs;
    ULONG       MaxTimeouts;
    ULONG       TimeoutCount;
    ULONG       SendWindowSize;
    ULONG       OutstandingSends;
    ULONG       Mtu;
    BOOLEAN     AcceptAnyService;
    BOOLEAN     ServiceMatched;
} PP_LINK, *PPP_LINK;

typedef struct _PP_STATE_GLOBAL {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KTIMER          Timer;
    KDPC            TimerDpc;
    PP_LINK         Link;
    ULONG64         CurrentTickMs;
    ULONG           PadiSent;
    ULONG           SessionEstablished;
    EX_RUNDOWN_REF  Rundown;
} PP_STATE_GLOBAL, *PPP_STATE_GLOBAL;

static PP_STATE_GLOBAL g_Pp;

/* ------------------------------------------------------------------ */
/* Discovery state machine                                           */
/* ------------------------------------------------------------------ */

/*
 * PADI is broadcast: every concentrator may answer with PADO, so more than one
 * offer can arrive. PADR picks ONE, and PADS confirms with a session id. Any step
 * can be lost, which is why the timeout counter exists.
 * GAP: the tag layout inside each message.
 */
static VOID
PpAdvance(_Inout_ PPP_STATE_GLOBAL State, _In_ PP_DISCOVERY Received)
{
    PPP_LINK link = &State->Link;

    switch (Received) {
    case PpPado:
        if (link->State == PpStateDiscovering) {
            /* GAP: offer selection when several concentrators answer. */
            link->State = PpStateRequesting;
            link->TimeoutCount = 0;
        }
        break;

    case PpPads:
        if (link->State == PpStateRequesting) {
            link->State = PpStateSession;
            State->SessionEstablished++;
        }
        break;

    case PpPadi:
    case PpPadr:
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Service name matching                                             */
/* ------------------------------------------------------------------ */

/*
 * Most ISPs advertise an empty service name; fAcceptAnyService exists for the ones
 * that do not. Without it a non-standard concentrator would be ignored.
 */
static BOOLEAN
PpServiceAccepted(_In_ PPP_LINK Link, _In_ BOOLEAN NamesEqual)
{
    if (NamesEqual) {
        return TRUE;
    }
    if (Link->AcceptAnyService) {
        Link->ServiceMatched = TRUE;
        return TRUE;
    }

    (VOID)g_ValueAcceptAnyService;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Timeout / retransmit                                              */
/* ------------------------------------------------------------------ */

/*
 * Discovery MUST retransmit: PADI and PADR are both droppable. After MaxTimeouts
 * attempts the call fails rather than retrying forever.
 */
static NTSTATUS
PpOnTimeout(_Inout_ PPP_STATE_GLOBAL State)
{
    PPP_LINK link = &State->Link;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    link->TimeoutCount++;
    if (link->TimeoutCount > link->MaxTimeouts) {
        link->State = PpStateFailed;
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_UNSUCCESSFUL;
    }
    if (link->State == PpStateDiscovering) {
        State->PadiSent++;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueSendTimeout;
    (VOID)g_ValueMaxTimeouts;
    return STATUS_SUCCESS;
}

static VOID
PpTimerDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PPP_STATE_GLOBAL state = (PPP_STATE_GLOBAL)Context;
    LARGE_INTEGER due;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL) {
        return;
    }

    state->CurrentTickMs += state->Link.SendTimeoutMs;

    if (state->Link.State == PpStateDiscovering ||
        state->Link.State == PpStateRequesting) {
        (VOID)PpOnTimeout(state);
    }

    due.QuadPart = -((LONGLONG)state->Link.SendTimeoutMs * 10000);
    KeSetTimer(&state->Timer, due, &state->TimerDpc);
}

/* ------------------------------------------------------------------ */
/* Framing                                                           */
/* ------------------------------------------------------------------ */

/*
 * A session frame is ethernet (14) + PPPoE header (6) + PPP protocol id (2) + the
 * PPP payload. That 8-byte cost is why a PPPoE link reports MTU 1492.
 */
static ULONG
PpBuildFrameHeader(_In_ PPP_LINK Link, _Out_writes_(Capacity) PUCHAR Buffer,
                   _In_ ULONG Capacity)
{
    if (Buffer == NULL || Capacity < 22) {
        return 0;
    }

    /* Ethernet header: destination, source, ethertype. */
    RtlZeroMemory(Buffer, 14);
    Buffer[12] = (UCHAR)(PP_ETH_P_SESSION >> 8);
    Buffer[13] = (UCHAR)(PP_ETH_P_SESSION & 0xFF);

    /* PPPoE header: version/type, code 0x00 for session, session id, length. */
    Buffer[14] = 0x11;
    Buffer[15] = 0x00;
    Buffer[16] = (UCHAR)(Link->SessionId >> 8);
    Buffer[17] = (UCHAR)(Link->SessionId & 0xFF);
    Buffer[18] = 0;
    Buffer[19] = 0;

    return 20;                          /* GAP: the 2-byte PPP protocol id, then payload */
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the WAN miniport and call-manager IOCTL set. */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
PpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR header[32];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pp, sizeof(g_Pp));
    KeInitializeSpinLock(&g_Pp.Lock);
    ExInitializeRundownProtection(&g_Pp.Rundown);
    KeInitializeTimer(&g_Pp.Timer);
    KeInitializeDpc(&g_Pp.TimerDpc, PpTimerDpc, &g_Pp);

    /* Defaults; the registry overrides them. */
    g_Pp.Link.SendTimeoutMs = 3000;
    g_Pp.Link.RecvTimeoutMs = 3000;
    g_Pp.Link.MaxTimeouts = 5;
    g_Pp.Link.SendWindowSize = 4;
    g_Pp.Link.AcceptAnyService = FALSE;
    g_Pp.Link.Mtu = PP_PPPOE_MTU;
    g_Pp.Link.State = PpStateDiscovering;
    g_Pp.PadiSent = 1;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pp.Self = deviceObject;

    /* Walk the discovery states once. */
    PpAdvance(&g_Pp, PpPado);
    PpAdvance(&g_Pp, PpPads);
    (VOID)PpServiceAccepted(&g_Pp.Link, FALSE);
    RtlZeroMemory(header, sizeof(header));
    (VOID)PpBuildFrameHeader(&g_Pp.Link, header, sizeof(header));

    (VOID)g_ValueRecvTimeout;
    (VOID)g_ValueSendWindow;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PpDeviceControl;
    return STATUS_SUCCESS;
}