/*
 * storufs.c — Clean-room C reimplementation of Microsoft's storufs.sys
 *              ("MS UFS Storport Miniport Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "MS UFS Storport Miniport Driver"; two DLLs - ntoskrnl and storport.
 * 2. The string table is unusual for this project: it holds ENGLISH DIAGNOSTIC MESSAGES rather than
 *    configuration. Almost every kernel driver keeps such text only in checked builds, while this
 *    one ships readable messages - because UFS is the primary storage of mobile and embedded
 *    platforms and a field problem needs readable evidence.
 * 3. Three of those messages give the design away:
 *      "Successfully disabled featureflag with UFS_FEATURE_DISABLE_ICE for 8380 QC hardware."
 *          ICE is the Inline Crypto Engine, and 8380 QC is a Qualcomm Snapdragon. So there is a
 *          patch table keyed by SoC, where a particular part has its crypto engine turned off.
 *          This is the same shape as cnghwassist masking algorithms by CPU errata, but keyed by SoC
 *          model instead.
 *      "Reset bus start adapter failed" and "Reset bus crypto engine enable failed"
 *          the reset order is fixed: adapter first, then the crypto engine.
 *      "Reset bus doesn't do anything for dump mode."
 *          during a crash dump the reset path is pointless, because the dump path cannot re-run full
 *          initialisation - exactly the constraint dumpata and hvcrash live under.
 *    F-state appears twice: it is the UFS LINK power state, and the "idle with no timeout" message
 *    shows there is an idle timer driving entry into the low-power state.
 * 4. UFS is the successor to eMMC: full duplex, command queueing, more bandwidth, and it speaks the
 *    SCSI command set, which is why it is a StorPort miniport where eMMC and SD have their own class
 *    drivers.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The UPIU command structure.
 *  - F-state entry and exit conditions.
 *  - The full FeatureFlags bit definitions.
 *  - ICE configuration.
 *  - The dump-mode special path.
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

#define SU_POOL_TAG 0x75667573u   /* 'sufu' */
#define SU_MAX_LUNS 8

/* Observed diagnostic messages. */
static const WCHAR g_MsgTimerCancelFailed[] =
    L"Adapter power active routine cancel F-state timer failed.";
static const WCHAR g_MsgIdleNoTimeout[] =
    L"Adapter power active routine idle with no timeout with more than one F-state.";
static const WCHAR g_MsgFeatureDisabled[] =
    L"Successfully disabled featureflag with UFS_FEATURE_DISABLE_ICE for 8380 QC hardware.";
static const WCHAR g_MsgResetAdapterFailed[] = L"Reset bus start adapter failed.";
static const WCHAR g_MsgResetCryptoFailed[] = L"Reset bus crypto engine enable failed.";
static const WCHAR g_MsgResetDumpNoop[] = L"Reset bus doesn't do anything for dump mode.";

/* Feature flags, of which one is the SoC-specific workaround. */
#define SU_FEATURE_DISABLE_ICE 0x0001u

/* The UFS link power states. */
typedef enum _SU_FSTATE {
    SuFStateActive = 0,
    SuFStateIdle,
    SuFStateSleep
} SU_FSTATE;

typedef struct _SU_ADAPTER {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ULONG           FeatureFlags;
    ULONG           SocModel;
    SU_FSTATE       FState;
    ULONG64         FStateTimerDeadline;
    ULONG64         CurrentTick;
    ULONG           FStateTransitions;
    ULONG           TimerCancelFailures;
    ULONG           ResetFailures;
    ULONG           LunCount;
    BOOLEAN         CryptoEngineEnabled;
    BOOLEAN         AdapterStarted;
    BOOLEAN         DumpMode;
    EX_RUNDOWN_REF  Rundown;
} SU_ADAPTER, *PSU_ADAPTER;

static SU_ADAPTER g_Su;

/* ------------------------------------------------------------------ */
/* SoC workarounds                                                   */
/* ------------------------------------------------------------------ */

/*
 * A patch table keyed by SoC model. The 8380 case disables the inline crypto engine because that
 * part's implementation is not usable - and shipping a readable message about it is the difference
 * between a diagnosable field failure and a mystery.
 * GAP: the full SoC list and what else each entry disables.
 */
static VOID
SuApplySocWorkarounds(_Inout_ PSU_ADAPTER State, _In_ ULONG SocModel)
{
    State->SocModel = SocModel;

    if (SocModel == 8380) {
        State->FeatureFlags |= SU_FEATURE_DISABLE_ICE;
        (VOID)g_MsgFeatureDisabled;
    }

    (VOID)g_MsgIdleNoTimeout;
}

/* ------------------------------------------------------------------ */
/* Link power states                                                 */
/* ------------------------------------------------------------------ */

/*
 * F-state is the UFS LINK power state, driven by an idle timer: too short and the link thrashes
 * between states, too long and the device wastes power. The diagnostic messages show both failure
 * modes - a timer that cannot be cancelled, and an adapter idle with no timeout configured while
 * several states exist.
 */
static NTSTATUS
SuEnterFState(_Inout_ PSU_ADAPTER State, _In_ SU_FSTATE Target, _In_ ULONG IdleTimeoutMs)
{
    if (Target == State->FState) {
        return STATUS_SUCCESS;
    }
    if (Target != SuFStateActive && IdleTimeoutMs == 0) {
        (VOID)g_MsgIdleNoTimeout;
        return STATUS_INVALID_PARAMETER;    /* no timeout: nothing would ever wake it */
    }

    State->FState = Target;
    State->FStateTransitions++;
    if (Target != SuFStateActive) {
        State->FStateTimerDeadline = State->CurrentTick + IdleTimeoutMs;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
SuCancelFStateTimer(_Inout_ PSU_ADAPTER State)
{
    if (State->FState == SuFStateActive) {
        return STATUS_SUCCESS;              /* nothing armed */
    }
    if (State->FStateTimerDeadline == 0) {
        State->TimerCancelFailures++;
        (VOID)g_MsgTimerCancelFailed;
        return STATUS_UNSUCCESSFUL;
    }

    State->FStateTimerDeadline = 0;
    State->FState = SuFStateActive;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Reset                                                             */
/* ------------------------------------------------------------------ */

/*
 * The order is not negotiable: start the adapter, THEN enable the crypto engine. Reversing it fails,
 * and the two distinct messages exist precisely because the two steps fail separately.
 * In dump mode the whole sequence is skipped, because the dump path cannot re-run initialisation.
 * GAP: the actual host controller reset.
 */
static NTSTATUS
SuResetBus(_Inout_ PSU_ADAPTER State)
{
    if (State->DumpMode) {
        (VOID)g_MsgResetDumpNoop;
        return STATUS_SUCCESS;              /* deliberately does nothing */
    }

    State->AdapterStarted = FALSE;
    State->CryptoEngineEnabled = FALSE;

    /* Step 1: the adapter. */
    if (!State->AdapterStarted) {
        State->ResetFailures++;
        (VOID)g_MsgResetAdapterFailed;
        return STATUS_UNSUCCESSFUL;         /* GAP: the real reset */
    }

    /* Step 2: the crypto engine, only after the adapter is up. */
    if ((State->FeatureFlags & SU_FEATURE_DISABLE_ICE) == 0) {
        if (!State->CryptoEngineEnabled) {
            State->ResetFailures++;
            (VOID)g_MsgResetCryptoFailed;
            return STATUS_UNSUCCESSFUL;
        }
    }

    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
SuPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Su, sizeof(g_Su));
    KeInitializeSpinLock(&g_Su.Lock);
    ExInitializeRundownProtection(&g_Su.Rundown);
    g_Su.CurrentTick = 1000;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Su.Self = deviceObject;

    /* A Snapdragon 8380 part: the ICE workaround applies, so reset must skip the crypto step. */
    SuApplySocWorkarounds(&g_Su, 8380);
    (VOID)SuEnterFState(&g_Su, SuFStateIdle, 100);
    (VOID)SuCancelFStateTimer(&g_Su);

    g_Su.AdapterStarted = TRUE;
    (VOID)SuResetBus(&g_Su);
    g_Su.DumpMode = TRUE;
    (VOID)SuResetBus(&g_Su);                /* no-op in dump mode */

    /* The StorPort miniport registration is a GAP: storport.h is not in this header set, so it is
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SuPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SuPassThrough;
    return STATUS_SUCCESS;
}