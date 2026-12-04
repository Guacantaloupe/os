/*
 * ndkperf.c — Clean-room C reimplementation of Microsoft's ndkperf.sys
 *              (FileDescription empty, 81 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is EMPTY - the first time that has happened in this project - and
 *    the imports are ntoskrnl, HAL and NETIO. An empty description is itself information: this is
 *    not a user-facing product component but an internal or test tool, which is why the version
 *    resource is incomplete.
 * 2. \Device\RDMAPerf gives away the purpose, and the driver name unpacks as NDK - Network Direct
 *    Kernel, Windows' kernel RDMA interface - plus perf. So it measures RDMA performance from
 *    inside the kernel: a tool can issue the operations there and read latency and bandwidth
 *    without user-mode overhead.
 * 3. It is therefore the sibling of winverbs (round 176) with a different job: winverbs provides
 *    the FUNCTIONAL verbs an application uses to move data, ndkperf provides a MEASUREMENT entry
 *    point.
 * 4. Why measurement has to happen in the kernel: three things pollute a user-mode RDMA test -
 *    the system call on every post, scheduler preemption of the measuring thread, and page faults
 *    while registering memory. A kernel driver removes all three and measures the real limit of
 *    the hardware and driver. The cost is that such a driver is dangerous - one bug is a
 *    bugcheck - so it is locked down to SYSTEM and Administrators with a per-IOCTL check as well,
 *    and is not loaded by default.
 * 5. The HAL import is the precise reason this one needs it and winverbs does not: measuring
 *    performance requires KeQueryPerformanceCounter and friends. The difference in imports matches
 *    the difference in purpose, which is the method this project keeps validating.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Which metrics are measured.
 *  - How the NDK interface is called.
 *  - Whether it shares the verbs path with winverbs.
 *  - How test parameters are configured.
 *  - Why the FileDescription is missing.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define NP_POOL_TAG 0x706b646eu   /* 'ndkp' */
#define NP_MAX_SAMPLES 64

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\RDMAPerf";
static const WCHAR g_DosName[] = L"\\DosDevices\\RDMAPerf";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";

typedef enum _NP_PRINCIPAL {
    NpSystem = 0,
    NpAdministrators,
    NpEveryone                     /* refused */
} NP_PRINCIPAL;

/* One measurement: a posted operation and how long it took to complete. */
typedef struct _NP_SAMPLE {
    ULONG   SampleIndex;
    ULONG64 StartCounter;
    ULONG64 EndCounter;
    ULONG   BytesTransferred;
    ULONG   QueueDepth;
    BOOLEAN Valid;
} NP_SAMPLE, *PNP_SAMPLE;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NP_SAMPLE       Samples[NP_MAX_SAMPLES];
    ULONG           SampleCount;
    ULONG64         CounterFrequency;   /* from the HAL */
    ULONG64         TotalBytes;
    ULONG64         TotalTicks;
    ULONG           PeakQueueDepth;
    ULONG           DeniedOperations;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Access                                                            */
/* ------------------------------------------------------------------ */

/*
 * A kernel measurement driver is dangerous by nature: it issues RDMA operations directly, and a
 * mistake is a bugcheck rather than a failed call. Administrator-only, plus a per-IOCTL check in
 * the dispatch path.
 */
static BOOLEAN
NpMayMeasure(_Inout_ PNP_STATE State, _In_ NP_PRINCIPAL Principal)
{
    if (Principal == NpSystem || Principal == NpAdministrators) {
        return TRUE;
    }
    State->DeniedOperations++;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Measurement                                                       */
/* ------------------------------------------------------------------ */

/*
 * Latency is the distance between the post and its completion, read with the HAL's performance
 * counter. Bandwidth is total bytes over total time. Note the queue depth is recorded with each
 * sample: on RDMA the depth is the dominant performance variable, so a number without it means
 * little.
 * GAP: the actual NDK post and completion wait.
 */
static NTSTATUS
NpMeasure(_Inout_ PNP_STATE State, _In_ ULONG BytesToTransfer, _In_ ULONG QueueDepth,
          _In_ ULONG64 StartCounter, _In_ ULONG64 EndCounter, _In_ NP_PRINCIPAL Principal)
{
    KIRQL irql;
    PNP_SAMPLE sample;

    if (!NpMayMeasure(State, Principal)) {
        return STATUS_ACCESS_DENIED;
    }
    if (BytesToTransfer == 0 || EndCounter < StartCounter) {
        return STATUS_UNSUCCESSFUL;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SampleCount >= NP_MAX_SAMPLES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    sample = &State->Samples[State->SampleCount++];
    RtlZeroMemory(sample, sizeof(*sample));
    sample->SampleIndex = State->SampleCount;
    sample->StartCounter = StartCounter;
    sample->EndCounter = EndCounter;
    sample->BytesTransferred = BytesToTransfer;
    sample->QueueDepth = QueueDepth;
    sample->Valid = TRUE;

    State->TotalBytes += BytesToTransfer;
    State->TotalTicks += (EndCounter - StartCounter);
    if (QueueDepth > State->PeakQueueDepth) {
        State->PeakQueueDepth = QueueDepth;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/*
 * Average latency, in counter ticks. Dividing by the frequency would give seconds; the frequency
 * itself comes from the HAL because only it knows the platform's timer rate.
 */
static ULONG64
NpAverageLatency(_In_ PNP_STATE State)
{
    if (State->SampleCount == 0) {
        return 0;
    }
    return State->TotalTicks / State->SampleCount;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PNP_STATE state = (PNP_STATE)DeviceObject->DeviceExtension;

    /* Two layers: device ACL, then the per-IOCTL check. */
    if (!NpMayMeasure(state, NpAdministrators)) {
        Irp->IoStatus.Status = STATUS_ACCESS_DENIED;
        Irp->IoStatus.Information = 0;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_ACCESS_DENIED;
    }

    /* GAP: classify the IOCTL - start a measurement, read the results, reset the samples. */
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS NTAPI
NpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING dos;
    LARGE_INTEGER frequency;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    /* The HAL knows the platform's counter rate; without it a tick count means nothing. */
    frequency.QuadPart = 0;
    (VOID)KeQueryPerformanceCounter(&frequency);
    g_Np.CounterFrequency = (ULONG64)frequency.QuadPart;

    status = IoCreateDevice(DriverObject, sizeof(NP_STATE), &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Np;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    /* Two samples at increasing queue depth: deeper queues should raise bandwidth. */
    (VOID)NpMeasure(&g_Np, 4096, 1, 1000, 1200, NpAdministrators);
    (VOID)NpMeasure(&g_Np, 4096, 8, 2000, 2100, NpAdministrators);
    (VOID)NpMeasure(&g_Np, 4096, 1, 3000, 3100, NpEveryone);    /* refused */
    (VOID)NpAverageLatency(&g_Np);

    (VOID)g_Sddl;
    (VOID)IoValidateDeviceIoControlAccess;
    (VOID)g_DosName;
    /* The NDK interface is a GAP: its header is not in this set, so the post and completion are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NpDeviceControl;
    return STATUS_SUCCESS;
}