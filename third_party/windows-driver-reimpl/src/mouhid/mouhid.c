/*
 * mouhid.c — Clean-room C reimplementation of Microsoft's mouhid.sys
 *             ("HID Mouse Filter Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "HID Mouse Filter Driver"; no service group. Four
 *    DLLs: ntoskrnl, WMILIB, HIDPARSE and WppRecorder.
 * 2. What it does: it sits above hidclass and turns a HID report - an opaque byte
 *    array - into mouse input (X, Y, buttons, wheel) for mouclass. The HIDPARSE
 *    import is the point: a HID report descriptor is self-describing byte code
 *    that says "bit 1 of byte 3 is the left button", and HIDPARSE interprets it.
 *    That is why this driver hard-codes no device's report format.
 * 3. The strings are a compatibility-switch list, the same design pattern as
 *    usbhub's usbflags and usbstor's per-VID/PID keys:
 *      UseOnlyMice                    only accept devices that are mice
 *      TreatAbsoluteAsRelative        treat an absolute pointer as relative, which
 *                                     fixes tablets whose cursor would otherwise
 *                                     teleport
 *      TreatAbsolutePointerAsAbsolute keep absolute pointers absolute
 *      FlipFlopWheel                  invert the wheel direction
 *      Kernel-OneCore-DeviceFamilyID  a feature gate on the device family
 *    ZwQueryLicenseValue gates further behaviour on the Windows edition.
 * 4. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HID report descriptor field extraction (that lives in HIDPARSE).
 *  - The absolute-to-relative conversion.
 *  - Report rate and buffering policy.
 *  - How Kernel-OneCore-DeviceFamilyID is evaluated.
 *  - The WMI class definition.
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

#define MH_POOL_TAG 0x6469686du   /* 'mhid' */
#define MH_MAX_REPORT 64

/* Observed compatibility switches. */
static const WCHAR g_ValueUseOnlyMice[] = L"UseOnlyMice";
static const WCHAR g_ValueAbsAsRel[] = L"TreatAbsoluteAsRelative";
static const WCHAR g_ValueAbsPointer[] = L"TreatAbsolutePointerAsAbsolute";
static const WCHAR g_ValueFlipWheel[] = L"FlipFlopWheel";
static const WCHAR g_ValueFamilyId[] = L"Kernel-OneCore-DeviceFamilyID";

/* Where each field sits in the HID report, as discovered from the descriptor. */
typedef struct _MH_REPORT_LAYOUT {
    ULONG   ReportLength;
    ULONG   ButtonByteOffset;
    ULONG   XOffset;
    ULONG   YOffset;
    ULONG   WheelOffset;
    ULONG   XBitSize;
    ULONG   YBitSize;
    BOOLEAN Absolute;
} MH_REPORT_LAYOUT, *PMH_REPORT_LAYOUT;

typedef struct _MH_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    IO_REMOVE_LOCK      RemoveLock;
    KSPIN_LOCK          Lock;
    MH_REPORT_LAYOUT    Layout;
    UNICODE_STRING      DeviceName;
    BOOLEAN             UseOnlyMice;
    BOOLEAN             TreatAbsoluteAsRelative;
    BOOLEAN             TreatAbsolutePointerAsAbsolute;
    BOOLEAN             FlipWheel;
    BOOLEAN             LicenseAllowsExtended;
} MH_DEVICE, *PMH_DEVICE;

static MH_DEVICE g_Mh;

/* ------------------------------------------------------------------ */
/* Report parsing                                                    */
/* ------------------------------------------------------------------ */

/*
 * The layout comes from HIDPARSE interpreting the report descriptor; this
 * function only applies it. Note the absolute/relative switch: a tablet reports
 * absolute coordinates, and treating them as relative makes the cursor jump to
 * wherever the absolute value happens to land.
 */
typedef struct _MH_MOUSE_INPUT {
    LONG    DeltaX;
    LONG    DeltaY;
    LONG    Wheel;
    ULONG   Buttons;
} MH_MOUSE_INPUT, *PMH_MOUSE_INPUT;

static NTSTATUS
MhParseReport(_Inout_ PMH_DEVICE Device, _In_ const UCHAR *Report, _In_ ULONG Length,
              _Out_ PMH_MOUSE_INPUT Input)
{
    PMH_REPORT_LAYOUT layout = &Device->Layout;

    if (Report == NULL || Input == NULL || Length < layout->ReportLength) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Input, sizeof(*Input));

    if (layout->ButtonByteOffset < Length) {
        Input->Buttons = Report[layout->ButtonByteOffset];
    }
    if (layout->XOffset < Length) {
        Input->DeltaX = (LONG)(CHAR)Report[layout->XOffset];
    }
    if (layout->YOffset < Length) {
        Input->DeltaY = (LONG)(CHAR)Report[layout->YOffset];
    }
    if (layout->WheelOffset != 0 && layout->WheelOffset < Length) {
        Input->Wheel = (LONG)(CHAR)Report[layout->WheelOffset];
        if (Device->FlipWheel) {
            Input->Wheel = -Input->Wheel;       /* FlipFlopWheel */
        }
    }

    if (layout->Absolute) {
        if (Device->TreatAbsoluteAsRelative) {
            /* GAP: the conversion needs the previous absolute position, which the
             * original keeps per device; here the value passes through so the
             * switch at least has a defined effect. */
        }
        if (Device->TreatAbsolutePointerAsAbsolute) {
            /* Leave the absolute value alone. */
        }
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * The switches are read per device from its registry key, so one mouse can be
 * flipped without affecting another.
 * GAP: the family-ID gate and the license check inputs.
 */
static VOID
MhLoadPolicy(_Inout_ PMH_DEVICE Device, _In_ PDEVICE_OBJECT Pdo)
{
    HANDLE key = NULL;

    Device->UseOnlyMice = FALSE;
    Device->TreatAbsoluteAsRelative = FALSE;
    Device->TreatAbsolutePointerAsAbsolute = FALSE;
    Device->FlipWheel = FALSE;

    if (NT_SUCCESS(IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key))) {
        /* GAP: ZwQueryValueKey for each of the five names. */
        ZwClose(key);
    }

    (VOID)g_ValueUseOnlyMice;
    (VOID)g_ValueAbsAsRel;
    (VOID)g_ValueAbsPointer;
    (VOID)g_ValueFlipWheel;
    (VOID)g_ValueFamilyId;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MhDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMH_DEVICE device = (PMH_DEVICE)DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(device);

    /* GAP: the HID IOCTL set (get report, set report, get descriptor). */
    Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
MhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMH_DEVICE device = (PMH_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    MH_MOUSE_INPUT input;
    UCHAR report[8];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Mh, sizeof(g_Mh));
    KeInitializeSpinLock(&g_Mh.Lock);
    IoInitializeRemoveLockEx(&g_Mh.RemoveLock, MH_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    /* A five-button mouse with X, Y, wheel: the layout HIDPARSE would produce. */
    g_Mh.Layout.ReportLength = 4;
    g_Mh.Layout.ButtonByteOffset = 0;
    g_Mh.Layout.XOffset = 1;
    g_Mh.Layout.YOffset = 2;
    g_Mh.Layout.WheelOffset = 3;
    g_Mh.Layout.XBitSize = 8;
    g_Mh.Layout.YBitSize = 8;
    g_Mh.Layout.Absolute = FALSE;

    status = IoCreateDevice(DriverObject, sizeof(MH_DEVICE), NULL,
                            FILE_DEVICE_MOUSE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mh.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Mh;

    RtlZeroMemory(report, sizeof(report));
    RtlZeroMemory(&input, sizeof(input));
    (VOID)MhParseReport(&g_Mh, report, sizeof(report), &input);
    MhLoadPolicy(&g_Mh, deviceObject);

    /* HIDPARSE (hidparse.sys) supplies the descriptor interpreter that produces
     * the layout above; hidpi.h is not in this header set, so the interpreter is
     * recorded rather than stubbed with invented signatures. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = MhDeviceControl;
    return STATUS_SUCCESS;
}