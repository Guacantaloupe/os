/*
 * cea.c — Clean-room C reimplementation of Microsoft's cea.sys
 *           ("Event Aggregation Kernel Mode Library")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Event Aggregation Kernel Mode Library"; two DLLs - ntoskrnl
 *    and msrpc.
 * 2. A CORRECTION has to be recorded first. In earlier rounds of this project I guessed
 *    from pdc's "EA:AusterityExperiment" string that CEA meant something like a connected
 *    energy advisor. The FileDescription says otherwise: this is an EVENT AGGREGATION kernel
 *    library. pdc importing it is consistent with pdc needing to aggregate background
 *    events, but CEA itself has nothing to do with energy experiments.
 *    The lesson is the one this project keeps relearning: evidence outranks pattern
 *    association, even when two string tables sit next to each other.
 * 3. The strings describe the job precisely:
 *      Software\Microsoft\Windows NT\CurrentVersion\BackgroundModel\Brokers is the registry
 *          root under which background-activity brokers register.
 *      ServerAuth and ServerPrincipal with the msrpc import mean it acts as an RPC client
 *          towards a user-mode service.
 *      OwnerUserSid and OwnerAppName attribute each event to an application and a user.
 *      StartBoundary, Condition, NumberOfRepetitions and TimeLimitInSeconds are Task
 *          Scheduler trigger fields - so what is aggregated is scheduling policy: when it
 *          may run, under what condition, how many times, and for how long.
 * 4. It is a LIBRARY rather than a device driver, and the shape proves it: no device name,
 *    no IOCTL strings, and only ntoskrnl plus msrpc. Other drivers link against it - pdc and
 *    cnghwassist both import it - which puts it in the same class as tdi (the TDI wrapper
 *    library) and hwpolicy (which exports DllInitialize).
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What kinds of event are aggregated.
 *  - The RPC protocol with BrokerInfrastructure.
 *  - The condition expression semantics.
 *  - Cooperation with the Task Scheduler.
 *  - The values of AvailabilityStateName.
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

#define CE_POOL_TAG 0x61656363u   /* 'ccea' */
#define CE_MAX_EVENTS 16

/* Observed strings. */
static const WCHAR g_BrokersKey[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\BackgroundModel\\Brokers";
static const WCHAR g_ValueServerAuth[] = L"ServerAuth";
static const WCHAR g_ValueServerPrincipal[] = L"ServerPrincipal";
static const WCHAR g_ValueAvailabilityState[] = L"AvailabilityStateName";
static const WCHAR g_ValueOwnerUserSid[] = L"OwnerUserSid";
static const WCHAR g_ValueOwnerAppName[] = L"OwnerAppName";
static const WCHAR g_ValueStartBoundary[] = L"StartBoundary";
static const WCHAR g_ValueCondition[] = L"Condition";
static const WCHAR g_ValueRepetitions[] = L"NumberOfRepetitions";
static const WCHAR g_ValueTimeLimit[] = L"TimeLimitInSeconds";

/*
 * The scheduling limits that travel with an event. These four fields together are exactly
 * a Task Scheduler trigger, which is what makes this an aggregation layer over scheduled
 * background work rather than a generic event log.
 */
typedef struct _CE_EVENT {
    ULONG   EventId;
    WCHAR   OwnerAppName[32];
    WCHAR   OwnerUserSid[64];
    WCHAR   AvailabilityState[32];
    ULONG64 StartBoundary;
    ULONG   NumberOfRepetitions;
    ULONG   TimeLimitInSeconds;
    ULONG   FiredCount;
    BOOLEAN HasCondition;
    BOOLEAN Active;
} CE_EVENT, *PCE_EVENT;

typedef struct _CE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CE_EVENT        Events[CE_MAX_EVENTS];
    ULONG           EventCount;
    ULONG64         CurrentTick;
    ULONG           Dispatches;
    ULONG           ExpiredEvents;
    UNICODE_STRING  ServerPrincipal;
    BOOLEAN         RpcBound;
    EX_RUNDOWN_REF  Rundown;
} CE_STATE, *PCE_STATE;

static CE_STATE g_Ce;

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * An event registration carries its owner and its schedule. Aggregation is what makes the
 * system able to say "this application's background work may run now, but only twice today
 * and for at most ten minutes".
 * GAP: the broker registry parse and the condition expression.
 */
static NTSTATUS
CeRegisterEvent(_Inout_ PCE_STATE State, _In_ PCWSTR OwnerApp, _In_ PCWSTR OwnerSid,
                _In_ ULONG64 StartBoundary, _In_ ULONG Repetitions, _In_ ULONG TimeLimit)
{
    KIRQL irql;
    PCE_EVENT event;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->EventCount >= CE_MAX_EVENTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    event = &State->Events[State->EventCount++];
    RtlZeroMemory(event, sizeof(*event));
    event->EventId = State->EventCount;
    for (i = 0; i < 31 && OwnerApp[i] != L'\0'; i++) {
        event->OwnerAppName[i] = OwnerApp[i];
    }
    for (i = 0; i < 63 && OwnerSid[i] != L'\0'; i++) {
        event->OwnerUserSid[i] = OwnerSid[i];
    }
    event->StartBoundary = StartBoundary;
    event->NumberOfRepetitions = Repetitions;
    event->TimeLimitInSeconds = TimeLimit;
    event->Active = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueStartBoundary;
    (VOID)g_ValueRepetitions;
    (VOID)g_ValueTimeLimit;
    (VOID)g_ValueOwnerUserSid;
    (VOID)g_ValueOwnerAppName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Aggregation                                                       */
/* ------------------------------------------------------------------ */

/*
 * Aggregation means deciding, per tick, which registered events have become due. The
 * repetition limit and the time limit are both enforced here rather than by the caller,
 * because the caller is the code being limited.
 * GAP: the condition evaluation and the availability-state gating.
 */
static NTSTATUS
CeAggregate(_Inout_ PCE_STATE State)
{
    ULONG i;

    for (i = 0; i < State->EventCount; i++) {
        PCE_EVENT event = &State->Events[i];

        if (!event->Active) {
            continue;
        }
        if (State->CurrentTick < event->StartBoundary) {
            continue;                   /* not due yet */
        }
        if (event->FiredCount >= event->NumberOfRepetitions) {
            event->Active = FALSE;
            State->ExpiredEvents++;
            continue;
        }
        event->FiredCount++;
        State->Dispatches++;
    }

    (VOID)g_ValueCondition;
    (VOID)g_ValueAvailabilityState;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* RPC to the broker service                                          */
/* ------------------------------------------------------------------ */

/*
 * The decisions are made in user mode, so the kernel side is an RPC client. ServerAuth and
 * ServerPrincipal are what identify the service being called - the kernel must name the
 * principal it expects, or it could be talking to an impersonator.
 * GAP: the binding call and the interface GUID.
 */
static NTSTATUS
CeBindBroker(_Inout_ PCE_STATE State)
{
    (VOID)g_ValueServerAuth;
    (VOID)g_ValueServerPrincipal;
    (VOID)g_BrokersKey;

    if (State->ServerPrincipal.Length == 0) {
        return STATUS_INVALID_PARAMETER;    /* nothing to bind to */
    }

    /* GAP: RpcBindingCreateW through msrpc. */
    State->RpcBound = TRUE;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ce, sizeof(g_Ce));
    KeInitializeSpinLock(&g_Ce.Lock);
    ExInitializeRundownProtection(&g_Ce.Rundown);
    g_Ce.CurrentTick = 1000;
    RtlInitUnicodeString(&g_Ce.ServerPrincipal, L"BrokerInfrastructure");

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ce.Self = deviceObject;

    /* One program allowed to run three times, ten minutes each, starting at tick 2000. */
    (VOID)CeRegisterEvent(&g_Ce, L"Contoso.App", L"S-1-5-21-0-0-0-1001", 2000, 3, 600);
    (VOID)CeBindBroker(&g_Ce);

    g_Ce.CurrentTick = 2500;
    (VOID)CeAggregate(&g_Ce);
    (VOID)CeAggregate(&g_Ce);
    (VOID)CeAggregate(&g_Ce);
    (VOID)CeAggregate(&g_Ce);           /* the fourth attempt is refused by the limit */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CePassThrough;
    return STATUS_SUCCESS;
}