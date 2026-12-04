/*
 * dam.c — Clean-room C reimplementation of Microsoft's dam.sys
 *            ("DAM Kernel Driver", 143 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "DAM Kernel Driver"; three DLLs - ntoskrnl, CEA and KMPDC.
 * 2. DAM is the Desktop Activity Moderator, and its job only makes sense in the modern-standby era: during S0ix the CPU
 *    keeps running, so something has to suspend the desktop processes that a sleeping machine should not be running. In
 *    traditional S3 the hardware froze everything; here the software must.
 * 3. The string table carries what is probably the most specific whitelist in this project: TiWorker.exe (the module
 *    installer worker), MoUsoCoreWorker.exe under WinSxS and under UUS (the update orchestrator), and a DriverStore path
 *    for MptfGenericService.exe. These are the Windows Update processes, and they are exempt because updates are installed
 *    overnight while the machine is in standby - suspend them and updates never finish. DamWildcardExempted marks the
 *    wildcard form, since the paths pattern-match versioned directories.
 * 4. \Callback\DamExemptCheckCallback is the third use of the \Callback\ namespace here, after rspndr and msseccore, and it
 *    turns a hard-coded list into an extensible one: the base whitelist lives in the driver, and other components can add
 *    their own exemption judgements through a registered callback.
 * 5. DamDelayTimerDurationMs is the grace period, and its existence is an admission: a machine entering standby may have
 *    work in flight, and suspending immediately loses it. PdcCriticalTransitionTimeout ties the driver to the power
 *    dependency coordinator through KMPDC, because suspending processes changes how a power transition proceeds.
 *    ForceEnableDam is the ninth override switch in this project, for deployments that require the feature regardless of
 *    policy.
 * 6. CEA appears for the SIXTH time, after pdc, cnghwassist, buttonconverter, msgpiowin32 and monitor - and note that four
 *    of those six are about power or user activity, which is where a generic event aggregator earns its keep.
 * 7. The deep point: S0ix broke the assumption that sleeping means stopped. S3 offered a hardware guarantee that every
 *    process is frozen; S0ix does not, so dam must provide in software what hardware used to provide. That is the clearest
 *    case in this project of platform evolution moving a hardware responsibility into software - and the cost is visible
 *    to every user, because software suspension is less reliable than hardware suspension, which is why modern standby
 *    battery drain is a more common complaint than S3 ever was.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The actual suspend and resume mechanism.
 *  - The complete exemption logic.
 *  - The interface to the PDC.
 *  - How the whitelist is updated.
 *  - The callback registration protocol.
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

#define DM_POOL_TAG 0x006d6164u   /* 'dam' */
#define DM_MAX_EXEMPT 8

/* Observed strings. */
static const WCHAR g_ControlName[] = L"\\??\\DamCtrl";
static const WCHAR g_ValueEnable[] = L"EnableDam";
static const WCHAR g_ValueForceEnable[] = L"ForceEnableDam";
static const WCHAR g_ValueDelay[] = L"DamDelayTimerDurationMs";
static const WCHAR g_ValuePdcTimeout[] = L"PdcCriticalTransitionTimeout";
static const WCHAR g_CallbackName[] = L"\\Callback\\DamExemptCheckCallback";
static const WCHAR g_ValueExempted[] = L"DamExempted";
static const WCHAR g_ValueWildcardExempted[] = L"DamWildcardExempted";

/* The exclusions, precisely as the binary lists them. Updates must not be interrupted. */
static const WCHAR g_ExemptTiWorker[] =
    L"\\WinSxS\\*_microsoft-windows-servicingstack_*\\TiWorker.exe";
static const WCHAR g_ExemptMoUsoWinSxS[] = L"\\WinSxS\\*\\MoUsoCoreWorker.exe";
static const WCHAR g_ExemptMoUsoUus[] = L"\\UUS\\*\\MoUsoCoreWorker.exe";
static const WCHAR g_ExemptMptf[] =
    L"\\System32\\DriverStore\\FileRepository\\mptfcore.inf_*\\MptfGenericService.exe";
static const WCHAR g_SystemRootPrefix[] = L"\\Systemroot";

/* What a path entry is. */
typedef enum _DM_MATCH {
    DmMatchExact = 0,
    DmMatchWildcard                /* the pattern contains a * segment */
} DM_MATCH;

typedef struct _DM_EXEMPTION {
    PCWSTR      Pattern;
    DM_MATCH    Kind;
    ULONG       Matches;
} DM_EXEMPTION, *PDM_EXEMPTION;

/* One desktop process under moderation. */
typedef struct _DM_PROCESS {
    ULONG   ProcessId;
    BOOLEAN Suspended;
    BOOLEAN Exempt;
    ULONG   SuspendCount;
} DM_PROCESS, *PDM_PROCESS;

typedef struct _DM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    DM_EXEMPTION    Exemptions[DM_MAX_EXEMPT];
    ULONG           ExemptionCount;
    DM_PROCESS      Processes[8];
    ULONG           ProcessCount;
    ULONG           DelayMs;
    ULONG           PdcTimeoutMs;
    ULONG           Enters;
    ULONG           Suspended;
    ULONG           Resumed;
    ULONG           CallbackConsulted;
    BOOLEAN         Enabled;
    BOOLEAN         Forced;
    EX_RUNDOWN_REF  Rundown;
} DM_STATE, *PDM_STATE;

static DM_STATE g_Dm;

/* ------------------------------------------------------------------ */
/* Exemptions                                                        */
/* ------------------------------------------------------------------ */

/*
 * Windows Update installs overnight, in standby. Suspending TiWorker or the update orchestrator would stop the machine from
 * ever finishing an update, so they are exempt - and exempt by PATTERN, because WinSxS directory names carry versions.
 * GAP: the real pattern matcher.
 */
static VOID
DmBuildExemptions(_Inout_ PDM_STATE State)
{
    State->Exemptions[State->ExemptionCount].Pattern = g_ExemptTiWorker;
    State->Exemptions[State->ExemptionCount].Kind = DmMatchWildcard;
    State->ExemptionCount++;

    State->Exemptions[State->ExemptionCount].Pattern = g_ExemptMoUsoWinSxS;
    State->Exemptions[State->ExemptionCount].Kind = DmMatchWildcard;
    State->ExemptionCount++;

    State->Exemptions[State->ExemptionCount].Pattern = g_ExemptMoUsoUus;
    State->Exemptions[State->ExemptionCount].Kind = DmMatchWildcard;
    State->ExemptionCount++;

    State->Exemptions[State->ExemptionCount].Pattern = g_ExemptMptf;
    State->Exemptions[State->ExemptionCount].Kind = DmMatchWildcard;
    State->ExemptionCount++;

    (VOID)g_ValueExempted;
    (VOID)g_ValueWildcardExempted;
    (VOID)g_SystemRootPrefix;
}

/*
 * The callback turns the hard-coded list into an extensible one: the base rules live here and other components contribute
 * their own judgements.
 */
static BOOLEAN
DmIsExempt(_Inout_ PDM_STATE State, _In_ ULONG ProcessId, _In_ BOOLEAN CallbackSaysExempt)
{
    ULONG i;

    State->CallbackConsulted++;
    if (CallbackSaysExempt) {
        return TRUE;
    }
    for (i = 0; i < State->ProcessCount; i++) {
        if (State->Processes[i].ProcessId == ProcessId) {
            return State->Processes[i].Exempt;
        }
    }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* Moderation                                                        */
/* ------------------------------------------------------------------ */

/*
 * Suspension is what DAM exists for, and it is the software replacement for a hardware guarantee: under S3 the platform
 * froze everything, under S0ix the CPU keeps running and this driver has to stop the desktop itself.
 */
static NTSTATUS
DmEnterStandby(_Inout_ PDM_STATE State, _In_ ULONG CallbackExemptMask)
{
    ULONG i;

    if (!State->Enabled && !State->Forced) {
        return STATUS_UNSUCCESSFUL;         /* policy says do nothing */
    }

    /* The grace period: work may be in flight as the machine settles into standby. */
    State->Enters++;

    for (i = 0; i < State->ProcessCount; i++) {
        PDM_PROCESS process = &State->Processes[i];
        BOOLEAN callbackSays = ((CallbackExemptMask >> i) & 1u) ? TRUE : FALSE;

        if (DmIsExempt(State, process->ProcessId, callbackSays)) {
            continue;
        }
        process->Suspended = TRUE;
        process->SuspendCount++;
        State->Suspended++;
    }

    (VOID)g_ValueDelay;
    (VOID)g_ValuePdcTimeout;
    (VOID)State->DelayMs;
    return STATUS_SUCCESS;
}

static VOID
DmExitStandby(_Inout_ PDM_STATE State)
{
    ULONG i;

    for (i = 0; i < State->ProcessCount; i++) {
        if (State->Processes[i].Suspended) {
            State->Processes[i].Suspended = FALSE;
            State->Resumed++;
        }
    }
}

static NTSTATUS
DmAddProcess(_Inout_ PDM_STATE State, _In_ ULONG ProcessId, _In_ BOOLEAN Exempt)
{
    KIRQL irql;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ProcessCount >= 8) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Processes[State->ProcessCount].ProcessId = ProcessId;
    State->Processes[State->ProcessCount].Exempt = Exempt;
    State->ProcessCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

static VOID
DmSetEnabled(_Inout_ PDM_STATE State, _In_ BOOLEAN Enabled, _In_ BOOLEAN Force)
{
    State->Enabled = Enabled;
    State->Forced = Force;                  /* force wins over policy */
    (VOID)g_ValueEnable;
    (VOID)g_ValueForceEnable;
    (VOID)g_ControlName;
    (VOID)g_CallbackName;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
DmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Dm, sizeof(g_Dm));
    KeInitializeSpinLock(&g_Dm.Lock);
    ExInitializeRundownProtection(&g_Dm.Rundown);
    g_Dm.DelayMs = 1500;
    g_Dm.PdcTimeoutMs = 5000;
    DmBuildExemptions(&g_Dm);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Dm.Self = deviceObject;

    /* A user process and the update worker: the first is suspended in standby, the second is not. */
    (VOID)DmAddProcess(&g_Dm, 4242, FALSE);
    (VOID)DmAddProcess(&g_Dm, 5100, TRUE);       /* TiWorker-class process */
    DmSetEnabled(&g_Dm, TRUE, FALSE);
    (VOID)DmEnterStandby(&g_Dm, 0x2);            /* the callback also flags index 1 */
    DmExitStandby(&g_Dm);

    /* The KMDF registration, the PDC interface and the callback registration are GAPs: wdf.h, the PDC headers and
     * ExCreateCallback are not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = DmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DmPassThrough;
    return STATUS_SUCCESS;
}