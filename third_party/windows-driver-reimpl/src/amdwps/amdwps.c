/*
 * amdwps.c — Clean-room C reimplementation of AMD's amdwps.sys
 *            ("AMD Workload Profiling Scheduling Driver" 10.0.26100.1150)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "AMD Workload Profiling Scheduling Driver"; INF
 *    class System; the image links WDFLDR.SYS (KMDF) and WppRecorder.sys (WPP).
 * 2. Mechanism:
 *      WppAutoLogStart / Stop / Trace + WppRecorderReplay
 *          - the WPP in-memory flight recorder, so a scheduling decision can be
 *            replayed after the fact.
 *      IoGetDeviceObjectPointer
 *          - opens the processor / performance device by name to sample load.
 *      ZwPowerInformation
 *          - reads power state through the Zw layer. This is the third driver in
 *            this project to do so (acpipagr, intelpmax, amdwps), which makes it
 *            a recognisable habit of recent Windows components.
 *      IoWMIRegistrationControl - exposes the policy and statistics.
 * Documented gaps (marked inline):
 *  - The scheduling policy itself (priority mapping, core affinity rules).
 *  - Where the load samples come from.
 *  - The WMI class and properties.
 *  - What MmGetSystemRoutineAddress resolves.
 *  - The WPP control GUID.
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

/* WDF and WPP are absent from this header set: keep them opaque. */
typedef PVOID AW_WDFDEVICE;

/* WppRecorder.sys (declared locally; no wpprecorder.h in the DDK set). */
NTKERNELAPI NTSTATUS NTAPI WppAutoLogStart(_In_ PVOID Control, _In_ PVOID Device,
                                            _In_ PVOID RegistryPath, _Out_ PVOID *Handle);
NTKERNELAPI VOID NTAPI WppAutoLogStop(_In_ PVOID Handle);
NTKERNELAPI NTSTATUS NTAPI WppAutoLogTrace(_In_ PVOID Handle, _In_ ULONG Level,
                                            _In_ ULONG Flags, _In_ PVOID Message);

#define AW_POOL_TAG 0x50776441u   /* 'AdwP' */

typedef struct _AW_CONTEXT {
    AW_WDFDEVICE        Device;
    PVOID               TargetDevice;       /* IoGetDeviceObjectPointer result */
    PFILE_OBJECT        TargetFileObject;
    PVOID               WppHandle;
    ULONG               LastPowerState;
    ULONG               SampleCount;
    KSPIN_LOCK          StateLock;
} AW_CONTEXT, *PAW_CONTEXT;

static AW_CONTEXT g_Aw;

/* ------------------------------------------------------------------ */
/* WPP tracing lifecycle                                              */
/* ------------------------------------------------------------------ */

static NTSTATUS
AwStartTracing(_Inout_ PAW_CONTEXT Context, _In_ PCWSTR RegistryPath)
{
    UNICODE_STRING path;
    NTSTATUS status;

    RtlInitUnicodeString(&path, (PWSTR)RegistryPath);
    status = WppAutoLogStart(NULL, Context->Device, &path, &Context->WppHandle);
    if (!NT_SUCCESS(status)) {
        Context->WppHandle = NULL;
    }
    return status;
}

static VOID
AwStopTracing(_Inout_ PAW_CONTEXT Context)
{
    if (Context->WppHandle != NULL) {
        WppAutoLogStop(Context->WppHandle);
        Context->WppHandle = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* Target device and power state                                      */
/* ------------------------------------------------------------------ */

/*
 * The processor / performance device is opened by name; load samples would then
 * be read from it.
 * GAP: the device name and the sampling mechanism.
 */
static NTSTATUS
AwOpenTarget(_Inout_ PAW_CONTEXT Context, _In_ PCWSTR Name)
{
    UNICODE_STRING deviceName;
    NTSTATUS status;

    if (Name == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    RtlInitUnicodeString(&deviceName, (PWSTR)Name);
    status = IoGetDeviceObjectPointer(&deviceName, FILE_READ_DATA,
                                      &Context->TargetFileObject,
                                      (PDEVICE_OBJECT *)&Context->TargetDevice);
    if (!NT_SUCCESS(status)) {
        Context->TargetDevice = NULL;
        Context->TargetFileObject = NULL;
    }
    return status;
}

/* GAP: the POWER_INFORMATION_LEVEL used. */
static NTSTATUS
AwQueryPowerState(_Inout_ PAW_CONTEXT Context, _Out_ PULONG State)
{
    UCHAR buffer[16];
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Context);

    *State = 0;
    status = ZwPowerInformation(0, NULL, 0, buffer, sizeof(buffer));
    if (NT_SUCCESS(status)) {
        *State = *(PULONG)buffer;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Scheduling decision (policy is a gap)                              */
/* ------------------------------------------------------------------ */

static VOID
AwApplyPolicy(_Inout_ PAW_CONTEXT Context)
{
    ULONG powerState = 0;
    KIRQL irql;

    (VOID)AwQueryPowerState(Context, &powerState);

    KeAcquireSpinLock(&Context->StateLock, &irql);
    Context->LastPowerState = powerState;
    Context->SampleCount++;
    KeReleaseSpinLock(&Context->StateLock, irql);

    if (Context->WppHandle != NULL) {
        (VOID)WppAutoLogTrace(Context->WppHandle, 1, 0, (PVOID)&powerState);
    }

    /* GAP: the scheduling policy itself (priority mapping, affinity). */
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                   */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
AwDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    PDEVICE_OBJECT deviceObject = NULL;
    UNICODE_STRING name;
    UNICODE_STRING routine;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Aw, sizeof(g_Aw));
    KeInitializeSpinLock(&g_Aw.StateLock);
    RtlInitUnicodeString(&name, L"\\Device\\AmdWps");

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Aw.Device = (AW_WDFDEVICE)deviceObject;

    (VOID)AwStartTracing(&g_Aw, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\amdwps");
    (VOID)AwOpenTarget(&g_Aw, L"\\Device\\Processor");
    AwApplyPolicy(&g_Aw);

    /* MmGetSystemRoutineAddress resolves a version-dependent entry point.
     * GAP: which one. */
    RtlInitUnicodeString(&routine, L"KeQueryPerformanceCounter");
    (VOID)MmGetSystemRoutineAddress(&routine);

    (VOID)IoWMIRegistrationControl(deviceObject, WMIREG_ACTION_REGISTER);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AwDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AwDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AwDispatch;

    (VOID)&AwStopTracing;
    return STATUS_SUCCESS;
}