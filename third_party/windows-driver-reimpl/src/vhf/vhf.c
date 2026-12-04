/*
 * vhf.c — Clean-room C reimplementation of Microsoft's vhf.sys
 *           ("Virtual HID Framework (VHF) Driver", 88 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Virtual HID Framework (VHF) Driver"; four DLLs - ntoskrnl, HIDPARSE,
 *    WppRecorder and WDFLDR.
 * 2. VHF lets a driver conjure a HID device out of nothing - no USB, no Bluetooth, no I2C. Its users
 *    are things like a software precision touchpad, a pen implementation, assistive input, KVM and
 *    remote-control software, and HID tests. It complements hidusb, hidbth, hidir and hidspi, all of
 *    which bind real hardware, by binding none at all.
 * 3. The two hardware id forms say how it presents itself: VHF\HID_DEVICE_SYSTEM_VHF marks the device
 *    as a SYSTEM-level virtual device rather than a peripheral, and VHF\VID_xxxx&PID_xxxx lets the
 *    client claim a specific vendor and product - which software sometimes needs, for instance to make
 *    remote input indistinguishable from a local touchpad. IdleSupported covers the HID idle
 *    reporting mechanism.
 * 4. HIDPARSE is imported because the client supplies a REPORT DESCRIPTOR and a stream of reports, and
 *    the framework has to parse the descriptor into a field table before it can inject anything. Note
 *    the direction: mouhid and kbdhid use HIDPARSE to interpret a real device's descriptor, while VHF
 *    interprets a descriptor its own client hands it. VHF is therefore a HID protocol interpreter AND
 *    an injector.
 * 5. The trust boundary deserves stating plainly: software that can inject HID input can fabricate
 *    keystrokes, including clicks on "yes" dialogs. User mode cannot do this directly - a kernel driver
 *    must exist and be loaded, signed and permitted - so VHF's entire security model rests on driver
 *    signing and load permissions. It belongs to the same class as ksld (which can read any process's
 *    memory): enormous capability, gated by signature.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The client registration interface.
 *  - Descriptor parsing and caching.
 *  - How idle detection works.
 *  - The extent of the VID/PID spoofing.
 *  - The injection path into HIDCLASS.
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

#define VH_POOL_TAG 0x66687676u   /* 'vvhf' */
#define VH_MAX_DEVICES 4
#define VH_MAX_REPORT 64

/* Observed strings. */
static const WCHAR g_SystemHidId[] = L"VHF\\HID_DEVICE_SYSTEM_VHF";
static const WCHAR g_VendorHidFormat[] = L"VHF\\VID_%04X&PID_%04X";
static const WCHAR g_ValueIdleSupported[] = L"IdleSupported";

/* A field the parsed descriptor declares: where it sits in the report and how wide. */
typedef struct _VH_FIELD {
    ULONG   Usage;
    ULONG   BitOffset;
    ULONG   BitSize;
    BOOLEAN IsInput;
} VH_FIELD, *PVH_FIELD;

/* A virtual device: a descriptor and the reports its client submits. */
typedef struct _VH_DEVICE {
    ULONG       DeviceId;
    UCHAR       ReportDescriptor[128];
    ULONG       DescriptorLength;
    VH_FIELD    Fields[16];
    ULONG       FieldCount;
    USHORT      VendorId;
    USHORT      ProductId;
    BOOLEAN     UsesVendorIds;
    BOOLEAN     IdleSupported;
    BOOLEAN     Started;
    ULONG       ReportsInjected;
} VH_DEVICE, *PVH_DEVICE;

typedef struct _VH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VH_DEVICE       Devices[VH_MAX_DEVICES];
    ULONG           DeviceCount;
    ULONG           DescriptorsParsed;
    ULONG           Injections;
    ULONG           RejectedInjections;
    EX_RUNDOWN_REF  Rundown;
} VH_STATE, *PVH_STATE;

static VH_STATE g_Vh;

/* ------------------------------------------------------------------ */
/* Device creation                                                   */
/* ------------------------------------------------------------------ */

/*
 * The client supplies the descriptor; the framework parses it and creates a system-level HID device.
 * Optionally the device claims a vendor and product id, which is why the second hardware id form exists.
 * GAP: the client registration and the HIDCLASS device creation.
 */
static NTSTATUS
VhCreateDevice(_Inout_ PVH_STATE State, _In_reads_(DescriptorLength) const UCHAR *Descriptor,
               _In_ ULONG DescriptorLength, _In_ USHORT VendorId, _In_ USHORT ProductId,
               _Out_ PULONG DeviceId)
{
    KIRQL irql;
    PVH_DEVICE device;

    if (Descriptor == NULL || DescriptorLength == 0 || DescriptorLength > 128) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DeviceCount >= VH_MAX_DEVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device = &State->Devices[State->DeviceCount++];
    RtlZeroMemory(device, sizeof(*device));
    device->DeviceId = State->DeviceCount;
    RtlCopyMemory(device->ReportDescriptor, Descriptor, DescriptorLength);
    device->DescriptorLength = DescriptorLength;
    device->VendorId = VendorId;
    device->ProductId = ProductId;
    device->UsesVendorIds = (VendorId != 0 && ProductId != 0) ? TRUE : FALSE;
    device->Started = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *DeviceId = device->DeviceId;
    (VOID)g_SystemHidId;
    if (device->UsesVendorIds) {
        (VOID)g_VendorHidFormat;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Descriptor parsing                                                */
/* ------------------------------------------------------------------ */

/*
 * Parsing turns "I have 5 buttons and 2 axes" into field offsets, which is what makes injection possible:
 * without it the framework would be forwarding opaque bytes and could not validate a report against its
 * own descriptor.
 * GAP: the real HIDPARSE call and the full item grammar.
 */
static NTSTATUS
VhParseDescriptor(_Inout_ PVH_STATE State, _In_ ULONG DeviceId)
{
    ULONG i;

    for (i = 0; i < State->DeviceCount; i++) {
        PVH_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        /* GAP: HidP_GetValueCaps over the descriptor to fill Fields. */
        device->FieldCount = 0;
        State->DescriptorsParsed++;

        (VOID)g_ValueIdleSupported;
        device->IdleSupported = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Report injection                                                  */
/* ------------------------------------------------------------------ */

/*
 * A report is only accepted from a started device whose descriptor has been parsed - otherwise the
 * bytes have no defined meaning and injecting them would deliver garbage to the consumer of the device.
 * GAP: the HidP_* path into HIDCLASS.
 */
static NTSTATUS
VhInjectReport(_Inout_ PVH_STATE State, _In_ ULONG DeviceId,
               _In_reads_(Length) const UCHAR *Report, _In_ ULONG Length)
{
    ULONG i;

    if (Report == NULL || Length == 0 || Length > VH_MAX_REPORT) {
        State->RejectedInjections++;
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->DeviceCount; i++) {
        PVH_DEVICE device = &State->Devices[i];

        if (device->DeviceId != DeviceId) {
            continue;
        }
        if (!device->Started || State->DescriptorsParsed == 0) {
            State->RejectedInjections++;
            return STATUS_UNSUCCESSFUL;     /* nothing defines what these bytes mean */
        }
        device->ReportsInjected++;
        State->Injections++;
        return STATUS_SUCCESS;
    }

    State->RejectedInjections++;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UCHAR descriptor[8];
    UCHAR report[4];
    ULONG deviceId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vh, sizeof(g_Vh));
    KeInitializeSpinLock(&g_Vh.Lock);
    ExInitializeRundownProtection(&g_Vh.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_KEYBOARD,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vh.Self = deviceObject;

    /* A virtual touchpad-ish device that claims Microsoft's vendor id, then one injected report. */
    RtlZeroMemory(descriptor, sizeof(descriptor));
    descriptor[0] = 0x05;               /* Usage Page (Generic Desktop) */
    descriptor[1] = 0x01;
    (VOID)VhCreateDevice(&g_Vh, descriptor, sizeof(descriptor), 0x045E, 0x0001, &deviceId);
    (VOID)VhParseDescriptor(&g_Vh, deviceId);

    RtlZeroMemory(report, sizeof(report));
    (VOID)VhInjectReport(&g_Vh, deviceId, report, sizeof(report));

    /* The KMDF registration, the HIDCLASS injection path and the client interface are GAPs: wdf.h,
     * hidclass.h and vhf.h are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VhPassThrough;
    return STATUS_SUCCESS;
}