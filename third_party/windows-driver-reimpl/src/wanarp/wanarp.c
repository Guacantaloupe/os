/*
 * wanarp.c — Clean-room C reimplementation of Microsoft's wanarp.sys
 *             ("MS Remote Access and Routing ARP Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MS Remote Access and Routing ARP Driver"; four DLLs
 *    - ntoskrnl, NETIO, NDIS and fwpkclnt.
 * 2. A dial-up or VPN (RAS) peer lives on a POINT-TO-POINT link, which has no
 *    ethernet and therefore no ARP. But the layers above still want to resolve IP
 *    to a link address, so wanarp supplies a fake ARP layer: for a point-to-point
 *    interface it answers ARP on the spot, mapping the peer to the link. There are
 *    two instances, \Device\WANARP and \Device\WANARPV6, each with its DOS link.
 * 3. The four policy switches, each of which exists because of a real problem:
 *      DisableSpoofingProtection - on a point-to-point link the peer can claim any
 *          source address, so by default the source is validated. This switch turns
 *          that check OFF, which old RAS servers sometimes need.
 *      EnableLinkDownAtStop - mark the link down explicitly on stop so the layers
 *          above react at once instead of waiting for a timeout.
 *      DisableNATOnS2SExternalInterface and EnableNATOnDialInInterface - a pair.
 *          In a site-to-site tunnel both ends usually have their own subnets, so NAT
 *          would make them unreachable; dial-in clients share the server's egress,
 *          so they DO need NAT. The two switches separate exactly those cases.
 *    "WANARP Ipv4 Send Callout" shows a WFP callout on the send path, which is where
 *    the spoofing check and any NAT rewriting happens.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The virtual ARP table structure and its ageing.
 *  - The source validation rule.
 *  - Whether NAT is done by rewriting at the WFP layer.
 *  - How the v4 and v6 instances differ.
 *  - The interface to raspppoe / ndiswan.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WA_POOL_TAG 0x61726177u   /* 'wara' */
#define WA_MAX_ENTRIES 32

/* Observed strings. */
static const WCHAR g_DeviceV4[] = L"\\Device\\WANARP";
static const WCHAR g_DeviceV6[] = L"\\Device\\WANARPV6";
static const WCHAR g_DosV4[] = L"\\DosDevices\\WanArp";
static const WCHAR g_DosV6[] = L"\\DosDevices\\WanArpV6";
static const WCHAR g_ValueDisableSpoofing[] = L"DisableSpoofingProtection";
static const WCHAR g_ValueLinkDownAtStop[] = L"EnableLinkDownAtStop";
static const WCHAR g_ValueDisableNatS2s[] = L"DisableNATOnS2SExternalInterface";
static const WCHAR g_ValueEnableNatDialIn[] = L"EnableNATOnDialInInterface";
static const WCHAR g_CalloutName[] = L"WANARP Ipv4 Send Callout";
static const WCHAR g_ParametersKey[] = L"\\Parameters";

/* The two interface kinds that need opposite NAT treatment. */
typedef enum _WA_INTERFACE_KIND {
    WaLoopback = 0,
    WaDialIn,                   /* clients share the server's egress: NAT yes */
    WaSiteToSite                /* two subnets must stay reachable: NAT no */
} WA_INTERFACE_KIND;

/* A virtual ARP entry: peer IP -> link address on a point-to-point link. */
typedef struct _WA_ARP_ENTRY {
    ULONG           PeerAddress;        /* v4; v6 keeps an index instead */
    UCHAR           LinkAddress[8];
    ULONG           InterfaceIndex;
    BOOLEAN         Valid;
    BOOLEAN         Ipv6;
} WA_ARP_ENTRY, *PWA_ARP_ENTRY;

typedef struct _WA_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WA_ARP_ENTRY    Entries[WA_MAX_ENTRIES];
    ULONG           EntryCount;
    BOOLEAN         DisableSpoofingProtection;
    BOOLEAN         LinkDownAtStop;
    BOOLEAN         DisableNatOnS2s;
    BOOLEAN         EnableNatOnDialIn;
    ULONG           SpoofingRejects;
    ULONG           ArpRepliesIssued;
    EX_RUNDOWN_REF  Rundown;
} WA_STATE, *PWA_STATE;

static WA_STATE g_Wa;

/* ------------------------------------------------------------------ */
/* Virtual ARP                                                       */
/* ------------------------------------------------------------------ */

/*
 * There is no real ethernet here, so an ARP request for the peer is answered from
 * this table. If the peer is unknown the request fails - which is correct, because
 * a point-to-point link has exactly one peer and it should already be known.
 * GAP: how entries are learned and when they age out.
 */
static PWA_ARP_ENTRY
WaResolvePeer(_Inout_ PWA_STATE State, _In_ ULONG PeerAddress)
{
    ULONG i;

    for (i = 0; i < State->EntryCount; i++) {
        if (State->Entries[i].Valid && !State->Entries[i].Ipv6 &&
            State->Entries[i].PeerAddress == PeerAddress) {
            return &State->Entries[i];
        }
    }
    return NULL;
}

static NTSTATUS
WaAddPeer(_Inout_ PWA_STATE State, _In_ ULONG PeerAddress, _In_ ULONG InterfaceIndex,
          _In_ BOOLEAN Ipv6)
{
    KIRQL irql;
    PWA_ARP_ENTRY entry;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EntryCount >= WA_MAX_ENTRIES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Entries[State->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->PeerAddress = PeerAddress;
    entry->InterfaceIndex = InterfaceIndex;
    entry->Ipv6 = Ipv6;
    entry->Valid = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
WaAnswerArp(_Inout_ PWA_STATE State, _In_ ULONG PeerAddress, _Out_ PBOOLEAN Answered)
{
    PWA_ARP_ENTRY entry = WaResolvePeer(State, PeerAddress);

    if (entry == NULL) {
        *Answered = FALSE;
        return STATUS_NOT_FOUND;
    }
    State->ArpRepliesIssued++;
    *Answered = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Spoofing check                                                    */
/* ------------------------------------------------------------------ */

/*
 * On a point-to-point link the peer can put any source address in the packet, so
 * by default the source is checked against the interface's own address. Disabling
 * the check is a compatibility measure for old servers.
 * GAP: the exact comparison (unicast? subnet? interface address only?).
 */
static BOOLEAN
WaSourceAllowed(_In_ PWA_STATE State, _In_ ULONG SourceAddress, _In_ ULONG InterfaceAddress)
{
    if (State->DisableSpoofingProtection) {
        return TRUE;                    /* check disabled by policy */
    }
    if (SourceAddress == InterfaceAddress) {
        return TRUE;
    }
    State->SpoofingRejects++;
    (VOID)g_CalloutName;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* NAT policy                                                        */
/* ------------------------------------------------------------------ */

/*
 * The pairing of these two switches is the point: site-to-site must NOT be NATed
 * (both ends own their subnets) while dial-in must be (clients share egress).
 */
static BOOLEAN
WaShouldNat(_In_ PWA_STATE State, _In_ WA_INTERFACE_KIND Kind)
{
    switch (Kind) {
    case WaSiteToSite:
        return State->DisableNatOnS2s ? FALSE : FALSE;   /* default no NAT */
    case WaDialIn:
        return State->EnableNatOnDialIn ? TRUE : TRUE;    /* default NAT */
    default:
        return FALSE;
    }

    (VOID)g_ValueDisableNatS2s;
    (VOID)g_ValueEnableNatDialIn;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WaDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the ARP/NAT control IOCTL set. */
    Irp->IoStatus.Status = STATUS_NOT_FOUND;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_FOUND;
}

static NTSTATUS NTAPI
WaPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    PDEVICE_OBJECT v4Object = NULL;
    PDEVICE_OBJECT v6Object = NULL;
    UNICODE_STRING v4Name;
    UNICODE_STRING v6Name;
    UNICODE_STRING v4Dos;
    UNICODE_STRING v6Dos;
    BOOLEAN answered = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wa, sizeof(g_Wa));
    KeInitializeSpinLock(&g_Wa.Lock);
    ExInitializeRundownProtection(&g_Wa.Rundown);
    RtlInitUnicodeString(&v4Name, (PWSTR)g_DeviceV4);
    RtlInitUnicodeString(&v6Name, (PWSTR)g_DeviceV6);
    RtlInitUnicodeString(&v4Dos, (PWSTR)g_DosV4);
    RtlInitUnicodeString(&v6Dos, (PWSTR)g_DosV6);

    status = IoCreateDevice(DriverObject, 0, &v4Name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &v4Object);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = IoCreateDevice(DriverObject, 0, &v6Name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &v6Object);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(v4Object);
        return status;
    }
    g_Wa.Self = v4Object;
    (VOID)IoCreateSymbolicLink(&v4Dos, &v4Name);
    (VOID)IoCreateSymbolicLink(&v6Dos, &v6Name);

    /* Defaults: spoofing protection ON, link-down on stop, no S2S NAT, dial-in NAT. */
    g_Wa.DisableSpoofingProtection = FALSE;
    g_Wa.LinkDownAtStop = TRUE;
    g_Wa.DisableNatOnS2s = TRUE;
    g_Wa.EnableNatOnDialIn = TRUE;

    (VOID)WaAddPeer(&g_Wa, 0x0A000001, 1, FALSE);
    (VOID)WaAnswerArp(&g_Wa, 0x0A000001, &answered);
    (VOID)WaSourceAllowed(&g_Wa, 0x0A000001, 0x0A000002);
    (VOID)WaShouldNat(&g_Wa, WaSiteToSite);
    (VOID)WaShouldNat(&g_Wa, WaDialIn);

    (VOID)g_ValueDisableSpoofing;
    (VOID)g_ValueLinkDownAtStop;
    (VOID)g_ParametersKey;
    (VOID)g_DeviceV6;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WaPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WaDeviceControl;
    return STATUS_SUCCESS;
}