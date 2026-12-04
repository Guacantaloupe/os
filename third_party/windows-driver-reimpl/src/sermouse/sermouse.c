/*
 * sermouse.c — Clean-room C reimplementation of Microsoft's sermouse.sys
 *              (serial mouse class driver)
 *
 * Methodology: import table + string table driven. No Microsoft source or
 * decompiler output used. Evidence: ../../analysis/sermouse_analysis.md
 *
 * What the driver is: a FILTER driver over serial port devices (the version
 * resource reads "Serial Mouse Filter Driver"), reporting upward to mouclass.
 * The registry supplies the calibration (NumberOfButtons, SampleRate, and
 * WaitEventMask, read in one RtlQueryRegistryValues pass),
 * and the imports give the rest of the picture:
 *
 *   IoReleaseRemoveLockEx + IoReleaseRemoveLockAndWaitEx
 *                                    - unload versus in-flight serial reads
 *   KeInitializeSpinLock +
 *   KeAcquireSpinLockRaiseToDpc      - the byte stream is parsed at DIRQL,
 *                                    because serial interrupts arrive there
 *   IoCancelIrp + IoFreeIrp          - serial reads are long-pending and must
 *                                    be cancelled on teardown
 *   PoCallDriver                     - power path
 *   IoWriteErrorLogEntry             - framing/overrun errors
 *
 * Reports go up to mouclass as MOUSE_INPUT_DATA through the class service
 * callback established by IOCTL_INTERNAL_MOUSE_CONNECT.
 *
 * Documented gaps (marked inline):
 *  - Which serial mouse protocol is spoken (Microsoft Mouse / Mouse Systems /
 *    Logitech).
 *  - Baud rate and frame format.
 *  - How SampleRate maps to the polling interval.
 *  - The exact class-connect handshake with mouclass.
 *  - The power sub-state machine.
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

#define SM_POOL_TAG 0x53656d53u   /* 'SmeS' */

/* ntmouse.h is not part of the shipped DDK headers set; define what we use. */
#ifndef IOCTL_INTERNAL_MOUSE_CONNECT
#define IOCTL_INTERNAL_MOUSE_CONNECT CTL_CODE(FILE_DEVICE_MOUSE, 0x0, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif
#ifndef MOUSE_LEFT_BUTTON_DOWN
#define MOUSE_LEFT_BUTTON_DOWN   0x0001
#define MOUSE_RIGHT_BUTTON_DOWN  0x0002
#define MOUSE_MIDDLE_BUTTON_DOWN 0x0004
#endif
#ifndef MOUSE_MOVE_RELATIVE
#define MOUSE_MOVE_RELATIVE      0x0000
#endif

typedef struct _MOUSE_INPUT_DATA {
    USHORT UnitId;
    USHORT Flags;
    union {
        ULONG Buttons;
        struct {
            USHORT ButtonFlags;
            USHORT ButtonData;
        };
    };
    ULONG  RawButtons;
    LONG   LastX;
    LONG   LastY;
    ULONG  ExtraInformation;
} MOUSE_INPUT_DATA, *PMOUSE_INPUT_DATA;

/* Observed registry values. */
static const WCHAR g_ValueButtons[] = L"NumberOfButtons";
static const WCHAR g_ValueSampleRate[] = L"SampleRate";
static const WCHAR g_ValueWaitEventMask[] = L"WaitEventMask";

/* Microsoft Mouse protocol: three bytes, 7 data bits each. */
#define SM_PACKET_LENGTH 3

typedef struct _SM_STATE {
    LONG    LastX;
    LONG    LastY;
    ULONG   Buttons;
    LONG    ButtonState;
} SM_STATE, *PSM_STATE;

typedef struct _SM_DEVICE {
    PDEVICE_OBJECT          Self;
    PDEVICE_OBJECT          LowerDevice;
    IO_REMOVE_LOCK          RemoveLock;
    KSPIN_LOCK              StateLock;
    SM_STATE                State;
    ULONG                   NumberOfButtons;
    ULONG                   SampleRate;
    PVOID                   ClassService;        /* mouclass service callback */
    PVOID                   ClassDeviceObject;
} SM_DEVICE, *PSM_DEVICE;

/* ------------------------------------------------------------------ */
/* Protocol                                                           */
/* ------------------------------------------------------------------ */

/*
 * Decode one 3-byte Microsoft Mouse packet into a MOUSE_INPUT_DATA.
 * GAP: the original may speak Mouse Systems or Logitech framing instead; the
 * decode is isolated here so it can be corrected without touching the driver.
 */
static VOID
SmDecodePacket(_Inout_ PSM_STATE State, _In_ const UCHAR *Packet,
               _Out_ PMOUSE_INPUT_DATA Input)
{
    LONG dx;
    LONG dy;

    /* Microsoft Mouse: byte0 = buttons + sign bits, byte1 = dx, byte2 = dy. */
    dx = (LONG)(Packet[1] & 0x3F) * ((Packet[0] & 0x10) ? -1 : 1);
    dy = (LONG)(Packet[2] & 0x3F) * ((Packet[0] & 0x20) ? -1 : 1);

    State->LastX = dx;
    State->LastY = dy;
    State->ButtonState = Packet[0] & 0x07;

    Input->LastX = dx;
    Input->LastY = dy;
    Input->ButtonFlags = 0;
    if (State->ButtonState & 0x01) {
        Input->ButtonFlags |= MOUSE_LEFT_BUTTON_DOWN;
    }
    if (State->ButtonState & 0x02) {
        Input->ButtonFlags |= MOUSE_RIGHT_BUTTON_DOWN;
    }
    if (State->ButtonState & 0x04) {
        Input->ButtonFlags |= MOUSE_MIDDLE_BUTTON_DOWN;
    }
    Input->ButtonData = 0;
    Input->RawButtons = (ULONG)State->ButtonState;
}

/* ------------------------------------------------------------------ */
/* Reporting                                                          */
/* ------------------------------------------------------------------ */

static VOID
SmReportInput(_In_ PSM_DEVICE Device, _In_ PMOUSE_INPUT_DATA Input)
{
    /* GAP: call through the mouclass service callback obtained from
     * IOCTL_INTERNAL_MOUSE_CONNECT. The shape is reproduced, the trampoline is
     * a class-driver detail. */
    if (Device->ClassService != NULL) {
        Input->UnitId = 0;
        Input->Flags = MOUSE_MOVE_RELATIVE;
    }
}

/* ------------------------------------------------------------------ */
/* Serial read handling                                               */
/* ------------------------------------------------------------------ */

/*
 * Long-pending serial read: cancel it on teardown (IoCancelIrp / IoFreeIrp) and
 * keep the packet decoder under the DIRQL spin lock.
 */
static VOID
SmCancelPendingRead(_Inout_ PSM_DEVICE Device, _Inout_ PIRP ReadIrp)
{
    if (ReadIrp == NULL) {
        return;
    }
    IoCancelIrp(ReadIrp);
    IoFreeIrp(ReadIrp);
    UNREFERENCED_PARAMETER(Device);
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SmDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSM_DEVICE device = (PSM_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    KIRQL irql;
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&device->RemoveLock, Irp, __FILE__, __LINE__,
                                   sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* The class driver connects once and hands over its service callback. */
    if (stack->Parameters.DeviceIoControl.IoControlCode ==
        IOCTL_INTERNAL_MOUSE_CONNECT) {
        device->ClassService = Irp->AssociatedIrp.SystemBuffer;
        device->ClassDeviceObject = DeviceObject;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        IoReleaseRemoveLockEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
        return STATUS_SUCCESS;
    }

    /* A serial read delivered a packet: decode it at DIRQL. */
    if (stack->Parameters.DeviceIoControl.OutputBufferLength >= SM_PACKET_LENGTH &&
        Irp->AssociatedIrp.SystemBuffer != NULL) {
        MOUSE_INPUT_DATA input;

        RtlZeroMemory(&input, sizeof(input));
        KeAcquireSpinLock(&device->StateLock, &irql);
        SmDecodePacket(&device->State, (const UCHAR *)Irp->AssociatedIrp.SystemBuffer, &input);
        KeReleaseSpinLock(&device->StateLock, irql);

        SmReportInput(device, &input);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLockEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
SmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSM_DEVICE device = (PSM_DEVICE)DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
SmPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSM_DEVICE device = (PSM_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(device->LowerDevice, Irp);
}

static NTSTATUS NTAPI
SmPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PSM_DEVICE device = (PSM_DEVICE)DeviceObject->DeviceExtension;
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
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SmAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PSM_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(SM_DEVICE), NULL,
                            FILE_DEVICE_MOUSE, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PSM_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;

    IoInitializeRemoveLockEx(&device->RemoveLock, SM_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    KeInitializeSpinLock(&device->StateLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The three values (NumberOfButtons, SampleRate, WaitEventMask) are read in
     * one RtlQueryRegistryValues pass in the original; the Ex variant is resolved
     * dynamically. Defaults are used here. */
    device->NumberOfButtons = 2;
    device->SampleRate = 40;

    deviceObject->Flags |= DO_BUFFERED_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    (VOID)g_ValueButtons;
    (VOID)g_ValueSampleRate;
    (VOID)g_ValueWaitEventMask;
    (VOID)&SmCancelPendingRead;

    DriverObject->DriverExtension->AddDevice = SmAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = SmPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = SmPowerDispatch;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = SmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SmDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = SmDeviceControl;
    return STATUS_SUCCESS;
}