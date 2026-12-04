/*
 * usbvideo.c — Clean-room C reimplementation of Microsoft's usbvideo.sys
 *              ("USB Video Class Driver" 10.0.26100.9974)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "USB Video Class Driver"; INF usbvideo.inf, class
 *    Camera. Four DLLs, 145 thunks: ntoskrnl (102), HAL (1), ks.sys (39),
 *    USBD (3). Ninety-nine percent of the string table is UVC DESCRIPTOR
 *    VALIDATION ERROR TEXT.
 * 2. Mechanism:
 *      ks.sys (39) - this is a KS filter driver: KsInitializeDriver,
 *          KsCreateFilterFactory, KsPinAcquireProcessingMutex,
 *          KsPinGetLeadingEdgeStreamPointer, KsStreamPointerClone/Advance/
 *          Delete/Unlock, KsRegisterCountedWorker,
 *          KsPinGetReferenceClockInterface, KsPinRegisterPowerCallbacks and
 *          KsMergeAutomationTables.
 *      IoCsqInitialize / IoCsqInsertIrp / IoCsqRemoveNextIrp - cancel-safe
 *          queueing of the video requests.
 *      IoGetDeviceInterfaceAlias - one device exposed under several KS
 *          interfaces (capture, preview).
 *      IoSetDevicePropertyData / IoGetDevicePropertyData /
 *          IoOpenDeviceInterfaceRegistryKey - per-interface properties.
 *      PoRegisterPowerSettingCallback - reacts to system power policy.
 *      KsRegisterCountedWorker + PsCreateSystemThread + KeSetPriorityThread -
 *          the frame pump.
 *    The strings enumerate the UVC descriptor checks by subclass: the control
 *    subclass H264 encoding unit, and the streaming subclass UNCOMPRESSED,
 *    Still Image, Mpeg2TS, FrameBased and Stream Based formats, plus the
 *    InputHeader and classSpecInterfaceDescriptor length checks. So a large part
 *    of this image is a descriptor validator, which is why it is 272 KB.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The field-by-field UVC descriptor validation order.
 *  - KS pin / stream pointer scheduling details.
 *  - MJPEG/H264 frame parsing and synchronisation.
 *  - What the vendor extension control bitmask means.
 *  - The WMI data blocks.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
/* ks.sys and USBD helpers (ks.h and usbdlib.h are absent here). */
NTKERNELAPI NTSTATUS NTAPI KsInitializeDriver(_In_ PDRIVER_OBJECT DriverObject,
                                                 _In_ PUNICODE_STRING RegistryPath,
                                                 _In_opt_ PVOID Initialization);
NTKERNELAPI NTSTATUS NTAPI KsCreateFilterFactory(_In_ PDEVICE_OBJECT DeviceObject,
                                                    _In_ PVOID Descriptor,
                                                    _In_opt_ PCWSTR RefString,
                                                    _In_opt_ PVOID Notify,
                                                    _In_ ULONG Flags);
NTKERNELAPI NTSTATUS NTAPI KsRegisterCountedWorker(_In_ ULONG Type,
                                                       _In_ PVOID Worker,
                                                       _Out_ PVOID *WorkerHandle);
NTKERNELAPI PVOID NTAPI USBD_ParseConfigurationDescriptorEx(_In_ PVOID ConfigurationDescriptor,
                                                               _In_ PVOID StartPosition,
                                                               _In_ LONG InterfaceNumber,
                                                               _In_ LONG AlternateSetting,
                                                               _In_ LONG InterfaceClass,
                                                               _In_ LONG InterfaceSubClass,
                                                               _In_ LONG InterfaceProtocol);

#define UV_POOL_TAG 0x64697655u   /* 'Uvid' */

/* UVC descriptor types and the two subclass groups, from the validation text. */
#define UV_DESC_CONFIGURATION 0x02
#define UV_DESC_INTERFACE     0x04
#define UV_DESC_CLASS_SPECIFIC_INTERFACE 0x24
#define UV_DESC_CLASS_SPECIFIC_ENDPOINT  0x25

#define UV_SC_VIDEOCONTROL 0x01
#define UV_SC_VIDEOSTREAMING 0x02

/* Control-subclass units seen in the strings. */
#define UV_VC_HEADER       0x01
#define UV_VC_INPUT_TERMINAL 0x02
#define UV_VC_OUTPUT_TERMINAL 0x03
#define UV_VC_ENCODING_UNIT 0x06      /* "Invalid H264 Encoding Unit" */

/* Streaming-subclass formats seen in the strings. */
#define UV_VS_INPUT_HEADER 0x01       /* "Invalid InputHeader" */
#define UV_VS_FORMAT_UNCOMPRESSED 0x04
#define UV_VS_FORMAT_MJPEG  0x06
#define UV_VS_FORMAT_MPEG2TS 0x0A
#define UV_VS_FORMAT_FRAME_BASED 0x10
#define UV_VS_FORMAT_STREAM_BASED 0x12

typedef enum _UV_VALIDATION {
    UvOk = 0,
    UvConfigTooShort,
    UvWrongDescriptorType,
    UvBadClassSpecLength,
    UvBadEncodingUnit,
    UvBadInputHeader,
    UvBadUncompressedFormat,
    UvBadStillImageFrame,
    UvBadMpeg2TsFormat,
    UvBadFrameBasedFormat,
    UvBadStreamBasedFormat
} UV_VALIDATION;

typedef struct _UV_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    IO_REMOVE_LOCK  RemoveLock;
    IO_CSQ          Csq;
    LIST_ENTRY      PendingReads;
    UNICODE_STRING  CaptureAlias;
    UNICODE_STRING  PreviewAlias;
    PVOID           Worker;             /* KsRegisterCountedWorker */
    ULONG           InterruptReissueLimit;
    ULONG           ControlBitmask;     /* MsxuControlBitmask */
    BOOLEAN         CacheUvcControl;
    BOOLEAN         SkipCameraEnumeration;
    BOOLEAN         SensorCameraMode;
} UV_DEVICE, *PUV_DEVICE;

static UV_DEVICE g_Uv;

/* ------------------------------------------------------------------ */
/* UVC descriptor validation                                          */
/* ------------------------------------------------------------------ */

/*
 * This is the part the string table spends almost all its text on: a descriptor
 * is walked record by record and each class-specific record is dispatched on
 * (subclass, subtype). Every failure branch in the original has its own message,
 * reproduced here as an enum.
 * GAP: the field-level checks inside each branch.
 */
static UV_VALIDATION
UvValidateDescriptor(_In_ PUCHAR Descriptor, _In_ ULONG TotalLength)
{
    ULONG offset = 0;

    if (Descriptor == NULL || TotalLength < 9) {
        return UvConfigTooShort;        /* "The total size of Configuration
                                         * Descriptor is too short" */
    }
    if (Descriptor[1] != UV_DESC_CONFIGURATION) {
        return UvWrongDescriptorType;   /* "Wrong Descriptor Type for
                                         * USB_CONFIGURATION_DESCRIPTOR" */
    }

    offset = Descriptor[0];
    while (offset + 2 <= TotalLength) {
        ULONG length = Descriptor[offset];
        UCHAR type = Descriptor[offset + 1];

        if (length < 2) {
            return UvWrongDescriptorType;
        }
        if (type == UV_DESC_INTERFACE) {
            if (length < 9) {
                return UvWrongDescriptorType;
            }
            /* Interface descriptor: class at +5, subclass at +6. */
        } else if (type == UV_DESC_CLASS_SPECIFIC_INTERFACE) {
            /* The class-specific interface record's own header byte is the
             * subtype at +2; the enclosing interface's subclass selects which
             * validation set applies. */
            switch (Descriptor[offset + 2]) {
            case UV_VC_ENCODING_UNIT:
                if (length < 4) {
                    return UvBadEncodingUnit;
                }
                break;
            case UV_VS_INPUT_HEADER:
                if (length < 4) {
                    return UvBadInputHeader;
                }
                break;
            case UV_VS_FORMAT_UNCOMPRESSED:
                if (length < 4) {
                    return UvBadUncompressedFormat;
                }
                break;
            case UV_VS_FORMAT_MPEG2TS:
                if (length < 4) {
                    return UvBadMpeg2TsFormat;
                }
                break;
            case UV_VS_FORMAT_FRAME_BASED:
                if (length < 4) {
                    return UvBadFrameBasedFormat;
                }
                break;
            case UV_VS_FORMAT_STREAM_BASED:
                if (length < 4) {
                    return UvBadStreamBasedFormat;
                }
                break;
            default:
                break;
            }
        }
        offset += length;
    }

    (VOID)UV_SC_VIDEOCONTROL;
    (VOID)UV_SC_VIDEOSTREAMING;
    (VOID)UV_VC_HEADER;
    (VOID)UV_VC_INPUT_TERMINAL;
    (VOID)UV_VC_OUTPUT_TERMINAL;
    (VOID)UV_DESC_CLASS_SPECIFIC_ENDPOINT;
    (VOID)UV_VS_FORMAT_MJPEG;
    return UvOk;
}

/* ------------------------------------------------------------------ */
/* Cancel-safe queue                                                  */
/* ------------------------------------------------------------------ */

static VOID UvCsqInsert(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    PUV_DEVICE device = CONTAINING_RECORD(Csq, UV_DEVICE, Csq);

    InsertTailList(&device->PendingReads, &Irp->Tail.Overlay.ListEntry);
}

static VOID UvCsqRemove(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP UvCsqPeek(_In_ PIO_CSQ Csq, _In_opt_ PIRP Irp, _In_opt_ PVOID Context)
{
    PUV_DEVICE device = CONTAINING_RECORD(Csq, UV_DEVICE, Csq);
    PLIST_ENTRY entry;

    UNREFERENCED_PARAMETER(Context);

    entry = (Irp == NULL) ? device->PendingReads.Flink : Irp->Tail.Overlay.ListEntry.Flink;
    if (entry == &device->PendingReads) {
        return NULL;
    }
    return CONTAINING_RECORD(entry, IRP, Tail.Overlay.ListEntry);
}

static VOID UvCsqAcquire(_In_ PIO_CSQ Csq, _Out_ PKIRQL Irql)
{
    UNREFERENCED_PARAMETER(Csq);
    *Irql = PASSIVE_LEVEL;
}

static VOID UvCsqRelease(_In_ PIO_CSQ Csq, _In_ KIRQL Irql)
{
    UNREFERENCED_PARAMETER(Csq);
    UNREFERENCED_PARAMETER(Irql);
}

static VOID UvCsqCancel(_In_ PIO_CSQ Csq, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* ------------------------------------------------------------------ */
/* Power setting callback                                             */
/* ------------------------------------------------------------------ */

/*
 * The camera reacts to system power policy through a power setting callback
 * rather than inspecting every power IRP.
 * GAP: which settings it cares about.
 */
static NTSTATUS
UvPowerSettingCallback(_In_ PVOID Context, _In_ PVOID SettingGuid,
                       _In_ ULONG ValueLength, _In_opt_ PVOID SettingValue)
{
    PUV_DEVICE device = (PUV_DEVICE)Context;

    UNREFERENCED_PARAMETER(SettingGuid);
    UNREFERENCED_PARAMETER(SettingValue);

    if (device != NULL && ValueLength > 0) {
        /* GAP: apply the policy to the streaming state. */
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
UvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PUV_DEVICE device = (PUV_DEVICE)DeviceObject->DeviceExtension;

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
UvAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT deviceObject = NULL;
    PUV_DEVICE device;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(UV_DEVICE), NULL,
                            FILE_DEVICE_KS, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PUV_DEVICE)deviceObject->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = deviceObject;
    InitializeListHead(&device->PendingReads);
    IoInitializeRemoveLockEx(&device->RemoveLock, UV_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));

    status = IoCsqInitialize(&device->Csq, UvCsqInsert, UvCsqRemove, UvCsqPeek,
                             UvCsqAcquire, UvCsqRelease, UvCsqCancel);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    device->LowerDevice = IoAttachDeviceToDeviceStack(deviceObject, Pdo);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(deviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* GAP: KsInitializeDriver / KsCreateFilterFactory and the pin descriptors. */
    device->InterruptReissueLimit = 1;
    device->ControlBitmask = 0;

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    (VOID)&UvValidateDescriptor;
    (VOID)&UvPowerSettingCallback;
    (VOID)IoGetDeviceInterfaceAlias;
    (VOID)PoRegisterPowerSettingCallback;
    (VOID)KsCreateFilterFactory;
    (VOID)KsInitializeDriver;
    (VOID)KsRegisterCountedWorker;
    (VOID)IoSetDevicePropertyData;
    (VOID)USBD_ParseConfigurationDescriptorEx;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Uv, sizeof(g_Uv));

    DriverObject->DriverExtension->AddDevice = UvAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = UvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UvPassThrough;
    return STATUS_SUCCESS;
}