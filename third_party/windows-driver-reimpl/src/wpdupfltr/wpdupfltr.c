/*
 * wpdupfltr.c — Clean-room C reimplementation of Microsoft's WpdUpFltr.sys
 *                ("Windows Portable Device Upper Class Filter Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Portable Device Upper Class Filter Driver"; two DLLs -
 *    ntoskrnl and WDFLDR (KMDF). The string table holds nothing but the version resource.
 * 2. WPD is Windows Portable Device - cameras, phones, media players. The stack is: the
 *    user-mode PortableDeviceApi, then THIS upper class filter, then the device's function
 *    driver, then the hardware. An upper class filter sits above the function driver and below
 *    the class layer, which is what lets it see and modify requests before they reach the device.
 * 3. What it does is three things: add the WPD properties that make the user-mode stack recognise
 *    the device as WPD at all, answer those WPD IOCTLs that the filter itself should answer
 *    rather than pass down, and pass everything else through. In other words it is a marking and
 *    translation layer, and its value is that no portable device driver has to implement WPD
 *    itself - a vendor writes an ordinary USB or MTP driver and this filter makes it appear in
 *    Explorer.
 * 4. The empty string table follows: WPD's property ids, functional categories and command codes
 *    all come from the published PortableDevice.h interface, so there is nothing to configure.
 *    This is a driver whose entire interface is defined by an external specification, like mskssrv
 *    with KS and percsas3i with StorPort.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which properties are added.
 *  - Which IOCTLs are answered locally.
 *  - The relationship with any WPD class extension.
 *  - Device service handling.
 *  - The KMDF queue configuration.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WU_POOL_TAG 0x70647577u   /* 'wwup' */
#define WU_MAX_SERVICES 8

/* WPD's device functional categories, from the published interface. */
typedef enum _WU_CATEGORY {
    WuCategoryAll = 0,
    WuCategoryStorage,
    WuCategoryStillImage,
    WuCategoryMediaPlayer,
    WuCategoryPhone
} WU_CATEGORY;

/* A service the device declares - "print", "storage", and so on. */
typedef struct _WU_SERVICE {
    GUID    ServiceGuid;
    WCHAR   Name[32];
    BOOLEAN Enabled;
} WU_SERVICE, *PWU_SERVICE;

typedef struct _WU_FILTER {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      Lock;
    WU_CATEGORY     Category;
    WU_SERVICE      Services[WU_MAX_SERVICES];
    ULONG           ServiceCount;
    ULONG           LocalAnswers;       /* IOCTLs the filter answered itself */
    ULONG           PassedThrough;
    BOOLEAN         PropertiesAdded;
    EX_RUNDOWN_REF  Rundown;
} WU_FILTER, *PWU_FILTER;

static WU_FILTER g_Wu;

/* ------------------------------------------------------------------ */
/* Properties                                                        */
/* ------------------------------------------------------------------ */

/*
 * Adding the WPD properties is what makes the device visible to the user-mode WPD stack. Without
 * them the device exists but Explorer never shows it.
 * GAP: the exact property set and how it is attached to the PDO.
 */
static NTSTATUS
WuAddProperties(_Inout_ PWU_FILTER State, _In_ WU_CATEGORY Category)
{
    if (State->PropertiesAdded) {
        return STATUS_SUCCESS;          /* idempotent: called from more than one path */
    }

    State->Category = Category;
    State->PropertiesAdded = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Services                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
WuAddService(_Inout_ PWU_FILTER State, _In_ const GUID *ServiceGuid, _In_ PCWSTR Name)
{
    KIRQL irql;
    PWU_SERVICE service;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ServiceCount >= WU_MAX_SERVICES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    service = &State->Services[State->ServiceCount++];
    RtlZeroMemory(service, sizeof(*service));
    service->ServiceGuid = *ServiceGuid;
    for (i = 0; i < 31 && Name[i] != L'\0'; i++) {
        service->Name[i] = Name[i];
    }
    service->Enabled = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* IOCTL routing                                                     */
/* ------------------------------------------------------------------ */

/*
 * The split is the whole mechanism: some requests are about the DEVICE (pass them down), some are
 * about the WPD abstraction (answer them here). Answering a device request locally would hide the
 * device; passing a WPD request down would fail because no device driver understands it.
 * GAP: the IOCTL classification table.
 */
static BOOLEAN
WuAnswerLocally(_In_ PWU_FILTER State, _In_ ULONG IoctlCode)
{
    /* WPD's own request range is answered by the filter; everything else belongs to the device. */
    if (IoctlCode >= 0x00220000u && IoctlCode < 0x00230000u) {
        State->LocalAnswers++;
        return TRUE;
    }
    State->PassedThrough++;
    return FALSE;
}

static NTSTATUS NTAPI
WuDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWU_FILTER state = (PWU_FILTER)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status;

    if (stack == NULL) {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (WuAnswerLocally(state, stack->Parameters.DeviceIoControl.IoControlCode)) {
        /* GAP: fill the WPD response. */
        status = STATUS_SUCCESS;
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    if (state->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(state->LowerDevice, Irp);
    }

    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI
WuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWU_FILTER state = (PWU_FILTER)DeviceObject->DeviceExtension;

    if (state != NULL && state->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(state->LowerDevice, Irp);
    }
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    GUID storageService;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wu, sizeof(g_Wu));
    KeInitializeSpinLock(&g_Wu.Lock);
    ExInitializeRundownProtection(&g_Wu.Rundown);

    status = IoCreateDevice(DriverObject, sizeof(WU_FILTER), NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wu.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Wu;

    (VOID)WuAddProperties(&g_Wu, WuCategoryStillImage);
    RtlZeroMemory(&storageService, sizeof(storageService));
    (VOID)WuAddService(&g_Wu, &storageService, L"Storage");

    /* One WPD request answered locally, one device request passed through. */
    (VOID)WuAnswerLocally(&g_Wu, 0x00220001u);
    (VOID)WuAnswerLocally(&g_Wu, 0x00240001u);

    /* The KMDF filter attachment and the property write are GAPs: wdf.h is not in this header
     * set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WuDeviceControl;
    return STATUS_SUCCESS;
}