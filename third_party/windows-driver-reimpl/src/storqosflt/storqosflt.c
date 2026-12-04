/*
 * storqosflt.c — Clean-room C reimplementation of Microsoft's storqosflt.sys
 *                  ("Storage QoS Filter", 131 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage QoS Filter"; four DLLs - ntoskrnl, HAL, FLTMGR and ksecdd.
 * 2. It is the storage counterpart of mmcss (round 228), and the fifth resource allocator in this project: mmcss
 *    allocates CPU time, qWave reserves network bandwidth, pacer shapes packet rate, bam limits background activity,
 *    and this one limits storage by flow.
 * 3. The strings give QoS three dimensions: LatencyTargetMicroseconds, MinimumDeviceLatencyMicroseconds and
 *    UnreservedCapacityPercent, plus \DefaultFlow for unclassified I/O.
 * 4. The choice to express the goal as a LATENCY target rather than an IOPS ceiling is the design insight. A ceiling of
 *    a thousand IOPS means something very different on a slow device than on a fast one, so it does not describe what
 *    the user experiences. A latency target does: "this workload must see under ten milliseconds" leaves how many IOPS
 *    that takes to the hardware. That is why the driver must MEASURE the device's minimum latency - to decide whether
 *    the target is even reachable - and refuse a target below the floor rather than pretend to meet it.
 * 5. UnreservedCapacityPercent exists to prevent a subtler failure: if every unit of capacity is reserved, no new
 *    workload can be guaranteed anything and the system reaches a state where every flow is waiting for its own share.
 *    Keeping a percentage unreserved guarantees progress always happens - the standard defence against complete
 *    starvation, different in purpose from the bounded-resource limits in afunix and TsUsbFlt, which guard against
 *    exhaustion rather than deadlock.
 * 6. ksecdd appears for the NINTH distinct purpose here, after storage encryption, classpnp hashing, IPsec,
 *    rdbss/dfsc identity, hidbth, filecrypt, ucmcx device policy and usbhub3 authentication: validating the integrity of
 *    a QoS policy. Policies come from user-mode services such as Hyper-V's manager, so without validation a process
 *    could forge a policy granting itself unlimited capacity.
 * 7. The hard part is that latency is an OUTPUT, not an input. IOPS can be controlled by admitting or refusing
 *    requests; latency is the joint result of queue depth, device speed and request size, so the driver has to ESTIMATE
 *    what the current queue will produce and decide from that. Controlling an indirect quantity is the classic control
 *    problem, and it is why this is far harder than mmcss, where the quantity being allocated is directly observable.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Flow identification.
 *  - The latency estimation model.
 *  - Device baseline measurement.
 *  - The ksecdd policy validation interface.
 *  - Coordination across volumes.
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

#define SQ_POOL_TAG 0x736f7173u   /* 'sqos' */
#define SQ_MAX_FLOWS 8

/* Observed strings. */
static const WCHAR g_FilterName[] = L"Storage QoS Filter - Volume";
static const WCHAR g_DefaultFlowName[] = L"\\DefaultFlow";
static const WCHAR g_ValueLatencyTarget[] = L"LatencyTargetMicroseconds";
static const WCHAR g_ValueMinDeviceLatency[] = L"MinimumDeviceLatencyMicroseconds";
static const WCHAR g_ValueUnreserved[] = L"UnreservedCapacityPercent";
static const WCHAR g_QosKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\QoS";

/* One flow: a workload the policy applies to. Unclassified I/O lands on the default flow. */
typedef struct _SQ_FLOW {
    ULONG       FlowId;
    WCHAR       Name[32];
    ULONG       LatencyTargetUs;
    ULONG       ReservedIops;
    ULONG       IssuedIops;
    ULONG       QueuedRequests;
    ULONG64     BytesServed;
    BOOLEAN     IsDefault;
} SQ_FLOW, *PSQ_FLOW;

typedef struct _SQ_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SQ_FLOW         Flows[SQ_MAX_FLOWS];
    ULONG           FlowCount;
    ULONG           DeviceMinLatencyUs;     /* the floor: no target below this is reachable */
    ULONG           UnreservedPercent;
    ULONG           ReservedPercent;        /* the rest */
    ULONG           PolicyValidations;
    ULONG           PolicyRejections;
    ULONG           ThrottleEvents;
    BOOLEAN         Attached;
    EX_RUNDOWN_REF  Rundown;
} SQ_STATE, *PSQ_STATE;

static SQ_STATE g_Sq;

/* ------------------------------------------------------------------ */
/* Flows                                                             */
/* ------------------------------------------------------------------ */

/*
 * Every workload gets a flow, and anything unclassified goes to \DefaultFlow rather than being exempt. That default is
 * what keeps a policy from being trivially evaded by producing I/O the classifier does not recognise.
 * GAP: the flow classifier itself.
 */
static NTSTATUS
SqAddFlow(_Inout_ PSQ_STATE State, _In_ ULONG LatencyTargetUs, _In_ ULONG ReservedIops,
          _In_ BOOLEAN IsDefault, _Out_ PULONG FlowId)
{
    KIRQL irql;
    PSQ_FLOW flow;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FlowCount >= SQ_MAX_FLOWS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    flow = &State->Flows[State->FlowCount++];
    RtlZeroMemory(flow, sizeof(*flow));
    flow->FlowId = State->FlowCount;
    flow->LatencyTargetUs = LatencyTargetUs;
    flow->ReservedIops = ReservedIops;
    flow->IsDefault = IsDefault;
    if (IsDefault) {
        for (i = 0; i < 31 && g_DefaultFlowName[i] != L'\0'; i++) {
            flow->Name[i] = g_DefaultFlowName[i];
        }
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *FlowId = flow->FlowId;
    (VOID)g_FilterName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reachability                                                      */
/* ------------------------------------------------------------------ */

/*
 * A target below the device's floor is not a strict policy, it is an impossible one, and accepting it would guarantee
 * permanent failure. Refusing it up front is the only honest answer.
 */
static NTSTATUS
SqCheckReachable(_Inout_ PSQ_STATE State, _In_ ULONG FlowId)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        PSQ_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        if (flow->LatencyTargetUs != 0 && flow->LatencyTargetUs < State->DeviceMinLatencyUs) {
            State->PolicyRejections++;
            return STATUS_UNSUCCESSFUL;     /* below the floor: unreachable */
        }
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Estimation                                                        */
/* ------------------------------------------------------------------ */

/*
 * Latency is estimated from the queue: the device's floor plus one service time per queued request. That is a crude
 * model and it is the correct SHAPE of the problem - the quantity being controlled cannot be set directly, only
 * inferred from what is already outstanding.
 * GAP: the real service-time model, which depends on request size and device behaviour.
 */
static ULONG
SqEstimateLatencyUs(_Inout_ PSQ_STATE State, _In_ ULONG FlowId)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        PSQ_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        return State->DeviceMinLatencyUs + (flow->QueuedRequests * State->DeviceMinLatencyUs);
    }
    return State->DeviceMinLatencyUs;
}

/*
 * Admission control: a request is refused when serving it would push the estimated latency past the target. Refusing
 * rather than queueing is the point - a queue that grows without bound meets no latency target at all.
 */
static NTSTATUS
SqAdmitRequest(_Inout_ PSQ_STATE State, _In_ ULONG FlowId)
{
    ULONG i;
    ULONG estimated;

    for (i = 0; i < State->FlowCount; i++) {
        PSQ_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        estimated = SqEstimateLatencyUs(State, FlowId);
        if (flow->LatencyTargetUs != 0 && estimated > flow->LatencyTargetUs) {
            State->ThrottleEvents++;
            return STATUS_INSUFFICIENT_RESOURCES;   /* back-pressure, never a growing queue */
        }
        flow->QueuedRequests++;
        flow->IssuedIops++;
        return STATUS_SUCCESS;
    }
    return STATUS_UNSUCCESSFUL;
}

static VOID
SqCompleteRequest(_Inout_ PSQ_STATE State, _In_ ULONG FlowId, _In_ ULONG64 Bytes)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        if (State->Flows[i].FlowId != FlowId) {
            continue;
        }
        if (State->Flows[i].QueuedRequests > 0) {
            State->Flows[i].QueuedRequests--;
        }
        State->Flows[i].BytesServed += Bytes;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Policy integrity                                                  */
/* ------------------------------------------------------------------ */

/*
 * Policies are configured from user mode, so they have to be authenticated before they are applied; otherwise a process
 * could forge a policy granting itself unlimited capacity. This is the ninth distinct use of ksecdd in this project.
 */
static NTSTATUS
SqValidatePolicy(_Inout_ PSQ_STATE State, _In_ BOOLEAN Authenticated)
{
    if (!Authenticated) {
        State->PolicyRejections++;
        return STATUS_ACCESS_DENIED;
    }
    State->PolicyValidations++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Capacity                                                          */
/* ------------------------------------------------------------------ */

/*
 * A slice of capacity is deliberately left unreserved. Reserving all of it would leave a new workload nothing to
 * guarantee, and the system would reach a state where every flow waits for its own share.
 */
static NTSTATUS
SqSetUnreservedPercent(_Inout_ PSQ_STATE State, _In_ ULONG Percent)
{
    if (Percent == 0 || Percent > 100) {
        return STATUS_UNSUCCESSFUL;         /* reserving everything deadlocks the system */
    }
    State->UnreservedPercent = Percent;
    State->ReservedPercent = 100 - Percent;
    (VOID)g_ValueUnreserved;
    (VOID)g_ValueLatencyTarget;
    (VOID)g_ValueMinDeviceLatency;
    (VOID)g_QosKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SqPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG flowId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sq, sizeof(g_Sq));
    KeInitializeSpinLock(&g_Sq.Lock);
    ExInitializeRundownProtection(&g_Sq.Rundown);
    g_Sq.DeviceMinLatencyUs = 200;      /* an SSD's neighbourhood, measured in HAL terms */
    g_Sq.Attached = TRUE;               /* GAP: FltRegisterFilter */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK_FILE_SYSTEM,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sq.Self = deviceObject;

    (VOID)SqSetUnreservedPercent(&g_Sq, 10);

    /* A workload asking for 10 ms, which is reachable; a default flow to catch everything else. */
    (VOID)SqAddFlow(&g_Sq, 10000, 5000, FALSE, &flowId);
    (VOID)SqCheckReachable(&g_Sq, flowId);
    (VOID)SqAdmitRequest(&g_Sq, flowId);
    (VOID)SqAdmitRequest(&g_Sq, flowId);
    SqCompleteRequest(&g_Sq, flowId, 4096);

    (VOID)SqAddFlow(&g_Sq, 0, 0, TRUE, &flowId);    /* \DefaultFlow */
    (VOID)SqValidatePolicy(&g_Sq, TRUE);

    /* The minifilter registration is a GAP: fltmgr.h is not in this header set, so it is recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SqPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SqPassThrough;
    return STATUS_SUCCESS;
}