/*
 * fdc.c — Clean-room C reimplementation of Microsoft's fdc.sys
 *         ("Floppy Disk Controller Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Floppy Disk Controller Driver"; every import comes
 *    from ntoskrnl, so this is a monolithic controller driver with no class
 *    driver above or below it.
 * 2. Mechanism, grouped:
 *      IoConnectInterrupt + KeSynchronizeExecution
 *          - an ISR plus serialised execution at DIRQL. The floppy controller's
 *            registers are shared by the ISR and the request path, so every
 *            access has to be synchronised, not just locked.
 *      IoStartPacket + IoStartNextPacket + IoSetStartIoAttributes
 *          - the classic StartIo queue: one request at a time, which is a hard
 *            property of the hardware.
 *      IoInitializeTimer + IoStartTimer + IoStopTimer
 *          - motor-off delay: the drive stays spinning for a while after a
 *            request and is then powered down by a timer.
 *      IoGetDmaAdapter + IoAllocateMdl + MmBuildMdlForNonPagedPool
 *          - ISA DMA channel 2; the buffer must be described by an MDL.
 *      PoCallDriver + PoRequestPowerIrp - power forwarding and self-requests.
 * 3. This is a skeleton-level reconstruction: 21 KB of .text collapses to the
 *    device setup, the ISR, the queue and the motor timer.
 *
 * Documented gaps (marked inline):
 *  - Controller register offsets (DOR/MSR/FIFO/CCR) and the command encoding.
 *  - The per-phase timeouts (seek, spin-up, motor-off).
 *  - The geometry/media parameter structure.
 *  - DMA segmentation and EOP handling.
 *  - The error-code to NTSTATUS mapping table.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

#define FD_POOL_TAG 0x63646646u   /* 'Ffdc' */

/* Controller registers: GAP, named so they can be filled from disassembly. */
#define FD_DOR 0   /* digital output */
#define FD_MSR 1   /* main status */
#define FD_FIFO 2  /* data */
#define FD_CCR 3   /* configuration control */

typedef struct _FD_DEVICE {
    PDEVICE_OBJECT   Self;
    PDEVICE_OBJECT   LowerDevice;
    PKINTERRUPT      Interrupt;
    KTIMER           MotorTimer;        /* IoInitializeTimer */
    KDPC             MotorDpc;
    KSPIN_LOCK       StateLock;
    PDMA_ADAPTER     DmaAdapter;        /* IoGetDmaAdapter */
    PVOID            ControllerBase;
    ULONG            MotorState;
    BOOLEAN          InterruptConnected;
} FD_DEVICE, *PFD_DEVICE;

static FD_DEVICE g_Fd;

/* ------------------------------------------------------------------ */
/* Register access (must run synchronised with the ISR)               */
/* ------------------------------------------------------------------ */

static UCHAR
FdReadRegister(_In_ PFD_DEVICE Device, _In_ ULONG Index)
{
    if (Device->ControllerBase == NULL) {
        return 0;
    }
    return *((PUCHAR)Device->ControllerBase + Index);
}

static VOID
FdWriteRegister(_In_ PFD_DEVICE Device, _In_ ULONG Index, _In_ UCHAR Value)
{
    if (Device->ControllerBase != NULL) {
        *((PUCHAR)Device->ControllerBase + Index) = Value;
    }
}

/* ------------------------------------------------------------------ */
/* ISR                                                                */
/* ------------------------------------------------------------------ */

/*
 * The ISR runs at DIRQL; the request path reaches the controller through
 * KeSynchronizeExecution so the two never interleave.
 */
static BOOLEAN
FdInterruptService(_In_ PKINTERRUPT Interrupt, _In_opt_ PVOID Context)
{
    PFD_DEVICE device = (PFD_DEVICE)Context;
    UCHAR status;

    UNREFERENCED_PARAMETER(Interrupt);

    status = FdReadRegister(device, FD_MSR);
    if ((status & 0x80) == 0) {
        return FALSE;               /* not ours */
    }

    /* GAP: the per-phase state machine (seek / read / write / format). */
    FdWriteRegister(device, FD_FIFO, 0);

    /* A completed request restarts the motor-off timer. */
    IoStartTimer(device->Self);
    return TRUE;
}

/* Wrapper used by the request path so the access is serialised with the ISR. */
static BOOLEAN
FdSynchronizedReset(_In_ PVOID Context)
{
    PFD_DEVICE device = (PFD_DEVICE)Context;

    FdWriteRegister(device, FD_DOR, 0);
    (VOID)FdReadRegister(device, FD_MSR);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Motor timer                                                        */
/* ------------------------------------------------------------------ */

/*
 * Motor-off delay: the drive keeps spinning after the last request and is
 * powered down by a timer. This is why the driver imports the Io*timer* set.
 * GAP: the delay value.
 */
static VOID
FdMotorTimeout(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PFD_DEVICE device = (PFD_DEVICE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (device == NULL) {
        return;
    }
    device->MotorState = 0;
    FdWriteRegister(device, FD_DOR, 0);
}

/* ------------------------------------------------------------------ */
/* StartIo                                                            */
/* ------------------------------------------------------------------ */

/* GAP: the command dispatch per IRP. */
static VOID
FdStartIo(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PFD_DEVICE device = (PFD_DEVICE)DeviceObject->DeviceExtension;
    NTSTATUS status = STATUS_UNSUCCESSFUL;

    /* Everything below touches the controller, so do it synchronised. */
    (VOID)KeSynchronizeExecution(device->Interrupt, FdSynchronizedReset, device);

    /* GAP: build and issue the controller command for this request. */
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IoStartNextPacket(DeviceObject, TRUE);
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Power                                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FdPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PFD_DEVICE device = (PFD_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(device->LowerDevice, Irp);
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
FdAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PFD_DEVICE device;
    DEVICE_DESCRIPTION description;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(FD_DEVICE), NULL,
                            FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PFD_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* ISA DMA channel 2 for the floppy controller. */
    RtlZeroMemory(&description, sizeof(description));
    description.Version = DEVICE_DESCRIPTION_VERSION;
    description.Master = FALSE;
    description.ScatterGather = FALSE;
    description.DemandMode = FALSE;
    description.AutoInitialize = TRUE;
    description.BusNumber = 0;
    description.InterfaceType = Isa;
    description.DmaChannel = 2;
    description.MaximumLength = 0x10000;
    device->DmaAdapter = IoGetDmaAdapter(Pdo, &description, NULL);
    if (device->DmaAdapter != NULL) {
        device->DmaAdapter->DmaOperations = device->DmaAdapter->DmaOperations;
    }

    IoInitializeTimer(deviceObject, FdMotorTimeout, device);

    deviceObject->Flags |= DO_BUFFERED_IO;
    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PFD_DEVICE device = &g_Fd;
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(device, sizeof(*device));

    /* GAP: the registry-read media parameters (RtlQueryRegistryValues) and the
     * geometry structure are not recovered. */
    DriverObject->DriverExtension->AddDevice = FdAddDevice;
    DriverObject->MajorFunction[IRP_MJ_POWER] = FdPowerDispatch;
    DriverObject->DriverStartIo = FdStartIo;

    (VOID)&FdInterruptService;
    (VOID)&FdMotorTimeout;
    (VOID)&FdStartIo;
    (VOID)&IoStartPacket;
    (VOID)&IoWriteErrorLogEntry;
    return STATUS_SUCCESS;
}