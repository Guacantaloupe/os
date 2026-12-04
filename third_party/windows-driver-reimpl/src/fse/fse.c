/*
 * fse.c — Clean-room C reimplementation of Microsoft's fse.sys
 *           ("Flow Steering Engine Driver", 239 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Flow Steering Engine Driver"; five DLLs - ntoskrnl, fwpkclnt, NDIS, NETIO and msrpc. Strings include
 *    \GLOBAL??\FseIoDevice, FlowSteeringEnabled, and again the bucket-index counters.
 * 2. Those counters - SummaryCount, NumAllocationFailures, NumLargeEventFailures, MinEntriesFlushed, NumBucketLimitReached - are the
 *    fifth appearance in this project, after afunix, spaceparser, wimmount and one more. Four domains already suggested a generic
 *    kernel facility; five unrelated domains, now including network flow steering, settles it.
 * 3. Flow steering is about which receive queue a flow lands in. A modern NIC has several queues, one per CPU, so interrupt and
 *    processing stay on the same core; without steering the NIC hashes, and hashing can put one overloaded flow on an overloaded
 *    queue, or move a connection between queues and cause reordering. Steering lets the driver say "this flow goes to queue 3" -
 *    explicitly, stickily, and with priority.
 * 4. fwpkclnt is imported because steering interacts with policy: a rule can only be applied to a flow the firewall permits. So this
 *    engine sits between WFP's decision and the NIC's queues. And msrpc is the first appearance of a kernel RPC client in a non-RPC
 *    driver here: rules arrive from user mode over RPC, the same need WdNisDrv meets with a communication port and AppvStrm with a
 *    pair of them.
 * 5. Two configuration layers show in the strings - Machine\Devices\Networking\Fse for per-device settings and the service's own
 *    Parameters key for global defaults - because a rule set needs a machine-wide default that individual adapters may override.
 * 6. The performance argument is worth stating because it is the third distinct flavour of determinism in this project. Isolating a
 *    CPU (ExecutionContext), allocating storage latency budgets (storqosflt) and steering network flows (here) are all the same
 *    bargain: give up flexibility, buy predictability. Configuration in exchange for certainty.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The rule format.
 *  - The NDIS queue interface.
 *  - Where WFP is consulted.
 *  - The RPC interface.
 *  - Whether the hash is configurable.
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

#define FS_POOL_TAG 0x65736666u   /* 'ffse' */
#define FS_BUCKET_LIMIT 8

/* Observed strings, including the bucket counters seen four times before. */
static const WCHAR g_DeviceName[] = L"\\GLOBAL??\\FseIoDevice";
static const WCHAR g_ValueFlowSteering[] = L"FlowSteeringEnabled";
static const WCHAR g_PerDeviceKey[] = L"\\Registry\\Machine\\Devices\\Networking\\Fse\\";
static const WCHAR g_ServiceKey[] =
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\fse\\Parameters\\";
static const WCHAR g_ValueSummaryCount[] = L"SummaryCount";
static const WCHAR g_ValueAllocationFailures[] = L"NumAllocationFailures";
static const WCHAR g_ValueLargeEventFailures[] = L"NumLargeEventFailures";
static const WCHAR g_ValueMinFlushed[] = L"MinEntriesFlushed";
static const WCHAR g_ValueBucketLimit[] = L"NumBucketLimitReached";

/* A steering rule: this flow belongs on that receive queue. */
typedef struct _FS_RULE {
    ULONG       RuleId;
    ULONG       Protocol;
    ULONG       LocalPort;
    ULONG       RemotePort;
    ULONG       QueueIndex;
    ULONG       Priority;
    ULONG       Hits;
    BOOLEAN     Sticky;             /* the same flow must keep the same queue */
    BOOLEAN     Active;
} FS_RULE, *PFS_RULE;

/* The bounded bucket index, which is the same construct seen four times before. */
typedef struct _FS_BUCKET {
    ULONG   Key;
    ULONG   RuleIndex;
    BOOLEAN InUse;
} FS_BUCKET, *PFS_BUCKET;

typedef struct _FS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FS_RULE         Rules[FS_BUCKET_LIMIT];
    ULONG           RuleCount;
    FS_BUCKET       Buckets[FS_BUCKET_LIMIT];
    ULONG           BucketLimitReached;
    ULONG           EntriesFlushed;
    ULONG           MinFlushed;
    ULONG           AllocationFailures;
    ULONG           SteersApplied;
    ULONG           PolicyDenials;  /* WFP would not permit the flow at all */
    BOOLEAN         SteeringEnabled;
    EX_RUNDOWN_REF  Rundown;
} FS_STATE, *PFS_STATE;

static FS_STATE g_Fs;

/* ------------------------------------------------------------------ */
/* Rules                                                             */
/* ------------------------------------------------------------------ */

/*
 * A rule names a flow and a queue. Sticky matters: without it the NIC's own hashing could move a connection between queues mid-stream
 * and reorder its packets, which the transport would read as loss.
 * GAP: the NDIS queue-setting call.
 */
static NTSTATUS
FsAddRule(_Inout_ PFS_STATE State, _In_ ULONG Protocol, _In_ ULONG LocalPort,
          _In_ ULONG RemotePort, _In_ ULONG QueueIndex, _In_ ULONG Priority,
          _In_ BOOLEAN Sticky, _Out_ PULONG RuleId)
{
    KIRQL irql;
    PFS_RULE rule;
    ULONG i;

    if (QueueIndex == 0 || Protocol == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RuleCount >= FS_BUCKET_LIMIT) {
        /* The bounded index again: flush rather than grow without limit. */
        State->BucketLimitReached++;
        State->EntriesFlushed++;
        State->RuleCount = 0;
        for (i = 0; i < FS_BUCKET_LIMIT; i++) {
            State->Buckets[i].InUse = FALSE;
        }
    }
    rule = &State->Rules[State->RuleCount++];
    RtlZeroMemory(rule, sizeof(*rule));
    rule->RuleId = State->RuleCount;
    rule->Protocol = Protocol;
    rule->LocalPort = LocalPort;
    rule->RemotePort = RemotePort;
    rule->QueueIndex = QueueIndex;
    rule->Priority = Priority;
    rule->Sticky = Sticky;
    rule->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    *RuleId = rule->RuleId;
    (VOID)g_DeviceName;
    (VOID)g_ValueSummaryCount;
    (VOID)g_ValueAllocationFailures;
    (VOID)g_ValueLargeEventFailures;
    (VOID)g_ValueMinFlushed;
    (VOID)g_ValueBucketLimit;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Steering                                                          */
/* ------------------------------------------------------------------ */

/*
 * The order matters: policy first, then steering. There is no point telling the NIC which queue to use for a flow the firewall is
 * about to drop - so a denial from the policy layer ends the decision here.
 * GAP: the WFP callout and the NDIS receive-queue assignment.
 */
static NTSTATUS
FsSteerFlow(_Inout_ PFS_STATE State, _In_ ULONG Protocol, _In_ ULONG LocalPort,
            _In_ ULONG RemotePort, _In_ BOOLEAN PolicyPermits, _Out_ PULONG QueueIndex)
{
    ULONG i;

    if (!State->SteeringEnabled) {
        return STATUS_UNSUCCESSFUL;     /* steering switched off: let the NIC hash */
    }
    if (!PolicyPermits) {
        State->PolicyDenials++;
        return STATUS_UNSUCCESSFUL;     /* the flow will not exist, so steering it is moot */
    }

    for (i = 0; i < State->RuleCount; i++) {
        PFS_RULE rule = &State->Rules[i];

        if (!rule->Active) {
            continue;
        }
        /* A zero port is a wildcard, which is how a rule can cover a whole protocol. */
        if (rule->Protocol != 0 && rule->Protocol != Protocol) {
            continue;
        }
        if (rule->LocalPort != 0 && rule->LocalPort != LocalPort) {
            continue;
        }
        if (rule->RemotePort != 0 && rule->RemotePort != RemotePort) {
            continue;
        }
        rule->Hits++;
        State->SteersApplied++;
        *QueueIndex = rule->QueueIndex;
        return STATUS_SUCCESS;
    }

    /* No rule: the NIC's own hash decides, which is the default and is fine until it is not. */
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                     */
/* ------------------------------------------------------------------ */

/*
 * Two layers on purpose: a machine-wide default under the service key, and per-adapter overrides under Devices\Networking. A rule set
 * that could not be overridden per adapter would force every NIC to share one policy.
 */
static NTSTATUS
FsSetEnabled(_Inout_ PFS_STATE State, _In_ BOOLEAN Enabled, _In_ BOOLEAN PerDevice)
{
    State->SteeringEnabled = Enabled;
    if (PerDevice) {
        (VOID)g_PerDeviceKey;
    } else {
        (VOID)g_ServiceKey;
    }
    (VOID)g_ValueFlowSteering;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
FsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG ruleId = 0;
    ULONG queueIndex = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Fs, sizeof(g_Fs));
    KeInitializeSpinLock(&g_Fs.Lock);
    ExInitializeRundownProtection(&g_Fs.Rundown);
    g_Fs.SteeringEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Fs.Self = deviceObject;

    /* Steer RDP traffic to queue 2, then try to steer a flow the firewall refuses. */
    (VOID)FsAddRule(&g_Fs, 6 /* TCP */, 3389, 0, 2, 100, TRUE, &ruleId);
    (VOID)FsSteerFlow(&g_Fs, 6, 3389, 51000, TRUE, &queueIndex);
    (VOID)FsSteerFlow(&g_Fs, 6, 443, 51001, FALSE, &queueIndex);   /* policy denied */
    (VOID)FsSetEnabled(&g_Fs, TRUE, FALSE);

    /* The WFP callouts, the NDIS queue interface and the RPC binding are GAPs: fwpsk.h, ndis.h and the RPC headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FsPassThrough;
    return STATUS_SUCCESS;
}