/*
 * vmswitch.c — Clean-room C reimplementation of Microsoft's vmswitch.sys
 *               (FileDescription "Microsoft", 2523 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription is just "Microsoft" - no product name - and the image is 2523 KB,
 *    one of the largest in this workorder. EIGHT imported DLLs, the most in this project:
 *    ntoskrnl, NDIS, WppRecorder, winhvr, vmbkmclr, HAL, cng and NETIO.
 * 2. Those imports fix its place. NDIS and NETIO make it an NDIS protocol/miniport that moves
 *    ethernet frames between virtual NICs and can hook WFP. winhvr puts it in direct touch with
 *    the hypervisor, and vmbkmclr gives it the VMBus client path to the host. cng adds
 *    cryptography. So it is not an ordinary NDIS driver: it is a kernel network device AND a
 *    hypervisor agent in one image.
 * 3. "OID HOST VNIC" is the string that states the central problem of a virtual switch: the
 *    HOST is itself a port on the switch. Without that, the host could not talk to its own
 *    virtual machines. OID is NDIS's standard query/set mechanism, so this is a custom OID
 *    configuring the host's virtual NIC.
 * 4. The remaining strings are the object model, each object carrying an internal name and a
 *    friendly name as Windows devices do everywhere:
 *        Switch -> Port -> Nic / Vm
 *    "WORK ITEMS" and the "<====== LibIoctlFinalizeAndDeinitializeOperationEx" marker show
 *    heavy asynchronous work and a full IOCTL lifecycle - the same arrow-marker style seen in
 *    ndu.
 * 5. Why 2.5 MB: five jobs in one binary - the NDIS data path (performance-critical), the
 *    hypervisor protocol, object lifetime management, the IOCTL surface, and WFP integration.
 *    That is also exactly why Microsoft split vmsproxy (last round) off as a separate
 *    control-plane driver.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The forwarding path itself.
 *  - The protocol with winhvr.
 *  - What cng is used for.
 *  - VLAN and ACL policy.
 *  - The OID set and the custom OIDs.
 *  - The WFP hook points.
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

#define VS_POOL_TAG 0x73767776u   /* 'vvws' */
#define VS_MAX_PORTS 16
#define VS_MAX_NICS 32

/* Observed strings. */
static const WCHAR g_ValueSwitchName[] = L"SwitchName";
static const WCHAR g_ValueSwitchFriendlyName[] = L"SwitchFriendlyName";
static const WCHAR g_ValuePortName[] = L"PortName";
static const WCHAR g_ValuePortFriendlyName[] = L"PortFriendlyName";
static const WCHAR g_ValueNicFriendlyName[] = L"NicFriendlyName";
static const WCHAR g_ValueVmFriendlyName[] = L"VmFriendlyName";
static const WCHAR g_OidHostVnic[] = L"OID HOST VNIC";

/* Every object in this model has an internal name and a display name. */
typedef struct _VS_PORT {
    ULONG   PortId;
    ULONG   VlanId;
    WCHAR   PortName[32];
    WCHAR   PortFriendlyName[64];
    BOOLEAN IsHostPort;             /* the host's own virtual NIC */
    BOOLEAN Up;
} VS_PORT, *PVS_PORT;

typedef struct _VS_NIC {
    ULONG       NicId;
    ULONG       PortId;
    WCHAR       NicFriendlyName[64];
    WCHAR       VmFriendlyName[64];
    ULONG       MacAddressHigh;
    ULONG       MacAddressLow;
    BOOLEAN     Connected;
} VS_NIC, *PVS_NIC;

typedef struct _VS_SWITCH {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WCHAR           SwitchName[32];
    WCHAR           SwitchFriendlyName[64];
    VS_PORT         Ports[VS_MAX_PORTS];
    ULONG           PortCount;
    VS_NIC          Nics[VS_MAX_NICS];
    ULONG           NicCount;
    ULONG           FramesForwarded;
    ULONG           VlanDrops;
    ULONG           Flushes;
    BOOLEAN         HostVnicConfigured;
    EX_RUNDOWN_REF  Rundown;
} VS_SWITCH, *PVS_SWITCH;

static VS_SWITCH g_Vs;

/* ------------------------------------------------------------------ */
/* Object model                                                      */
/* ------------------------------------------------------------------ */

static NTSTATUS
VsAddPort(_Inout_ PVS_SWITCH State, _In_ ULONG PortId, _In_ ULONG VlanId,
          _In_ BOOLEAN IsHostPort, _In_ PCWSTR FriendlyName)
{
    KIRQL irql;
    PVS_PORT port;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= VS_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = PortId;
    port->VlanId = VlanId;
    port->IsHostPort = IsHostPort;
    port->Up = TRUE;
    for (i = 0; i < 63 && FriendlyName[i] != L'\0'; i++) {
        port->PortFriendlyName[i] = FriendlyName[i];
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePortName;
    (VOID)g_ValuePortFriendlyName;
    return STATUS_SUCCESS;
}

static NTSTATUS
VsAttachNic(_Inout_ PVS_SWITCH State, _In_ ULONG NicId, _In_ ULONG PortId,
            _In_ PCWSTR VmName, _In_ ULONG MacHigh, _In_ ULONG MacLow)
{
    KIRQL irql;
    PVS_NIC nic;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NicCount >= VS_MAX_NICS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    nic = &State->Nics[State->NicCount++];
    RtlZeroMemory(nic, sizeof(*nic));
    nic->NicId = NicId;
    nic->PortId = PortId;
    nic->MacAddressHigh = MacHigh;
    nic->MacAddressLow = MacLow;
    nic->Connected = TRUE;
    for (i = 0; i < 63 && VmName[i] != L'\0'; i++) {
        nic->VmFriendlyName[i] = VmName[i];
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueNicFriendlyName;
    (VOID)g_ValueVmFriendlyName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Forwarding                                                        */
/* ------------------------------------------------------------------ */

/*
 * The data path: find the destination port, check the VLAN, hand the frame over. Note the
 * VLAN check happens BEFORE the forward - a frame on the wrong VLAN must never reach another
 * tenant's port, and doing the check afterwards would mean it already had.
 * GAP: the actual frame hand-off to the destination NIC and the winhvr side of it.
 */
static NTSTATUS
VsForward(_Inout_ PVS_SWITCH State, _In_ ULONG SourcePortId, _In_ ULONG DestPortId,
          _In_ ULONG FrameVlanId)
{
    PVS_PORT source = NULL;
    PVS_PORT dest = NULL;
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId == SourcePortId) {
            source = &State->Ports[i];
        }
        if (State->Ports[i].PortId == DestPortId) {
            dest = &State->Ports[i];
        }
    }
    if (source == NULL || dest == NULL || !source->Up || !dest->Up) {
        return STATUS_INVALID_PARAMETER;
    }

    /* Isolation first: the VLAN must match on both ends. */
    if (FrameVlanId != source->VlanId || FrameVlanId != dest->VlanId) {
        State->VlanDrops++;
        return STATUS_UNSUCCESSFUL;
    }

    /* GAP: hand the frame to the destination NIC. */
    State->FramesForwarded++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Host VNIC                                                         */
/* ------------------------------------------------------------------ */

/*
 * The host is a port like any other, which is what OID HOST VNIC is for. Without it a host
 * could not reach its own virtual machines.
 */
static NTSTATUS
VsConfigureHostVnic(_Inout_ PVS_SWITCH State, _In_ ULONG PortId)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        if (!State->Ports[i].IsHostPort) {
            return STATUS_INVALID_PARAMETER;    /* not the host's port */
        }
        State->HostVnicConfigured = TRUE;
        (VOID)g_OidHostVnic;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vs, sizeof(g_Vs));
    KeInitializeSpinLock(&g_Vs.Lock);
    ExInitializeRundownProtection(&g_Vs.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vs.Self = deviceObject;

    RtlCopyMemory(g_Vs.SwitchName, L"Default Switch", sizeof(L"Default Switch"));
    RtlCopyMemory(g_Vs.SwitchFriendlyName, L"Default Switch", sizeof(L"Default Switch"));

    /* The host port plus one VM on VLAN 0, then a VLAN-mismatched forward that must drop. */
    (VOID)VsAddPort(&g_Vs, 1, 0, TRUE, L"Host Port");
    (VOID)VsAddPort(&g_Vs, 2, 0, FALSE, L"VM Port");
    (VOID)VsAddPort(&g_Vs, 3, 100, FALSE, L"Isolated Port");
    (VOID)VsAttachNic(&g_Vs, 1, 2, L"TestVM", 0x00155D00, 0x000001);

    (VOID)VsConfigureHostVnic(&g_Vs, 1);
    (VOID)VsForward(&g_Vs, 1, 2, 0);        /* allowed */
    (VOID)VsForward(&g_Vs, 1, 3, 0);        /* VLAN mismatch: dropped */

    (VOID)g_ValueSwitchName;
    (VOID)g_ValueSwitchFriendlyName;
    /* The NDIS registration, the winhvr protocol and the vmbkmclr channel are GAPs: those
     * headers are not in this set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VsPassThrough;
    return STATUS_SUCCESS;
}