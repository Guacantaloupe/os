/*
 * pacer.c — Clean-room C reimplementation of Microsoft's pacer.sys
 *            ("QoS Packet Scheduler" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "QoS Packet Scheduler", but the SERVICE is Psched
 *    (there is no Services\pacer key). Group NDIS, boot start. Five DLLs, 169
 *    imports: ntoskrnl (92), NDIS (44), NETIO (26), fwpkclnt (6), HAL (1).
 * 2. Mechanism - the interesting choice is how it times traffic:
 *      NETIO exports ELEVEN timer-wheel functions (RtlInitializeTimerWheel,
 *          RtlUpdateCurrentTimerWheelTick, RtlGetNextExpiredTimerWheelEntry,
 *          RtlIndicateTimerWheelEntryTimerStart, Suspend/Resume, Return, Cleanup).
 *          A timer wheel processes thousands of expiries per tick; KeSetTimer per
 *          flow would not scale to a machine with many paced streams. That is
 *          the whole reason the wheel is used here.
 *      NDIS (44 NdisF*) - it is a lightweight filter, so every send passes
 *          through it.
 *      WFP (6 fwpkclnt) - it does NOT implement its own filtering layer; it
 *          registers callouts onto the existing ones
 *          (FwpiCalloutRegisterAndAddWithoutDevice0).
 *      the NETIO handle factory (HfCreateFactory / HfAllocateHandle32) gives each
 *          flow a 32-bit handle that user mode can reference.
 *      PCW counters for per-flow statistics.
 *    Strings describe the policy: ServiceTypeBestEffort / ControlledLoad /
 *    Guaranteed / NetworkControl, DiffservByteMappingConforming and
 *    ...NonConforming (DSCP to internal priority), UserPriorityMapping (802.1p),
 *    MaxOutstandingSends, NonBestEffortLimit (QoS traffic must not starve the
 *    rest) and DisableRecursionFix - which tells you this driver has been bitten
 *    by a re-entrancy bug at some point.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The token-bucket parameters (committed and peak rate).
 *  - The timer-wheel tick and the per-tick batch budget.
 *  - The ServiceType to DSCP mapping table.
 *  - What re-entrancy DisableRecursionFix guards.
 *  - The Pacer Flow / Pacer Pipe object layouts.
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
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define PC_POOL_TAG 0x65636170u   /* 'pace' */
#define PC_MAX_FLOWS 64
#define PC_TICK_MS 1
#define PC_MAX_SENDS_PER_TICK 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Psched";
static const WCHAR g_LinkName[] = L"\\DosDevices\\Psched";
static const WCHAR g_PolicyKey[] =
    L"\\Registry\\Machine\\SOFTWARE\\Policies\\Microsoft\\Windows\\PSched";
static const WCHAR g_FlowName[] = L"Pacer Flow";
static const WCHAR g_PipeName[] = L"Pacer Pipe";
static const WCHAR g_ValueMaxOutstanding[] = L"MaxOutstandingSends";
static const WCHAR g_ValueNonBestEffortLimit[] = L"NonBestEffortLimit";
static const WCHAR g_ValueDiffservConforming[] = L"DiffservByteMappingConforming";
static const WCHAR g_ValueUserPriority[] = L"UserPriorityMapping";
static const WCHAR g_ValueDisableRecursionFix[] = L"DisableRecursionFix";
static const WCHAR g_GlobalInterface[] = L"Traffic Control Global Interface";

/* The QoS service types the driver classifies into. */
typedef enum _PC_SERVICE_TYPE {
    PcServiceBestEffort = 0,
    PcServiceControlledLoad,
    PcServiceGuaranteed,
    PcServiceNetworkControl
} PC_SERVICE_TYPE;

/*
 * A flow is shaped by a token bucket. The bucket refills at CommittedRate and may
 * burst to PeakRate; a conforming packet gets the DSCP from
 * DiffservByteMappingConforming, otherwise the non-conforming mapping.
 */
typedef struct _PC_FLOW {
    ULONG           Handle;             /* HfAllocateHandle32 */
    PC_SERVICE_TYPE ServiceType;
    ULONG64         CommittedRate;      /* bytes per second */
    ULONG64         PeakRate;
    ULONG64         Tokens;
    ULONG           Outstandings;       /* MaxOutstandingSends */
    ULONG64         NextExpiryTick;     /* timer-wheel entry */
    BOOLEAN         NonConforming;
    BOOLEAN         Active;
} PC_FLOW, *PPC_FLOW;

typedef struct _PC_STATE {
    PDEVICE_OBJECT  Self;
    PVOID           WfpEngine;
    KSPIN_LOCK      Lock;
    PC_FLOW         Flows[PC_MAX_FLOWS];
    ULONG           FlowCount;
    ULONG64         CurrentTick;        /* RtlUpdateCurrentTimerWheelTick */
    ULONG           TickMs;
    ULONG           MaxSendsPerTick;
    ULONG           NonBestEffortLimit; /* percent of link */
    UCHAR           DiffservConforming[64];
    UCHAR           UserPriorityMapping[8];
    BOOLEAN         RecursionFixDisabled;
    EX_RUNDOWN_REF  Rundown;
} PC_STATE, *PPC_STATE;

static PC_STATE g_Pc;

/* ------------------------------------------------------------------ */
/* Token bucket                                                      */
/* ------------------------------------------------------------------ */

/*
 * Refill by elapsed ticks, then decide whether the packet conforms. A conforming
 * packet takes the DSCP from the conforming map; the rest are marked non
 * conforming and may be dropped once NonBestEffortLimit is reached.
 * GAP: the committed/peak parameters and the burst size.
 */
static BOOLEAN
PcRefillAndConform(_Inout_ PPC_STATE State, _Inout_ PPC_FLOW Flow, _In_ ULONG Bytes)
{
    ULONG64 elapsed;
    ULONG64 added;

    if (Flow->NextExpiryTick > State->CurrentTick) {
        return FALSE;               /* not due yet */
    }
    elapsed = State->CurrentTick - Flow->NextExpiryTick;
    if (elapsed == 0) {
        elapsed = 1;
    }

    /* Tokens are Bytes per second scaled by the tick length. */
    added = (Flow->CommittedRate / 1000) * elapsed * State->TickMs;
    Flow->Tokens += added;
    if (Flow->Tokens > Flow->PeakRate) {
        Flow->Tokens = Flow->PeakRate;      /* burst ceiling */
    }

    if (Flow->Tokens >= Bytes) {
        Flow->Tokens -= Bytes;
        Flow->NonConforming = FALSE;
        Flow->NextExpiryTick = State->CurrentTick + 1;
        return TRUE;
    }

    Flow->NonConforming = TRUE;
    Flow->NextExpiryTick = State->CurrentTick + 1;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Timer wheel                                                       */
/* ------------------------------------------------------------------ */

/*
 * The expiry list is a wheel: one tick advances the pointer and every entry in
 * that slot is due. Draining is bounded by MaxSendsPerTick so one busy tick
 * cannot monopolise the CPU.
 * GAP: the wheel size and the tick source.
 */
static VOID
PcAdvanceTick(_Inout_ PPC_STATE State)
{
    ULONG i;
    ULONG sent = 0;

    State->CurrentTick++;

    for (i = 0; i < State->FlowCount && sent < State->MaxSendsPerTick; i++) {
        PPC_FLOW flow = &State->Flows[i];

        if (!flow->Active) {
            continue;
        }
        if (flow->Outstandings >= State->NonBestEffortLimit && flow->NonConforming) {
            continue;               /* non-best-effort budget exhausted */
        }
        if (PcRefillAndConform(State, flow, 1)) {
            sent++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* DSCP / 802.1p mapping                                             */
/* ------------------------------------------------------------------ */

/*
 * DiffservByteMapping maps the 6-bit DSCP value to the internal priority, and
 * UserPriorityMapping does the same for the 802.1p user priority.
 * GAP: the actual tables, which come from the policy key.
 */
static UCHAR
PcMapDscp(_In_ PPC_STATE State, _In_ UCHAR Dscp)
{
    return State->DiffservConforming[Dscp & 0x3F];
}

static UCHAR
PcMapUserPriority(_In_ PPC_STATE State, _In_ UCHAR UserPriority)
{
    return State->UserPriorityMapping[UserPriority & 0x07];
}

/* ------------------------------------------------------------------ */
/* Flow creation                                                     */
/* ------------------------------------------------------------------ */

static NTSTATUS
PcCreateFlow(_Inout_ PPC_STATE State, _In_ PC_SERVICE_TYPE ServiceType,
             _In_ ULONG64 CommittedRate, _Out_ PPC_FLOW *Created)
{
    PPC_FLOW flow;
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->FlowCount >= PC_MAX_FLOWS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    flow = &State->Flows[State->FlowCount++];
    RtlZeroMemory(flow, sizeof(*flow));
    flow->Handle = State->FlowCount;        /* HfAllocateHandle32 in the original */
    flow->ServiceType = ServiceType;
    flow->CommittedRate = CommittedRate;
    flow->PeakRate = CommittedRate;         /* conservative default */
    flow->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_FlowName;
    (VOID)g_PipeName;
    *Created = flow;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PcDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the traffic-control IOCTL set behind \Device\Psched. */
    Irp->IoStatus.Status = STATUS_NOT_FOUND;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_FOUND;
}

static NTSTATUS NTAPI
PcPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    UNICODE_STRING link;
    PPC_FLOW flow = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Pc, sizeof(g_Pc));
    KeInitializeSpinLock(&g_Pc.Lock);
    ExInitializeRundownProtection(&g_Pc.Rundown);
    g_Pc.TickMs = PC_TICK_MS;
    g_Pc.MaxSendsPerTick = PC_MAX_SENDS_PER_TICK;
    g_Pc.NonBestEffortLimit = 80;       /* percent */
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    RtlInitUnicodeString(&link, (PWSTR)g_LinkName);

    status = IoCreateDevice(DriverObject, sizeof(PC_STATE), &name,
                            FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pc.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Pc;
    (VOID)IoCreateSymbolicLink(&link, &name);

    (VOID)PcCreateFlow(&g_Pc, PcServiceControlledLoad, 1000000, &flow);
    PcAdvanceTick(&g_Pc);

    (VOID)&PcMapDscp;
    (VOID)&PcMapUserPriority;
    (VOID)g_PolicyKey;
    (VOID)g_ValueMaxOutstanding;
    (VOID)g_ValueNonBestEffortLimit;
    (VOID)g_ValueDiffservConforming;
    (VOID)g_ValueUserPriority;
    (VOID)g_ValueDisableRecursionFix;
    (VOID)g_GlobalInterface;
    /* Imported and central to the original, but undeclared in this header set, so
     * recorded rather than stubbed with invented signatures:
     *   NdisFRegisterFilterDriver                  - the LWF registration
     *   RtlGetNextExpiredTimerWheelEntry           - the wheel drain (the pacing core)
     *   FwpiCalloutRegisterAndAddWithoutDevice0    - WFP callout registration
     *   HfCreateFactory / HfAllocateHandle32       - the flow handle factory
     *   PcwRegister / PcwAddInstance               - per-flow counters
     *   GetUnicastIpAddressTable                   - the interface address table */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PcPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PcDeviceControl;
    return STATUS_SUCCESS;
}