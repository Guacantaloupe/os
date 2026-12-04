/*
 * rfcomm.c — Clean-room C reimplementation of Microsoft's RFCOMM.sys
 *             ("Bluetooth RFCOMM Driver", 248 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Bluetooth RFCOMM Driver"; three DLLs - ntoskrnl, TDI.SYS and WppRecorder. The TDI import is the clue, and the string
 *    table points the same way with Winsock\Parameters plus three firewall switches.
 * 2. RFCOMM is Bluetooth's adaptation of TS 07.10, the GSM standard for multiplexing several channels over one physical serial line - so at heart
 *    it is "one link, many virtual serial ports", and it carries HFP's AT commands, SPP and OBEX.
 * 3. TDI means this driver does not expose a serial port but a TRANSPORT: Bluetooth RFCOMM is reached through Winsock, which is why
 *    Winsock\Parameters appears. That makes it the odd one out among the Bluetooth translators - bthpan makes a NIC, BthHFEnum makes audio and HID,
 *    bthmodem makes a COM port, while this one makes a socket. Analogy in the protocol layer does not imply analogy in the interface layer.
 * 4. The three firewall switches reveal the security model. Every RFCOMM service sits on a channel number, one to thirty, and any nearby device
 *    may try to connect to any of them - so by default unused channels are closed and opened only when a service asks. DisableFirewall is the
 *    dangerous global override, and DisableRestrictedAccess is worse still: it drops the requirement that the peer be paired.
 * 5. Multiplexing now appears at six layers in this project: RFCOMM putting thirty channels on one link, L2CAP putting several channels on one ACL
 *    link, profiles on one physical link, VMBus subchannels on one bus, endpoints on a USB bus, functions on a PCIe link. All the same idea -
 *    amortising an expensive resource. What is particular to RFCOMM is that its channel numbers IDENTIFY SERVICES, so "connect to the Bluetooth
 *    serial port" really means "connect to a channel".
 * 6. The cost of the design is worth recording: TS 07.10 assumes a reliable, ordered, lossless wire, and Bluetooth is a radio link that loses
 *    packets under interference, so reliability has to come from L2CAP's acknowledgement mode beneath. That is why Bluetooth SPP throughput sits
 *    well below the theoretical figure - a protocol designed for A used on B, the same shape as 9P on WSL and HTTP as a file system.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - TS 07.10 frame format.
 *  - Channel management.
 *  - The bthport interface.
 *  - The firewall implementation.
 *  - Socket semantic mapping.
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

#define RC_POOL_TAG 0x636d6672u   /* 'rfmc' */
#define RC_MAX_CHANNELS 30         /* the RFCOMM channel range */
#define RC_MAX_LINKS 4

/* Observed strings. */
static const WCHAR g_ValueOpenFirewall[] = L"OpenFirewall";
static const WCHAR g_ValueCloseFirewall[] = L"CloseFirewall";
static const WCHAR g_ValueDisableFirewall[] = L"DisableFirewall";
static const WCHAR g_ValueDisableRestricted[] = L"DisableRestrictedAccess";
static const WCHAR g_ValueTransports[] = L"Transports";
static const WCHAR g_WinsockKey[] = L"Winsock\\Parameters";
static const WCHAR g_SystemRoot[] = L"\\SystemRoot";

/* What a channel is reserved for; the number identifies the service, not a port. */
typedef enum _RC_SERVICE {
    RcServiceSpp = 0,               /* serial port profile: raw byte stream */
    RcServiceHfp,                   /* the AT command channel */
    RcServiceObex,                  /* object exchange: file transfer */
    RcServiceDun                    /* dial-up networking */
} RC_SERVICE;

typedef struct _RC_CHANNEL {
    ULONG       Channel;            /* 1 to 30 */
    RC_SERVICE  Service;
    ULONG64     LinkId;
    ULONG       BytesIn;
    ULONG       BytesOut;
    ULONG       Connections;
    BOOLEAN     Open;               /* firewall state for this channel */
    BOOLEAN     Server;
} RC_CHANNEL, *PRC_CHANNEL;

typedef struct _RC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    RC_CHANNEL      Channels[RC_MAX_CHANNELS];
    ULONG           ChannelCount;
    ULONG           Links;
    ULONG           FirewallRefusals;
    ULONG           RestrictedRefusals;
    ULONG           UnpairedConnections;    /* only possible when restricted access is off */
    BOOLEAN         FirewallDisabled;
    BOOLEAN         RestrictedAccess;
    EX_RUNDOWN_REF  Rundown;
} RC_STATE, *PRC_STATE;

static RC_STATE g_Rc;

/* ------------------------------------------------------------------ */
/* Channels                                                          */
/* ------------------------------------------------------------------ */

/*
 * A channel is a service, so opening one is a security decision: until a service asks, the channel stays closed and a remote attempt to connect is
 * refused and counted. This is the whole reason the driver carries firewall switches at all.
 * GAP: the L2CAP channel establishment beneath.
 */
static NTSTATUS
RcRegisterChannel(_Inout_ PRC_STATE State, _In_ ULONG Channel, _In_ RC_SERVICE Service,
                  _Out_ PULONG ChannelIndex)
{
    KIRQL irql;
    PRC_CHANNEL entry;
    ULONG i;

    if (Channel == 0 || Channel > RC_MAX_CHANNELS || Service > RcServiceDun) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    for (i = 0; i < State->ChannelCount; i++) {
        if (State->Channels[i].Channel == Channel) {
            /* The same channel cannot carry two services. */
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    if (State->ChannelCount >= RC_MAX_CHANNELS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Channels[State->ChannelCount];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->Channel = Channel;
    entry->Service = Service;
    entry->Open = TRUE;             /* registered by a service, so the firewall opens */
    entry->Server = TRUE;
    *ChannelIndex = State->ChannelCount;
    State->ChannelCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueOpenFirewall;
    return STATUS_SUCCESS;
}

static NTSTATUS
RcConnect(_Inout_ PRC_STATE State, _In_ ULONG Channel, _In_ BOOLEAN PeerPaired,
          _Out_ PULONG ChannelIndex)
{
    ULONG i;

    for (i = 0; i < State->ChannelCount; i++) {
        PRC_CHANNEL entry = &State->Channels[i];

        if (entry->Channel != Channel) {
            continue;
        }
        if (!entry->Open && !State->FirewallDisabled) {
            State->FirewallRefusals++;
            return STATUS_ACCESS_DENIED;        /* nothing listening: the firewall is the default */
        }
        if (State->RestrictedAccess && !PeerPaired) {
            State->RestrictedRefusals++;
            return STATUS_ACCESS_DENIED;        /* only paired devices may connect */
        }
        if (!PeerPaired) {
            /* Only reachable with restricted access turned off - which is why that switch is dangerous. */
            State->UnpairedConnections++;
            (VOID)g_ValueDisableRestricted;
        }
        entry->Connections++;
        *ChannelIndex = i;
        return STATUS_SUCCESS;
    }

    /* An unknown channel is refused like a closed one. */
    State->FirewallRefusals++;
    return STATUS_ACCESS_DENIED;
}

static VOID
RcCloseChannel(_Inout_ PRC_STATE State, _In_ ULONG Channel)
{
    ULONG i;

    for (i = 0; i < State->ChannelCount; i++) {
        if (State->Channels[i].Channel != Channel) {
            continue;
        }
        State->Channels[i].Open = FALSE;
        (VOID)g_ValueCloseFirewall;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Data                                                              */
/* ------------------------------------------------------------------ */

/*
 * A byte stream over a multiplexed channel. The reliability of this stream is not RFCOMM's - it comes from L2CAP's acknowledgement mode beneath,
 * because TS 07.10 was written for a wire that does not lose packets.
 */
static NTSTATUS
RcSend(_Inout_ PRC_STATE State, _In_ ULONG ChannelIndex, _In_ ULONG Length)
{
    if (ChannelIndex >= State->ChannelCount || Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->Channels[ChannelIndex].Open && !State->FirewallDisabled) {
        State->FirewallRefusals++;
        return STATUS_ACCESS_DENIED;
    }
    State->Channels[ChannelIndex].BytesOut += Length;
    return STATUS_SUCCESS;
}

static NTSTATUS
RcReceive(_Inout_ PRC_STATE State, _In_ ULONG ChannelIndex, _In_ ULONG Length)
{
    if (ChannelIndex >= State->ChannelCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Channels[ChannelIndex].BytesIn += Length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Link                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
RcAddLink(_Inout_ PRC_STATE State, _In_ ULONG64 RemoteAddress, _Out_ PULONG64 LinkId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->Links >= RC_MAX_LINKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Links++;
    *LinkId = RemoteAddress;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueTransports;
    (VOID)g_WinsockKey;
    (VOID)g_SystemRoot;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
RcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG channelIndex = 0;
    ULONG64 linkId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Rc, sizeof(g_Rc));
    KeInitializeSpinLock(&g_Rc.Lock);
    ExInitializeRundownProtection(&g_Rc.Rundown);
    g_Rc.RestrictedAccess = TRUE;       /* paired devices only, by default */
    g_Rc.FirewallDisabled = FALSE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NAMED_PIPE,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Rc.Self = deviceObject;

    /* A link, the SPP service on channel 1, a paired peer connects, an unpaired one is refused, then the channel closes. */
    (VOID)RcAddLink(&g_Rc, 0x001122334455ULL, &linkId);
    (VOID)RcRegisterChannel(&g_Rc, 1, RcServiceSpp, &channelIndex);
    (VOID)RcConnect(&g_Rc, 1, TRUE, &channelIndex);
    (VOID)RcSend(&g_Rc, channelIndex, 64);
    (VOID)RcReceive(&g_Rc, channelIndex, 64);
    (VOID)RcConnect(&g_Rc, 1, FALSE, &channelIndex);    /* refused: not paired */
    RcCloseChannel(&g_Rc, 1);
    (VOID)RcConnect(&g_Rc, 1, TRUE, &channelIndex);     /* refused: channel closed */

    (VOID)g_ValueDisableFirewall;

    /* The TS 07.10 frames, the L2CAP channels, the TDI socket interface and the firewall policy are GAPs: the Bluetooth and TDI headers are not in
     * this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = RcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = RcPassThrough;
    return STATUS_SUCCESS;
}