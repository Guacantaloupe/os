/*
 * ndkping.c — Clean-room C reimplementation of Microsoft's NDKPing.sys
 *              ("RDMA Sample Driver", 119 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the file is named NDKPing but its FileDescription says "RDMA Sample Driver" - the description wins, and it
 *    tells you this is sample code Microsoft ships to demonstrate the NDK API. Its SDDL is the narrowest in this
 *    project: D:P(A;;GA;;;SY)(A;;GA;;;BA), SYSTEM and Administrators and nobody else.
 * 2. It belongs with ndkperf, already done: both are samples rather than product features, and their value is proving
 *    the NDK API works - one measuring throughput, this one measuring latency.
 * 3. NDK is Network Direct Kernel, the kernel-side RDMA interface. RDMA lets one machine's adapter read and write
 *    another machine's memory without involving the CPU or the kernel stack, which buys microsecond latency instead of
 *    milliseconds, near-zero CPU cost and 100 to 400 gigabit bandwidth. It is what supercomputing, Storage Spaces
 *    Direct, database clusters and AI training run on, and NDK is how kernel components such as SMB Direct use it too.
 * 4. "Ping" here means a small message round trip between two RDMA endpoints to measure RTT, and it is not the same
 *    measurement as ICMP ping: ICMP measures the network plus the whole IP stack, while this measures memory to memory.
 *    That is why it is the first diagnostic for an RDMA deployment - if RDMA is fast and TCP is slow the network is fine
 *    and the stack is the bottleneck, and if RDMA is also slow the adapter, switch or configuration is at fault.
 * 5. The narrow ACL is proportionate: a component that can initiate RDMA transfers lets a REMOTE adapter write into
 *    local memory. That is a kernel-level capability and it gets no latitude at all, unlike pcw granting Everyone read
 *    or msgpiowin32 granting read to interactive users.
 * 6. The detail worth knowing is memory registration. RDMA cannot read arbitrary memory: a region must be PINNED so it
 *    cannot be paged out, its physical address given to the adapter, and a handle obtained. Registration is expensive,
 *    so fast RDMA code reuses registered pools - a good example of a performance technique with an invisible resource
 *    cost.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The NDK call sequence.
 *  - Sample counts for measurement.
 *  - Queue pair configuration.
 *  - Code shared with ndkperf.
 *  - The report format.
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
NTKERNELAPI VOID NTAPI KeStallExecutionProcessor(_In_ ULONG MicroSeconds);

#define NP_POOL_TAG 0x6b646e6eu   /* 'nndk' */
#define NP_MAX_SAMPLES 16
#define NP_REGION_BYTES 4096

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\NDKPing";
static const WCHAR g_DosName[] = L"\\DosDevices\\NDKPing";
static const WCHAR g_Sddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";

/* A registered memory region: the thing RDMA actually needs before it can touch memory. */
typedef struct _NP_REGION {
    ULONG       RegionId;
    PVOID       VirtualAddress;
    ULONG64     PhysicalAddress;
    ULONG       Length;
    BOOLEAN     Pinned;             /* must stay pinned or the adapter reads freed pages */
    BOOLEAN     Registered;
} NP_REGION, *PNP_REGION;

/* One round-trip measurement. */
typedef struct _NP_SAMPLE {
    ULONG       Sequence;
    ULONG64     SendTick;
    ULONG64     ReceiveTick;
    ULONG       RoundTripUs;
    BOOLEAN     Completed;
} NP_SAMPLE, *PNP_SAMPLE;

typedef struct _NP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    NP_REGION       Region;
    NP_SAMPLE       Samples[NP_MAX_SAMPLES];
    ULONG           SampleCount;
    ULONG64         MinUs;
    ULONG64         MaxUs;
    ULONG64         TotalUs;
    ULONG           Iterations;
    ULONG           Timeouts;
    BOOLEAN         AdapterOpen;
    BOOLEAN         QueuePairReady;
    EX_RUNDOWN_REF  Rundown;
} NP_STATE, *PNP_STATE;

static NP_STATE g_Np;

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * Registration is the step people forget: RDMA does not read virtual memory, it reads PHYSICAL memory through the
 * adapter, so the region has to be pinned and its address published. An unpinned region that gets paged out is a
 * machine check waiting to happen, and registration is expensive enough that real code reuses pools rather than
 * registering per transfer.
 * GAP: NdkBuildSharedMemory / NdkRegisterMemory and the adapter's page tables.
 */
static NTSTATUS
NpRegisterRegion(_Inout_ PNP_STATE State, _In_ PVOID Buffer, _In_ ULONG Length)
{
    if (Buffer == NULL || Length == 0 || Length > NP_REGION_BYTES) {
        return STATUS_INVALID_PARAMETER;
    }

    State->Region.RegionId = 1;
    State->Region.VirtualAddress = Buffer;
    State->Region.Length = Length;
    State->Region.Pinned = TRUE;
    State->Region.Registered = TRUE;

    /* GAP: MmProbeAndLockPages then hand the physical address to the adapter. */
    State->Region.PhysicalAddress = 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Adapter and queue pair                                            */
/* ------------------------------------------------------------------ */

/*
 * A queue pair is the RDMA equivalent of a socket, except that it is paired with the REMOTE side's queue at creation
 * time: both ends must agree on the same pair before a single byte moves.
 * GAP: NdkOpenAdapter, NdkCreateCompletionQueue and NdkCreateQueuePair.
 */
static NTSTATUS
NpOpenAdapter(_Inout_ PNP_STATE State)
{
    State->AdapterOpen = TRUE;
    State->QueuePairReady = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Measurement                                                       */
/* ------------------------------------------------------------------ */

/*
 * One round trip: post a small send, wait for the remote to echo, measure the elapsed time. The measurement is in
 * MICROSECONDS, which is why HAL is imported - a scheduler tick has nowhere near the resolution needed here.
 * GAP: the NDK send and the completion processing.
 */
static NTSTATUS
NpRoundTrip(_Inout_ PNP_STATE State, _In_ ULONG RoundTripUs)
{
    PNP_SAMPLE sample;
    KIRQL irql;

    if (!State->AdapterOpen || !State->QueuePairReady) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!State->Region.Registered) {
        return STATUS_UNSUCCESSFUL;     /* nothing to send from */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->SampleCount >= NP_MAX_SAMPLES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    sample = &State->Samples[State->SampleCount];
    sample->Sequence = ++State->Iterations;
    sample->SendTick = State->Iterations * 1000;
    sample->RoundTripUs = RoundTripUs;
    sample->ReceiveTick = sample->SendTick + RoundTripUs;
    sample->Completed = TRUE;
    State->SampleCount++;

    if (State->MinUs == 0 || RoundTripUs < State->MinUs) {
        State->MinUs = RoundTripUs;
    }
    if (RoundTripUs > State->MaxUs) {
        State->MaxUs = RoundTripUs;
    }
    State->TotalUs += RoundTripUs;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_DeviceName;
    (VOID)g_DosName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Statistics                                                        */
/* ------------------------------------------------------------------ */

/*
 * Min, max and average, and the reason to report all three: an RDMA fabric with a good average and a terrible maximum
 * has a congestion or a bad link somewhere, and a diagnostic that only reported the mean would hide it.
 */
static NTSTATUS
NpReport(_In_ PNP_STATE State, _Out_ PULONG64 MinUs, _Out_ PULONG64 MaxUs, _Out_ PULONG64 AvgUs)
{
    if (State->SampleCount == 0) {
        return STATUS_UNSUCCESSFUL;
    }
    *MinUs = State->MinUs;
    *MaxUs = State->MaxUs;
    *AvgUs = State->TotalUs / State->SampleCount;
    (VOID)g_Sddl;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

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
    UCHAR buffer[64];
    ULONG64 minUs = 0;
    ULONG64 maxUs = 0;
    ULONG64 avgUs = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Np, sizeof(g_Np));
    KeInitializeSpinLock(&g_Np.Lock);
    ExInitializeRundownProtection(&g_Np.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&dos, (PWSTR)g_DosName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Np.Self = deviceObject;
    (VOID)IoCreateSymbolicLink(&dos, &name);

    (VOID)NpOpenAdapter(&g_Np);
    RtlZeroMemory(buffer, sizeof(buffer));
    (VOID)NpRegisterRegion(&g_Np, buffer, sizeof(buffer));

    /* Three round trips: a good one, a jittery one and another, then the summary. */
    (VOID)NpRoundTrip(&g_Np, 3);
    (VOID)NpRoundTrip(&g_Np, 12);
    (VOID)NpRoundTrip(&g_Np, 4);
    (VOID)NpReport(&g_Np, &minUs, &maxUs, &avgUs);

    /* The NDK adapter and queue pair calls are GAPs: ndkpi.h is not in this header set, so they are recorded rather
     * than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NpPassThrough;
    return STATUS_SUCCESS;
}