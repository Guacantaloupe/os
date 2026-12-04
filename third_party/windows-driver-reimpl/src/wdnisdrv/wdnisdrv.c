/*
 * wdnisdrv.c — Clean-room C reimplementation of Microsoft's WdNisDrv.sys
 *                ("Windows Defender Network Stream Filter", 141 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Windows Defender Network Stream Filter"; three DLLs - ntoskrnl, fwpkclnt and NDIS.
 * 2. It is the kernel half of Defender's network inspection: the engine and its signature database live in user mode
 *    (MsMpEng.exe) because they update several times a day and a driver cannot be swapped that often, so the interception
 *    happens in the kernel and the judgement happens outside it.
 * 3. That is the mirror image of mpsdrv (round 256). There the policy is user mode and the ACTION is in the kernel; here
 *    the interception is in the kernel and the JUDGEMENT is in user mode. Data flows the other way.
 * 4. The diagnostic strings describe WFP REINJECTION: a callout may hold a packet, hand it to user mode, and inject it back
 *    into the flow afterwards. "Service requested a sync reinjection but traffic queue is empty" is the failure mode of that
 *    handshake, and "Custom UDP content is not supported" is an honest admission that TCP gets fuller treatment than UDP -
 *    protocol capability limits detection capability.
 * 5. \Callback\WdProcessNotificationCallback exists because a connection is only judgeable if you know which process owns
 *    it: much of the detection is process reputational. So the driver tracks process lifetimes, the same pattern as
 *    ExecutionContext registering for thread exit - kernel components must follow user-mode entities. It is the fourth
 *    \Callback\ consumer here, after rspndr, msseccore and dam.
 * 6. The trade-off that shapes the real implementation is not visible in the strings but must exist: handing every
 *    connection to user mode costs a microsecond or two per switch across tens of thousands of connections. So only
 *    suspicious flows go up, submissions are batched, and verdicts are cached per process. Security features have to
 *    engineer their cost away, and this is the clearest example here - compare mpsdrv, which judges in the kernel and
 *    therefore pays less.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The WFP callout layer.
 *  - Reinjection implementation.
 *  - The flow context structure.
 *  - The interface to MsMpEng.
 *  - The performance optimisations.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define WD_POOL_TAG 0x6e647764u   /* 'dwnd' */
#define WD_MAX_FLOWS 8

/* Observed strings. */
static const WCHAR g_ProcessCallbackName[] = L"\\Callback\\WdProcessNotificationCallback";
static const WCHAR g_NriCallbackName[] = L"\\Callback\\WdNriNotificationCallback";
static const WCHAR g_MsgCustomContent[] = L"Sending custom content on flow";
static const WCHAR g_MsgNoUdpCustom[] = L"Custom UDP content is not supported";
static const WCHAR g_MsgEmptyQueue[] =
    L"Service requested a sync reinjection but traffic queue is empty";
static const WCHAR g_MsgNoContext[] = L"Flow context not found on reinjection. Connection id: ";
static const WCHAR g_MsgRemoveContext[] = L"Removing contexts for flow id";

/* Whether the flow has been sent to user mode and is waiting to come back. */
typedef enum _WD_FLOW_STATE {
    WdFlowInspecting = 0,           /* held, awaiting a verdict */
    WdFlowReinjected,               /* cleared to continue */
    WdFlowBlocked
} WD_FLOW_STATE;

/* One inspected connection. */
typedef struct _WD_FLOW {
    ULONG           FlowId;
    ULONG           ProcessId;      /* needed because detection is largely reputational */
    BOOLEAN         IsUdp;
    WD_FLOW_STATE   State;
    BOOLEAN         Queued;         /* a packet is available for reinjection */
    ULONG           Inspections;
    ULONG           Reinjections;
} WD_FLOW, *PWD_FLOW;

typedef struct _WD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WD_FLOW         Flows[WD_MAX_FLOWS];
    ULONG           FlowCount;
    ULONG           VerdictsCached;     /* the optimisation that makes this affordable */
    ULONG           EmptyQueueErrors;
    ULONG           ContextLost;
    ULONG           UdpRefusals;
    ULONG           ProcessNotifications;
    BOOLEAN         CalloutsRegistered;
    EX_RUNDOWN_REF  Rundown;
} WD_STATE, *PWD_STATE;

static WD_STATE g_Wd;

/* ------------------------------------------------------------------ */
/* Flows                                                             */
/* ------------------------------------------------------------------ */

/*
 * A flow carries its owning process id because that is what makes a verdict possible: much of the detection is about which
 * program is connecting, not merely where to.
 * GAP: the WFP callout registration and the process attribution.
 */
static NTSTATUS
WdAddFlow(_Inout_ PWD_STATE State, _In_ ULONG ProcessId, _In_ BOOLEAN IsUdp, _Out_ PULONG FlowId)
{
    KIRQL irql;
    PWD_FLOW flow;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FlowCount >= WD_MAX_FLOWS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    flow = &State->Flows[State->FlowCount++];
    RtlZeroMemory(flow, sizeof(*flow));
    flow->FlowId = State->FlowCount;
    flow->ProcessId = ProcessId;
    flow->IsUdp = IsUdp;
    flow->State = WdFlowInspecting;
    flow->Queued = TRUE;                /* the packet that triggered the inspection */
    KeReleaseSpinLock(&State->Lock, irql);

    *FlowId = flow->FlowId;
    (VOID)g_ProcessCallbackName;
    (VOID)g_NriCallbackName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Inspection                                                        */
/* ------------------------------------------------------------------ */

/*
 * Handing a packet up to the engine is what costs: a switch to user mode and back per inspection. The driver therefore
 * caches verdicts per process and only escalates what looks suspicious - without that, Defender would throttle the network
 * it is trying to protect.
 * GAP: the interface to MsMpEng and the cache itself.
 */
static NTSTATUS
WdInspectFlow(_Inout_ PWD_STATE State, _In_ ULONG FlowId, _In_ BOOLEAN CustomContent,
              _Out_ PBOOLEAN Allow)
{
    ULONG i;

    *Allow = TRUE;

    for (i = 0; i < State->FlowCount; i++) {
        PWD_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }

        /* UDP does not get custom-content injection, and saying so is better than pretending. */
        if (CustomContent && flow->IsUdp) {
            State->UdpRefusals++;
            (VOID)g_MsgNoUdpCustom;
            return STATUS_NOT_SUPPORTED;
        }
        if (CustomContent) {
            (VOID)g_MsgCustomContent;
        }

        flow->Inspections++;
        State->VerdictsCached++;
        flow->State = WdFlowReinjected;
        *Allow = TRUE;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Reinjection                                                       */
/* ------------------------------------------------------------------ */

/*
 * Reinjection puts the held packet back into the stream. If the queue is empty the handshake has gone wrong - the packet may
 * have timed out or the flow may have ended - and that must be reported rather than silently dropping the traffic.
 */
static NTSTATUS
WdReinject(_Inout_ PWD_STATE State, _In_ ULONG FlowId)
{
    ULONG i;

    for (i = 0; i < State->FlowCount; i++) {
        PWD_FLOW flow = &State->Flows[i];

        if (flow->FlowId != FlowId) {
            continue;
        }
        if (!flow->Queued) {
            State->EmptyQueueErrors++;
            (VOID)g_MsgEmptyQueue;
            return STATUS_UNSUCCESSFUL;
        }
        /* GAP: FwpsInjectNetworkReceiveAsync. */
        flow->Queued = FALSE;
        flow->Reinjections++;
        flow->State = WdFlowReinjected;
        return STATUS_SUCCESS;
    }

    /* No context at all: the flow ended between the hold and the reinjection. */
    State->ContextLost++;
    (VOID)g_MsgNoContext;
    (VOID)g_MsgRemoveContext;
    return STATUS_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Process tracking                                                  */
/* ------------------------------------------------------------------ */

/*
 * A connection is only judgeable if the driver knows which process owns it, so process creation and exit are watched. The
 * same lesson as ExecutionContext following thread exits: kernel components must track user-mode lifetimes.
 */
static VOID
WdOnProcessNotification(_Inout_ PWD_STATE State, _In_ ULONG ProcessId, _In_ BOOLEAN Created)
{
    ULONG i;

    State->ProcessNotifications++;

    if (!Created) {
        /* The process is gone: its flows can no longer be attributed. */
        for (i = 0; i < State->FlowCount; i++) {
            if (State->Flows[i].ProcessId == ProcessId) {
                State->Flows[i].State = WdFlowReinjected;   /* let anything held continue */
                State->Flows[i].Queued = FALSE;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
WdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    BOOLEAN allow = TRUE;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wd, sizeof(g_Wd));
    KeInitializeSpinLock(&g_Wd.Lock);
    ExInitializeRundownProtection(&g_Wd.Rundown);
    g_Wd.CalloutsRegistered = TRUE;     /* GAP: FwpsCalloutRegister */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wd.Self = deviceObject;

    /* A TCP flow inspected and reinjected, then a reinjection with no packet queued: the broken handshake. */
    (VOID)WdAddFlow(&g_Wd, 4242, FALSE, &flowId);
    (VOID)WdInspectFlow(&g_Wd, flowId, FALSE, &allow);
    (VOID)WdReinject(&g_Wd, flowId);
    (VOID)WdReinject(&g_Wd, flowId);        /* queue now empty */
    WdOnProcessNotification(&g_Wd, 4242, FALSE);

    /* The WFP callouts, the MsMpEng interface and the callback registrations are GAPs: fwpsk.h and the Defender headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WdPassThrough;
    return STATUS_SUCCESS;
}