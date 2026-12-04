/*
 * l1vhlwf.c — Clean-room C reimplementation of Microsoft's l1vhlwf.sys
 *               ("Nested Network Virtualization", 151 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Nested Network Virtualization"; five DLLs - ntoskrnl, HAL, NDIS, NETIO and WDFLDR. The string
 *    table also carries an INTERNAL image name, nnvdrv.sys, which differs from the file name - the second time in this project
 *    that internal and external names disagree, after HwNClx0101 mapping to mshwnclx.
 * 2. l1vhlwf spells out L1 Virtual Hardware LightWeight Filter: L1 is the hypervisor inside a guest when virtualisation is
 *    nested, L0 being the physical machine's hypervisor, and a lightweight filter is an NDIS construct. nnvdrv.sys, Nested
 *    Network Virtualization Driver, says the same thing more plainly.
 * 3. #VPCI(....) is virtual PCI. In nested virtualisation the L1 hypervisor must SEE a network adapter whose PCI configuration
 *    space L0 emulates, which is also why HAL is imported. It is a neat contrast with pcip (round 276): that driver PROTECTS
 *    configuration space, this one SUPPLIES it. One defends, one provisions.
 * 4. IgnorePartitionPrivileges is the security-sensitive switch here. A partition is a virtual machine, and the check being
 *    bypassed is what stops L1 from controlling hardware it does not own - so the default must be to check, and the override
 *    exists for scenarios like testing. It is the twelfth override in this project and by far the most dangerous: in the wrong
 *    hands, ignoring partition privileges assists virtual machine escape.
 * 5. The ETW channel names the architecture: Hyper-V Hierarchical NIC Switch. Switches are layered - L0's, then L1's, then
 *    further - so this project now has the virtual switch at two levels, vmswitch (round 199) at L0 and this at L1.
 * 6. The deep point is that nesting turns the trust boundary into three layers: L0 may do anything, L1 may operate only the
 *    virtual hardware L0 gave it, and L2 only what L1 gave it. L1 must never reach physical hardware, or its guest could bypass
 *    it entirely - which is why IgnorePartitionPrivileges can only ever be set by L0's administrator. Layered trust now appears
 *    three times in this project: VTLs in WindowsTrustedRT are a CPU privilege boundary, VBS a security world, and this a
 *    hypervisor boundary.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full NVSP protocol.
 *  - Virtual PCI emulation.
 *  - The privilege check itself.
 *  - The hierarchical switch implementation.
 *  - The interface to the L0 hypervisor.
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

#define LV_POOL_TAG 0x686c7631u   /* '1vlh' */
#define LV_MAX_PARTITIONS 4

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\NestedNetworkVirtualization";
static const WCHAR g_VpciFormat[] = L"#VPCI(....)";
static const WCHAR g_ValueIgnorePrivileges[] = L"IgnorePartitionPrivileges";
static const WCHAR g_EtwChannel[] =
    L"Microsoft-Windows-Hyper-V-Hierarchical-NIC-Switch/Operational";
static const WCHAR g_InternalName[] = L"nnvdrv.sys";
static const WCHAR g_ServiceKey[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\l1vhlwf";
static const WCHAR g_IoctlMap[] = L"map_ioctl_kind";

/* A virtual NIC handed to the L1 hypervisor, whose PCI space L0 emulates. */
typedef struct _LV_VNIC {
    ULONG       PartitionId;
    ULONG       VpciId;             /* the virtual PCI device identifier */
    ULONG64     MacAddress;
    ULONG64     FramesIn;
    ULONG64     FramesOut;
    BOOLEAN     Attached;
    BOOLEAN     Privileged;         /* may this partition control hardware directly? */
} LV_VNIC, *PLV_VNIC;

typedef struct _LV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LV_VNIC         Vnics[LV_MAX_PARTITIONS];
    ULONG           VnicCount;
    ULONG           NvspMessages;
    ULONG           VpciEmulations;
    ULONG           PrivilegeDenials;
    ULONG           PrivilegeOverrides;  /* how often the bypass was used */
    BOOLEAN         IgnorePrivileges;
    EX_RUNDOWN_REF  Rundown;
} LV_STATE, *PLV_STATE;

static LV_STATE g_Lv;

/* ------------------------------------------------------------------ */
/* Virtual PCI                                                       */
/* ------------------------------------------------------------------ */

/*
 * The L1 hypervisor has to see a network adapter, and what it sees is a PCI device whose configuration space L0 emulates - which
 * is exactly the opposite job from pcip, which protects configuration space rather than supplying it.
 * GAP: the config space emulation and the guest's access path.
 */
static NTSTATUS
LvCreateVnic(_Inout_ PLV_STATE State, _In_ ULONG PartitionId, _In_ ULONG64 MacAddress,
             _Out_ PULONG VpciId)
{
    KIRQL irql;
    PLV_VNIC vnic;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VnicCount >= LV_MAX_PARTITIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    vnic = &State->Vnics[State->VnicCount++];
    RtlZeroMemory(vnic, sizeof(*vnic));
    vnic->PartitionId = PartitionId;
    vnic->VpciId = State->VnicCount;
    vnic->MacAddress = MacAddress;
    vnic->Attached = TRUE;
    vnic->Privileged = FALSE;       /* no partition gets hardware control by default */
    State->VpciEmulations++;
    KeReleaseSpinLock(&State->Lock, irql);

    *VpciId = vnic->VpciId;
    (VOID)g_VpciFormat;
    (VOID)g_DeviceName;
    (VOID)g_InternalName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Privileges                                                        */
/* ------------------------------------------------------------------ */

/*
 * The boundary the whole design rests on: L1 must operate only the virtual hardware L0 gave it, never physical hardware, or its
 * guest could bypass it entirely. So the check is on by default, and IgnorePartitionPrivileges is the escape hatch that exists for
 * testing - and is the most dangerous override in this project, because in the wrong hands it assists a virtual machine escape.
 * GAP: the real privilege evaluation.
 */
static NTSTATUS
LvCheckPrivilege(_Inout_ PLV_STATE State, _In_ ULONG PartitionId, _In_ BOOLEAN WantsHardware)
{
    ULONG i;

    if (!WantsHardware) {
        return STATUS_SUCCESS;      /* virtual hardware needs no special right */
    }

    for (i = 0; i < State->VnicCount; i++) {
        if (State->Vnics[i].PartitionId != PartitionId) {
            continue;
        }
        if (State->Vnics[i].Privileged) {
            return STATUS_SUCCESS;
        }
        if (State->IgnorePrivileges) {
            /* The override: only L0's administrator may set this, never L1 itself. */
            State->PrivilegeOverrides++;
            (VOID)g_ValueIgnorePrivileges;
            return STATUS_SUCCESS;
        }
        State->PrivilegeDenials++;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* NVSP                                                              */
/* ------------------------------------------------------------------ */

/*
 * NVSP is the network virtual service protocol spoken between the levels: the L1 hypervisor asks L0 to set up or tear down a
 * virtual NIC, and every message crosses the trust boundary, so each one is a candidate for a privilege check.
 * GAP: the message set.
 */
static NTSTATUS
LvHandleNvsp(_Inout_ PLV_STATE State, _In_ ULONG PartitionId, _In_ ULONG MessageType)
{
    NTSTATUS status = LvCheckPrivilege(State, PartitionId, FALSE);

    if (status != STATUS_SUCCESS) {
        return status;
    }
    State->NvspMessages++;
    (VOID)g_EtwChannel;
    (VOID)g_ServiceKey;
    (VOID)g_IoctlMap;
    (VOID)MessageType;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Data                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
LvTransmit(_Inout_ PLV_STATE State, _In_ ULONG VpciId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VnicCount; i++) {
        PLV_VNIC vnic = &State->Vnics[i];

        if (vnic->VpciId != VpciId || !vnic->Attached) {
            continue;
        }
        vnic->FramesOut++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
LvReceive(_Inout_ PLV_STATE State, _In_ ULONG VpciId, _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < State->VnicCount; i++) {
        PLV_VNIC vnic = &State->Vnics[i];

        if (vnic->VpciId != VpciId || !vnic->Attached) {
            continue;
        }
        vnic->FramesIn++;
        (VOID)Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
LvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG vpciId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Lv, sizeof(g_Lv));
    KeInitializeSpinLock(&g_Lv.Lock);
    ExInitializeRundownProtection(&g_Lv.Rundown);
    g_Lv.IgnorePrivileges = FALSE;      /* the safe default: the boundary holds */
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Lv.Self = deviceObject;

    /* A virtual NIC for partition 1: frames flow, then a hardware request is refused. */
    (VOID)LvCreateVnic(&g_Lv, 1, 0x00155D000001ULL, &vpciId);
    (VOID)LvHandleNvsp(&g_Lv, 1, 1 /* NVSP_MSG1_TYPE_SEND_RECV_BUF */);
    (VOID)LvReceive(&g_Lv, vpciId, 1514);
    (VOID)LvTransmit(&g_Lv, vpciId, 1514);
    (VOID)LvCheckPrivilege(&g_Lv, 1, TRUE);     /* denied: no partition owns hardware */

    /* The NDIS LWF registration, the NVSP transport and the VMBus channel are GAPs: ndis.h and the NVSP headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LvPassThrough;
    return STATUS_SUCCESS;
}