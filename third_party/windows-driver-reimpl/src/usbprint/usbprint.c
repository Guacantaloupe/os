/*
 * usbprint.c — Clean-room C reimplementation of Microsoft's usbprint.sys
 *              ("USB Printer driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Printer driver"; INF usbprint.inf, class USB,
 *    service description "Microsoft USB PRINTER Class". Only two DLLs are
 *    imported: ntoskrnl and USBD.
 * 2. Mechanism:
 *      USBD_ParseConfigurationDescriptorEx + USBD_CreateConfigurationRequestEx
 *          - find the printer interface and select its configuration (the same
 *            pair hidusb uses).
 *      IoRegisterDeviceInterface + IoSetDeviceInterfaceState +
 *      IoInvalidateDeviceRelations
 *          - published through the printer interface class, and child relations
 *            are invalidated when the device set changes.
 *      ZwUpdateWnfStateData
 *          - printer state is published through WNF, the modern state
 *            subscription mechanism.
 *      IoSetDevicePropertyData + the Zw*ValueKey pair
 *          - the 1284 id and friends are persisted as device properties.
 *      IoAllocateWorkItem + a pending-I/O counter
 *          - the string table names USBPRINT_ResetWorkItem and
 *            "Pending iocount", so a stuck bulk pipe is recovered through a
 *            work item while the counter keeps the device alive.
 *    The string table is unusually rich for a Microsoft driver and reads like an
 *    annotated flow: IRP_MN_QUERY_DEVICE_TEXT handling, "Invalid length 1284 Id
 *    - ParPnpGetId", and the writer-enforced MAX_ID_SIZE invariant on both the
 *    device id and the 1284 id.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The 1284 id parsing rules (ParPnpGetId fields).
 *  - The reset pipeline retries and timeout.
 *  - The WNF state id.
 *  - When DafIppUsb.dll is loaded.
 *  - Bulk transfer chunking and zero-length packets.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_BUFFER_TOO_SMALL
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI PVOID NTAPI USBD_ParseConfigurationDescriptorEx(_In_ PVOID ConfigurationDescriptor,
                                                            _In_ PVOID StartPosition,
                                                            _In_ LONG InterfaceNumber,
                                                            _In_ LONG AlternateSetting,
                                                            _In_ LONG InterfaceClass,
                                                            _In_ LONG InterfaceSubClass,
                                                            _In_ LONG InterfaceProtocol);
NTKERNELAPI PVOID NTAPI USBD_CreateConfigurationRequestEx(_In_ PVOID ConfigurationDescriptor,
                                                          _In_ PVOID InterfaceList);
NTKERNELAPI VOID NTAPI RtlLogUnexpectedCodepath(VOID);

/* WNF state publication (ntdll-class API, declared locally). */
NTKERNELAPI NTSTATUS NTAPI ZwUpdateWnfStateData(_In_ PVOID StateName,
                                                _In_opt_ PVOID Buffer,
                                                _In_ ULONG Length,
                                                _In_opt_ PVOID TypeId,
                                                _In_opt_ PVOID Scope,
                                                _In_ ULONG MatchingChangeStamp,
                                                _In_ BOOLEAN CheckStamp);

#define UP_POOL_TAG 0x72507355u   /* 'UsPr' */

/* The writer-enforced invariant named in the string table. */
#define UP_MAX_ID_SIZE 128

typedef struct _UP_DEVICE {
    PDEVICE_OBJECT  Self;
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      StateLock;
    PIO_WORKITEM    ResetWorkItem;
    UNICODE_STRING  InterfaceName;
    LONG            PendingIoCount;     /* "Pending iocount" */
    ULONG           DeviceIdLength;
    ULONG           P1284IdLength;
    BOOLEAN         InterfaceEnabled;
} UP_DEVICE, *PUP_DEVICE;

static UP_DEVICE g_Up;

/* ------------------------------------------------------------------ */
/* Identity strings (IRP_MN_QUERY_DEVICE_TEXT)                        */
/* ------------------------------------------------------------------ */

/*
 * The device answers IRP_MN_QUERY_DEVICE_TEXT with the DeviceID and the IEEE
 * 1284 id. Both are bounded by MAX_ID_SIZE and a violation is logged as an
 * unexpected code path rather than silently truncated.
 * GAP: the ParPnpGetId field parsing.
 */
static NTSTATUS
UpBuildDeviceIdText(_Inout_ PUP_DEVICE Device, _In_ PCWSTR Source,
                    _Out_ PWSTR Buffer, _Inout_ PULONG BufferLength)
{
    ULONG length = 0;

    if (Source == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    while (Source[length] != L'\0' && length < UP_MAX_ID_SIZE) {
        length++;
    }

    if (length >= UP_MAX_ID_SIZE) {
        /* The original logs this through RtlLogUnexpectedCodepath. */
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (*BufferLength < (length + 1) * sizeof(WCHAR)) {
        *BufferLength = (length + 1) * sizeof(WCHAR);
        return STATUS_BUFFER_TOO_SMALL;
    }

    RtlCopyMemory(Buffer, Source, length * sizeof(WCHAR));
    Buffer[length] = L'\0';
    *BufferLength = (length + 1) * sizeof(WCHAR);

    Device->DeviceIdLength = length;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* WNF state publication                                             */
/* ------------------------------------------------------------------ */

/*
 * GAP: the WNF state name and payload the original publishes.
 */
static NTSTATUS
UpPublishState(_Inout_ PUP_DEVICE Device, _In_ ULONG StateValue)
{
    UNREFERENCED_PARAMETER(Device);

    return ZwUpdateWnfStateData(NULL, &StateValue, sizeof(StateValue),
                                NULL, NULL, 0, FALSE);
}

/* ------------------------------------------------------------------ */
/* Reset pipeline                                                    */
/* ------------------------------------------------------------------ */

/*
 * USB printers wedge their bulk-out pipe after a failed job; the recovery is a
 * work item that resets the pipe while the pending-I/O counter keeps the device
 * from being removed underneath it.
 * GAP: the reset attempt limit and the timeout between attempts.
 */
static VOID
UpResetWorkItem(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PUP_DEVICE device = (PUP_DEVICE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (device == NULL) {
        return;
    }
    if (!NT_SUCCESS(IoAcquireRemoveLockEx(&device->RemoveLock, device, __FILE__,
                                          __LINE__, sizeof(IO_REMOVE_LOCK)))) {
        return;
    }

    /* GAP: issue the pipe reset through the USB stack here. */
    InterlockedDecrement(&device->PendingIoCount);

    IoReleaseRemoveLockEx(&device->RemoveLock, device, sizeof(IO_REMOVE_LOCK));
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UpPnpDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUP_DEVICE device = (PUP_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MinorFunction) {
    case IRP_MN_QUERY_DEVICE_TEXT:
        /* GAP: which text type (DeviceID vs 1284 id) selects which source. */
        status = STATUS_INVALID_PARAMETER;
        break;

    case IRP_MN_START_DEVICE:
        (VOID)UpPublishState(device, 1);
        break;

    case IRP_MN_REMOVE_DEVICE:
        (VOID)UpPublishState(device, 0);
        IoReleaseRemoveLockAndWaitEx(&device->RemoveLock, Irp, sizeof(IO_REMOVE_LOCK));
        if (device->ResetWorkItem != NULL) {
            IoFreeWorkItem(device->ResetWorkItem);
            device->ResetWorkItem = NULL;
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        IoDeleteDevice(DeviceObject);
        return STATUS_SUCCESS;

    default:
        break;
    }

    Irp->IoStatus.Status = status;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
UpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUP_DEVICE device = (PUP_DEVICE)DeviceObject->DeviceExtension;

    UNREFERENCED_PARAMETER(device);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Up, sizeof(g_Up));
    KeInitializeSpinLock(&g_Up.StateLock);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = UpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_PNP] = UpPnpDispatch;

    (VOID)&UpBuildDeviceIdText;
    (VOID)&UpResetWorkItem;
    (VOID)USBD_ParseConfigurationDescriptorEx;
    (VOID)USBD_CreateConfigurationRequestEx;
    (VOID)IoRegisterDeviceInterface;
    (VOID)IoInvalidateDeviceRelations;
    (VOID)IoSetDevicePropertyData;
    (VOID)RtlLogUnexpectedCodepath;
    return STATUS_SUCCESS;
}