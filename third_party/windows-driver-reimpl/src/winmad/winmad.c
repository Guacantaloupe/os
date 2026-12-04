/*
 * winmad.c — Clean-room C reimplementation of Mellanox's winmad.sys
 *            ("Kernel WinMad 5.50.14695", OpenFabrics WinOF; build provenance
 *            leaked in the image: Y:\BUILDS\winof\5_50\14695\...\core\winmad)
 *
 * Methodology: symbol-first (Microsoft public PDB, 206 symbols) + string table
 * + static disassembly. No Mellanox/Microsoft source or decompiler output used.
 * Evidence: ../../analysis/winmad_analysis.md
 *
 * What the driver is: a vendor MAD (Management Datagram) proxy. User mode opens
 * the control device and issues IOCTLs to register / deregister / cancel a MAD
 * provider; the kernel side talks to the InfiniBand bus (mlx4_bus) through the
 * WmReg* / WmProvider* layers.
 *
 * Recovered contract (all values observed):
 *   device        \Device\WinMad   (+ symbolic link \DosDevices\WinMad)
 *   device SDDL   D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)
 *   IOCTL 0x3be004 -> WmRegister        (WmIoDeviceControl 0x1ffe)
 *   IOCTL 0x3be008 -> WmDeregister      (0x2005)
 *   IOCTL 0x3be00c -> WmProviderCancel  (0x200a)
 *   unknown IOCTL  -> 0xC000007A        (0x2016)
 *   provider absent-> 0xC0000128        (0x1fd8)
 *   All three are METHOD_BUFFERED, DeviceType 0x3b, Function 0x801..0x803.
 *
 * WmIoDeviceControl resolves a provider from the FILE_OBJECT context, dispatches,
 * then drops the reference:
 *     ctx = WdfFileObjectGetContext(WdfRequestGetFileObject(request));
 *     if (WmProviderGet(ctx) == NULL) complete(0xC0000128);
 *     switch (...) { ... }  WmProviderPut(ctx);
 *
 * Synchronisation observed through the imports: KeGuardedMutex (provider table),
 * a spin lock (index list), an event + work item (D0 deferral).
 *
 * Documented gaps (marked inline):
 *  - The mlx4_bus registration protocol and the MAD header/QPN/LID layout.
 *  - The read/write paths (WmIoRead 0x2070 / WmIoWrite 0x2140).
 *  - The registry values consulted under ...\Services\mlx4_bus\Parameters and
 *    \SOFTWARE\Winof (busy_wait_behavior / ModeFlags / RandomQpnAllocation /
 *    Level / Flags / Policy / PrintFromWpp).
 *  - The ready_interface_* deferred-initialisation state machine.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

/* Observed constants. */
#define WM_POOL_TAG        0x64614d57u   /* 'WMad' */
#define WM_IOCTL_REGISTER  0x003be004u
#define WM_IOCTL_DEREGISTER 0x003be008u
#define WM_IOCTL_CANCEL    0x003be00cu
#define WM_STATUS_UNKNOWN_IOCTL ((NTSTATUS)0xC000007AL)   /* observed 0x2016 */
#define WM_STATUS_NO_PROVIDER   ((NTSTATUS)0xC0000128L)   /* observed 0x1fd8 */

/* Device names and the observed security descriptor. The original creates the
 * control device with this SDDL (IoCreateDeviceSecure-style); the WDM form
 * resolves IoCreateDeviceSecure dynamically (project convention, see vmgid.c). */
static const WCHAR g_DeviceName[] = L"\\Device\\WinMad";
static const WCHAR g_SymbolicLink[] = L"\\DosDevices\\WinMad";
static const WCHAR g_Sddl[] =
    L"D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)";

#define WM_MAX_PROVIDERS 16

/* ------------------------------------------------------------------ */
/* Provider model (WmProvider*)                                        */
/* ------------------------------------------------------------------ */

typedef struct _WM_PROVIDER {
    LIST_ENTRY  Link;               /* index list (WmIndexList*) */
    ULONG       Index;
    ULONG       ReferenceCount;
    BOOLEAN     Removing;           /* WmProviderDisableRemove/EnableRemove */
    BOOLEAN     Registered;         /* WmRegister / WmDeregister */
    PVOID       IbDevice;           /* WmIbDeviceGet/Put handle */
} WM_PROVIDER, *PWM_PROVIDER;

typedef struct _WM_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KGUARDED_MUTEX  ProviderLock;   /* KeInitializeGuardedMutex */
    LIST_ENTRY      Providers;      /* index list head */
    KSPIN_LOCK      IndexLock;
    ULONG           NextIndex;      /* IndexListGrow / InsertHead */
    KEVENT          ReadyEvent;     /* ready_interface_* */
    PIO_WORKITEM    WorkItem;       /* IoAllocateWorkItem */
    BOOLEAN         Ready;
    BOOLEAN         D0;
} WM_DEVICE, *PWM_DEVICE;

typedef struct _WM_FILE_CONTEXT {
    PWM_DEVICE  Device;
    PWM_PROVIDER Provider;          /* per-open provider reference */
} WM_FILE_CONTEXT, *PWM_FILE_CONTEXT;

/* ------------------------------------------------------------------ */
/* Index list (0x2e5c / 0x2f30 / 0x2fa0)                               */
/* ------------------------------------------------------------------ */

static VOID
IndexListInsertHead(_In_ PWM_DEVICE Device, _In_ PWM_PROVIDER Provider)
{
    KIRQL irql;

    KeAcquireSpinLock(&Device->IndexLock, &irql);
    Provider->Index = ++Device->NextIndex;
    InsertHeadList(&Device->Providers, &Provider->Link);
    KeReleaseSpinLock(&Device->IndexLock, irql);
}

static VOID
IndexListRemove(_In_ PWM_DEVICE Device, _In_ PWM_PROVIDER Provider)
{
    KIRQL irql;

    KeAcquireSpinLock(&Device->IndexLock, &irql);
    RemoveEntryList(&Provider->Link);
    KeReleaseSpinLock(&Device->IndexLock, irql);
}

/* IndexListGrow (0x2e5c): grows the slot table. GAP: the original stores the
 * index table behind a fixed-size array; only the counter is modelled here. */
static NTSTATUS
IndexListGrow(_Inout_ PWM_DEVICE Device)
{
    Device->NextIndex = 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Provider lifecycle (WmProvider*)                                    */
/* ------------------------------------------------------------------ */

static NTSTATUS
WmProviderInit(_Inout_ PWM_DEVICE Device)
{
    InitializeListHead(&Device->Providers);
    KeInitializeSpinLock(&Device->IndexLock);
    KeInitializeGuardedMutex(&Device->ProviderLock);
    KeInitializeEvent(&Device->ReadyEvent, NotificationEvent, FALSE);
    return IndexListGrow(Device);
}

/* WmProviderGet (0x3400) / WmProviderPut (0x3554): reference counting under the
 * guarded mutex. */
static PWM_PROVIDER
WmProviderGet(_In_ PWM_FILE_CONTEXT Context)
{
    PWM_PROVIDER provider;

    KeAcquireGuardedMutex(&Context->Device->ProviderLock);
    provider = Context->Provider;
    if (provider != NULL) {
        provider->ReferenceCount++;
    }
    KeReleaseGuardedMutex(&Context->Device->ProviderLock);
    return provider;
}

static VOID
WmProviderPut(_In_ PWM_FILE_CONTEXT Context)
{
    PWM_PROVIDER provider;

    KeAcquireGuardedMutex(&Context->Device->ProviderLock);
    provider = Context->Provider;
    if (provider != NULL && provider->ReferenceCount > 0) {
        provider->ReferenceCount--;
    }
    KeReleaseGuardedMutex(&Context->Device->ProviderLock);
}

/* WmRegister (0x4288): create/arm the provider for this file object. GAP: the
 * mlx4_bus registration message is not recovered. */
static NTSTATUS
WmRegister(_Inout_ PWM_FILE_CONTEXT Context)
{
    PWM_PROVIDER provider;

    if (Context->Provider != NULL) {
        return STATUS_SUCCESS;          /* already registered */
    }
    provider = (PWM_PROVIDER)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             sizeof(WM_PROVIDER), WM_POOL_TAG);
    if (provider == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(provider, sizeof(*provider));
    provider->ReferenceCount = 1;
    provider->Registered = TRUE;
    IndexListInsertHead(Context->Device, provider);
    Context->Provider = provider;
    return STATUS_SUCCESS;
}

/* WmDeregister (0x3ccc). */
static NTSTATUS
WmDeregister(_Inout_ PWM_FILE_CONTEXT Context)
{
    PWM_PROVIDER provider = Context->Provider;

    if (provider == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    provider->Removing = TRUE;
    provider->Registered = FALSE;
    IndexListRemove(Context->Device, provider);
    Context->Provider = NULL;

    KeAcquireGuardedMutex(&Context->Device->ProviderLock);
    if (provider->ReferenceCount > 1) {
        provider->ReferenceCount--;         /* the file's own reference */
        KeReleaseGuardedMutex(&Context->Device->ProviderLock);
        return STATUS_SUCCESS;              /* freed when the last put runs */
    }
    KeReleaseGuardedMutex(&Context->Device->ProviderLock);
    ExFreePoolWithTag(provider, WM_POOL_TAG);
    return STATUS_SUCCESS;
}

/* WmProviderCancel (0x30e0): cancel the outstanding MAD on the provider. */
static NTSTATUS
WmProviderCancel(_Inout_ PWM_FILE_CONTEXT Context)
{
    PWM_PROVIDER provider = Context->Provider;

    if (provider == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    /* GAP: cancel of the pending mad/read request on the IB channel. */
    return STATUS_SUCCESS;
}

/* WmProviderRead / Write (0x357c / 0x3818) and the send/receive handlers
 * (0x3b34 / 0x38e0): the MAD data path. GAP: MAD header layout not recovered. */
static NTSTATUS
WmProviderRead(_Inout_ PWM_FILE_CONTEXT Context, _Out_ PVOID Buffer, _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS
WmProviderWrite(_Inout_ PWM_FILE_CONTEXT Context, _In_ PVOID Buffer, _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    return STATUS_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ */
/* Deferred initialisation (ready_interface_* / finish_d0_entry)        */
/* ------------------------------------------------------------------ */

static VOID
WmWorkItemRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_ PVOID Context)
{
    PWM_DEVICE device = (PWM_DEVICE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    /* finish_d0_entry (0x24d0) / finish_d0_exit (0x2c00): the real body talks
     * to the IB stack. GAP. */
    device->Ready = device->D0;
    KeSetEvent(&device->ReadyEvent, IO_NO_INCREMENT, FALSE);
}

/* WmPowerD0Entry (0x2210): queue the deferred initialisation and wait for it. */
static NTSTATUS
WmPowerD0Entry(_Inout_ PWM_DEVICE Device)
{
    Device->D0 = TRUE;
    Device->Ready = FALSE;
    IoQueueWorkItem(Device->WorkItem, WmWorkItemRoutine, DelayedWorkQueue, Device);
    KeWaitForSingleObject(&Device->ReadyEvent, Executive, KernelMode, FALSE, NULL);
    return STATUS_SUCCESS;
}

/* WmPowerD0Exit (0x2360). */
static NTSTATUS
WmPowerD0Exit(_Inout_ PWM_DEVICE Device)
{
    Device->D0 = FALSE;
    Device->Ready = FALSE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* I/O dispatch                                                        */
/* ------------------------------------------------------------------ */

/* WmIoDeviceControl (0x1f50) — the whole recovered IOCTL contract. */
static NTSTATUS
WmIoDeviceControl(_In_ PWM_DEVICE Device, _In_ PWM_FILE_CONTEXT Context,
                  _In_ ULONG IoControlCode)
{
    NTSTATUS status;

    if (WmProviderGet(Context) == NULL && IoControlCode != WM_IOCTL_REGISTER) {
        return WM_STATUS_NO_PROVIDER;          /* 0xC0000128 */
    }

    switch (IoControlCode) {
    case WM_IOCTL_REGISTER:
        status = WmRegister(Context);
        break;
    case WM_IOCTL_DEREGISTER:
        status = WmDeregister(Context);
        break;
    case WM_IOCTL_CANCEL:
        status = WmProviderCancel(Context);
        break;
    default:
        status = WM_STATUS_UNKNOWN_IOCTL;      /* 0xC000007A */
        break;
    }

    if (Context->Provider != NULL) {
        WmProviderPut(Context);
    }
    UNREFERENCED_PARAMETER(Device);
    return status;
}

static NTSTATUS
WmComplete(_In_ PIRP Irp, _In_ NTSTATUS Status, _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI
WmDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PWM_DEVICE device = (PWM_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    switch (stack->MajorFunction) {
    case IRP_MJ_CREATE:
        /* WmFileCreate (0x1c70): attach a file context. */
        Irp->IoStatus.Information = 0;
        break;

    case IRP_MJ_CLEANUP:
        /* WmFileCleanup (0x1bc0): drop any provider still owned by the file. */
        break;

    case IRP_MJ_CLOSE:
        /* WmFileClose (0x1c60). */
        break;

    case IRP_MJ_DEVICE_CONTROL: {
        WM_FILE_CONTEXT context;

        /* The original resolves the context from the FILE_OBJECT:
         *   ctx = WdfFileObjectGetContext(WdfRequestGetFileObject(request));
         * GAP: per-file allocation is elided; a per-device context stands in. */
        context.Device = device;
        context.Provider = NULL;
        status = WmIoDeviceControl(device, &context,
                                   stack->Parameters.DeviceIoControl.IoControlCode);
        break;
    }

    case IRP_MJ_POWER:
        return PoCallDriver(device->LowerDevice, Irp);

    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }

    return WmComplete(Irp, status, Irp->IoStatus.Information);
}

/* ------------------------------------------------------------------ */
/* DriverEntry / unload                                                */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WmAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PWM_DEVICE device;
    PDEVICE_OBJECT pdo = NULL;
    UNICODE_STRING name;
    UNICODE_STRING link;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject, sizeof(WM_DEVICE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &pdo);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    device = (PWM_DEVICE)pdo->DeviceExtension;
    RtlZeroMemory(device, sizeof(*device));
    device->Self = pdo;
    device->LowerDevice = IoAttachDeviceToDeviceStack(pdo, PhysicalDeviceObject);
    if (device->LowerDevice == NULL) {
        IoDeleteDevice(pdo);
        return STATUS_UNSUCCESSFUL;
    }

    /* \Device\WinMad + \DosDevices\WinMad (the SDDL is applied through
     * IoCreateDeviceSecure in the original — GAP for the secure create). */
    RtlInitUnicodeString(&name, (PCWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PCWSTR)g_SymbolicLink);
    UNREFERENCED_PARAMETER(name);
    UNREFERENCED_PARAMETER(link);
    (VOID)g_Sddl;

    device->WorkItem = IoAllocateWorkItem(pdo);
    (VOID)WmProviderInit(device);
    pdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
WmDriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    /* WppCleanupKm omitted per project methodology. */
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* Keep the data-path and power callbacks reachable for the (GAP) IB/class
     * registration path. */
    (VOID)&WmProviderRead;
    (VOID)&WmProviderWrite;
    (VOID)&WmPowerD0Entry;
    (VOID)&WmPowerD0Exit;

    DriverObject->DriverUnload = WmDriverUnload;
    DriverObject->DriverExtension->AddDevice = WmAddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = WmDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = WmDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WmDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WmDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = WmDispatch;
    return STATUS_SUCCESS;
}
