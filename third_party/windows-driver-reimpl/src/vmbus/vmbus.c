/*
 * vmbus.c — Clean-room C reimplementation of Microsoft's vmbus.sys
 *            ("Microsoft Hyper-V Virtual Machine Bus Child Driver", 223 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Hyper-V Virtual Machine Bus Child Driver"; SIX imports - ntoskrnl, HAL, vmbkmcl, winhv,
 *    ext-ms-win-vmbus-hvsocket-l1-1-0 and WDFLDR - which makes it one of the most diversely linked drivers here.
 * 2. VMBus is Hyper-V's internal bus: everything between guest and host crosses it, network, storage, input, time sync. This
 *    driver is the ENUMERATOR - it walks the bus, creates a PDO per device and hands each to its client driver - and note that
 *    it imports vmbkmcl rather than implementing the protocol itself. A library plus a client, like usbd and cng.
 * 3. The strings name three kinds of thing on the bus: VMBUS\PowerDevice, meaning the host can ask the guest to power off or
 *    sleep through a dedicated channel rather than through ACPI, and VMBUS\SUBCHANNEL, the unit of communication. So a virtual
 *    machine has its own power-event source: a physical machine relies on ACPI, a guest relies on VMBus. Two independent paths.
 * 4. The three GUID format strings show how instance ids are built - interface class GUID plus an instance number - because a
 *    virtual device has no physical location to name it by. Same shape as the ids on vdrvroot's fictional bus (round 258) and as
 *    ACPI's _HID plus _UID.
 * 5. The hvsocket API set is worth noting: Hyper-V sockets give guest-to-host and cross-guest communication with socket
 *    semantics, and Windows containers and WSL use them. So this bus carries a socket service - the same need afunix meets inside
 *    one machine (round 221), extended across a VM boundary.
 * 6. With this driver the Hyper-V family is essentially complete: hvservice boots the hypervisor, winhvr and vmbkmcl provide the
 *    interfaces, vmbus enumerates the bus, and netvsc, storvsc, vmswitch, vmsproxy, hvcrash, vkrnlintvsc and vmgid sit above.
 * 7. SIX kinds of bus now appear in this project - PCI, USB, ACPI, VMBus, vdrvroot's fictional VHD bus and swenum/umbus for
 *    software devices - which settles what a bus actually is: a mechanism for enumerating devices and creating PDOs, with no
 *    requirement of physicality. Anything that enumerates can be a bus.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The channel protocol, which lives in vmbkmcl.
 *  - Subchannel establishment.
 *  - The PowerDevice message format.
 *  - The interface to winhv.
 *  - The hvsocket layer beneath.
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

#define VB_POOL_TAG 0x7375626du   /* 'mbus' */
#define VB_MAX_DEVICES 8

/* Observed strings. */
static const WCHAR g_PowerDevice[] = L"VMBUS\\PowerDevice";
static const WCHAR g_PowerDeviceInstance[] = L"PowerDevice0";
static const WCHAR g_Subchannel[] = L"VMBUS\\SUBCHANNEL";
static const WCHAR g_DeviceIdFormat[] = L"VMBUS\\{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}";
static const WCHAR g_InstanceIdFormat[] =
    L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}-%04x";

/* What a VMBus child is. Power devices are special: their channel carries host power requests. */
typedef enum _VB_KIND {
    VbKindPowerDevice = 0,          /* the host asks us to power off or sleep */
    VbKindSubchannel,               /* a communication unit */
    VbKindDevice                    /* an ordinary service device */
} VB_KIND;

typedef struct _VB_DEVICE {
    ULONG       DeviceIndex;
    VB_KIND     Kind;
    GUID        InterfaceType;
    USHORT      InstanceNumber;
    ULONG       ChannelId;
    ULONG64     MessagesIn;
    ULONG64     MessagesOut;
    BOOLEAN     Started;
    BOOLEAN     PowerRequestPending;
} VB_DEVICE, *PVB_DEVICE;

typedef struct _VB_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VB_DEVICE       Devices[VB_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           Enumerations;
    ULONG           PowerRequests;
    ULONG           SubchannelsOpened;
    ULONG           SocketEndpoints;
    BOOLEAN         BusOpened;
    EX_RUNDOWN_REF  Rundown;
} VB_STATE, *PVB_STATE;

static VB_STATE g_Vb;

/* ------------------------------------------------------------------ */
/* Enumeration                                                       */
/* ------------------------------------------------------------------ */

/*
 * A virtual device has no physical location, so its id is an interface class GUID plus an instance number - the only two things
 * that can distinguish it. The bus is walked once and each child becomes a PDO for its client driver.
 * GAP: the VMBus offer enumeration through vmbkmcl and the PDO creation.
 */
static NTSTATUS
VbOfferDevice(_Inout_ PVB_STATE State, _In_ const GUID *InterfaceType, _In_ USHORT InstanceNumber,
              _In_ VB_KIND Kind, _Out_ PULONG DeviceIndex)
{
    KIRQL irql;
    PVB_DEVICE device;
    ULONG i;

    if (InterfaceType == NULL) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= VB_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceIndex = State->DeviceCount;
    device->Kind = Kind;
    device->InterfaceType = *InterfaceType;
    device->InstanceNumber = InstanceNumber;
    device->Started = TRUE;
    if (Kind == VbKindSubchannel) {
        State->SubchannelsOpened++;
    }
    State->Enumerations++;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceIndex = device->DeviceIndex;

    /* The id formats: a class GUID for the type, and the same GUID plus an instance number for the instance. */
    for (i = 0; i < 1; i++) {
        (VOID)g_DeviceIdFormat;
        (VOID)g_InstanceIdFormat;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power                                                             */
/* ------------------------------------------------------------------ */

/*
 * PowerDevice exists because a virtual machine has its own power-event source: the host can send a request down a dedicated
 * channel instead of going through ACPI, which is entirely the host's business and not something the guest's firmware describes.
 * GAP: the PowerDevice message set.
 */
static NTSTATUS
VbOnPowerMessage(_Inout_ PVB_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG PowerMessage,
                 _Out_ PBOOLEAN Accepted)
{
    ULONG i;

    *Accepted = FALSE;

    for (i = 0; i < State->DeviceCount; i++) {
        PVB_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        if (device->Kind != VbKindPowerDevice) {
            return STATUS_INVALID_PARAMETER;    /* power requests go to the power device only */
        }
        device->PowerRequestPending = TRUE;
        State->PowerRequests++;
        *Accepted = TRUE;
        (VOID)PowerMessage;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
VbAckPower(_Inout_ PVB_STATE State, _In_ ULONG DeviceIndex)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceIndex == DeviceIndex) {
            /* The host waits for this before acting, so refusing to acknowledge would hang the shutdown. */
            State->Devices[i].PowerRequestPending = FALSE;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Channels                                                          */
/* ------------------------------------------------------------------ */

/*
 * A subchannel is VMBus's unit of communication, and it is opened through vmbkmcl rather than by this driver - the whole point of
 * that library is that each client does not have to speak the ring-buffer protocol itself.
 */
static NTSTATUS
VbOpenChannel(_Inout_ PVB_STATE State, _In_ ULONG DeviceIndex, _Out_ PULONG ChannelId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PVB_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex) {
            continue;
        }
        /* GAP: VmbKmclOpen through the library. */
        device->ChannelId = DeviceIndex;
        if (device->Kind == VbKindSubchannel) {
            State->SubchannelsOpened++;
        }
        *ChannelId = device->ChannelId;
        (VOID)g_Subchannel;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
VbSendMessage(_Inout_ PVB_STATE State, _In_ ULONG DeviceIndex, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->DeviceCount; i++) {
        PVB_DEVICE device = &State->Devices[i];

        if (device->DeviceIndex != DeviceIndex || !device->Started) {
            continue;
        }
        device->MessagesOut++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
VbOnMessageReceived(_Inout_ PVB_STATE State, _In_ ULONG DeviceIndex)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        if (State->Devices[i].DeviceIndex == DeviceIndex) {
            State->Devices[i].MessagesIn++;
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Hyper-V sockets                                                   */
/* ------------------------------------------------------------------ */

/*
 * The hvsocket API set lets a guest and its host, or two guests, communicate with socket semantics - Windows containers and WSL
 * rely on it. So this bus carries a socket service across a VM boundary, which is what afunix does within one machine.
 */
static NTSTATUS
VbRegisterSocketEndpoint(_Inout_ PVB_STATE State)
{
    State->SocketEndpoints++;
    (VOID)g_PowerDevice;
    (VOID)g_PowerDeviceInstance;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VbPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    GUID powerType;
    ULONG powerDevice = 0;
    ULONG channelId = 0;
    BOOLEAN accepted = FALSE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vb, sizeof(g_Vb));
    KeInitializeSpinLock(&g_Vb.Lock);
    ExInitializeRundownProtection(&g_Vb.Rundown);
    g_Vb.BusOpened = TRUE;              /* GAP: VmbKmclInitialize */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vb.Self = deviceObject;

    /* The power device arrives first, takes one host power request, then an ordinary device opens a channel. */
    RtlZeroMemory(&powerType, sizeof(powerType));
    powerType.Data1 = 0x24295721;       /* the power-device interface class, for the skeleton */
    (VOID)VbOfferDevice(&g_Vb, &powerType, 0, VbKindPowerDevice, &powerDevice);
    (VOID)VbOnPowerMessage(&g_Vb, powerDevice, 1 /* a shutdown request */, &accepted);
    VbAckPower(&g_Vb, powerDevice);

    powerType.Data1 = 0x1E5F0B1A;
    (VOID)VbOfferDevice(&g_Vb, &powerType, 1, VbKindDevice, &channelId);
    (VOID)VbOpenChannel(&g_Vb, channelId, &channelId);
    (VOID)VbSendMessage(&g_Vb, channelId, 64);
    VbOnMessageReceived(&g_Vb, channelId);
    (VOID)VbRegisterSocketEndpoint(&g_Vb);

    /* The vmbkmcl library calls, the winhv interface and the PDO creation are GAPs: vmbkmcl.h, winhv.h and the VMBus headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VbPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VbPassThrough;
    return STATUS_SUCCESS;
}