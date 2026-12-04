/*
 * vfpext.c — Clean-room C reimplementation of Microsoft's VfpExt.sys
 *             ("Microsoft Azure VFP Extension", 1636 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Microsoft Azure VFP Extension" - the most explicit cloud reference in this project - with six DLLs including NDIS, cng and ksecdd. The strings are a
 *    family of performance counters for VFP ports and QoS queues.
 * 2. VFP is the Virtual Filtering Platform, Hyper-V's programmable switch data plane: ACLs, NAT, QoS, tenant encapsulation and load balancing. vms witch forwards and this enforces,
 *    both as NDIS lightweight filters in the same path.
 * 3. Why Azure's component lives in client Windows is the same story as Storage Spaces: one body of code serving Azure hosts, Windows clients and Windows Server SDN. Cloud
 *    infrastructure pushed down whole rather than in a cut-down form, which is what 1636 KB suggests.
 * 4. The two counter families differ meaningfully. Ports have Dropped counters and queues do not, because a port is where a policy can refuse while a queue can only delay - the
 *    distinction between an enforcement point and a scheduling point. And both families carry Average values alongside Totals, which means VFP maintains sliding averages rather
 *    than only accumulating.
 * 5. The overlap with winnat is worth noting: both do NAT and ACLs, but winnat is host-level NAT for containers leaving the machine while this is switch-level filtering for
 *    tenant isolation. Two independent implementations of one capability, as with the three software RAID stacks.
 * 6. The cost of pushing it down is that it runs even when unused. As a lightweight filter it binds to every adapter by default, so every packet on every client Windows machine
 *    passes through VFP's code even with an empty policy. That is why a 1636 KB driver can appear to do nothing - and it is the same bargain MsSecFlt and WdFilter make as
 *    file-system filters: being in the path by default is the point, and the price.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The VFP policy format.
 *  - Encapsulation protocols.
 *  - ACL matching.
 *  - QoS scheduling.
 *  - The Azure control plane interface.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VF_POOL_TAG 0x74706576u   /* 'vept' */
#define VF_MAX_PORTS 4
#define VF_MAX_QUEUES 4

/* Observed strings: two counter families, differing in one meaningful way. */
static const WCHAR g_PortInboundTraffic[] = L"VFP Port Total Inbound Network Traffic";
static const WCHAR g_PortInboundDropped[] = L"VFP Port Total Inbound Dropped Network Packets";
static const WCHAR g_PortOutboundAvg[] = L"VFP Port Average Outbound Network Traffic";
static const WCHAR g_PortOutboundTraffic[] = L"VFP Port Total Outbound Network Traffic";
static const WCHAR g_PortOutboundDropped[] = L"VFP Port Total Outbound Dropped Network Packets";
static const WCHAR g_QueueInboundAvg[] = L"VFP QoS Queue Average Inbound Network Traffic";
static const WCHAR g_QueueInboundTraffic[] = L"VFP QoS Queue Total Inbound Network Traffic";
static const WCHAR g_QueueOutboundAvg[] = L"VFP QoS Queue Average Outbound Network Traffic";
static const WCHAR g_QueueOutboundTraffic[] = L"VFP QoS Queue Total Outbound Network Traffic";
static const WCHAR g_ImageName[] = L"vfpext.sys";

/* The policy actions VFP can take on a packet. */
typedef enum _VF_ACTION {
    VfActionAllow = 0,
    VfActionDrop,
    VfActionNat,
    VfActionEncap                  /* tenant isolation: VXLAN or NVGRE */
} VF_ACTION;

/* A port is the enforcement point: it is where a packet can be refused. */
typedef struct _VF_PORT {
    ULONG       PortId;
    ULONG64     InboundBytes;
    ULONG64     OutboundBytes;
    ULONG       InboundDropped;
    ULONG       OutboundDropped;
    ULONG       NatTranslations;
    ULONG       Encapsulations;
    BOOLEAN     Active;
} VF_PORT, *PVF_PORT;

/* A QoS queue schedules; it delays rather than discards, which is why it has no Dropped counter. */
typedef struct _VF_QUEUE {
    ULONG       QueueId;
    ULONG64     InboundBytes;
    ULONG64     OutboundBytes;
    ULONG       Throttled;
    ULONG       LimitBytesPerSecond;
    BOOLEAN     Active;
} VF_QUEUE, *PVF_QUEUE;

typedef struct _VF_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VF_PORT         Ports[VF_MAX_PORTS];
    ULONG           PortCount;
    VF_QUEUE        Queues[VF_MAX_QUEUES];
    ULONG           QueueCount;
    ULONG           PacketsSeen;        /* even with an empty policy */
    ULONG           PacketsAllowed;
    ULONG           PacketsDropped;
    ULONG           EncapSessions;
    BOOLEAN         PolicyEmpty;        /* in the path doing nothing, which is the normal client case */
    EX_RUNDOWN_REF  Rundown;
} VF_STATE, *PVF_STATE;

static VF_STATE g_Vf;

/* ------------------------------------------------------------------ */
/* Ports                                                            */
/* ------------------------------------------------------------------ */

/*
 * A port enforces: allow, drop, translate or encapsulate. Dropping is what makes it an enforcement point rather than a scheduler, and the Dropped counters exist only here for
 * that reason.
 * GAP: the VFP policy format and the ACL matcher.
 */
static NTSTATUS
VfEvaluateOnPort(_Inout_ PVF_STATE State, _In_ ULONG PortId, _In_ ULONG Length,
                 _In_ BOOLEAN Inbound, _In_ VF_ACTION Action)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        PVF_PORT port = &State->Ports[i];

        if (port->PortId != PortId || !port->Active) {
            continue;
        }
        /* Every packet is evaluated, even with no policy. */
        State->PacketsSeen++;

        switch (Action) {
        case VfActionAllow:
            if (Inbound) {
                port->InboundBytes += Length;
            } else {
                port->OutboundBytes += Length;
            }
            State->PacketsAllowed++;
            return STATUS_SUCCESS;
        case VfActionDrop:
            if (Inbound) {
                port->InboundDropped++;
                (VOID)g_PortInboundDropped;
            } else {
                port->OutboundDropped++;
                (VOID)g_PortOutboundDropped;
            }
            State->PacketsDropped++;
            return STATUS_ACCESS_DENIED;
        case VfActionNat:
            port->NatTranslations++;
            State->PacketsAllowed++;
            return STATUS_SUCCESS;
        case VfActionEncap:
            port->Encapsulations++;
            State->EncapSessions++;
            State->PacketsAllowed++;
            return STATUS_SUCCESS;
        default:
            return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* QoS                                                              */
/* ------------------------------------------------------------------ */

/*
 * A queue does not drop, it delays - which is why its counter family has no Dropped values. Throttling is scheduling, and the distinction matters when reading the counters.
 */
static NTSTATUS
VfScheduleInQueue(_Inout_ PVF_STATE State, _In_ ULONG QueueId, _In_ ULONG Length,
                  _In_ ULONG CurrentRate)
{
    ULONG i;

    for (i = 0; i < State->QueueCount; i++) {
        PVF_QUEUE queue = &State->Queues[i];

        if (queue->QueueId != QueueId || !queue->Active) {
            continue;
        }
        if (CurrentRate > queue->LimitBytesPerSecond) {
            /* Over the limit: hold the packet, do not discard it. */
            queue->Throttled++;
            return STATUS_UNSUCCESSFUL;
        }
        queue->OutboundBytes += Length;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
VfAddPort(_Inout_ PVF_STATE State, _Out_ PULONG PortId)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= VF_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Ports[State->PortCount].PortId = State->PortCount + 1;
    State->Ports[State->PortCount].Active = TRUE;
    *PortId = State->Ports[State->PortCount].PortId;
    State->PortCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
VfAddQueue(_Inout_ PVF_STATE State, _In_ ULONG LimitBytesPerSecond, _Out_ PULONG QueueId)
{
    KIRQL irql;

    if (LimitBytesPerSecond == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->QueueCount >= VF_MAX_QUEUES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Queues[State->QueueCount].QueueId = State->QueueCount + 1;
    State->Queues[State->QueueCount].LimitBytesPerSecond = LimitBytesPerSecond;
    State->Queues[State->QueueCount].Active = TRUE;
    *QueueId = State->Queues[State->QueueCount].QueueId;
    State->QueueCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_PortInboundTraffic;
    (VOID)g_PortOutboundTraffic;
    (VOID)g_PortOutboundAvg;
    (VOID)g_QueueInboundAvg;
    (VOID)g_QueueInboundTraffic;
    (VOID)g_QueueOutboundAvg;
    (VOID)g_QueueOutboundTraffic;
    (VOID)g_ImageName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
VfPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portId = 0;
    ULONG queueId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vf, sizeof(g_Vf));
    KeInitializeSpinLock(&g_Vf.Lock);
    ExInitializeRundownProtection(&g_Vf.Rundown);
    g_Vf.PolicyEmpty = TRUE;            /* the normal client case: in the path, doing nothing */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vf.Self = deviceObject;

    /* One port allowing a packet, one dropping a packet, one encapsulated for a tenant, and a QoS queue that throttles rather than drops. */
    (VOID)VfAddPort(&g_Vf, &portId);
    (VOID)VfAddQueue(&g_Vf, 1000000, &queueId);
    (VOID)VfEvaluateOnPort(&g_Vf, portId, 1500, TRUE, VfActionAllow);
    (VOID)VfEvaluateOnPort(&g_Vf, portId, 1500, FALSE, VfActionDrop);
    (VOID)VfEvaluateOnPort(&g_Vf, portId, 1500, FALSE, VfActionEncap);
    (VOID)VfScheduleInQueue(&g_Vf, queueId, 1500, 2000000);   /* over the limit: held, not dropped */

    /* The policy format, the ACL matcher, encapsulation and the Azure control plane are GAPs: the VFP headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VfPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VfPassThrough;
    return STATUS_SUCCESS;
}