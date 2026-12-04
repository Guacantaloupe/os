/*
 * usbscan.c — Clean-room C reimplementation of Microsoft's usbscan.sys
 *             ("USB Scanner Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Scanner Driver"; INF sti.inf, class Image; only
 *    two DLLs are imported (ntoskrnl 61, USBD 3).
 * 2. Mechanism:
 *      strings \Device\Usbscan%d and \DosDevices\Usbscan%d
 *          - one device plus one DOS link per scanner.
 *      strings TimeoutEvent, TimeoutRead, TimeoutWrite together with the timer
 *      imports (KeSetTimer, KeCancelTimer, KeReadStateTimer) and the DPC pair
 *          - READ and WRITE each get their own timeout. A scanner's bulk read can
 *            wait a long time, so a single shared timeout would be wrong.
 *      IoIs32bitProcess
 *          - the IOCTL structures carry pointers, so a 32-bit caller has to be
 *            detected and the structure interpreted at its own width.
 *      ProbeForRead + __C_specific_handler
 *          - the user structure is validated before use.
 *      USBD_ParseDescriptors / ParseConfigurationDescriptorEx /
 *      CreateConfigurationRequestEx
 *          - endpoint configuration for the bulk pipes.
 *      IoRegisterDeviceInterface + IoSetDeviceInterfaceState
 *          - the STI (still image) interface is published.
 *      MmMapLockedPagesSpecifyCache - a scanned image is mapped rather than
 *          copied.
 *      CreateFileName - the default file name template for scan results.
 * 3. Skeleton-level: 15 KB of .text, IOCTL details are gaps.
 *
 * Documented gaps (marked inline):
 *  - The IOCTL set and the 32/64-bit structure conversion.
 *  - The CreateFileName template.
 *  - The default timeout values and whether they are configurable.
 *  - Bulk packet fragmentation and short-packet handling.
 *  - The STI interface GUID.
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

#define UC_POOL_TAG 0x6e537355u   /* 'UsSn' */
#define UC_DEVICE_NAME_MAX 40

/* Default timeouts, in milliseconds. GAP: the real defaults. */
#define UC_TIMEOUT_READ_MS 5000
#define UC_TIMEOUT_WRITE_MS 2000

typedef struct _UC_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      StateLock;
    KTIMER          ReadTimer;          /* TimeoutRead */
    KTIMER          WriteTimer;         /* TimeoutWrite */
    KDPC            ReadDpc;
    KDPC            WriteDpc;
    KEVENT          TimeoutEvent;       /* TimeoutEvent */
    PIO_WORKITEM    WorkItem;
    UNICODE_STRING  DeviceName;
    UNICODE_STRING  LinkName;
    UNICODE_STRING  InterfaceName;
    ULONG           DeviceIndex;
    BOOLEAN         ReadTimedOut;
    BOOLEAN         WriteTimedOut;
    BOOLEAN         CallerIs32Bit;
} UC_DEVICE, *PUC_DEVICE;

static UC_DEVICE g_Uc;

/* ------------------------------------------------------------------ */
/* Device naming: \Device\Usbscan<index>                              */
/* ------------------------------------------------------------------ */

static VOID
UcBuildNames(_Inout_ PUC_DEVICE Device, _In_ ULONG Index)
{
    static WCHAR deviceBuffer[UC_DEVICE_NAME_MAX];
    static WCHAR linkBuffer[UC_DEVICE_NAME_MAX];
    static const WCHAR devicePrefix[] = L"\\Device\\Usbscan";
    static const WCHAR linkPrefix[] = L"\\DosDevices\\Usbscan";
    ULONG i;
    ULONG length;

    for (i = 0; i < UC_DEVICE_NAME_MAX - 4 && devicePrefix[i] != L'\0'; i++) {
        deviceBuffer[i] = devicePrefix[i];
    }
    length = i;
    deviceBuffer[length++] = (WCHAR)(L'0' + (Index % 10));
    deviceBuffer[length] = L'\0';
    Device->DeviceName.Buffer = deviceBuffer;
    Device->DeviceName.Length = (USHORT)(length * sizeof(WCHAR));
    Device->DeviceName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));

    for (i = 0; i < UC_DEVICE_NAME_MAX - 4 && linkPrefix[i] != L'\0'; i++) {
        linkBuffer[i] = linkPrefix[i];
    }
    length = i;
    linkBuffer[length++] = (WCHAR)(L'0' + (Index % 10));
    linkBuffer[length] = L'\0';
    Device->LinkName.Buffer = linkBuffer;
    Device->LinkName.Length = (USHORT)(length * sizeof(WCHAR));
    Device->LinkName.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));

    Device->DeviceIndex = Index;
}

/* ------------------------------------------------------------------ */
/* Per-direction timeouts                                             */
/* ------------------------------------------------------------------ */

/*
 * Read and write have separate timers and separate flags; a bulk read timing out
 * must not discard a pending write.
 * GAP: what the timeout handler actually tears down.
 */
static VOID
UcReadTimeoutDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PUC_DEVICE device = (PUC_DEVICE)Context;
    KIRQL irql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (device == NULL) {
        return;
    }
    KeAcquireSpinLock(&device->StateLock, &irql);
    device->ReadTimedOut = TRUE;
    KeReleaseSpinLock(&device->StateLock, irql);

    KeSetEvent(&device->TimeoutEvent, IO_NO_INCREMENT, FALSE);
}

static VOID
UcWriteTimeoutDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PUC_DEVICE device = (PUC_DEVICE)Context;
    KIRQL irql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (device == NULL) {
        return;
    }
    KeAcquireSpinLock(&device->StateLock, &irql);
    device->WriteTimedOut = TRUE;
    KeReleaseSpinLock(&device->StateLock, irql);
}

static VOID
UcArmTimeout(_Inout_ PUC_DEVICE Device, _In_ BOOLEAN Read)
{
    LARGE_INTEGER due;

    if (Read) {
        due.QuadPart = -((LONGLONG)UC_TIMEOUT_READ_MS * 10000);
        KeSetTimer(&Device->ReadTimer, due, &Device->ReadDpc);
    } else {
        due.QuadPart = -((LONGLONG)UC_TIMEOUT_WRITE_MS * 10000);
        KeSetTimer(&Device->WriteTimer, due, &Device->WriteDpc);
    }
}

/* ------------------------------------------------------------------ */
/* IOCTL handling                                                     */
/* ------------------------------------------------------------------ */

/*
 * A 32-bit caller hands in 32-bit pointer fields; the structure has to be
 * interpreted at that width, which is exactly what IoIs32bitProcess answers.
 * GAP: the IOCTL set and the conversion.
 */
static NTSTATUS NTAPI
UcDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUC_DEVICE device = (PUC_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&device->RemoveLock, Irp, __FILE__, __LINE__,
                                   sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    /* Record the caller width; the IOCTL bodies then branch on it. */
    device->CallerIs32Bit = IoIs32bitProcess(Irp) ? TRUE : FALSE;

    if (stack->Parameters.DeviceIoControl.InputBufferLength > 0 &&
        Irp->AssociatedIrp.SystemBuffer != NULL) {
        /* The original wraps this in SEH (__C_specific_handler is imported);
         * gcc has no SEH keywords, so the probe is called directly and a bad
         * pointer surfaces as an exception rather than a status. */
        ProbeForRead(Irp->AssociatedIrp.SystemBuffer,
                     stack->Parameters.DeviceIoControl.InputBufferLength,
                     sizeof(UCHAR));
    }

    UcArmTimeout(device, TRUE);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLockEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
UcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUC_DEVICE device = (PUC_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
UcPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUC_DEVICE device = (PUC_DEVICE)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(device->LowerDevice, Irp);
    }
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UcAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUC_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(UC_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PUC_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    KeInitializeSpinLock(&device->StateLock);
    IoInitializeRemoveLockEx(&device->RemoveLock, UC_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    KeInitializeEvent(&device->TimeoutEvent, NotificationEvent, FALSE);
    KeInitializeTimer(&device->ReadTimer);
    KeInitializeTimer(&device->WriteTimer);
    KeInitializeDpc(&device->ReadDpc, UcReadTimeoutDpc, device);
    KeInitializeDpc(&device->WriteDpc, UcWriteTimeoutDpc, device);

    /* GAP: the index comes from the device's instance number. */
    UcBuildNames(device, 0);

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    (VOID)IoCreateSymbolicLink(&device->LinkName, &device->DeviceName);

    /* GAP: the STI interface GUID. */
    (VOID)IoRegisterDeviceInterface(Pdo, NULL, NULL, &device->InterfaceName);

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&UcDeviceControl;
    (VOID)&UcPowerDispatch;
    (VOID)IoAllocateWorkItem;
    (VOID)RtlUnicodeStringToInteger;
    (VOID)MmMapLockedPagesSpecifyCache;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uc, sizeof(g_Uc));

    DriverObject->DriverExtension->AddDevice = UcAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = UcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UcDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = UcPowerDispatch;
    return STATUS_SUCCESS;
}