/*
 * mtconfig.c — Clean-room C reimplementation of Microsoft's MTConfig.sys
 *              ("Microsoft Multi-Touch HID Driver" 10.0.26100.1150)
 *
 * Methodology: symbol-first (Microsoft public PDB) + static disassembly.
 * No Microsoft source or decompiler output used.
 * Evidence: ../../analysis/mtconfig_analysis.md
 *
 * What the driver is: a small KMDF function driver that pushes a vendor
 * "multi-touch configuration command" down to the HID stack. It exposes exactly
 * one IOCTL and builds a fixed 0x40-byte command block around a payload buffer.
 *
 * Recovered contract (all observed):
 *   IOCTL 0x000B0191   DeviceType 0x0B, Function 0x64, METHOD_IN_DIRECT
 *                      (the only accepted code; compared at 0x8479)
 *   guards             file context +0x40 must be 1        (0x8488)
 *                      device context +0x28 must be 0      (0x848f)
 *                      InputBufferLength must be non-zero  (0x84be)
 *   command block      0x40 bytes, pool tag 'TMco' (0x6f634d54)  (0x1215)
 *                      +0x00 = length, +0x08 = payload pointer,
 *                      +0x14 = length, +0x20 = source pointer
 *   payload buffer     separate pool allocation, same tag ('TMco')
 *   after a good send  device context +0x20 = InputBufferLength  (0x8560)
 *
 * Documented gaps (marked inline):
 *  - MTConfigSendCmd's target device and request format (the HID IOCTL code).
 *  - MTConfigRepeatConfigCmd's retry policy.
 *  - The ZwQuerySystemInformation class queried somewhere in the driver.
 *  - The IO_ERROR_LOG_PACKET contents written on failure.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_CANCELLED
#define STATUS_CANCELLED ((NTSTATUS)0xC0000120L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Observed values. */
#define MT_IOCTL_CONFIG     0x000B0191u
#define MT_POOL_TAG         0x6f634d54u   /* 'TMco' — observed at 0x1215 */
#define MT_CMD_SIZE         0x40u         /* command block size */
#define MT_CTX_READY_FLAG   0x40u         /* file context byte checked at 0x8488 */
#define MT_CTX_RETRY_FLAG   0x28u         /* device context byte checked at 0x848f */
#define MT_CTX_LENGTH       0x20u         /* device context dword written at 0x8560 */

/* ------------------------------------------------------------------ */
/* Command block (MTConfigBuildCommand 0x11f0)                          */
/* ------------------------------------------------------------------ */

typedef struct _MT_COMMAND {
    ULONG       Length;         /* +0x00 */
    ULONG       Reserved04;
    PVOID       Payload;        /* +0x08  separate pool allocation */
    ULONG       Reserved10;
    ULONG       Length2;        /* +0x14  same value as +0x00 */
    ULONG       Reserved18;
    ULONG       Reserved1c;
    PVOID       Source;         /* +0x20 */
    UCHAR       Reserved28[0x18];
} MT_COMMAND, *PMT_COMMAND;

typedef char MT_CMD_SIZE_CHECK[(sizeof(MT_COMMAND) == MT_CMD_SIZE) ? 1 : -1];

/* MTConfigBuildCommand (0x11f0): allocate the block and its payload. */
static BOOLEAN
MTConfigBuildCommand(_In_ ULONG Length, _In_ PVOID Source, _Out_ PMT_COMMAND *Command)
{
    PMT_COMMAND command;

    *Command = NULL;

    command = (PMT_COMMAND)ExAllocatePool2(POOL_FLAG_NON_PAGED, MT_CMD_SIZE,
                                           MT_POOL_TAG);
    if (command == NULL) {
        return FALSE;
    }
    RtlZeroMemory(command, MT_CMD_SIZE);

    command->Payload = ExAllocatePool2(POOL_FLAG_NON_PAGED, Length, MT_POOL_TAG);
    if (command->Payload == NULL) {
        /* WPP trace in the original (0x127a-0x129e). */
        ExFreePoolWithTag(command, MT_POOL_TAG);
        return FALSE;
    }

    command->Length = Length;
    command->Length2 = Length;
    command->Source = Source;
    *Command = command;
    return TRUE;
}

static VOID
MTConfigFreeCommand(_In_ PMT_COMMAND Command)
{
    if (Command == NULL) {
        return;
    }
    if (Command->Payload != NULL) {
        ExFreePoolWithTag(Command->Payload, MT_POOL_TAG);
    }
    ExFreePoolWithTag(Command, MT_POOL_TAG);
}

/* ------------------------------------------------------------------ */
/* Send / repeat (0x1420 / 0x131c)                                     */
/* ------------------------------------------------------------------ */

/* MTConfigSendCmd (0x1420): issue the configuration request to the HID stack.
 * GAP: the target device and the request (HID IOCTL code) are not recovered. */
static NTSTATUS
MTConfigSendCmd(_In_ PDEVICE_OBJECT Target, _In_ PMT_COMMAND Command)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Command);
    return STATUS_SUCCESS;
}

/* MTConfigRepeatConfigCmd (0x131c): re-send until accepted.
 * GAP: the retry bound/delay is not recovered; a single attempt is modelled. */
static NTSTATUS
MTConfigRepeatConfigCmd(_In_ PDEVICE_OBJECT Target, _In_ PMT_COMMAND Command)
{
    return MTConfigSendCmd(Target, Command);
}

/* IoctlRequestCompletion (0x1020): completion of the pushed request; the
 * observed code also handles STATUS_CANCELLED (0xc0000120). */
static NTSTATUS NTAPI
IoctlRequestCompletion(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp, _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }
    if (Irp->IoStatus.Status == STATUS_CANCELLED) {
        Irp->IoStatus.Status = STATUS_CANCELLED;
    }
    return Irp->IoStatus.Status;
}

/* ------------------------------------------------------------------ */
/* Contexts                                                            */
/* ------------------------------------------------------------------ */

typedef struct _MT_DEVICE_CONTEXT {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    PVOID           HidTarget;          /* GAP: HID target object */
    BOOLEAN         RetryFlag;          /* +0x28 in the original device context */
    UCHAR           Reserved29[3];
    ULONG           ConfiguredLength;   /* +0x20 */
} MT_DEVICE_CONTEXT, *PMT_DEVICE_CONTEXT;

typedef struct _MT_FILE_CONTEXT {
    UCHAR   State;                      /* +0x40 in the original: 1 = ready */
} MT_FILE_CONTEXT, *PMT_FILE_CONTEXT;

/* ------------------------------------------------------------------ */
/* Error log (IoAllocateErrorLogEntry / IoWriteErrorLogEntry)           */
/* ------------------------------------------------------------------ */

static VOID
MTConfigLogError(_In_ PDEVICE_OBJECT DeviceObject, _In_ NTSTATUS Status,
                 _In_ ULONG Length)
{
    PIO_ERROR_LOG_PACKET packet;

    packet = (PIO_ERROR_LOG_PACKET)IoAllocateErrorLogEntry(DeviceObject,
                                                           sizeof(IO_ERROR_LOG_PACKET));
    if (packet == NULL) {
        return;
    }
    /* GAP: the observed packet's error code / dump data words. */
    packet->MajorFunctionCode = IRP_MJ_DEVICE_CONTROL;
    packet->RetryCount = 0;
    packet->DumpDataSize = sizeof(ULONG) * 2;
    packet->DumpData[0] = (ULONG)Status;
    packet->DumpData[1] = Length;
    IoWriteErrorLogEntry(packet);
}

/* ------------------------------------------------------------------ */
/* I/O dispatch (MTConfigEvtIoDeviceControl 0x83f0)                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
MTConfigDeviceControl(_In_ PMT_DEVICE_CONTEXT DeviceContext,
                      _In_ PMT_FILE_CONTEXT FileContext,
                      _In_ ULONG IoControlCode,
                      _In_ PVOID InputBuffer,
                      _In_ ULONG InputLength,
                      _Out_ PULONG_PTR Information)
{
    PMT_COMMAND command = NULL;
    NTSTATUS status;

    *Information = 0;

    /* The single accepted code (0x8479). */
    if (IoControlCode != MT_IOCTL_CONFIG) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    /* File context must be in the ready state (0x8488). */
    if (FileContext == NULL || FileContext->State != 1) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    /* Device retry flag must be clear (0x848f). */
    if (DeviceContext->RetryFlag != 0) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    /* Zero-length input is rejected (0x84be). */
    if (InputLength == 0 || InputBuffer == NULL) {
        MTConfigLogError(DeviceContext->Self, STATUS_INVALID_PARAMETER, InputLength);
        return STATUS_INVALID_PARAMETER;
    }

    if (!MTConfigBuildCommand(InputLength, InputBuffer, &command)) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The original copies the retrieved input buffer into the payload, sends,
     * repeats, then records the programmed length (0x8542-0x8560). */
    RtlCopyMemory(command->Payload, InputBuffer, InputLength);
    status = MTConfigRepeatConfigCmd(DeviceContext->LowerDevice, command);
    if (!NT_SUCCESS(status)) {
        MTConfigFreeCommand(command);
        MTConfigLogError(DeviceContext->Self, status, InputLength);
        return status;
    }
    DeviceContext->ConfiguredLength = InputLength;
    MTConfigFreeCommand(command);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
MTConfigEvtIoDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp,
                           _In_ PMT_DEVICE_CONTEXT DeviceContext,
                           _In_ PMT_FILE_CONTEXT FileContext)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG_PTR information = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DeviceObject);

    status = MTConfigDeviceControl(DeviceContext, FileContext,
                                   stack->Parameters.DeviceIoControl.IoControlCode,
                                   Irp->AssociatedIrp.SystemBuffer,
                                   stack->Parameters.DeviceIoControl.InputBufferLength,
                                   &information);
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

/* ------------------------------------------------------------------ */
/* PnP / power                                                         */
/* ------------------------------------------------------------------ */

/* MTConfigEvtDeviceD0Entry (0x12e0): re-issue the last configuration on D0. */
static NTSTATUS
MTConfigEvtDeviceD0Entry(_In_ PMT_DEVICE_CONTEXT DeviceContext)
{
    if (DeviceContext->ConfiguredLength == 0) {
        return STATUS_SUCCESS;
    }
    /* GAP: the original re-sends the stored command buffer. */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
MTConfigPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMT_DEVICE_CONTEXT context = (PMT_DEVICE_CONTEXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(context->LowerDevice, Irp);
        IoDetachDevice(context->LowerDevice);
        IoDeleteDevice(context->Self);
        return status;
    }
    if (stack->MinorFunction == IRP_MN_START_DEVICE) {
        (VOID)MTConfigEvtDeviceD0Entry(context);
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(context->LowerDevice, Irp);
}

static NTSTATUS NTAPI
MTConfigEvtDeviceAdd(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT device = NULL;
    PMT_DEVICE_CONTEXT context;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(MT_DEVICE_CONTEXT), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    context = (PMT_DEVICE_CONTEXT)device->DeviceExtension;
    RtlZeroMemory(context, sizeof(*context));
    context->Self = device;
    context->LowerDevice = IoAttachDeviceToDeviceStack(device, Pdo);
    if (context->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
MTConfigEvtDriverContextCleanup(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* GAP: WPP cleanup and the classic ETW provider teardown. */
}

/* WDM entry point for IRP_MJ_DEVICE_CONTROL: unwraps the IRP and per-file state
 * and forwards to the recovered EvtIoDeviceControl. */
static NTSTATUS NTAPI
MTConfigDispatchDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMT_DEVICE_CONTEXT context = (PMT_DEVICE_CONTEXT)DeviceObject->DeviceExtension;
    MT_FILE_CONTEXT fileContext;

    fileContext.State = 1;      /* GAP: the KMDF file-object context */
    return MTConfigEvtIoDeviceControl(DeviceObject, Irp, context, &fileContext);
}
NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    (VOID)&IoctlRequestCompletion;   /* completion routine of the pushed request */

    DriverObject->DriverUnload = MTConfigEvtDriverContextCleanup;
    DriverObject->DriverExtension->AddDevice = MTConfigEvtDeviceAdd;
    DriverObject->MajorFunction[IRP_MJ_PNP] = MTConfigPnpDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = MTConfigDispatchDeviceControl;
    /* IRP_MJ_DEVICE_CONTROL is bound to MTConfigEvtIoDeviceControl through the
     * KMDF queue in the original; the WDM entry point is installed below. */
    return STATUS_SUCCESS;
}
