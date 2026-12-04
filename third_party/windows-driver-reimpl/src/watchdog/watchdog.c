/*
 * watchdog.c — Clean-room C reimplementation of Microsoft's watchdog.sys
 *               ("Watchdog Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Watchdog Driver"; two DLLs - ntoskrnl and
 *    ext-ms-win-ntos-werkernel-l1-1-0.dll.
 * 2. That API set name is the judgement, and it overturns the obvious guess: wer means
 *    WINDOWS ERROR REPORTING. So watchdog is not a hardware-style watchdog timer at all;
 *    it is the kernel-side agent of WER. It collects failure evidence, decides whether to
 *    report it, and suppresses reporting while the machine is mid-install or mid-upgrade.
 * 3. The strings bear that out:
 *      BreakOnError and BreakOnAssertion are developer switches to break into the debugger.
 *      SystemSetupInProgress and UpgradeInProgress are suppression conditions, and they
 *          matter: crash rates rise naturally during install and upgrade, so reporting
 *          everything then would drown the real signal in the noise of the expected.
 *      MaxObjectNumber with 0-LevelSizeLg2 (a power-of-two level size) shows a tiered
 *          object table underneath.
 * 4. This retroactively sharpens the last two rounds. basicdisplay imports watchdog not to
 *    reset itself but so that when it hangs - and a hung display driver leaves the user
 *    unable to see even a bugcheck - the evidence is recorded inside the machine and
 *    uploaded on the next boot. And basicrender's TdrDelay is a different layer again: TDR
 *    RECOVERS so graphics keep working, WER REPORTS so the problem gets fixed. They solve
 *    different problems and both are needed.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - What kinds of object are watched.
 *  - The evidence format.
 *  - The order of the suppression checks.
 *  - The interface to user-mode WerFault.
 *  - Report throttling.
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

#define WD_POOL_TAG 0x67646877u   /* 'whdg' */
#define WD_MAX_OBJECTS 16

/* Observed strings. */
static const WCHAR g_LoggingKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Watchdog\\Logging";
static const WCHAR g_ValueBreakOnError[] = L"BreakOnError";
static const WCHAR g_ValueBreakOnAssertion[] = L"BreakOnAssertion";
static const WCHAR g_ValueSetupInProgress[] = L"SystemSetupInProgress";
static const WCHAR g_ValueUpgradeInProgress[] = L"UpgradeInProgress";
static const WCHAR g_ValueMaxObject[] = L"MaxObjectNumber";
static const WCHAR g_ValueLevelSize[] = L"0-LevelSizeLg2";

/* What can go wrong, as distinct from "it crashed". */
typedef enum _WD_CONDITION {
    WdConditionHealthy = 0,
    WdConditionHung,                /* stopped responding */
    WdConditionDeadlocked,          /* waits in a cycle */
    WdConditionResourceExhausted,
    WdConditionAsserted
} WD_CONDITION;

typedef struct _WD_OBJECT {
    ULONG           ObjectIndex;
    ULONG           Level;          /* the tiered table is indexed by level */
    WD_CONDITION    Condition;
    ULONG64         LastProgressTick;
    ULONG64         Deadline;
    BOOLEAN         Monitored;
} WD_OBJECT, *PWD_OBJECT;

typedef struct _WD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    WD_OBJECT       Objects[WD_MAX_OBJECTS];
    ULONG           ObjectCount;
    ULONG           MaxObjectNumber;
    ULONG           LevelSizeLog2;
    ULONG64         CurrentTick;
    ULONG           ReportsSuppressed;
    ULONG           ReportsFiled;
    BOOLEAN         BreakOnError;
    BOOLEAN         BreakOnAssertion;
    BOOLEAN         SetupInProgress;
    BOOLEAN         UpgradeInProgress;
    EX_RUNDOWN_REF  Rundown;
} WD_STATE, *PWD_STATE;

static WD_STATE g_Wd;

/* ------------------------------------------------------------------ */
/* Objects                                                           */
/* ------------------------------------------------------------------ */

static NTSTATUS
WdMonitorObject(_Inout_ PWD_STATE State, _In_ ULONG ObjectIndex, _In_ ULONG Level)
{
    KIRQL irql;
    PWD_OBJECT object;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ObjectCount >= WD_MAX_OBJECTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    object = &State->Objects[State->ObjectCount++];
    RtlZeroMemory(object, sizeof(*object));
    object->ObjectIndex = ObjectIndex;
    object->Level = Level;
    object->Condition = WdConditionHealthy;
    object->LastProgressTick = State->CurrentTick;
    object->Deadline = State->CurrentTick + 30000;
    object->Monitored = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueMaxObject;
    (VOID)g_ValueLevelSize;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Health check                                                      */
/* ------------------------------------------------------------------ */

/*
 * Note the distinctions: a hung object still exists, a deadlocked one is waiting in a
 * cycle, and an exhausted one simply could not get what it asked for. Reporting all three
 * as "crash" would lose the information WER exists to collect.
 * GAP: how a wait cycle is actually detected.
 */
static WD_CONDITION
WdEvaluate(_Inout_ PWD_STATE State, _Inout_ PWD_OBJECT Object)
{
    if (State->CurrentTick <= Object->Deadline) {
        return Object->Condition;
    }

    if (Object->Condition == WdConditionHealthy) {
        Object->Condition = WdConditionHung;
    }
    return Object->Condition;
}

/* ------------------------------------------------------------------ */
/* Reporting                                                         */
/* ------------------------------------------------------------------ */

/*
 * Two reasons not to report: an install or an upgrade is in progress. Both raise the
 * background failure rate, so reporting during them would drown the real signal.
 */
static BOOLEAN
WdShouldSuppress(_Inout_ PWD_STATE State)
{
    if (State->SetupInProgress || State->UpgradeInProgress) {
        State->ReportsSuppressed++;
        (VOID)g_ValueSetupInProgress;
        (VOID)g_ValueUpgradeInProgress;
        return TRUE;
    }
    return FALSE;
}

/*
 * BreakOnError and BreakOnAssertion turn a report into a debugger break, which is how a
 * kernel developer sees the fault instead of reading about it afterwards.
 */
static BOOLEAN
WdShouldBreak(_In_ PWD_STATE State, _In_ WD_CONDITION Condition)
{
    if (Condition == WdConditionAsserted) {
        return State->BreakOnAssertion;
    }
    return State->BreakOnError;
}

static NTSTATUS
WdReport(_Inout_ PWD_STATE State, _In_ PWD_OBJECT Object)
{
    WD_CONDITION condition = WdEvaluate(State, Object);

    if (condition == WdConditionHealthy) {
        return STATUS_SUCCESS;
    }
    if (WdShouldSuppress(State)) {
        return STATUS_SUCCESS;          /* suppressed, not lost: a gap */
    }

    if (WdShouldBreak(State, condition)) {
        /* GAP: DbgBreakPoint inside the kernel debugger. */
        (VOID)g_ValueBreakOnError;
        (VOID)g_ValueBreakOnAssertion;
    }

    State->ReportsFiled++;
    (VOID)g_LoggingKey;
    return STATUS_SUCCESS;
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Wd, sizeof(g_Wd));
    KeInitializeSpinLock(&g_Wd.Lock);
    ExInitializeRundownProtection(&g_Wd.Rundown);
    g_Wd.CurrentTick = 1000;
    g_Wd.MaxObjectNumber = WD_MAX_OBJECTS;
    g_Wd.LevelSizeLog2 = 6;             /* 64 entries per level */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Wd.Self = deviceObject;

    (VOID)WdMonitorObject(&g_Wd, 0, 0);
    (VOID)WdMonitorObject(&g_Wd, 1, 0);
    g_Wd.CurrentTick = 40000;           /* past the deadline of the first object */
    (VOID)WdReport(&g_Wd, &g_Wd.Objects[0]);

    /* Suppression during setup: the same failure would be expected and is not reported. */
    g_Wd.SetupInProgress = TRUE;
    (VOID)WdReport(&g_Wd, &g_Wd.Objects[1]);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = WdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = WdPassThrough;
    return STATUS_SUCCESS;
}