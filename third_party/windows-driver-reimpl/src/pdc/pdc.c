/*
 * pdc.c — Clean-room C reimplementation of Microsoft's pdc.sys
 *           ("Power Dependency Coordinator Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Power Dependency Coordinator Driver"; three DLLs -
 *    ntoskrnl, HAL and CEA.sys.
 * 2. The problem it solves: Modern Standby (S0ix) wants the machine in a low power
 *    state while it still looks on. But something is always working - a background
 *    task, a download, a notification. Sleep now and the work is cut off; never
 *    sleep and standby power is lost. pdc arbitrates: each task that must finish is
 *    an ACTIVATOR that asks "do not sleep yet", and pdc aggregates the asks to
 *    decide whether DRIPS (the deepest low-power state) is reachable.
 * 3. The registry structure is the data model - a TASK TREE:
 *      ...\Control\Power\PDC\Activators    registered activators
 *      ...\Control\Power\PDC\TaskClients   task clients
 *      ...\Control\Power\PDC\VetoPolicy    policy that can override an activator
 *      ...\VetoPolicy\EA                   one specific policy (EA)
 *    plus DefaultTask / DefaultSubtask, and \PdcPort for the user-mode channel.
 * 4. Three details worth the attention:
 *      "EA:AusterityExperiment" together with the CEA.sys import is an A/B
 *          EXPERIMENT FRAMEWORK: a more aggressive power policy can be enabled on a
 *          subset of machines and measured. That is how modern Windows ships
 *          power changes.
 *      the S-1-15-3-1024-... string is a Windows CAPABILITY sid. Without it any
 *          application could register an activator and keep the machine awake
 *          forever - a denial of service. The capability limits who may ask.
 *      "PDC Suspend/Resume and Network-Refresh Activator" shows pdc is itself an
 *          activator: a network refresh keeps the machine up.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The Task / Subtask / Activator structures.
 *  - The aggregation algorithm and its timeout.
 *  - The capability name behind the sid.
 *  - The austerity experiment switch and its measurement.
 *  - The \PdcPort message format.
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

#define PD_POOL_TAG 0x63647070u   /* 'ppdc' */
#define PD_MAX_ACTIVATORS 32

/* Observed strings. */
static const WCHAR g_PortName[] = L"\\PdcPort";
static const WCHAR g_ActivatorsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\PDC\\Activators";
static const WCHAR g_TaskClientsKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\PDC\\TaskClients";
static const WCHAR g_VetoPolicyKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\PDC\\VetoPolicy";
static const WCHAR g_VetoEaKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\PDC\\VetoPolicy\\EA";
static const WCHAR g_ValueDefaultTask[] = L"DefaultTask";
static const WCHAR g_ValueDefaultSubtask[] = L"DefaultSubtask";
static const WCHAR g_ExperimentEa[] = L"EA:AusterityExperiment";
static const WCHAR g_ActivatorName[] =
    L"PDC Suspend/Resume and Network-Refresh Activator";
static const WCHAR g_CapabilitySid[] =
    L"S-1-15-3-1024-1502825166-1963708345-2616377461-2562897074-4192028372-3968301570-1997628692-1435953622";

/*
 * Who is asking. A capability-restricted caller is the normal case for a packaged
 * app; anything else must be the system.
 */
typedef enum _PD_CALLER {
    PdCallerSystem = 0,
    PdCallerCapabilityHolder,       /* holds the S-1-15-3 capability */
    PdCallerUnknown                 /* everything else: rejected */
} PD_CALLER;

/* A request to stay awake. */
typedef struct _PD_ACTIVATOR {
    ULONG       ActivatorId;
    WCHAR       TaskName[32];
    WCHAR       SubtaskName[32];
    PD_CALLER   Caller;
    ULONG64     RequestedUntilTick;
    BOOLEAN     VetoedByPolicy;
    BOOLEAN     Active;
} PD_ACTIVATOR, *PPD_ACTIVATOR;

typedef struct _PD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    PPD_ACTIVATOR   Activators[PD_MAX_ACTIVATORS];
    ULONG           ActivatorCount;
    ULONG64         CurrentTick;
    ULONG           RejectedCallers;
    BOOLEAN         AusterityExperiment;
    BOOLEAN         VetoPolicyEa;
    EX_RUNDOWN_REF  Rundown;
} PD_STATE, *PPD_STATE;

static PD_STATE g_Pd;

/* ------------------------------------------------------------------ */
/* Who may ask                                                       */
/* ------------------------------------------------------------------ */

/*
 * Without the capability check, any application could register an activator and
 * hold the machine awake indefinitely - a trivial denial of service.
 * GAP: querying the capability from the caller's token.
 */
static BOOLEAN
PdCallerMayRegister(_Inout_ PPD_STATE State, _In_ PD_CALLER Caller)
{
    switch (Caller) {
    case PdCallerSystem:
        return TRUE;
    case PdCallerCapabilityHolder:
        (VOID)g_CapabilitySid;
        return TRUE;                /* the capability is present */
    default:
        State->RejectedCallers++;
        return FALSE;
    }
}

/* ------------------------------------------------------------------ */
/* Activation                                                        */
/* ------------------------------------------------------------------ */

/*
 * A registered activator says "keep the machine up until this tick". The task tree
 * gives it a (task, subtask) identity, which is what the registry keys mirror.
 */
static NTSTATUS
PdRegister(_Inout_ PPD_STATE State, _In_ PCWSTR Task, _In_ PCWSTR Subtask,
           _In_ PD_CALLER Caller, _In_ ULONG64 UntilTick, _In_ BOOLEAN IsNetworkRefresh)
{
    PPD_ACTIVATOR activator;
    KIRQL irql;
    ULONG i;

    if (!PdCallerMayRegister(State, Caller)) {
        return STATUS_ACCESS_DENIED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ActivatorCount >= PD_MAX_ACTIVATORS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    activator = (PPD_ACTIVATOR)ExAllocatePool2(0x00000040u /* non-paged */,
                                               sizeof(*activator), PD_POOL_TAG);
    if (activator == NULL) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(activator, sizeof(*activator));
    activator->ActivatorId = State->ActivatorCount + 1;
    for (i = 0; i < 31 && Task[i] != L'\0'; i++) {
        activator->TaskName[i] = Task[i];
    }
    for (i = 0; i < 31 && Subtask[i] != L'\0'; i++) {
        activator->SubtaskName[i] = Subtask[i];
    }
    activator->Caller = Caller;
    activator->RequestedUntilTick = UntilTick;
    activator->Active = TRUE;
    State->Activators[State->ActivatorCount++] = activator;
    KeReleaseSpinLock(&State->Lock, irql);

    if (IsNetworkRefresh) {
        (VOID)g_ActivatorName;
    }
    (VOID)g_ValueDefaultTask;
    (VOID)g_ValueDefaultSubtask;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Veto policy                                                       */
/* ------------------------------------------------------------------ */

/*
 * VetoPolicy can neutralise an activator regardless of who registered it - that is
 * how a policy decision overrides an application's wish to stay awake.
 */
static BOOLEAN
PdIsVetoed(_Inout_ PPD_STATE State, _In_ PPD_ACTIVATOR Activator)
{
    if (State->VetoPolicyEa && Activator->Caller == PdCallerCapabilityHolder) {
        Activator->VetoedByPolicy = TRUE;
        (VOID)g_VetoPolicyKey;
        (VOID)g_VetoEaKey;
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* DRIPS decision                                                    */
/* ------------------------------------------------------------------ */

/*
 * The coordinator's single output: may the platform enter its deepest low-power
 * state right now? One live, un-vetoed activator is enough to say no.
 */
static BOOLEAN
PdMayEnterDrips(_Inout_ PPD_STATE State)
{
    ULONG i;

    for (i = 0; i < State->ActivatorCount; i++) {
        PPD_ACTIVATOR activator = State->Activators[i];

        if (activator == NULL || !activator->Active) {
            continue;
        }
        if (activator->RequestedUntilTick <= State->CurrentTick) {
            activator->Active = FALSE;      /* expired */
            continue;
        }
        if (PdIsVetoed(State, activator)) {
            continue;                       /* policy overrode it */
        }
        return FALSE;                       /* someone needs the platform up */
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
PdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Pd, sizeof(g_Pd));
    KeInitializeSpinLock(&g_Pd.Lock);
    ExInitializeRundownProtection(&g_Pd.Rundown);
    g_Pd.CurrentTick = 1000;
    g_Pd.AusterityExperiment = FALSE;
    g_Pd.VetoPolicyEa = FALSE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Pd.Self = deviceObject;

    /* A system activator keeps the machine up; an unknown caller is rejected. */
    (VOID)PdRegister(&g_Pd, L"Network", L"Refresh", PdCallerSystem,
                     g_Pd.CurrentTick + 500, TRUE);
    (VOID)PdRegister(&g_Pd, L"Unprivileged", L"App", PdCallerUnknown,
                     g_Pd.CurrentTick + 500, FALSE);
    (VOID)PdMayEnterDrips(&g_Pd);

    (VOID)g_PortName;
    (VOID)g_ActivatorsKey;
    (VOID)g_TaskClientsKey;
    (VOID)g_ExperimentEa;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PdPassThrough;
    return STATUS_SUCCESS;
}