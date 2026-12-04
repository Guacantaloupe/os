/*
 * wacompen.c — Clean-room C reimplementation of Wacom's wacompen.sys
 *              (pen digitizer driver, ISD V4 protocol)
 *
 * Methodology: import table + string table driven. No vendor source or
 * decompiler output used. Evidence: ../../analysis/wacompen_analysis.md
 *
 * What the driver is: a pen digitizer driver speaking Wacom's ISD V4 protocol
 * over a serial/PS/2 transport (both names appear in the string table, together
 * with the registry calibration values DeviceInfo and PressureThresholds).
 *
 * Its imports are the classic pen-driver skeleton plus one power hook:
 *
 *   IoInitializeRemoveLockEx / IoAcquireRemoveLockEx / IoReleaseRemoveLockEx
 *                                        - keep remove away from in-flight I/O
 *   KeInitializeSpinLock                 - protect the pen state at DIRQL
 *   PoSetSystemState                     - pen activity counts as user
 *                                          presence, feeding idle detection
 *   ZwQueryValueKey                      - read DeviceInfo and
 *                                          PressureThresholds for calibration
 *   IofCallDriver / IofCompleteRequest   - forward to the transport below
 *   IoWMIRegistrationControl + EtwRegisterClassicProvider - diagnostics
 *
 * Documented gaps (marked inline):
 *  - The ISD V4 packet length and bit fields (x, y, pressure, tilt, buttons).
 *  - The two PressureThresholds values (pen down / pen up hysteresis).
 *  - The DeviceInfo structure.
 *  - The device id match list (USB VID/PID vs serial enumeration).
 *  - Packet framing and timeout resynchronisation.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WP_POOL_TAG 0x50776157u   /* 'WawP' */

/* Observed strings. */
static const WCHAR g_ValueDeviceInfo[] = L"DeviceInfo";
static const WCHAR g_ValuePressureThresholds[] = L"PressureThresholds";

/* ISD V4: the report length is a gap; 8 bytes is the common serial packet. */
#define WP_PACKET_LENGTH 8

typedef struct _WP_PEN_STATE {
    LONG    X;
    LONG    Y;
    ULONG   Pressure;
    ULONG   Threshold;              /* PressureThresholds[0] */
    BOOLEAN InRange;
    BOOLEAN Button;
} WP_PEN_STATE, *PWP_PEN_STATE;

typedef struct _WP_DEVICE {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    IO_REMOVE_LOCK   RemoveLock;    /* IoInitializeRemoveLockEx */
    KSPIN_LOCK       StateLock;     /* KeInitializeSpinLock */
    WP_PEN_STATE     Pen;
    UNICODE_STRING   DeviceName;
} WP_DEVICE, *PWP_DEVICE;

/* ------------------------------------------------------------------ */
/* Protocol (ISD V4)                                                  */
/* ------------------------------------------------------------------ */

/*
 * Decode one ISD V4 report into the pen state.
 * GAP: the exact bit layout is not recovered; the field order below follows the
 * protocol's public description (in-range flag, x, y, pressure, buttons) and is
 * kept separate so it can be corrected without touching the driver logic.
 */
static VOID
WpDecodePacket(_Inout_ PWP_PEN_STATE Pen, _In_reads_(WP_PACKET_LENGTH) const UCHAR *Packet)
{
    ULONG pressure;
    BOOLEAN inRange;

    inRange = (Packet[0] & 0x80) != 0;
    Pen->X = ((LONG)Packet[1] << 8) | Packet[2];
    Pen->Y = ((LONG)Packet[3] << 8) | Packet[4];
    pressure = ((ULONG)Packet[5] << 8) | Packet[6];
    Pen->Button = (Packet[7] & 0x01) != 0;

    /* Hysteresis: a report below the calibrated threshold is not a pen-down. */
    if (pressure < Pen->Threshold) {
        pressure = 0;
    }
    Pen->Pressure = pressure;
    Pen->InRange = inRange;
}

/* ------------------------------------------------------------------ */
/* Presence reporting                                                 */
/* ------------------------------------------------------------------ */

/*
 * Pen activity is user presence: this is the one power-management hook the
 * driver imports (PoSetSystemState).
 */
static VOID
WpReportPresence(VOID)
{
    PoSetSystemState(ES_USER_PRESENT);
}

/* ------------------------------------------------------------------ */
/* Calibration from the registry                                      */
/* ------------------------------------------------------------------ */

/* GAP: DeviceInfo layout and the second PressureThresholds value. */
static ULONG
WpQueryThreshold(_In_ PDEVICE_OBJECT DeviceObject)
{
    HANDLE key = NULL;
    UNICODE_STRING value;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    ULONG length = 0;
    ULONG threshold = 0;

    UNREFERENCED_PARAMETER(DeviceObject);

    RtlInitUnicodeString(&value, (PWSTR)g_ValuePressureThresholds);
    if (NT_SUCCESS(IoOpenDeviceRegistryKey(DeviceObject, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key))) {
        if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation,
                                       info, sizeof(buffer), &length)) &&
            info->Type == REG_DWORD && info->DataLength >= sizeof(ULONG)) {
            threshold = *(PULONG)info->Data;
        }
        ZwClose(key);
    }
    return threshold;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWP_DEVICE device = (PWP_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    KIRQL irql;
    NTSTATUS status = STATUS_SUCCESS;

    status = IoAcquireRemoveLockEx(&device->RemoveLock, Irp, __FILE__, __LINE__,
                                   sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* GAP: the transport read (internal IOCTL to the port driver below) that
     * would supply the ISD V4 packets. */
    if (stack->Parameters.DeviceIoControl.OutputBufferLength >= WP_PACKET_LENGTH) {
        PUCHAR packet = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
        UCHAR sample[WP_PACKET_LENGTH] = { 0 };

        if (packet != NULL) {
            RtlCopyMemory(sample, packet, WP_PACKET_LENGTH);
        }

        KeAcquireSpinLock(&device->StateLock, &irql);
        WpDecodePacket(&device->Pen, sample);
        KeReleaseSpinLock(&device->StateLock, irql);

        if (device->Pen.InRange && device->Pen.Pressure > 0) {
            WpReportPresence();
        }
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLockEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
WpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWP_DEVICE device = (PWP_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
WpPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWP_DEVICE device = (PWP_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoReleaseRemoveLockAndWaitEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(device->LowerDevice, Irp);
        IoDetachDevice(device->LowerDevice);
        IoDeleteDevice(device->Self);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                        */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WpAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PWP_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(WP_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PWP_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    IoInitializeRemoveLockEx(&device->RemoveLock, WP_POOL_TAG, 0, 1,
                             sizeof(IO_REMOVE_LOCK));
    KeInitializeSpinLock(&device->StateLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    device->Pen.Threshold = WpQueryThreshold(deviceObject);
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* GAP: the device id match list and the transport (serial vs PS/2). */
    (VOID)g_ValueDeviceInfo;

    DriverObject->DriverExtension->AddDevice = WpAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = WpPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = WpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WpDeviceControl;
    return STATUS_SUCCESS;
}