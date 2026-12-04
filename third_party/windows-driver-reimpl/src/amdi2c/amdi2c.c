/*
 * amdi2c.c — Clean-room C reimplementation of AMD's amdi2c.sys
 *            ("AMD I2C Controller Driver" 1.2.0.99)
 *
 * Methodology: symbol-first (Microsoft public PDB, 239 symbols) + import table
 * + static disassembly. No AMD/Microsoft source or decompiler output used.
 * Evidence: ../../analysis/amdi2c_analysis.md
 *
 * What the driver is: an **SpbCx** (Simple Peripheral Bus class extension) client
 * I2C controller driver built on KMDF ("SPBCx" + "KmdfLibrary" class binds).
 * Its layers, taken from the symbol table:
 *
 *   SpbCx entry      OnRead / OnWrite / OnSequence / OnOther / OnCancel
 *        ↓
 *   Pbc* helpers     PbcRequestValidate → PbcRequestConfigureFor* →
 *                    PbcRequestDoTransfer → PbcRequestComplete
 *        ↓
 *   I2C protocol     I2CXfer / I2CXferData / I2CReadData / I2CPostXfer /
 *                    I2CWaitForNoActivity / I2CHandleTxAbort
 *        ↓
 *   Controller HW    ControllerInitialize / EnableController / ConfigureForTransfer /
 *                    EnableInterrupts / ProcessInterrupts / CompleteTransfer
 *
 * plus a reset bypass (AllocResetIrp → SendDownResetIrp → ResetIrpIoCompletion,
 * implemented with IoBuildDeviceIoControlRequest towards the parent stack) and a
 * monitor power-setting callback (PoRegisterPowerSettingCallback).
 *
 * Import table as capability list:
 *   MmMapIoSpaceEx/MmUnmapIoSpace        - maps its own register window
 *   MmMapLockedPagesSpecifyCache         - maps request MDLs for the controller
 *   KeStallExecutionProcessor (HAL)      - bit-timing busy waits
 *   IoBuildDeviceIoControlRequest        - reset IOCTL down the stack
 *   PoRegisterPowerSettingCallback       - monitor power notifications
 *   RtlCompareMemory / wcsncmp           - hardware-ID matching
 *   WppRecorder (WppAutoLog*)            - WPP recorder ring buffer
 *
 * Documented gaps (marked inline):
 *  - Register offsets/bit fields inside ControllerInitialize/ConfigureForTransfer/
 *    ProcessInterrupts are not recovered.
 *  - GetGeneration (0x3738) decides on the hardware generation by a mechanism
 *    that was not read out.
 *  - The reset IOCTL code and request body of AllocResetIrp/SendDownResetIrp.
 *  - The concrete action of OnMonitorPowerSettingCallback.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_IO_TIMEOUT
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS, SIZE_T, ULONG);

/* GAP: the reset IOCTL code the original sends to its parent stack. */
#define IOCTL_ACPI_RESET 0x00000000u

#define I2C_POOL_TAG        0x32636d41u   /* 'Amc2' (ours) */
#define I2C_MAX_TRANSFER    0x1000u       /* GAP: observed FIFO depth */
#define I2C_STALL_LOOP      1000u         /* KeStallExecutionProcessor budget */
#define I2C_RESET_INTERVAL  50            /* ms between reset attempts (GAP) */

/* ------------------------------------------------------------------ */
/* Controller state                                                    */
/* ------------------------------------------------------------------ */

typedef enum _I2C_GENERATION {
    I2cGenerationUnknown = 0,
    I2cGeneration1,
    I2cGeneration2
} I2C_GENERATION;

typedef struct _I2C_CONTROLLER {
    PVOID       Registers;          /* MmMapIoSpaceEx result */
    ULONG       RegisterLength;
    ULONG       Index;              /* SpbCx target index (PbcRequestConfigureForIndex) */
    I2C_GENERATION Generation;      /* from GetGeneration (0x3738) */
    BOOLEAN     Enabled;
    BOOLEAN     InterruptsEnabled;
} I2C_CONTROLLER, *PI2C_CONTROLLER;

typedef struct _I2C_EXTENSION {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    PI2C_CONTROLLER  Controller;
    PVOID            PowerCallback;    /* PoRegisterPowerSettingCallback handle */
    PVOID            SpbCxHandle;      /* GAP: SpbCx class-extension handle */
} I2C_EXTENSION, *PI2C_EXTENSION;

/* One transfer descriptor as the Pbc* layer builds it. */
typedef struct _I2C_TRANSFER {
    ULONG   Address;        /* 7-bit target address */
    PULONG  Buffer;
    ULONG   Length;
    BOOLEAN IsRead;
    BOOLEAN Aborted;
} I2C_TRANSFER, *PI2C_TRANSFER;

/* ------------------------------------------------------------------ */
/* Controller hardware layer                                           */
/* ------------------------------------------------------------------ */

/* GetGeneration (0x3738). GAP: the decision input is not recovered; the
 * generation only selects timing constants in the original. */
static I2C_GENERATION
GetGeneration(VOID)
{
    return I2cGeneration1;
}

/* ControllerInitialize (0x1854): map and program the controller.
 * GAP: register programming sequence not recovered. */
static NTSTATUS
ControllerInitialize(_In_ PHYSICAL_ADDRESS Base, _In_ ULONG Length,
                     _Out_ PI2C_CONTROLLER *ControllerOut)
{
    PI2C_CONTROLLER controller;

    controller = (PI2C_CONTROLLER)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                  sizeof(I2C_CONTROLLER),
                                                  I2C_POOL_TAG);
    if (controller == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlZeroMemory(controller, sizeof(*controller));
    controller->Registers = MmMapIoSpaceEx(Base, Length, PAGE_READWRITE | PAGE_NOCACHE);
    if (controller->Registers == NULL) {
        ExFreePoolWithTag(controller, I2C_POOL_TAG);
        return STATUS_UNSUCCESSFUL;
    }
    controller->RegisterLength = Length;
    controller->Generation = GetGeneration();
    *ControllerOut = controller;
    return STATUS_SUCCESS;
}

/* ControllerUninitialize (0x1d34). */
static VOID
ControllerUninitialize(_In_ PI2C_CONTROLLER Controller)
{
    if (Controller == NULL) {
        return;
    }
    if (Controller->Registers != NULL) {
        MmUnmapIoSpace(Controller->Registers, Controller->RegisterLength);
    }
    ExFreePoolWithTag(Controller, I2C_POOL_TAG);
}

/* ControllerEnableController (0x15bc) / DisableController (0x136c).
 * GAP: the enable/disable register writes are not recovered. */
static NTSTATUS
ControllerEnableController(_Inout_ PI2C_CONTROLLER Controller)
{
    Controller->Enabled = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
ControllerDisableController(_Inout_ PI2C_CONTROLLER Controller)
{
    Controller->Enabled = FALSE;
    return STATUS_SUCCESS;
}

/* ControllerEnableInterrupts (0x1704) / ControllerDisableInterrupts (0x14a4). */
static NTSTATUS
ControllerEnableInterrupts(_Inout_ PI2C_CONTROLLER Controller)
{
    Controller->InterruptsEnabled = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS
ControllerDisableInterrupts(_Inout_ PI2C_CONTROLLER Controller)
{
    Controller->InterruptsEnabled = FALSE;
    return STATUS_SUCCESS;
}

/* ControllerConfigureForTransfer (0x1260): program address/length/direction.
 * GAP: register field layout not recovered. */
static NTSTATUS
ControllerConfigureForTransfer(_In_ PI2C_CONTROLLER Controller,
                               _In_ PI2C_TRANSFER Transfer)
{
    UNREFERENCED_PARAMETER(Controller);
    UNREFERENCED_PARAMETER(Transfer);
    return STATUS_SUCCESS;
}

/* ControllerCompleteTransfer (0x1000): read the result out of the status
 * register and translate to an NTSTATUS. GAP: status bit meanings. */
static NTSTATUS
ControllerCompleteTransfer(_In_ PI2C_CONTROLLER Controller,
                           _In_ PI2C_TRANSFER Transfer)
{
    UNREFERENCED_PARAMETER(Controller);
    return Transfer->Aborted ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

/* ControllerProcessInterrupts (0x1ab8) — called from OnInterruptDpc. */
static NTSTATUS
ControllerProcessInterrupts(_In_ PI2C_CONTROLLER Controller)
{
    UNREFERENCED_PARAMETER(Controller);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* I2C protocol layer                                                  */
/* ------------------------------------------------------------------ */

/* I2CHandleTxAbort (0x1e78). */
static VOID
I2CHandleTxAbort(_Inout_ PI2C_TRANSFER Transfer)
{
    Transfer->Aborted = TRUE;
}

/* I2CWaitForNoActivity (0x23d0): poll the activity bit with stall-based
 * backoff (KeStallExecutionProcessor is imported from HAL for exactly this). */
static NTSTATUS
I2CWaitForNoActivity(_In_ PI2C_CONTROLLER Controller, _In_ ULONG StallUs)
{
    ULONG i;

    UNREFERENCED_PARAMETER(Controller);
    for (i = 0; i < I2C_STALL_LOOP; i++) {
        /* GAP: activity bit test; treated as immediately idle here. */
        KeStallExecutionProcessor(StallUs);
        return STATUS_SUCCESS;
    }
    return STATUS_IO_TIMEOUT;
}

/* I2CReadData (0x2170) / I2CXferData (0x2794) / I2CXfer (0x24a4) /
 * I2CPostXfer (0x1ff8): the transfer engine. The C model keeps the call order
 * recovered from the symbol layer; the register-level byte pumping is GAP. */
static NTSTATUS
I2CXferData(_Inout_ PI2C_CONTROLLER Controller, _Inout_ PI2C_TRANSFER Transfer)
{
    NTSTATUS status;

    status = ControllerConfigureForTransfer(Controller, Transfer);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = I2CWaitForNoActivity(Controller, 100);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    return ControllerCompleteTransfer(Controller, Transfer);
}

static NTSTATUS
I2CReadData(_Inout_ PI2C_CONTROLLER Controller, _Inout_ PI2C_TRANSFER Transfer)
{
    Transfer->IsRead = TRUE;
    return I2CXferData(Controller, Transfer);
}

static VOID
I2CPostXfer(_Inout_ PI2C_TRANSFER Transfer, _In_ NTSTATUS Status)
{
    if (Status == STATUS_IO_TIMEOUT) {
        I2CHandleTxAbort(Transfer);
    }
}

static NTSTATUS
I2CXfer(_Inout_ PI2C_CONTROLLER Controller, _Inout_ PI2C_TRANSFER Transfer)
{
    NTSTATUS status = Transfer->IsRead
        ? I2CReadData(Controller, Transfer)
        : I2CXferData(Controller, Transfer);

    I2CPostXfer(Transfer, status);
    return status;
}

/* ------------------------------------------------------------------ */
/* Pbc* request layer                                                  */
/* ------------------------------------------------------------------ */

/* PbcRequestValidate (0x689c): length/address sanity. */
static NTSTATUS
PbcRequestValidate(_In_ PI2C_TRANSFER Transfer)
{
    if (Transfer->Address > 0x7f || Transfer->Length == 0 ||
        Transfer->Length > I2C_MAX_TRANSFER) {
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

/* PbcRequestConfigureForIndex (0x6178) / ConfigureForNonSequence (0x6394). */
static NTSTATUS
PbcRequestConfigureForIndex(_Inout_ PI2C_CONTROLLER Controller,
                            _Inout_ PI2C_TRANSFER Transfer)
{
    Controller->Index = 0;          /* GAP: index extraction from the SpbCx request */
    return PbcRequestValidate(Transfer);
}

static NTSTATUS
PbcRequestConfigureForNonSequence(_Inout_ PI2C_TRANSFER Transfer)
{
    return PbcRequestValidate(Transfer);
}

/* PbcRequestDoTransfer (0x672c). */
static NTSTATUS
PbcRequestDoTransfer(_Inout_ PI2C_CONTROLLER Controller, _Inout_ PI2C_TRANSFER Transfer)
{
    return I2CXfer(Controller, Transfer);
}

/* PbcRequestComplete (0x601c): completes the SpbCx request with the status. */
static VOID
PbcRequestComplete(_In_ PVOID Request, _In_ NTSTATUS Status)
{
    UNREFERENCED_PARAMETER(Request);
    UNREFERENCED_PARAMETER(Status);
    /* GAP: WdfRequestCompleteWithInformation on the SpbCx request. */
}

/* PbcTargetGetSettings (0x6a48): per-target connection settings from SpbCx. */
static NTSTATUS
PbcTargetGetSettings(_In_ PVOID Target, _Out_ PULONG BusSpeed)
{
    UNREFERENCED_PARAMETER(Target);
    *BusSpeed = 100000;              /* 100 kHz default */
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reset bypass                                                        */
/* ------------------------------------------------------------------ */

/* AllocResetIrp (0x3578) / SendDownResetIrp (0x6f58) / ResetIrpIoCompletion
 * (0x6d48) / FreeResetIrp (0x366c): build an IOCTL for the parent stack, send it
 * synchronously and free it. GAP: the IOCTL code and request body. */
static NTSTATUS
ResetI2CController(_In_ PI2C_EXTENSION Ext)
{
    KEVENT event;
    PIRP irp;
    NTSTATUS status;
    PIO_STACK_LOCATION stack;

    if (Ext->LowerDevice == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    irp = IoAllocateIrp(Ext->LowerDevice->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    stack->MinorFunction = 0;
    stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_ACPI_RESET;  /* GAP code */
    stack->Parameters.DeviceIoControl.InputBufferLength = 0;
    stack->Parameters.DeviceIoControl.OutputBufferLength = 0;
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    irp->IoStatus.Information = 0;
    status = IoCallDriver(Ext->LowerDevice, irp);
    IoFreeIrp(irp);
    UNREFERENCED_PARAMETER(event);   /* asynchronous completion path omitted */
    return status;
}

/* ------------------------------------------------------------------ */
/* SpbCx / power callbacks                                             */
/* ------------------------------------------------------------------ */

static VOID NTAPI
OnMonitorPowerSettingCallback(_In_ PVOID Context, _In_ PVOID SettingGuid,
                              _In_ PVOID Value, _In_ ULONG ValueLength)
{
    UNREFERENCED_PARAMETER(SettingGuid);
    UNREFERENCED_PARAMETER(Value);
    UNREFERENCED_PARAMETER(ValueLength);
    /* GAP: the concrete action (likely a bus-speed drop while the monitor is
     * off) is not recovered. */
    UNREFERENCED_PARAMETER(Context);
}

static NTSTATUS
OnPrepareHardware(_Inout_ PI2C_EXTENSION Ext, _In_ PCM_RESOURCE_LIST Resources)
{
    PCM_FULL_RESOURCE_DESCRIPTOR full;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR partial;
    PHYSICAL_ADDRESS base;
    ULONG length = 0;
    ULONG i, j;

    if (Resources == NULL || Resources->Count == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    base.QuadPart = 0;
    full = &Resources->List[0];
    for (i = 0; i < Resources->Count; i++) {
        partial = full->PartialResourceList.PartialDescriptors;
        for (j = 0; j < full->PartialResourceList.Count; j++, partial++) {
            if (partial->Type == CmResourceTypeMemory && length == 0) {
                base = partial->u.Memory.Start;
                length = partial->u.Memory.Length;
            }
        }
        full++;
    }
    if (length == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    return ControllerInitialize(base, length, &Ext->Controller);
}

static NTSTATUS
OnReleaseHardware(_Inout_ PI2C_EXTENSION Ext)
{
    if (Ext->Controller != NULL) {
        (VOID)ControllerDisableInterrupts(Ext->Controller);
        (VOID)ControllerDisableController(Ext->Controller);
        ControllerUninitialize(Ext->Controller);
        Ext->Controller = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
OnD0Entry(_Inout_ PI2C_EXTENSION Ext)
{
    if (Ext->Controller == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)ControllerEnableController(Ext->Controller);
    (VOID)ControllerEnableInterrupts(Ext->Controller);
    return STATUS_SUCCESS;
}

static NTSTATUS
OnD0Exit(_Inout_ PI2C_EXTENSION Ext)
{
    if (Ext->Controller == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    (VOID)ControllerDisableInterrupts(Ext->Controller);
    (VOID)ControllerDisableController(Ext->Controller);
    return STATUS_SUCCESS;
}

static BOOLEAN
OnInterruptIsr(_Inout_ PI2C_EXTENSION Ext)
{
    UNREFERENCED_PARAMETER(Ext);
    return TRUE;                    /* GAP: status-register acknowledgement */
}

static VOID
OnInterruptDpc(_Inout_ PI2C_EXTENSION Ext)
{
    if (Ext->Controller != NULL) {
        (VOID)ControllerProcessInterrupts(Ext->Controller);
    }
}

/* SpbCx request entry points. */
static NTSTATUS
OnIoRequest(_Inout_ PI2C_EXTENSION Ext, _In_ BOOLEAN IsRead)
{
    I2C_TRANSFER transfer;
    NTSTATUS status;

    RtlZeroMemory(&transfer, sizeof(transfer));
    transfer.IsRead = IsRead;
    status = PbcRequestValidate(&transfer);
    if (!NT_SUCCESS(status)) {
        PbcRequestComplete(NULL, status);
        return status;
    }
    status = PbcRequestDoTransfer(Ext->Controller, &transfer);
    PbcRequestComplete(NULL, status);
    return status;
}

static NTSTATUS
OnSequence(_Inout_ PI2C_EXTENSION Ext)
{
    return OnIoRequest(Ext, FALSE);      /* GAP: sequence = multi-transfer batch */
}

/* ------------------------------------------------------------------ */
/* Driver / device lifecycle                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
OnDeviceAdd(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT device = NULL;
    PI2C_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(I2C_EXTENSION), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ext = (PI2C_EXTENSION)device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self = device;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(device, Pdo);
    if (ext->LowerDevice == NULL) {
        IoDeleteDevice(device);
        return STATUS_UNSUCCESSFUL;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
I2cPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PI2C_EXTENSION ext = (PI2C_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
        status = OnPrepareHardware(ext,
                                   stack->Parameters.StartDevice.AllocatedResourcesTranslated);
        if (!NT_SUCCESS(status)) {
            Irp->IoStatus.Status = status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return status;
        }
        break;

    case IRP_MN_REMOVE_DEVICE:
        (VOID)OnReleaseHardware(ext);
        IoSkipCurrentIrpStackLocation(Irp);
        status = IofCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->Self);
        return status;

    default:
        break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IofCallDriver(ext->LowerDevice, Irp);
}

static VOID NTAPI
OnDriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* WppCleanupKm omitted per project methodology. */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the SpbCx callback roster and the reset bypass reachable: in the
     * original they are wired through the SpbCx class extension (GAP). */
    (VOID)&OnD0Entry;
    (VOID)&OnD0Exit;
    (VOID)&OnInterruptIsr;
    (VOID)&OnInterruptDpc;
    (VOID)&OnSequence;
    (VOID)&OnMonitorPowerSettingCallback;
    (VOID)&PbcRequestConfigureForIndex;
    (VOID)&PbcRequestConfigureForNonSequence;
    (VOID)&PbcTargetGetSettings;
    (VOID)&ResetI2CController;

    DriverObject->DriverUnload = OnDriverUnload;
    DriverObject->DriverExtension->AddDevice = OnDeviceAdd;
    DriverObject->MajorFunction[IRP_MJ_PNP] = I2cPnpDispatch;
    return STATUS_SUCCESS;
}
