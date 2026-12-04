/*
 * uefi.c — Clean-room C reimplementation of Microsoft's UEFI.sys
 *          ("UEFI Driver for NT", 95.3 KB, recovered from the DriverStore)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: one import, ntoskrnl. Forty-four Unicode strings naming UEFI\RES_%wZ and UEFI\CC_%04X%04X plus a FirmwareResources registry key, and ASCII symbols giving the rest of
 *    the update state machine.
 * 2. RES_ is an ESRT entry - the EFI System Resource Table, in which firmware declares what it can update - and CC_ is a capsule class. So this driver reads the ESRT, publishes
 *    FirmwareResources under the registry for Windows Update to consume, and tracks each attempt.
 * 3. The ASCII symbols are the UEFI specification's own result variables: FirmwareLastAttemptStatus and FirmwareLastAttemptVersion, plus LowestSupportedFirmwareVersion and
 *    UpdateAttempted. They exist because a firmware update can fail IRREVERSIBLY, so what was tried and how it ended must be remembered or the machine retries for ever.
 *    Accounting for an irreversible operation, as fvevol does for encryption and pmem for persistence loss.
 * 4. PcrChangeMask is the link to measured boot: a firmware update changes PCR[0], which under BitLocker means a recovery key on next boot unless protection is suspended. So the
 *    driver DECLARES which PCRs will move, fvevol acts on that, and tpm does the measuring - the clearest cross-component chain in this project, and the explanation for why Windows
 *    asks to suspend BitLocker before a firmware update.
 * 5. MeasurementsFilename and MeasurementsPhase show the update itself being measured into the Measured Boot log; IntegrityFilename and Catalog show authenticity checking.
 * 6. Eight steps across three worlds - Windows, firmware and TPM - and this driver is the only component sitting on the Windows/firmware boundary. Nothing below it is Windows any
 *    more.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - ESRT parsing.
 *  - The capsule format.
 *  - The Windows Update interface.
 *  - Writing the measured boot log.
 *  - Integrity verification.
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

#define UE_POOL_TAG 0x69666575u   /* 'uefi' */
#define UE_MAX_RESOURCES 4
#define UE_MAX_PCRS 8

/* Observed strings: ESRT entries, capsule classes, and the registry surface. */
static const WCHAR g_ResourceFormat[] = L"UEFI\\RES_%wZ";
static const WCHAR g_ResourceRevFormat[] = L"UEFI\\RES_%wZ&REV_%X";
static const WCHAR g_CapsuleFormat[] = L"UEFI\\CC_%04X%04X";
static const WCHAR g_FirmwareResources[] = L"FirmwareResources";
static const WCHAR g_FirmwareResourcesKey[] = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\FirmwareResources";
static const WCHAR g_ValueVersion[] = L"Version";
static const WCHAR g_ValueFilename[] = L"Filename";
static const WCHAR g_ValueIntegrityFilename[] = L"IntegrityFilename";
static const WCHAR g_ValueMeasurementsFilename[] = L"MeasurementsFilename";
static const WCHAR g_ValuePcrChangeMask[] = L"PcrChangeMask";
static const WCHAR g_ValueMeasurementsPhase[] = L"MeasurementsPhase";
static const WCHAR g_ValueCatalog[] = L"Catalog";
static const WCHAR g_ValuePhase[] = L"Phase";
static const WCHAR g_GenResource[] = L"GenFirmwareResource";

/* The UEFI specification's own status values, which is why the names match it verbatim. */
typedef enum _UE_ATTEMPT {
    UeAttemptNotStarted = 0,
    UeAttemptSuccess,
    UeAttemptUnsuccessful,
    UeAttemptInsufficientResources,
    UeAttemptIncorrectVersion
} UE_ATTEMPT;

/* One ESRT entry: a firmware resource the firmware itself declares as updatable. */
typedef struct _UE_RESOURCE {
    ULONG       ResourceId;
    ULONG       FirmwareType;
    ULONG       FirmwareVersion;
    ULONG       LowestSupportedVersion;
    ULONG       LastAttemptStatus;
    ULONG       LastAttemptVersion;
    ULONG64     LastAttemptDate;
    ULONG64     CapsuleSize;
    BOOLEAN     UpdateAttempted;
    BOOLEAN     Valid;
} UE_RESOURCE, *PUE_RESOURCE;

typedef struct _UE_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    UE_RESOURCE     Resources[UE_MAX_RESOURCES];
    ULONG           ResourceCount;
    ULONG64         PcrChangeMask;
    ULONG           Registrations;
    ULONG           Attempts;
    ULONG           Successes;
    ULONG           Refusals;       /* an update the firmware said it cannot take */
    ULONG           SuspensionRequests;
    ULONG           MeasurementsWritten;
    EX_RUNDOWN_REF  Rundown;
} UE_STATE, *PUE_STATE;

static UE_STATE g_Ue;

/* ------------------------------------------------------------------ */
/* ESRT                                                              */
/* ------------------------------------------------------------------ */

/*
 * The firmware declares what it can update, so the driver's job is not to guess but to publish. A resource whose version is below the lowest supported one cannot be updated at all,
 * and pretending otherwise is how firmware gets bricked.
 * GAP: the ESRT parse and the capsule format.
 */
static NTSTATUS
UeRegisterResource(_Inout_ PUE_STATE State, _In_ ULONG FirmwareType, _In_ ULONG FirmwareVersion,
                   _In_ ULONG LowestSupported, _Out_ PULONG ResourceId)
{
    KIRQL irql;
    PUE_RESOURCE res;

    if (FirmwareType == 0 || FirmwareVersion == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ResourceCount >= UE_MAX_RESOURCES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    res = &State->Resources[State->ResourceCount++];
    RtlZeroMemory(res, sizeof(*res));
    res->ResourceId = State->ResourceCount;
    res->FirmwareType = FirmwareType;
    res->FirmwareVersion = FirmwareVersion;
    res->LowestSupportedVersion = LowestSupported;
    res->LastAttemptStatus = UeAttemptNotStarted;
    res->Valid = TRUE;
    State->Registrations++;
    *ResourceId = res->ResourceId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ResourceFormat;
    (VOID)g_ResourceRevFormat;
    (VOID)g_CapsuleFormat;
    (VOID)g_FirmwareResources;
    (VOID)g_FirmwareResourcesKey;
    (VOID)g_ValueVersion;
    (VOID)g_ValueFilename;
    (VOID)g_GenResource;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Update attempt                                                    */
/* ------------------------------------------------------------------ */

/*
 * A resource below its lowest supported version cannot be updated, and an update is refused rather than attempted into an irreversible failure. This is the check that keeps a bad
 * capsule from being written.
 */
static NTSTATUS
UeInitiateUpdate(_Inout_ PUE_STATE State, _In_ ULONG ResourceId, _In_ ULONG TargetVersion,
                 _In_ BOOLEAN IntegrityVerified, _In_ BOOLEAN CatalogValid)
{
    ULONG i;

    for (i = 0; i < State->ResourceCount; i++) {
        PUE_RESOURCE res = &State->Resources[i];

        if (res->ResourceId != ResourceId || !res->Valid) {
            continue;
        }
        if (TargetVersion <= res->LowestSupportedVersion) {
            /* Below the floor the firmware refuses, so do not try. */
            State->Refusals++;
            return STATUS_UNSUCCESSFUL;
        }
        if (!IntegrityVerified || !CatalogValid) {
            /* An unverified capsule must never reach firmware. */
            State->Refusals++;
            return STATUS_UNSUCCESSFUL;
        }
        res->UpdateAttempted = TRUE;
        res->LastAttemptVersion = TargetVersion;
        res->LastAttemptStatus = UeAttemptNotStarted;
        State->Attempts++;
        (VOID)g_ValueIntegrityFilename;
        (VOID)g_ValueCatalog;
        (VOID)g_ValuePhase;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
UeRecordAttempt(_Inout_ PUE_STATE State, _In_ ULONG ResourceId, _In_ UE_ATTEMPT Result,
                _In_ ULONG64 Now)
{
    ULONG i;

    for (i = 0; i < State->ResourceCount; i++) {
        PUE_RESOURCE res = &State->Resources[i];

        if (res->ResourceId != ResourceId) {
            continue;
        }
        if (!res->UpdateAttempted) {
            return STATUS_UNSUCCESSFUL;     /* cannot record an attempt that never started */
        }
        res->LastAttemptStatus = (ULONG)Result;
        res->LastAttemptDate = Now;
        if (Result == UeAttemptSuccess) {
            res->FirmwareVersion = res->LastAttemptVersion;
            State->Successes++;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* PCR and measurement                                               */
/* ------------------------------------------------------------------ */

/*
 * A firmware update moves PCR[0], which under BitLocker means a recovery key on the next boot unless protection is suspended first. So the driver declares which PCRs will change and
 * the volume-encryption driver acts on it.
 */
static NTSTATUS
UeDeclarePcrChanges(_Inout_ PUE_STATE State, _In_ ULONG64 PcrMask)
{
    if (PcrMask == 0) {
        return STATUS_INVALID_PARAMETER;    /* no firmware update leaves PCRs untouched */
    }
    if (PcrMask >= (1ULL << UE_MAX_PCRS)) {
        return STATUS_INVALID_PARAMETER;
    }
    State->PcrChangeMask = PcrMask;
    /* If any PCR used by a protector moves, protection has to be suspended first. */
    State->SuspensionRequests++;
    (VOID)g_ValuePcrChangeMask;
    return STATUS_SUCCESS;
}

/*
 * The update is measured into the same log that measured boot uses, so a change to firmware is visible afterwards in the attestation record.
 */
static NTSTATUS
UeWriteMeasurement(_Inout_ PUE_STATE State, _In_ ULONG Phase)
{
    if (Phase == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->MeasurementsWritten++;
    (VOID)g_ValueMeasurementsFilename;
    (VOID)g_ValueMeasurementsPhase;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
UePassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG resId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ue, sizeof(g_Ue));
    KeInitializeSpinLock(&g_Ue.Lock);
    ExInitializeRundownProtection(&g_Ue.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ue.Self = deviceObject;

    /* A firmware resource declared at version 7 with a floor of 3; an unverified capsule refused; a verified update attempted and recorded as successful; PCR 0 declared and the phase measured. */
    (VOID)UeRegisterResource(&g_Ue, 1, 7, 3, &resId);
    (VOID)UeInitiateUpdate(&g_Ue, resId, 8, FALSE, TRUE);      /* refused: integrity unverified */
    (VOID)UeInitiateUpdate(&g_Ue, resId, 8, TRUE, TRUE);
    (VOID)UeRecordAttempt(&g_Ue, resId, UeAttemptSuccess, 1000);
    (VOID)UeDeclarePcrChanges(&g_Ue, 0x1);                     /* PCR 0 */
    (VOID)UeWriteMeasurement(&g_Ue, 1);

    /* The ESRT parse, the capsule format and the Windows Update interface are GAPs: UEFI is public but the Windows interface to it is not, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = UePassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = UePassThrough;
    return STATUS_SUCCESS;
}