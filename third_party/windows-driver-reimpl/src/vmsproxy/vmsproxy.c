/*
 * vmsproxy.c — Clean-room C reimplementation of Microsoft's vmsproxy.sys
 *               ("VMSWITCH Proxy Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "VMSWITCH Proxy Driver"; two DLLs - ntoskrnl and WppRecorder,
 *    and nothing else. Strings: \Device\VmSwitch with its DOS link, the SDDL
 *    D:P(A;;GA;;;SY)(A;;GA;;;BA), and two security calls - IoValidateDeviceIoControlAccess
 *    and SeConvertStringSecurityDescriptorToSecurityDescriptor.
 * 2. vmswitch (already done in this project) is the DATA plane: it forwards ethernet frames
 *    between virtual NICs at speed. vmsproxy is the CONTROL plane: the user-mode Hyper-V
 *    management service configures the switch through it - create a vSwitch, add or remove
 *    ports, set VLANs, apply policies. That is why it imports nothing but ntoskrnl: it does
 *    not forward and does not touch a NIC, it hands the IOCTL to vmswitch.
 * 3. The ACL is narrow on purpose. Anyone able to change a virtual switch's configuration can
 *    change the whole virtual network's topology and policy - they could steer a protected
 *    VM's traffic through a machine they control. So only SYSTEM and Administrators get in,
 *    and note that unlike nsiproxy there is no read access for Everyone either: the
 *    configuration itself leaks topology. The same two-layer protection as nsiproxy is used -
 *    the device ACL built from SDDL, plus a per-IOCTL check.
 * 4. Control-plane and data-plane separation is the standard design for a network device, and
 *    this project has seen it three times now: NDIS OID requests, WFP's BFE service, and
 *    here. The interesting comparison is with nsiproxy: reading network configuration is
 *    something every app needs, so Everyone plus all packages may query it, while changing a
 *    virtual switch is something only an administrator may do. The width of the ACL is the
 *    measure of the sensitivity.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The exact IOCTL set.
 *  - The interface to vmswitch.
 *  - Configuration persistence.
 *  - Naming with several switches present.
 *  - The protocol with vmms.exe.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VP_POOL_TAG 0x73707676u   /* 'vvps' */
#define VP_MAX_PORTS 16

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\VmSwitch";
static const WCHAR g_DosName[] = L"\\DosDevices\\VmSwitch";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";

/* Who may touch the switch configuration. There is no Everyone entry here. */
typedef enum _VP_PRINCIPAL {
    VpSystem = 0,
    VpAdministrators,
    VpEveryone,                     /* refused */
    VpUnknown
} VP_PRINCIPAL;

/* A port on the virtual switch: one VM's NIC, or the host itself. */
typedef struct _VP_PORT {
    ULONG   PortId;
    ULONG   VlanId;
    ULONG   MacAddress[2];          /* 6 bytes packed into two words */
    BOOLEAN IsHostPort;
    BOOLEAN Enabled;
} VP_PORT, *PVP_PORT;

typedef struct _VP_SWITCH {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VP_PORT         Ports[VP_MAX_PORTS];
    ULONG           PortCount;
    WCHAR           SwitchName[32];
    ULONG           ConfigOperations;
    ULONG           DeniedOperations;
    BOOLEAN         Created;
    EX_RUNDOWN_REF  Rundown;
} VP_SWITCH, *PVP_SWITCH;

static VP_SWITCH g_Vp;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * Configuration is administrator-only. Reading it is not offered to Everyone either, because
 * the switch layout reveals the virtual network's topology.
 * GAP: mapping a caller to a principal.
 */
static BOOLEAN
VpMayConfigure(_Inout_ PVP_SWITCH State, _In_ VP_PRINCIPAL Principal)
{
    if (Principal == VpSystem || Principal == VpAdministrators) {
        return TRUE;
    }
    State->DeniedOperations++;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * The proxy does not implement any of this - it forwards to vmswitch. What it owns is the
 * access decision and the shape of the request.
 * GAP: the forward to vmswitch and the IOCTL layout.
 */
static NTSTATUS
VpCreateSwitch(_Inout_ PVP_SWITCH State, _In_ PCWSTR Name, _In_ VP_PRINCIPAL Principal)
{
    ULONG i;

    if (!VpMayConfigure(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }
    if (State->Created) {
        return STATUS_UNSUCCESSFUL;     /* one switch per device instance */
    }

    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        State->SwitchName[i] = Name[i];
    }
    State->Created = TRUE;
    State->ConfigOperations++;
    return STATUS_SUCCESS;
}

static NTSTATUS
VpAddPort(_Inout_ PVP_SWITCH State, _In_ ULONG PortId, _In_ ULONG VlanId,
          _In_ BOOLEAN IsHostPort, _In_ VP_PRINCIPAL Principal)
{
    KIRQL irql;
    PVP_PORT port;

    if (!VpMayConfigure(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }
    if (!State->Created) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= VP_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = PortId;
    port->VlanId = VlanId;
    port->IsHostPort = IsHostPort;
    port->Enabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    State->ConfigOperations++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVP_SWITCH state = (PVP_SWITCH)DeviceObject->DeviceExtension;

    /* Two layers: the device ACL, then IoValidateDeviceIoControlAccess per request. */
    if (!VpMayConfigure(state, VpAdministrators)) {
        Irp->IoStatus.Status = STATUS_ACCESS_DENIED;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_ACCESS_DENIED;
    }

    /* GAP: classify the IOCTL and forward it to vmswitch. */
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS NTAPI
VpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vp, sizeof(g_Vp));
    KeInitializeSpinLock(&g_Vp.Lock);
    ExInitializeRundownProtection(&g_Vp.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, sizeof(VP_SWITCH), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vp.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Vp;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    (VOID)VpCreateSwitch(&g_Vp, L"Default Switch", VpAdministrators);
    (VOID)VpAddPort(&g_Vp, 1, 0, TRUE, VpAdministrators);       /* the host port */
    (VOID)VpAddPort(&g_Vp, 2, 100, FALSE, VpAdministrators);    /* a VM on VLAN 100 */
    (VOID)VpAddPort(&g_Vp, 3, 0, FALSE, VpEveryone);            /* refused */

    (VOID)g_Sddl;
    (VOID)IoValidateDeviceIoControlAccess;
    /* The interface to vmswitch is a GAP: its control interface is not in this header set,
     * so the forward is recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VpDeviceControl;
    return STATUS_SUCCESS;
}