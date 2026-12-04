/*
 * bam.c — Clean-room C reimplementation of Microsoft's bam.sys
 *           ("BAM Kernel Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "BAM Kernel Driver"; ONE imported DLL only (ntoskrnl).
 * 2. BAM is the Background Activity Moderator: it limits what background
 *    applications may do, based on how the user has actually been using them.
 *    The key string is WIN://SYSAPPID - a Windows PROPERTY CLAIM carried in the
 *    token of packaged apps, whose value is the system application id. So bam
 *    identifies "which application" from the TOKEN CLAIM, not from the image path,
 *    because one application may run as several processes. npfs does the same kind
 *    of thing with RtlGetAppContainerSidType, and filecrypt with PackageSid:
 *    decide on APPLICATION identity, not process identity.
 * 3. The strings are timers:
 *      TimerDelayMs / TimerCoalesceMs - coalescing matters for power: timers that
 *          expire close together are merged into one CPU wake. battc uses
 *          KeSetCoalescableTimer for the same reason; bam exposes the window.
 *      DebounceIntervalMs - stop an app that oscillates across the foreground
 *          boundary from flapping its state.
 *      RecheckSettingsIntervalMs / ScavengeUserSettingsIntervalMs /
 *          UserSettingsLifetimeMs - policy refresh and cache ageing.
 *      TelemetryIntervalMs.
 *      GlobalPolicy and ImagePolicy - two policy levels.
 * 4. Persistence is the \...\Session Manager\BAM registry key, and the device is
 *    \Device\Bam.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The usage-history format and its expiry rules.
 *  - The fields inside GlobalPolicy / ImagePolicy.
 *  - How the claim is queried.
 *  - The timer coalescing implementation.
 *  - Cooperation with psm.sys.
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

#define BM_POOL_TAG 0x6d616277u   /* 'wbam' */
#define BM_MAX_APPS 32

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\Bam";
static const WCHAR g_BamKey[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Session Manager\\BAM";
static const WCHAR g_ClaimSysAppId[] = L"WIN://SYSAPPID";
static const WCHAR g_ValueTimerDelay[] = L"TimerDelayMs";
static const WCHAR g_ValueTimerCoalesce[] = L"TimerCoalesceMs";
static const WCHAR g_ValueTelemetry[] = L"TelemetryIntervalMs";
static const WCHAR g_ValueDebounce[] = L"DebounceIntervalMs";
static const WCHAR g_ValueRecheck[] = L"RecheckSettingsIntervalMs";
static const WCHAR g_ValueScavenge[] = L"ScavengeUserSettingsIntervalMs";
static const WCHAR g_ValueLifetime[] = L"UserSettingsLifetimeMs";
static const WCHAR g_ValueGlobalPolicy[] = L"GlobalPolicy";
static const WCHAR g_ValueImagePolicy[] = L"ImagePolicy";

/* One application, identified by its token claim rather than by image path. */
typedef struct _BM_APP {
    ULONG       SystemAppId;            /* value of WIN://SYSAPPID */
    ULONG64     LastForegroundTick;
    ULONG64     DebounceUntilTick;
    ULONG       BackgroundSeconds;
    BOOLEAN     Foreground;
    BOOLEAN     Throttled;
    BOOLEAN     Active;
} BM_APP, *PBM_APP;

typedef struct _BM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    KTIMER          Evaluator;
    KDPC            EvaluatorDpc;
    BM_APP          Apps[BM_MAX_APPS];
    ULONG           AppCount;
    ULONG64         CurrentTick;
    ULONG           TimerDelayMs;
    ULONG           TimerCoalesceMs;
    ULONG           TelemetryIntervalMs;
    ULONG           DebounceIntervalMs;
    ULONG           RecheckSettingsMs;
    ULONG           ScavengeSettingsMs;
    ULONG           UserSettingsLifetimeMs;
    ULONG64         NextRecheckTick;
    ULONG64         NextScavengeTick;
    BOOLEAN         GlobalPolicyAllows;
    EX_RUNDOWN_REF  Rundown;
} BM_STATE, *PBM_STATE;

static BM_STATE g_Bm;

/* ------------------------------------------------------------------ */
/* Application identity                                              */
/* ------------------------------------------------------------------ */

/*
 * The identity is a token claim, not a path: one application can be several
 * processes, and a repackaged app can change its path without changing what the
 * user perceives as "the app".
 * GAP: reading the claim from the token.
 */
static NTSTATUS
BmResolveAppId(_Out_ PULONG SystemAppId)
{
    if (SystemAppId == NULL) {
        return STATUS_NOT_FOUND;
    }

    (VOID)g_ClaimSysAppId;
    /* GAP: SeQueryInformationToken for the claim set, then match WIN://SYSAPPID. */
    *SystemAppId = 0;
    return STATUS_NOT_FOUND;
}

static PBM_APP
BmLookupApp(_Inout_ PBM_STATE State, _In_ ULONG SystemAppId)
{
    ULONG i;

    for (i = 0; i < State->AppCount; i++) {
        if (State->Apps[i].SystemAppId == SystemAppId && State->Apps[i].Active) {
            return &State->Apps[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Foreground / background transitions                               */
/* ------------------------------------------------------------------ */

/*
 * An app moving across the foreground boundary is DEBOUNCED: without it an app
 * that flickers would be repeatedly throttled and unthrottled, and the evaluation
 * itself would burn more CPU than it saves.
 */
static NTSTATUS
BmSetForeground(_Inout_ PBM_STATE State, _In_ ULONG SystemAppId, _In_ BOOLEAN Foreground)
{
    PBM_APP app = BmLookupApp(State, SystemAppId);
    KIRQL irql;

    if (app == NULL) {
        KeAcquireSpinLock(&State->Lock, &irql);
        if (State->AppCount >= BM_MAX_APPS) {
            KeReleaseSpinLock(&State->Lock, irql);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        app = &State->Apps[State->AppCount++];
        RtlZeroMemory(app, sizeof(*app));
        app->SystemAppId = SystemAppId;
        app->Active = TRUE;
        KeReleaseSpinLock(&State->Lock, irql);
    }

    if (State->CurrentTick < app->DebounceUntilTick) {
        return STATUS_UNSUCCESSFUL;     /* still inside the debounce window */
    }

    app->Foreground = Foreground;
    app->DebounceUntilTick = State->CurrentTick + State->DebounceIntervalMs;
    if (Foreground) {
        app->LastForegroundTick = State->CurrentTick;
        app->BackgroundSeconds = 0;
        app->Throttled = FALSE;
    }
    (VOID)g_ValueDebounce;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Policy evaluation                                                 */
/* ------------------------------------------------------------------ */
/*
 * Two levels: GlobalPolicy says whether background activity is limited at all;
 * ImagePolicy refines it per application. Global wins when it forbids.
 */
static BOOLEAN
BmMayRunInBackground(_In_ PBM_STATE State, _In_ PBM_APP App)
{
    if (!State->GlobalPolicyAllows) {
        return FALSE;                   /* global switch off: nothing runs */
    }
    if (App->Foreground) {
        return TRUE;                    /* foreground is never throttled */
    }
    /* Recently used applications keep running; long-idle ones are throttled. */
    if (App->LastForegroundTick != 0 &&
        State->CurrentTick > App->LastForegroundTick + State->UserSettingsLifetimeMs) {
        App->Throttled = TRUE;
        return FALSE;
    }

    (VOID)g_ValueGlobalPolicy;
    (VOID)g_ValueImagePolicy;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Evaluator timer                                                   */
/* ------------------------------------------------------------------ */

/*
 * The evaluator runs on a coalescable timer so that this power-saving driver does
 * not itself cause wakes. TimerCoalesceMs is the window in which expiries are
 * merged.
 * GAP: the coalescing call and the batch policy.
 */
static VOID
BmEvaluatorDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PBM_STATE state = (PBM_STATE)Context;
    LARGE_INTEGER due;
    ULONG i;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (state == NULL) {
        return;
    }

    state->CurrentTick += state->TimerDelayMs;

    for (i = 0; i < state->AppCount; i++) {
        if (state->Apps[i].Active) {
            (VOID)BmMayRunInBackground(state, &state->Apps[i]);
        }
    }

    /* Periodic maintenance, each on its own interval. */
    if (state->CurrentTick >= state->NextRecheckTick) {
        state->NextRecheckTick = state->CurrentTick + state->RecheckSettingsMs;
        (VOID)g_ValueRecheck;
    }
    if (state->CurrentTick >= state->NextScavengeTick) {
        state->NextScavengeTick = state->CurrentTick + state->ScavengeSettingsMs;
        (VOID)g_ValueScavenge;
    }

    due.QuadPart = -((LONGLONG)state->TimerDelayMs * 10000);
    /* GAP: KeSetCoalescableTimer with TimerCoalesceMs. */
    KeSetTimer(&state->Evaluator, due, &state->EvaluatorDpc);
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
BmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG appId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Bm, sizeof(g_Bm));
    KeInitializeSpinLock(&g_Bm.Lock);
    ExInitializeRundownProtection(&g_Bm.Rundown);
    KeInitializeTimer(&g_Bm.Evaluator);
    KeInitializeDpc(&g_Bm.EvaluatorDpc, BmEvaluatorDpc, &g_Bm);

    /* Defaults; the BAM key overrides them. */
    g_Bm.TimerDelayMs = 1000;
    g_Bm.TimerCoalesceMs = 500;
    g_Bm.TelemetryIntervalMs = 60000;
    g_Bm.DebounceIntervalMs = 5000;
    g_Bm.RecheckSettingsMs = 30000;
    g_Bm.ScavengeSettingsMs = 300000;
    g_Bm.UserSettingsLifetimeMs = 3600000;
    g_Bm.GlobalPolicyAllows = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Bm.Self = deviceObject;
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);
    deviceObject->DeviceExtension = &g_Bm;

    (VOID)BmResolveAppId(&appId);
    (VOID)BmSetForeground(&g_Bm, 1, TRUE);
    (VOID)BmSetForeground(&g_Bm, 1, FALSE);

    (VOID)g_BamKey;
    (VOID)g_ValueTimerDelay;
    (VOID)g_ValueTimerCoalesce;
    (VOID)g_ValueTelemetry;
    (VOID)g_ValueLifetime;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = BmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BmPassThrough;
    return STATUS_SUCCESS;
}