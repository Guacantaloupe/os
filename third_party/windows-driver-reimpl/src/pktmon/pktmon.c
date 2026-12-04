/*
 * pktmon.c — Clean-room C reimplementation of Microsoft's pktmon.sys
 *             ("Packet Monitor Driver", 227 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Packet Monitor Driver"; five DLLs - ntoskrnl, WppRecorder, NETIO, NDIS and WDFLDR.
 * 2. NdisCap (round 238) is already done here, and the relationship matters: that is "Microsoft NDIS Packet Capture Filter
 *    Driver", the NDIS half of packet capture, while this is the complete Packet Monitor - capture, counters, network events and a
 *    legacy session mode. NdisCap is effectively the narrower, older shape of the same function, and modern Windows uses this.
 *    Second time in this project that two drivers serve one purpose side by side, after serial.sys and SerCx.
 * 3. MaxCounterSessions reveals the mode that makes this usable in production: counting instead of capturing. A capture copies
 *    every packet into an ETL and costs real CPU; a counter session only tallies packets and bytes, which is nearly free. Several
 *    counters can run at once, for the situation where you want to know who is using the bandwidth without wanting the packets.
 *    Observation cost is graded, the same instinct as storqosflt escalating only suspicious flows.
 * 4. NetEvt means network events - the WFP side, where a connection is established or a packet is dropped - so this driver sees
 *    both the NDIS layer and the WFP layer. That makes pktmon a single entry point for network diagnosis: which packet was lost
 *    and which connection the firewall refused, from one tool. Multi-layer observation unified, like wtd's ALE plus stream
 *    callouts and WdNisDrv's flow plus packet layers.
 * 5. The history is worth noting because it explains why this exists at all. Network diagnosis used to require netmon, then
 *    Wireshark with Npcap. pktmon ships with the system, so it is always available on a server where installing Wireshark may not
 *    be permitted - and it beats Wireshark in three specific ways: it can see virtual adapters, it reports WFP events, and it can
 *    count without capturing. It loses on protocol dissection entirely. Complementary, not a replacement.
 * 6. The final point is an observer problem: capturing traffic costs resources, and on a busy link the capture changes the
 *    behaviour being measured. That is the network version of the observer effect. The mitigations are the counters, the filters
 *    and the bounded ring buffer - and NdisCap's lesson from round 238 still applies, that dropped frames must be counted, because
 *    a silently truncated capture is worse than no capture at all.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Counter session implementation.
 *  - The NetEvt wiring.
 *  - Dual NDIS and WFP registration.
 *  - The ETL output format.
 *  - How the legacy path is chosen.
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

#define PM_POOL_TAG 0x6d746b70u   /* 'pktm' */
#define PM_MAX_SESSIONS 8
#define PM_RING_DEPTH 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\PktMonDev";
static const WCHAR g_DosName[] = L"\\DosDevices\\PktMonDev";
static const WCHAR g_ValueMaxCounterSessions[] = L"MaxCounterSessions";
static const WCHAR g_LegacySession[] = L"Legacy PktMon Session";
static const WCHAR g_NetEvtSession[] = L"Session for NetEvt packet event";

/* The two modes, whose costs differ by orders of magnitude. */
typedef enum _PM_MODE {
    PmModeCapture = 0,              /* copy every packet: expensive, complete */
    PmModeCounter                   /* tally only: nearly free, no payload */
} PM_MODE;

typedef struct _PM_SESSION {
    ULONG       SessionId;
    PM_MODE     Mode;
    ULONG       FilterPort;         /* 0 means everything */
    ULONG64     PacketsSeen;
    ULONG64     BytesSeen;
    ULONG       PacketsCopied;
    ULONG       PacketsDropped;     /* ring full: must be reported, never hidden */
    ULONG       NetEvtReceived;
    BOOLEAN     Legacy;
    BOOLEAN     Active;
} PM_SESSION, *PPM_SESSION;

typedef struct _PM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PM_SESSION      Sessions[PM_MAX_SESSIONS];
    ULONG           SessionCount;
    ULONG           MaxCounterSessions;
    UCHAR           Ring[PM_RING_DEPTH][64];
    ULONG           RingHead;
    ULONG           RingTail;
    ULONG           CounterSessions;
    BOOLEAN         NdisAttached;
    BOOLEAN         WfpRegistered;
    EX_RUNDOWN_REF  Rundown;
} PM_STATE, *PPM_STATE;

static PM_STATE g_Pm;

/* ------------------------------------------------------------------ */
/* Sessions                                                          */
/* ------------------------------------------------------------------ */

/*
 * A counter session costs almost nothing and a capture session costs real CPU, so the counter is what makes this usable on a
 * production server. Several counters may run at once, each watching a different port.
 * GAP: the NDIS filter and WFP callout registration.
 */
static NTSTATUS
PmStartSession(_Inout_ PPM_STATE State, _In_ PM_MODE Mode, _In_ ULONG FilterPort,
               _In_ BOOLEAN Legacy, _Out_ PULONG SessionId)
{
    KIRQL irql;
    PPM_SESSION session;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SessionCount >= PM_MAX_SESSIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (Mode == PmModeCounter && State->CounterSessions >= State->MaxCounterSessions) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;   /* the counter budget is separate */
    }
    session = &State->Sessions[State->SessionCount++];
    RtlZeroMemory(session, sizeof(*session));
    session->SessionId = State->SessionCount;
    session->Mode = Mode;
    session->FilterPort = FilterPort;
    session->Legacy = Legacy;
    session->Active = TRUE;
    if (Mode == PmModeCounter) {
        State->CounterSessions++;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *SessionId = session->SessionId;
    if (Legacy) {
        (VOID)g_LegacySession;
    }
    (VOID)g_ValueMaxCounterSessions;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Packets                                                           */
/* ------------------------------------------------------------------ */

/*
 * Capture copies the packet into a bounded ring; when the ring is full the packet is DROPPED AND COUNTED. A silently truncated
 * capture is worse than none, because the analysis will conclude from packets that are simply missing.
 * GAP: the ETL write.
 */
static NTSTATUS
PmOnPacket(_Inout_ PPM_STATE State, _In_ ULONG SessionId, _In_ ULONG Port, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PPM_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId || !session->Active) {
            continue;
        }
        if (session->FilterPort != 0 && session->FilterPort != Port) {
            return STATUS_SUCCESS;          /* filtered out: not an error */
        }

        session->PacketsSeen++;
        session->BytesSeen += Length;

        if (session->Mode == PmModeCounter) {
            return STATUS_SUCCESS;          /* the whole point: no copy, no cost */
        }

        if (((State->RingHead + 1) % PM_RING_DEPTH) == State->RingTail) {
            session->PacketsDropped++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* say so rather than truncate silently */
        }
        State->Ring[State->RingHead][0] = (UCHAR)Length;
        State->RingHead = (State->RingHead + 1) % PM_RING_DEPTH;
        session->PacketsCopied++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Network events                                                    */
/* ------------------------------------------------------------------ */

/*
 * NetEvt is the WFP side: a connection established, a packet dropped by policy. Seeing both layers from one tool is what lets a
 * diagnosis answer "the packet is missing AND the firewall refused the connection" in one session.
 */
static VOID
PmOnNetEvt(_Inout_ PPM_STATE State, _In_ ULONG SessionId, _In_ ULONG EventKind)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId != SessionId) {
            continue;
        }
        State->Sessions[i].NetEvtReceived++;
        (VOID)g_NetEvtSession;
        (VOID)EventKind;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Statistics                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS
PmGetStatistics(_Inout_ PPM_STATE State, _In_ ULONG SessionId, _Out_ PULONG64 Packets,
                _Out_ PULONG64 Bytes, _Out_ PULONG Dropped)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        PPM_SESSION session = &State->Sessions[i];

        if (session->SessionId != SessionId) {
            continue;
        }
        *Packets = session->PacketsSeen;
        *Bytes = session->BytesSeen;
        *Dropped = session->PacketsDropped;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
PmStopSession(_Inout_ PPM_STATE State, _In_ ULONG SessionId)
{
    ULONG i;

    for (i = 0; i < State->SessionCount; i++) {
        if (State->Sessions[i].SessionId != SessionId || !State->Sessions[i].Active) {
            continue;
        }
        State->Sessions[i].Active = FALSE;
        if (State->Sessions[i].Mode == PmModeCounter && State->CounterSessions > 0) {
            State->CounterSessions--;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG sessionId = 0;
    ULONG64 packets = 0;
    ULONG64 bytes = 0;
    ULONG dropped = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pm, sizeof(g_Pm));
    KeInitializeSpinLock(&g_Pm.Lock);
    ExInitializeRundownProtection(&g_Pm.Rundown);
    g_Pm.MaxCounterSessions = 4;
    g_Pm.NdisAttached = TRUE;           /* GAP: the NDIS LWF */
    g_Pm.WfpRegistered = TRUE;          /* GAP: the WFP callout */
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pm.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* A capture session on port 443, one packet copied, and a counter session that sees two. */
    (VOID)PmStartSession(&g_Pm, PmModeCapture, 443, FALSE, &sessionId);
    (VOID)PmOnPacket(&g_Pm, sessionId, 443, 512);
    (VOID)PmOnNetEvt(&g_Pm, sessionId, 1 /* a drop */);
    (VOID)PmGetStatistics(&g_Pm, sessionId, &packets, &bytes, &dropped);
    PmStopSession(&g_Pm, sessionId);

    (VOID)PmStartSession(&g_Pm, PmModeCounter, 0, TRUE, &sessionId);   /* legacy: catch everything */
    (VOID)PmOnPacket(&g_Pm, sessionId, 80, 128);
    (VOID)PmOnPacket(&g_Pm, sessionId, 53, 64);
    PmStopSession(&g_Pm, sessionId);

    /* The NDIS filter registration, the WFP callouts and the ETL writer are GAPs: ndis.h, fwpsk.h and the WPP macros are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PmPassThrough;
    return STATUS_SUCCESS;
}