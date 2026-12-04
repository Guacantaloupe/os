/*
 * mausbip.c — Clean-room C reimplementation of Microsoft's mausbip.sys
 *              ("MA-USB IP Driver", 107 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MA-USB IP Driver"; four DLLs - ntoskrnl, NETIO, WppRecorder and WDFLDR. The
 *    string table holds only the version resource.
 * 2. MA-USB is Media Agnostic USB, a USB-IF standard for carrying the USB protocol over a medium that is not
 *    a USB cable. The logical protocol - tokens, endpoints, transfer types - is unchanged; only the physical
 *    transport moves to Wi-Fi, ethernet or UWB. A device connected over Wi-Fi still appears as a USB device,
 *    so enumeration, drivers and IOCTLs behave as before.
 * 3. NETIO but not NDIS places it exactly: USB transfers are encapsulated in IP packets, so it needs the
 *    kernel networking facilities, but it drives no adapter - the same judgement afunix and ndiscap's
 *    siblings allow: NETIO means USE the network, NDIS means DRIVE a network card.
 * 4. It is not usbip, already done here. usbip comes from the Linux community's USB/IP project with its own
 *    protocol; this follows the USB-IF standard. They solve one problem with incompatible wire formats, and
 *    Windows supports both - which says the demand for remote USB is strong enough to justify two standards.
 * 5. The empty string table has a different cause from the ones catalogued so far: not "no function", not "in
 *    ACPI", not "the peer decides", but "the standard is complete enough that nothing is configurable".
 * 6. The deep difficulty is worth recording. USB isochronous transfer assumes a 125 microsecond microframe
 *    cadence, guaranteed bandwidth and NO retransmission, because late data is worthless for audio or video.
 *    Wi-Fi and ethernet give tens of milliseconds of jittery latency, no bandwidth guarantee and loss. So
 *    MA-USB must RECONSTRUCT time - map the network timeline back onto USB microframes and discard what
 *    arrives too late rather than retransmitting it. This is the clearest case in the project of a protocol's
 *    semantics having to be reinterpreted when the medium changes.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MA-USB packet format.
 *  - The clock synchronisation mechanism.
 *  - Isochronous handling.
 *  - The interface to the host-side controller.
 *  - Retransmission and congestion behaviour.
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

#define MA_POOL_TAG 0x70697375u   /* 'usip' */
#define MA_MAX_PEERS 4
#define MA_USB_MICROFRAME_US 125     /* the cadence USB promises */
#define MA_LATE_THRESHOLD_US 1000    /* beyond this a pending transfer is worse than useless */

/* USB transfer types: what the network has to preserve differs for each. */
typedef enum _MA_TRANSFER_TYPE {
    MaControl = 0,                  /* reliable, ordered, small */
    MaBulk,                         /* reliable, ordered, throughput matters */
    MaInterrupt,                    /* reliable, bounded latency */
    MaIsochronous                   /* UNRELIABLE BY DESIGN: late data is dropped */
} MA_TRANSFER_TYPE;

/* One remote USB peer reachable over IP. */
typedef struct _MA_PEER {
    ULONG       PeerId;
    ULONG       RemoteIp;
    USHORT      RemotePort;
    ULONG64     ClockOffsetUs;      /* remote microframe clock minus local */
    ULONG       Transactions;
    ULONG       DroppedLate;        /* isochronous data that missed its slot */
    ULONG       Retransmits;
    BOOLEAN     Synchronised;
    BOOLEAN     Connected;
} MA_PEER, *PMA_PEER;

typedef struct _MA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    MA_PEER         Peers[MA_MAX_PEERS];
    ULONG           PeerCount;
    ULONG64         LocalClockUs;
    ULONG           SyncRounds;
    ULONG           Timeouts;
    BOOLEAN         NetioReady;
    EX_RUNDOWN_REF  Rundown;
} MA_STATE, *PMA_STATE;

static MA_STATE g_Ma;

/* ------------------------------------------------------------------ */
/* Peers                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
MaAddPeer(_Inout_ PMA_STATE State, _In_ ULONG RemoteIp, _In_ USHORT RemotePort,
          _Out_ PULONG PeerId)
{
    KIRQL irql;
    PMA_PEER peer;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PeerCount >= MA_MAX_PEERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    peer = &State->Peers[State->PeerCount++];
    RtlZeroMemory(peer, sizeof(*peer));
    peer->PeerId = State->PeerCount;
    peer->RemoteIp = RemoteIp;
    peer->RemotePort = RemotePort;
    peer->Connected = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *PeerId = peer->PeerId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Clock reconstruction                                              */
/* ------------------------------------------------------------------ */

/*
 * USB promises a frame every 125 microseconds; a network gives no such thing. Before any transfer can be
 * scheduled the two timelines have to be related, and the offset has to be re-estimated because clocks drift
 * in opposite directions across two machines.
 * GAP: the timing exchange and the drift filter.
 */
static NTSTATUS
MaSynchronise(_Inout_ PMA_STATE State, _In_ ULONG PeerId, _In_ ULONG64 MeasuredOffsetUs)
{
    ULONG i;

    for (i = 0; i < State->PeerCount; i++) {
        if (State->Peers[i].PeerId != PeerId) {
            continue;
        }
        State->Peers[i].ClockOffsetUs = MeasuredOffsetUs;
        State->Peers[i].Synchronised = TRUE;
        State->SyncRounds++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Transfer                                                          */
/* ------------------------------------------------------------------ */

/*
 * The interesting branch is isochronous. For bulk and control, a late packet is retransmitted because the data
 * is still wanted. For isochronous it is DROPPED, because a late audio frame has already been heard as a gap -
 * retransmitting it would consume bandwidth to deliver something that can no longer be played in time. That
 * asymmetry is the whole difficulty of moving USB onto a lossy, jittery medium.
 * GAP: the MA-USB packet format and the NETIO submission path.
 */
static NTSTATUS
MaTransfer(_Inout_ PMA_STATE State, _In_ ULONG PeerId, _In_ MA_TRANSFER_TYPE Type,
           _In_ ULONG LatencyUs)
{
    PMA_PEER peer = NULL;
    ULONG i;

    for (i = 0; i < State->PeerCount; i++) {
        if (State->Peers[i].PeerId == PeerId && State->Peers[i].Connected) {
            peer = &State->Peers[i];
            break;
        }
    }
    if (peer == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!peer->Synchronised) {
        State->Timeouts++;
        return STATUS_IO_TIMEOUT;       /* no time base, no schedule */
    }

    peer->Transactions++;
    State->LocalClockUs += MA_USB_MICROFRAME_US;

    if (LatencyUs > MA_LATE_THRESHOLD_US) {
        if (Type == MaIsochronous) {
            /* Late isochronous data is worthless: drop it and keep the timeline. */
            peer->DroppedLate++;
            return STATUS_UNSUCCESSFUL;
        }
        /* Everything else can still be useful, so it is retried. */
        peer->Retransmits++;
        return STATUS_IO_TIMEOUT;
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG peerId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ma, sizeof(g_Ma));
    KeInitializeSpinLock(&g_Ma.Lock);
    ExInitializeRundownProtection(&g_Ma.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000022u /* USB */,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ma.Self = deviceObject;
    g_Ma.NetioReady = TRUE;             /* GAP: the NETIO client registration */

    /* A Wi-Fi peer, synchronised, then a timely transfer and a late isochronous one. */
    (VOID)MaAddPeer(&g_Ma, 0xC0A80102, 3240, &peerId);
    (VOID)MaSynchronise(&g_Ma, peerId, 1500);
    (VOID)MaTransfer(&g_Ma, peerId, MaBulk, 200);
    (VOID)MaTransfer(&g_Ma, peerId, MaIsochronous, 5000);   /* dropped: too late to play */

    /* The KMDF registration and the NETIO interface are GAPs: wdf.h and the MA-USB headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MaPassThrough;
    return STATUS_SUCCESS;
}