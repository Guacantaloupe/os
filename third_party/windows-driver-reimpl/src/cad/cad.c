/*
 * cad.c — Clean-room C reimplementation of Microsoft's cad.sys
 *          ("Charge Arbiration Driver", 111 KB - Microsoft's own string mis-spells Arbitration as Arbiration;
 *           the typo is preserved here because it is the evidence)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Charge Arbiration Driver"; two DLLs - ntoskrnl and WDFLDR.
 * 2. The strings are the richest in this project. CadRequestPowerSourcePredictions is a kernel event object for
 *    requesting a FORECAST of the power source, and MinimumPredictionConfidenceRequired plus
 *    ForwardLookingBatteryPredictionDuration say how much confidence is demanded and how far ahead to look.
 * 3. That forecasting is what makes this driver unusual. A transient load can exceed what the adapter can
 *    supply - a 65 W peripheral on a 45 W adapter - so the driver asks what the power source will look like over
 *    the next seconds and throttles BEFORE the rail collapses instead of after. The confidence floor exists
 *    because the forecast comes from a battery model built on historical discharge curves, and it goes wrong
 *    exactly when the load changes shape, so it is only trusted when it is sure of itself.
 * 4. Every other power driver in this project is reactive: detect, then respond. This one is predictive. It has
 *    to be, because power is the one resource with no second chance - a CPU that runs slow is still running, but
 *    a rail that drops takes the machine with it.
 * 5. The C:\Dpp\ files are a factory and debug provision: UsbNoCurrentDraw.txt forbids USB current draw
 *    entirely, and UsbKdMaxCurrent{500,900}mA.txt cap it during kernel debugging, because a production test
 *    fixture cannot supply what a device would normally draw. This is the first factory provisioning file in
 *    this project, and its switch is the file's EXISTENCE - the crudest and most robust configuration
 *    mechanism there is, since nothing has to be parsed.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - Who supplies the prediction.
 *  - How confidence is computed.
 *  - The meaning of HPMI hints.
 *  - The arbitration policy itself.
 *  - What else those provision files control.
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

#define CD_POOL_TAG 0x64616363u   /* 'ccad' */
#define CD_MAX_SOURCES 4
#define CD_MAX_CONFIDENCE 100

/* Observed strings. */
static const WCHAR g_HintObjectName[] = L"\\KernelObjects\\CadRequestPowerSourcePredictions";
static const WCHAR g_ConfigKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\CAD";
static const WCHAR g_ValueMinConfidence[] = L"MinimumPredictionConfidenceRequired";
static const WCHAR g_ValuePredictDuration[] = L"ForwardLookingBatteryPredictionDuration";
static const WCHAR g_ValueHpmiDelay[] = L"EvaluateHpmiHintDelay";
static const WCHAR g_DppNoDrawFile[] = L"\\??\\C:\\Dpp\\Microsoft\\UsbNoCurrentDraw.txt";
static const WCHAR g_DppKd500File[] = L"\\??\\C:\\Dpp\\Microsoft\\UsbKdMaxCurrent500mA.txt";
static const WCHAR g_DppKd900File[] = L"\\??\\C:\\Dpp\\Microsoft\\UsbKdMaxCurrent900mA.txt";

/* Where the machine's power comes from. */
typedef enum _CD_SOURCE {
    CdSourceAdapter = 0,
    CdSourceUsbPd,
    CdSourceBattery,
    CdSourceWireless
} CD_SOURCE;

/* A provision override that caps or forbids USB current draw. */
typedef enum _CD_PROVISION {
    CdProvisionNone = 0,
    CdProvisionNoDraw,
    CdProvisionKd500,
    CdProvisionKd900
} CD_PROVISION;

/* A forecast of the power source, with the confidence that decides whether it is used at all. */
typedef struct _CD_PREDICTION {
    CD_SOURCE   Source;
    ULONG       Confidence;         /* 0..100 */
    ULONG       DurationSeconds;    /* how far ahead the forecast looks */
    ULONG       AvailableMilliWatt;
    ULONG64     GeneratedTick;
    BOOLEAN     Usable;
} CD_PREDICTION, *PCD_PREDICTION;

typedef struct _CD_STATE_BLOCK {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CD_SOURCE       ActiveSource;
    CD_PREDICTION   LastPrediction;
    ULONG           MinConfidenceRequired;
    ULONG           PredictDurationSeconds;
    ULONG           AllowanceMilliWatt;      /* what we are willing to draw right now */
    CD_PROVISION    Provision;
    ULONG           PredictionsRequested;
    ULONG           PredictionsRejected;    /* below the confidence floor */
    ULONG           ThrottleEvents;
    BOOLEAN         HpmiHintPending;
    EX_RUNDOWN_REF  Rundown;
} CD_STATE_BLOCK, *PCD_STATE_BLOCK;

static CD_STATE_BLOCK g_Cd;

/* ------------------------------------------------------------------ */
/* Provision                                                         */
/* ------------------------------------------------------------------ */

/*
 * A provision file's EXISTENCE is the switch. Nothing is parsed, so an OEM technician cannot get the format wrong,
 * and a file written by a test fixture is honoured by the same code path that honours one written by an OEM.
 * GAP: the file existence checks themselves.
 */
static CD_PROVISION
CdDetermineProvision(_In_ BOOLEAN NoDrawFilePresent, _In_ BOOLEAN Kd500Present,
                     _In_ BOOLEAN Kd900Present)
{
    if (NoDrawFilePresent) {
        (VOID)g_DppNoDrawFile;
        return CdProvisionNoDraw;
    }
    if (Kd500Present) {
        (VOID)g_DppKd500File;
        return CdProvisionKd500;
    }
    if (Kd900Present) {
        (VOID)g_DppKd900File;
        return CdProvisionKd900;
    }
    return CdProvisionNone;
}

/* ------------------------------------------------------------------ */
/* Predictions                                                       */
/* ------------------------------------------------------------------ */

/*
 * A forecast below the confidence floor is discarded rather than blended: acting on a reading the model itself does
 * not believe is worse than not acting, because it would throttle a machine that is in no danger.
 */
static NTSTATUS
CdSubmitPrediction(_Inout_ PCD_STATE_BLOCK State, _In_ CD_SOURCE Source, _In_ ULONG Confidence,
                   _In_ ULONG DurationSeconds, _In_ ULONG AvailableMilliWatt)
{
    State->PredictionsRequested++;

    if (Confidence < State->MinConfidenceRequired) {
        State->PredictionsRejected++;
        return STATUS_UNSUCCESSFUL;         /* not sure enough to act on */
    }
    if (DurationSeconds < State->PredictDurationSeconds) {
        State->PredictionsRejected++;
        return STATUS_UNSUCCESSFUL;         /* does not look far enough ahead */
    }

    State->LastPrediction.Source = Source;
    State->LastPrediction.Confidence = Confidence;
    State->LastPrediction.DurationSeconds = DurationSeconds;
    State->LastPrediction.AvailableMilliWatt = AvailableMilliWatt;
    State->LastPrediction.Usable = TRUE;

    /* Throttle BEFORE the rail collapses: that is the whole point of forecasting. */
    if (AvailableMilliWatt < State->AllowanceMilliWatt) {
        State->AllowanceMilliWatt = AvailableMilliWatt;
        State->ThrottleEvents++;
    }

    (VOID)g_HintObjectName;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Arbitration                                                       */
/* ------------------------------------------------------------------ */

/*
 * Arbitration picks the source the machine draws from. A provision that forbids USB draw is applied on top of the
 * choice, not instead of it: the machine still runs, it just does not charge over USB.
 * GAP: the real policy, which weighs adapter capability against battery state.
 */
static NTSTATUS
CdSelectSource(_Inout_ PCD_STATE_BLOCK State, _In_ CD_SOURCE Source,
               _In_ ULONG SourceMilliWatt)
{
    if (Source > CdSourceWireless) {
        return STATUS_INVALID_PARAMETER;
    }

    State->ActiveSource = Source;
    State->AllowanceMilliWatt = SourceMilliWatt;

    switch (State->Provision) {
    case CdProvisionNoDraw:
        State->AllowanceMilliWatt = 0;          /* the fixture supplies nothing */
        break;
    case CdProvisionKd500:
        if (State->AllowanceMilliWatt > 2500) {  /* 500 mA at 5 V */
            State->AllowanceMilliWatt = 2500;
        }
        break;
    case CdProvisionKd900:
        if (State->AllowanceMilliWatt > 4500) {  /* 900 mA at 5 V */
            State->AllowanceMilliWatt = 4500;
        }
        break;
    case CdProvisionNone:
    default:
        break;
    }

    (VOID)g_ConfigKey;
    (VOID)g_ValueMinConfidence;
    (VOID)g_ValuePredictDuration;
    (VOID)g_ValueHpmiDelay;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* HPMI                                                              */
/* ------------------------------------------------------------------ */

/*
 * An HPMI hint is a hardware nudge that power is about to change shape. It is evaluated after a delay because the
 * hint typically precedes the event it predicts, and reacting immediately would throttle on a change that has not
 * happened yet.
 */
static VOID
CdHpmiHint(_Inout_ PCD_STATE_BLOCK State)
{
    State->HpmiHintPending = TRUE;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Cd, sizeof(g_Cd));
    KeInitializeSpinLock(&g_Cd.Lock);
    ExInitializeRundownProtection(&g_Cd.Rundown);
    g_Cd.MinConfidenceRequired = 70;
    g_Cd.PredictDurationSeconds = 10;
    g_Cd.Provision = CdDetermineProvision(FALSE, FALSE, FALSE);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_BATTERY,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cd.Self = deviceObject;

    /* A 45 W adapter, a confident forecast of only 40 W, then an unsure one that is discarded. */
    (VOID)CdSelectSource(&g_Cd, CdSourceAdapter, 45000);
    (VOID)CdSubmitPrediction(&g_Cd, CdSourceAdapter, 85, 15, 40000);
    (VOID)CdSubmitPrediction(&g_Cd, CdSourceAdapter, 40, 15, 20000);
    CdHpmiHint(&g_Cd);

    /* The KMDF registration and the power framework interface are GAPs: wdf.h and the power framework headers are
     * not in this header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdPassThrough;
    return STATUS_SUCCESS;
}