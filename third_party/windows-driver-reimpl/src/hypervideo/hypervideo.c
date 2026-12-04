/*
 * hypervideo.c — Clean-room C reimplementation of Microsoft's hypervideo.sys
 *                ("Microsoft VMBus Video Device Miniport Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft VMBus Video Device Miniport Driver";
 *    INF wvmbusvideo.inf, class Display.
 * 2. Mechanism, and the surprise worth recording: despite the "VMBus" in its
 *    name this image imports NO VmbChannel* entry point at all. Instead:
 *      IoGetDeviceObjectPointer on \Device\DxgKrnl, IoBuildDeviceIoControlRequest,
 *      IoAllocateIrp/IoReuseIrp, IofCallDriver
 *          - the display capabilities are handed to the kernel display stack
 *            through DXGKrnl IOCTLs, not through a VMBus channel.
 *      ZwLoadDriver / ZwUnloadDriver
 *          - it loads and unloads another driver on demand.
 *      ExInitializeRundownProtection family, fast mutex plus critical region,
 *      work items, MDLs - the usual unload-safe plumbing.
 *    So within the Hyper-V family the communication path differs per device:
 *    storvsc and netvsc speak VMBus, hypervideo speaks DXGKrnl.
 *    The string table is the configuration surface: MonitorCount,
 *    Video\Virtualization, Horizontal/vertical size in cm and in pixels,
 *    MaskWidth, InternalDisplay, VirtualModeSupport,
 *    HyperVNonStandardVideoResolution.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The DXGKrnl IOCTL codes and structures.
 *  - The EDID field synthesis and where the timing tables come from.
 *  - Which driver ZwLoadDriver loads.
 *  - What RtlGetProductInfo gates.
 *  - The multi-monitor allocation policy.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define HV_POOL_TAG 0x64695648u   /* 'HVid' */
#define HV_MAX_MONITORS 4

/* Observed strings. */
static const WCHAR g_DxgDeviceName[] = L"\\Device\\DxgKrnl";
static const WCHAR g_DxgServiceKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
static const WCHAR g_ValueMonitorCount[] = L"MonitorCount";
static const WCHAR g_ValueNonStandard[] = L"HyperVNonStandardVideoResolution";
static const WCHAR g_ValueVirtualMode[] = L"VirtualModeSupport";

/* Display capability block handed to the display stack. */
typedef struct _HV_MONITOR {
    ULONG HorizontalResolution;
    ULONG VerticalResolution;
    ULONG HorizontalSizeInCm;
    ULONG VerticalSizeInCm;
    ULONG MaskWidth;
    ULONG AuxiliaryHorizontal;
    ULONG AuxiliaryVertical;
    BOOLEAN Internal;
} HV_MONITOR, *PHV_MONITOR;

typedef struct _HV_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           DxgDevice;
    PFILE_OBJECT    DxgFileObject;
    EX_RUNDOWN_REF  Rundown;
    FAST_MUTEX      ConfigLock;
    PIO_WORKITEM    WorkItem;
    HV_MONITOR      Monitors[HV_MAX_MONITORS];
    ULONG           MonitorCount;
    BOOLEAN         VirtualModeSupport;
} HV_STATE, *PHV_STATE;

static HV_STATE g_Hv;

/* ------------------------------------------------------------------ */
/* DXGKrnl channel                                                    */
/* ------------------------------------------------------------------ */

/*
 * Open the display stack device. Everything else in this driver exists to send
 * it a capability block.
 * GAP: the IOCTL code and the request/response structure.
 */
static NTSTATUS
HvOpenDisplayStack(_Inout_ PHV_STATE State)
{
    UNICODE_STRING name;
    NTSTATUS status;

    RtlInitUnicodeString(&name, (PWSTR)g_DxgDeviceName);
    status = IoGetDeviceObjectPointer(&name, FILE_ALL_ACCESS,
                                      &State->DxgFileObject, (PDEVICE_OBJECT *)&State->DxgDevice);
    if (!NT_SUCCESS(status)) {
        State->DxgDevice = NULL;
        State->DxgFileObject = NULL;
    }
    return status;
}

/* GAP: the capability block layout expected by DXGKrnl. */
static NTSTATUS
HvSendCapabilities(_Inout_ PHV_STATE State)
{
    PDEVICE_OBJECT deviceObject;
    KEVENT event;
    IO_STATUS_BLOCK statusBlock;
    PIRP irp;
    PIO_STACK_LOCATION stack;
    NTSTATUS status;

    if (State->DxgDevice == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    deviceObject = (PDEVICE_OBJECT)State->DxgDevice;

    KeInitializeEvent(&event, NotificationEvent, FALSE);
    RtlZeroMemory(&statusBlock, sizeof(statusBlock));

    irp = IoAllocateIrp(deviceObject->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_DEVICE_CONTROL;
    stack->Parameters.DeviceIoControl.IoControlCode = 0;      /* GAP */
    stack->Parameters.DeviceIoControl.InputBufferLength = sizeof(HV_MONITOR) * State->MonitorCount;
    stack->Parameters.DeviceIoControl.OutputBufferLength = 0;
    irp->UserBuffer = State->Monitors;
    irp->UserIosb = &statusBlock;

    IoSetCompletionRoutine(irp, NULL, &event, TRUE, TRUE, TRUE);
    status = IofCallDriver(deviceObject, irp);
    if (status == STATUS_PENDING) {
        (VOID)KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
        status = irp->IoStatus.Status;
    }
    IoFreeIrp(irp);
    return status;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                      */
/* ------------------------------------------------------------------ */

/*
 * The registry supplies the geometry; the physical size in centimetres is what
 * makes the virtual monitor look plausible to the display stack.
 * GAP: the per-monitor keys for MonitorCount > 1.
 */
static VOID
HvLoadConfiguration(_Inout_ PHV_STATE State)
{
    ULONG i;

    State->MonitorCount = 1;
    State->VirtualModeSupport = FALSE;

    for (i = 0; i < State->MonitorCount && i < HV_MAX_MONITORS; i++) {
        State->Monitors[i].HorizontalResolution = 1024;
        State->Monitors[i].VerticalResolution = 768;
        State->Monitors[i].HorizontalSizeInCm = 27;
        State->Monitors[i].VerticalSizeInCm = 20;
        State->Monitors[i].MaskWidth = 0;
        State->Monitors[i].AuxiliaryHorizontal = 0;
        State->Monitors[i].AuxiliaryVertical = 0;
        State->Monitors[i].Internal = TRUE;
    }
}

/* ------------------------------------------------------------------ */
/* Deferred work                                                      */
/* ------------------------------------------------------------------ */

static VOID
HvWorkerRoutine(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PHV_STATE state = (PHV_STATE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (state == NULL) {
        return;
    }
    if (!ExAcquireRundownProtection(&state->Rundown)) {
        return;
    }
    (VOID)HvSendCapabilities(state);
    ExReleaseRundownProtection(&state->Rundown);
}

/* ------------------------------------------------------------------ */
/* DriverEntry                                                       */
/* ------------------------------------------------------------------ */

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Hv, sizeof(g_Hv));
    ExInitializeRundownProtection(&g_Hv.Rundown);
    ExInitializeFastMutex(&g_Hv.ConfigLock);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_VIDEO,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Hv.Self = deviceObject;
    g_Hv.WorkItem = IoAllocateWorkItem(deviceObject);

    ExAcquireFastMutex(&g_Hv.ConfigLock);
    HvLoadConfiguration(&g_Hv);
    ExReleaseFastMutex(&g_Hv.ConfigLock);

    (VOID)HvOpenDisplayStack(&g_Hv);

    /* ZwLoadDriver/ZwUnloadDriver: the original brings the compositor driver up
     * on demand. GAP: which driver name. */
    (VOID)g_DxgServiceKey;
    (VOID)g_ValueMonitorCount;
    (VOID)g_ValueNonStandard;
    (VOID)g_ValueVirtualMode;

    (VOID)&HvWorkerRoutine;
    (VOID)IoQueueWorkItem;
    (VOID)RtlGetProductInfo;
    return STATUS_SUCCESS;
}