/*
 * vpci.c — Clean-room C reimplementation of Microsoft's vpci.sys
 *            ("Virtual PCI Bus")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual PCI Bus"; imports come from ntoskrnl, HAL,
 *    winhv.sys, vmbkmcl.sys, WDFLDR and WppRecorder.
 * 2. Mechanism, and the string table here is unusually explicit:
 *      \Interrupt Management\MessageSignaledInterruptProperties\Range
 *      \Interrupt Management\Affinity Policy
 *          - the standard per-device registry keys that tell PnP which MSI
 *            messages a device supports and which CPUs they may be bound to. A
 *            virtual PCI bus has to ALLOCATE MSIs for the synthetic devices it
 *            exposes, so it writes these keys.
 *      \Callback\PowerState
 *          - a power-state callback object, used to subscribe to system power
 *            transitions instead of handling every power IRP.
 *      \DosDevices\Global\VPCIVSC
 *          - the link lives in the Global namespace, i.e. visible from every
 *            session, and it is the same VPCIVSC name netvsc uses as its device
 *            name.
 *      winhv.sys   - hypervisor primitives.
 *      vmbkmcl.sys - the VMBus channel to the host.
 * 3. Skeleton-level. The .text size could not be read with objdump on this image
 *    (section table read failed); that is recorded as a tooling limitation, not
 *    estimated.
 *
 * Documented gaps (marked inline):
 *  - The virtual PCI configuration-space path (ECAM or MMIO mapping).
 *  - The MSI range allocation algorithm.
 *  - How it ties into the VMBus offer protocol.
 *  - The .text size.
 *  - What the e5b3b5ac-... interface GUID is for.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* winhv / vmbkmcl entry points: channel objects stay opaque. */
typedef PVOID VP_CHANNEL;

NTKERNELAPI NTSTATUS NTAPI VmbChannelAllocate(_In_ ULONG Flags, _Out_ VP_CHANNEL *Channel);
NTKERNELAPI NTSTATUS NTAPI VmbChannelEnable(_In_ VP_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelDisable(_In_ VP_CHANNEL Channel);
NTKERNELAPI VOID NTAPI VmbChannelCleanup(_In_ VP_CHANNEL Channel);

#define VP_POOL_TAG 0x63697056u   /* 'Vpic' */
#define VP_MAX_VDEVICES 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\VPCIVSC";
static const WCHAR g_GlobalLink[] = L"\\DosDevices\\Global\\VPCIVSC";
static const WCHAR g_MsiRangeKey[] =
    L"Interrupt Management\\MessageSignaledInterruptProperties";
static const WCHAR g_MsiRangeValue[] = L"Range";
static const WCHAR g_AffinityKey[] = L"Interrupt Management\\Affinity Policy";
static const WCHAR g_PowerCallbackName[] = L"\\Callback\\PowerState";
static const WCHAR g_VpciInterfaceGuid[] = L"{e5b3b5ac-9725-4f78-963f-03dfb1d828c7}";

typedef struct _VP_DEVICE_ENTRY {
    ULONG   BusNumber;
    ULONG   DeviceNumber;
    ULONG   FunctionNumber;
    ULONG   MsiFirst;
    ULONG   MsiCount;
    BOOLEAN Present;
} VP_DEVICE_ENTRY, *PVP_DEVICE_ENTRY;

typedef struct _VP_BUS {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    VP_CHANNEL      Channel;
    PVOID           PowerCallback;      /* \Callback\PowerState */
    KSPIN_LOCK      DeviceLock;
    VP_DEVICE_ENTRY Devices[VP_MAX_VDEVICES];
    ULONG           DeviceCount;
    ULONG           NextMsi;
} VP_BUS, *PVP_BUS;

static VP_BUS g_Vp;

/* ------------------------------------------------------------------ */
/* MSI allocation                                                     */
/* ------------------------------------------------------------------ */

/*
 * A virtual device needs MSI messages, and PnP is told about them through the
 * standard Interrupt Management keys. Allocating them is this driver's job
 * because no real PCI configuration space exists to do it.
 * GAP: the range algorithm and how the host-side vectors are coordinated.
 */
static NTSTATUS
VpAssignMsi(_Inout_ PVP_BUS Bus, _Inout_ PVP_DEVICE_ENTRY Entry, _In_ ULONG Count)
{
    KIRQL irql;

    if (Count == 0) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&Bus->DeviceLock, &irql);
    if (Bus->NextMsi + Count > 0x800) {          /* GAP: the real vector space */
        KeReleaseSpinLock(&Bus->DeviceLock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Entry->MsiFirst = Bus->NextMsi;
    Entry->MsiCount = Count;
    Bus->NextMsi += Count;
    KeReleaseSpinLock(&Bus->DeviceLock, irql);

    return STATUS_SUCCESS;
}

/* Write the two Interrupt Management keys for one device.
 * GAP: the actual ZwSetValueKey calls land under the device's own key. */
static VOID
VpPublishInterruptManagement(_In_ PVP_DEVICE_ENTRY Entry)
{
    if (Entry == NULL) {
        return;
    }
    (VOID)g_MsiRangeKey;
    (VOID)g_MsiRangeValue;
    (VOID)g_AffinityKey;
}

/* ------------------------------------------------------------------ */
/* Virtual device enumeration                                         */
/* ------------------------------------------------------------------ */

/*
 * GAP: the synthetic devices arrive over the VMBus offer protocol, and their
 * configuration space is exposed through a path that is not recovered.
 */
static NTSTATUS
VpAddVirtualDevice(_Inout_ PVP_BUS Bus, _In_ ULONG Device, _In_ ULONG Function,
                   _Out_ PVP_DEVICE_ENTRY *Out)
{
    KIRQL irql;
    PVP_DEVICE_ENTRY entry;

    KeAcquireSpinLock(&Bus->DeviceLock, &irql);
    if (Bus->DeviceCount >= VP_MAX_VDEVICES) {
        KeReleaseSpinLock(&Bus->DeviceLock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &Bus->Devices[Bus->DeviceCount++];
    entry->BusNumber = 0;
    entry->DeviceNumber = Device;
    entry->FunctionNumber = Function;
    entry->Present = TRUE;
    KeReleaseSpinLock(&Bus->DeviceLock, irql);

    (VOID)VpAssignMsi(Bus, entry, 1);
    VpPublishInterruptManagement(entry);

    *Out = entry;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power state callback                                               */
/* ------------------------------------------------------------------ */

/*
 * Rather than handling every power IRP, the driver subscribes to the system
 * power-state callback object.
 * GAP: the callback body.
 */
static VOID
VpPowerStateCallback(_In_ PVOID CallbackContext, _In_opt_ PVOID Argument1,
                     _In_opt_ PVOID Argument2)
{
    PVP_BUS bus = (PVP_BUS)CallbackContext;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (bus == NULL) {
        return;
    }
    /* GAP: save/restore virtual device state across sleep. */
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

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
    UNICODE_STRING link;
    PVP_DEVICE_ENTRY entry = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vp, sizeof(g_Vp));
    KeInitializeSpinLock(&g_Vp.DeviceLock);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_GlobalLink);

    status = IoCreateDevice(DriverObject, sizeof(VP_BUS), &name,
                            FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN,
                            TRUE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vp.Self = deviceObject;

    /* The Global namespace link is what makes the control device visible from
     * every session. */
    (VOID)IoCreateSymbolicLink(&link, &name);

    status = VmbChannelAllocate(0, &g_Vp.Channel);
    if (NT_SUCCESS(status)) {
        (VOID)VmbChannelEnable(g_Vp.Channel);
    } else {
        g_Vp.Channel = NULL;
    }

    (VOID)VpAddVirtualDevice(&g_Vp, 0, 0, &entry);

    /* GAP: ExCreateCallback on \Callback\PowerState. */
    (VOID)g_PowerCallbackName;
    (VOID)g_VpciInterfaceGuid;

    (VOID)&VpPowerStateCallback;
    (VOID)&VpPublishInterruptManagement;
    (VOID)VmbChannelDisable;
    (VOID)VmbChannelCleanup;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VpPassThrough;
    return STATUS_SUCCESS;
}