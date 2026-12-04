/*
 * vmbushid.c — Clean-room C reimplementation of Microsoft's vmbushid.sys
 *              ("Microsoft VMBus HID Miniport" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft VMBus HID Miniport"; INF wvmbushid.inf,
 *    class HIDClass ({745A17A0-74D3-11D0-B6FE-00A0C90F57DA}); hardware id
 *    VMBUS\{CFA8B69E-5B4A-4cc0-B98B-8BA1A1F3F95A}. The image has almost no
 *    strings at all (seven printable UTF-16 strings, all version resource), so
 *    the imports carry everything again.
 * 2. Mechanism:
 *      HIDCLASS.SYS!HidRegisterMinidriver
 *          - exactly one HIDCLASS import: this is a HID minidriver. Report
 *            descriptors, collections and the IOCTL surface belong to HIDCLASS.
 *      NO VmbChannel* import at all
 *          - despite the name, the VMBus transport is provided by the parent
 *            bus device. Same phenomenon as hypervideo: a "VMBus" name does not
 *            imply a VMBus channel in the imports.
 *      IoCsqInitialize + IoCsqInsertIrp + IoCsqRemoveNextIrp with the cancel
 *      spin lock pair
 *          - a CANCEL-SAFE QUEUE. HID read requests stay pending for a long
 *            time, so the queue has to own cancellation instead of the driver
 *            writing a cancel routine by hand.
 *      remove-lock trio + PoStartNextPowerIrp/PoSetPowerState/PoCallDriver
 *          - removal safety and the power path.
 *      IoAllocateMdl / MmMapLockedPagesSpecifyCache / MmUnmapLockedPages
 *          - the report buffer is mapped rather than copied.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The HID_MINIDRIVER_REGISTRATION callback set.
 *  - The interface with the parent bus that actually delivers HID reports.
 *  - When the CSQ is drained (work item, DPC or parent callback).
 *  - The power sub-state machine.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* HIDCLASS.SYS: hidclass.h is not in this header set, so the registration block
 * below is a RECONSTRUCTION, not the verified layout. */
typedef struct _VH_MINIDRIVER_REGISTRATION {
    PDRIVER_OBJECT  DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG           RevisionsCompatible;
    PVOID           DriverExtension;
} VH_MINIDRIVER_REGISTRATION, *PVH_MINIDRIVER_REGISTRATION;

typedef NTSTATUS (NTAPI *PHID_REGISTER_MINIDRIVER)(
    _In_ PVH_MINIDRIVER_REGISTRATION MinidriverRegistration);

#define VH_POOL_TAG 0x69486256u   /* 'VbHi' */

typedef struct _VH_DEVICE {
    PDEVICE_OBJECT      Self;
    PDEVICE_OBJECT      LowerDevice;
    IO_REMOVE_LOCK      RemoveLock;
    KSPIN_LOCK          StateLock;
    IO_CSQ              Csq;                /* cancel-safe queue */
    LIST_ENTRY          PendingReads;
    PMDL                ReportMdl;
    PVOID               ReportBuffer;
    ULONG               ReportLength;
} VH_DEVICE, *PVH_DEVICE;

static VH_DEVICE g_Vh;
static VH_MINIDRIVER_REGISTRATION g_VhRegistration;

/* ------------------------------------------------------------------ */
/* Cancel-safe queue                                                  */
/* ------------------------------------------------------------------ */

static VOID
VhCsqInsertIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    PVH_DEVICE device = CONTAINING_RECORD(Csq, VH_DEVICE, Csq);

    InsertTailList(&device->PendingReads, &Irp->Tail.Overlay.ListEntry);
}

static VOID
VhCsqRemoveIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP
VhCsqPeekNextIrp(_In_ PIO_CSQ Csq, _In_opt_ PIRP Irp, _In_opt_ PVOID PeekContext)
{
    PVH_DEVICE device = CONTAINING_RECORD(Csq, VH_DEVICE, Csq);
    PLIST_ENTRY entry;
    PIRP next = NULL;

    UNREFERENCED_PARAMETER(PeekContext);

    entry = (Irp == NULL) ? device->PendingReads.Flink : ((PIRP)Irp)->Tail.Overlay.ListEntry.Flink;
    if (entry != &device->PendingReads) {
        next = CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
    }
    return next;
}

static VOID
VhCsqAcquireLock(_In_ PIO_CSQ Csq, _Out_ PKIRQL Irql)
{
    PVH_DEVICE device = CONTAINING_RECORD(Csq, VH_DEVICE, Csq);

    KeAcquireSpinLock((PKSPIN_LOCK)&device->StateLock, Irql);
}

static VOID
VhCsqReleaseLock(_In_ PIO_CSQ Csq, _In_ KIRQL Irql)
{
    PVH_DEVICE device = CONTAINING_RECORD(Csq, VH_DEVICE, Csq);

    KeReleaseSpinLock((PKSPIN_LOCK)&device->StateLock, Irql);
}

static VOID
VhCsqCompleteCanceledIrp(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Report delivery                                                    */
/* ------------------------------------------------------------------ */

/*
 * Deliver one HID report: complete the oldest queued read with the mapped
 * report buffer. The parent bus drives this in the original.
 * GAP: the parent-bus interface that hands reports over.
 */
static NTSTATUS
VhDeliverReport(_Inout_ PVH_DEVICE Device, _In_ PVOID Report, _In_ ULONG Length)
{
    PIRP irp;
    PVOID mapped;

    if (Device->ReportBuffer == NULL || Length > Device->ReportLength) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlCopyMemory(Device->ReportBuffer, Report, Length);

    irp = IoCsqRemoveNextIrp(&Device->Csq, NULL);
    if (irp == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    mapped = MmMapLockedPagesSpecifyCache(Device->ReportMdl, UserMode, MmCached,
                                          NULL, FALSE, NormalPagePriority);
    if (mapped != NULL) {
        RtlCopyMemory(mapped, Device->ReportBuffer, Length);
        MmUnmapLockedPages(mapped, Device->ReportMdl);
    }

    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = Length;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhRead(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PVH_DEVICE device = (PVH_DEVICE)DeviceObject->DeviceExtension;
    NTSTATUS status;

    status = IoAcquireRemoveLockEx(&device->RemoveLock, Irp, __FILE__, __LINE__,
                                   sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    IoCsqInsertIrp(&device->Csq, Irp, NULL);
    IoReleaseRemoveLockEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
    return STATUS_PENDING;
}

static NTSTATUS NTAPI
VhPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    VH_DEVICE *device = (VH_DEVICE *)DeviceObject->DeviceExtension;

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
VhPowerDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    VH_DEVICE *device = (VH_DEVICE *)DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return PoCallDriver(device->LowerDevice, Irp);
    }
    /* GAP: the device-power state transition; PoSetPowerState takes a POWER_STATE
     * by value and the request has none once the stack location is gone, so the
     * stub only completes. */
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* AddDevice / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VhAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PVH_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(VH_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PVH_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    InitializeListHead(&device->PendingReads);
    IoInitializeRemoveLockEx(&device->RemoveLock, VH_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    /* The cancel-safe queue is what makes long-pending HID reads safe. */
    status = IoCsqInitialize(&device->Csq, VhCsqInsertIrp, VhCsqRemoveIrp,
                             VhCsqPeekNextIrp, VhCsqAcquireLock, VhCsqReleaseLock,
                             VhCsqCompleteCanceledIrp);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING routine;
    PHID_REGISTER_MINIDRIVER hidRegisterMinidriver;
    NTSTATUS status;

    RtlZeroMemory(&g_Vh, sizeof(g_Vh));
    RtlZeroMemory(&g_VhRegistration, sizeof(g_VhRegistration));

    DriverObject->DriverExtension->AddDevice = VhAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VhPassThrough;
    DriverObject->MajorFunction[IRP_MJ_READ] = VhRead;
    DriverObject->MajorFunction[IRP_MJ_POWER] = VhPowerDispatch;

    g_VhRegistration.DriverObject = DriverObject;
    g_VhRegistration.RegistryPath = RegistryPath;
    g_VhRegistration.RevisionsCompatible = 1;

    RtlInitUnicodeString(&routine, L"HidRegisterMinidriver");
    hidRegisterMinidriver = (PHID_REGISTER_MINIDRIVER)MmGetSystemRoutineAddress(&routine);
    if (hidRegisterMinidriver == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = hidRegisterMinidriver(&g_VhRegistration);

    (VOID)&VhDeliverReport;
    (VOID)RtlGetVersion;
    (VOID)IoReuseIrp;
    (VOID)KeAcquireSpinLockRaiseToDpc;
    return status;
}