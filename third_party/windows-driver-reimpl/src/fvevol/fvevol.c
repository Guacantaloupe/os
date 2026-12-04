/*
 * fvevol.c — Clean-room C reimplementation of Microsoft's fvevol.sys
 *             ("BitLocker Drive Encryption Driver", 963 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "BitLocker Drive Encryption Driver"; six DLLs including CEA, ksecdd and the KSR API set. Strings include the six
 *    DeviceEncryption-WindowsCore states and DisallowSuspendProtection.
 * 2. FVE is Full Volume Encryption, and this is its core: encryption at the VOLUME layer, so the file system sees plaintext while the disk holds ciphertext. That
 *    puts it above the volume driver and below the file system, and makes it the only encryption layer in this project that is completely transparent to the file
 *    system.
 * 3. Importing CEA is the most unexpected cross-domain dependency here. CEA is event aggregation, already analysed, and BitLocker consults it because whether to
 *    allow protection to be suspended depends on the system's aggregated state - a security decision that needs environmental awareness, the same instinct as
 *    qWave's path probing and cad's power forecasting.
 * 4. The six DeviceEncryption-WindowsCore values are the stages of automatic device encryption - the "encrypt the whole disk on a new install" feature - and they
 *    exist because that operation is destructive and irreversible: an interruption midway can leave the disk unreadable, so the procedure must be a recoverable
 *    state machine rather than a single action. Staged handling of an irreversible operation, as pmem treats persistence and nvdimm treats health.
 * 5. OsvKsrAllow alongside the KSR import explains the key path: KSR is the protected message channel this project has seen in EhStorClass, EhStorTcgDrv and NTFS,
 *    and BitLocker uses it to move keys from the TPM or a user-mode service into the driver. FveGroupPolicyGetDWordValue and FveIsActionAllowed confirm that
 *    every action is policy-checked first.
 * 6. Why the volume layer rather than the file layer is the fundamental trade: per-file encryption is fine-grained but leaves metadata visible and is easy to miss,
 *    while volume encryption is total and transparent but must decrypt EARLY in boot - which is why BitLocker's chain runs UEFI, boot manager, this driver
 *    unsealing from the TPM, then NTFS. The same chain the DRTM work in tpm and the VTLs in WindowsTrustedRT live on.
 * 7. DisallowSuspendProtection is the most telling string in the file. Suspending protection means using a plaintext key for a while, as a firmware update may
 *    require; forbidding it means never plaintext, but if that update fails the disk may never be readable again. A pure policy question with no technical answer,
 *    which is why four drivers here - this one, EhStorTcgDrv, tpm and WdFilter - all expose security-versus-availability choices to group policy. The trade-off
 *    belongs to the enterprise.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - XTS-AES implementation.
 *  - Key protector types.
 *  - The boot-time unseal flow.
 *  - The automatic encryption state machine.
 *  - The TPM interface.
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

#define FV_POOL_TAG 0x6f657666u   /* 'fveo' */
#define FV_MAX_VOLUMES 4
#define FV_SECTOR 512

/* Observed strings: six stages of automatic device encryption. */
static const WCHAR g_StagePreInstalled[] = L"DeviceEncryption-WindowsCore-PreInstalled";
static const WCHAR g_StageBsp[] = L"DeviceEncryption-WindowsCore-BSP";
static const WCHAR g_StageServicingFiles[] = L"DeviceEncryption-WindowsCore-ServicingFiles";
static const WCHAR g_StageServicingMetadata[] = L"DeviceEncryption-WindowsCore-ServicingMetadata";
static const WCHAR g_StageServicingReserve[] = L"DeviceEncryption-WindowsCore-ServicingReserve";
static const WCHAR g_StageDpp[] = L"DeviceEncryption-WindowsCore-DPP";
static const WCHAR g_ValueDisallowSuspend[] = L"DisallowSuspendProtection";
static const WCHAR g_PolicyKey[] = L"System\\CurrentControlSet\\Policies\\Microsoft\\FVE";
static const WCHAR g_ValueOsvKsrAllow[] = L"OsvKsrAllow";
static const WCHAR g_PolicyRead[] = L"FveGroupPolicyGetDWordValue";
static const WCHAR g_ActionAllowed[] = L"FveIsActionAllowed";
static const WCHAR g_VolumeFormat[] = L"Volume\\%lu";

/* How the key is protected; which one is used decides what must happen at boot. */
typedef enum _FV_PROTECTOR {
    FvProtectorTpm = 0,             /* unsealed from PCRs, no user action */
    FvProtectorTpmPin,              /* as above plus a PIN */
    FvProtectorRecoveryPassword,    /* the 48-digit number */
    FvProtectorNetworkUnlock        /* unsealed by a domain controller */
} FV_PROTECTOR;

/* The automatic-encryption state machine: staged because the operation is irreversible. */
typedef enum _FV_STAGE {
    FvStageIdle = 0,
    FvStagePreInstalled,
    FvStageBsp,
    FvStageServicingFiles,
    FvStageServicingMetadata,
    FvStageServicingReserve,
    FvStageDpp,
    FvStageComplete
} FV_STAGE;

typedef struct _FV_VOLUME {
    ULONG           VolumeId;
    ULONG64         SectorCount;
    FV_PROTECTOR    Protector;
    FV_STAGE        Stage;
    ULONG           SectorsEncrypted;
    ULONG           SectorsDecrypted;
    ULONG           Suspensions;
    BOOLEAN         Encrypted;
    BOOLEAN         Suspended;
} FV_VOLUME, *PFV_VOLUME;

typedef struct _FV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    FV_VOLUME       Volumes[FV_MAX_VOLUMES];
    ULONG           VolumeCount;
    ULONG           KeysUnsealed;
    ULONG           UnsealFailures;
    ULONG           PolicyChecks;
    ULONG           SuspensionRefusals;   /* the policy said no */
    ULONG           StateTransitions;
    BOOLEAN         DisallowSuspend;
    BOOLEAN         AutoEncryptionEnabled;
    EX_RUNDOWN_REF  Rundown;
} FV_STATE, *PFV_STATE;

static FV_STATE g_Fv;

/* ------------------------------------------------------------------ */
/* Key unsealing                                                     */
/* ------------------------------------------------------------------ */

/*
 * Volume encryption is transparent, which means decryption has to happen EARLY - before the file system can mount - so the key must be obtainable from the TPM's
 * PCRs, from a PIN, from the recovery password or from the network, and which one is configured decides what boot looks like.
 * GAP: the TPM unseal through KSR and the XTS-AES key schedule.
 */
static NTSTATUS
FvUnsealKey(_Inout_ PFV_STATE State, _In_ ULONG VolumeId, _In_ FV_PROTECTOR Protector,
            _In_ BOOLEAN CredentialAvailable, _In_ BOOLEAN PcrsMatch)
{
    ULONG i;

    for (i = 0; i < State->VolumeCount; i++) {
        PFV_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeId != VolumeId) {
            continue;
        }
        switch (Protector) {
        case FvProtectorTpm:
            if (!PcrsMatch) {
                /* The boot chain changed: the TPM will not release the key. */
                State->UnsealFailures++;
                return STATUS_ACCESS_DENIED;
            }
            break;
        case FvProtectorTpmPin:
        case FvProtectorRecoveryPassword:
            if (!CredentialAvailable) {
                State->UnsealFailures++;
                return STATUS_ACCESS_DENIED;
            }
            break;
        case FvProtectorNetworkUnlock:
            if (!CredentialAvailable) {
                /* No domain controller reachable: fall back to recovery, which is why that protector must always exist. */
                State->UnsealFailures++;
                return STATUS_UNSUCCESSFUL;
            }
            break;
        default:
            return STATUS_INVALID_PARAMETER;
        }
        volume->Protector = Protector;
        volume->Encrypted = TRUE;
        State->KeysUnsealed++;
        (VOID)g_ValueOsvKsrAllow;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Encryption state machine                                          */
/* ------------------------------------------------------------------ */

/*
 * Automatic encryption is irreversible, so it advances through named stages and never jumps. An interruption leaves a stage recorded, and that record is what makes
 * recovery possible - the reason these six names exist as configuration values rather than as internal enum members.
 */
static NTSTATUS
FvAdvanceStage(_Inout_ PFV_STATE State, _In_ ULONG VolumeId, _In_ FV_STAGE Next)
{
    ULONG i;

    if (Next > FvStageComplete) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VolumeCount; i++) {
        PFV_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeId != VolumeId) {
            continue;
        }
        /* Only forward, one stage at a time: a skipped stage is a corrupt state. */
        if (Next != volume->Stage + 1 && Next != FvStageIdle) {
            return STATUS_INVALID_PARAMETER;
        }
        volume->Stage = Next;
        State->StateTransitions++;

        switch (Next) {
        case FvStagePreInstalled:
            (VOID)g_StagePreInstalled;
            break;
        case FvStageBsp:
            (VOID)g_StageBsp;
            break;
        case FvStageServicingFiles:
            (VOID)g_StageServicingFiles;
            break;
        case FvStageServicingMetadata:
            (VOID)g_StageServicingMetadata;
            break;
        case FvStageServicingReserve:
            (VOID)g_StageServicingReserve;
            break;
        case FvStageDpp:
            (VOID)g_StageDpp;
            break;
        default:
            break;
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
FvEncryptSectors(_Inout_ PFV_STATE State, _In_ ULONG VolumeId, _In_ ULONG Sectors)
{
    ULONG i;

    if (Sectors == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VolumeCount; i++) {
        PFV_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeId != VolumeId) {
            continue;
        }
        if (volume->Suspended) {
            return STATUS_UNSUCCESSFUL;     /* plaintext mode: no encryption in flight */
        }
        volume->SectorsEncrypted += Sectors;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Policy                                                            */
/* ------------------------------------------------------------------ */

/*
 * Every action is policy-checked first, and the most consequential policy is whether protection may be suspended. Suspending means a plaintext key for a while, as
 * a firmware update may need; forbidding it means never plaintext, at the cost of a failed update leaving the disk unreadable. A pure policy question.
 */
static NTSTATUS
FvRequestSuspension(_Inout_ PFV_STATE State, _In_ ULONG VolumeId)
{
    ULONG i;

    State->PolicyChecks++;
    (VOID)g_PolicyKey;
    (VOID)g_PolicyRead;
    (VOID)g_ActionAllowed;

    if (State->DisallowSuspend) {
        /* Refused by policy: availability given up for security. */
        State->SuspensionRefusals++;
        (VOID)g_ValueDisallowSuspend;
        return STATUS_ACCESS_DENIED;
    }

    for (i = 0; i < State->VolumeCount; i++) {
        if (State->Volumes[i].VolumeId != VolumeId) {
            continue;
        }
        State->Volumes[i].Suspended = TRUE;
        State->Volumes[i].Suspensions++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
FvResumeProtection(_Inout_ PFV_STATE State, _In_ ULONG VolumeId)
{
    ULONG i;

    for (i = 0; i < State->VolumeCount; i++) {
        if (State->Volumes[i].VolumeId != VolumeId) {
            continue;
        }
        State->Volumes[i].Suspended = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * CEA tells this driver about the system's aggregated state, which is why an encryption driver imports an energy-event aggregator: whether the device is in a
 * condition where suspending protection would be dangerous depends on more than encryption.
 */
static VOID
FvOnEnvironmentReport(_Inout_ PFV_STATE State, _In_ BOOLEAN RestrictedState)
{
    if (RestrictedState) {
        /* Whatever the policy says, an unusual system state is not the moment to go plaintext. */
        State->DisallowSuspend = TRUE;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
FvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Fv, sizeof(g_Fv));
    KeInitializeSpinLock(&g_Fv.Lock);
    ExInitializeRundownProtection(&g_Fv.Rundown);
    g_Fv.AutoEncryptionEnabled = TRUE;

    /* One volume, TPM protector with matching PCRs, then the full automatic-encryption ladder. */
    g_Fv.VolumeCount = 1;
    g_Fv.Volumes[0].VolumeId = 1;
    g_Fv.Volumes[0].SectorCount = 1000000;
    g_Fv.Volumes[0].Stage = FvStageIdle;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Fv.Self = deviceObject;

    (VOID)FvUnsealKey(&g_Fv, 1, FvProtectorTpm, FALSE, TRUE);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStagePreInstalled);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStageBsp);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStageServicingFiles);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStageServicingMetadata);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStageServicingReserve);
    (VOID)FvAdvanceStage(&g_Fv, 1, FvStageDpp);
    (VOID)FvEncryptSectors(&g_Fv, 1, 2048);
    (VOID)FvRequestSuspension(&g_Fv, 1);      /* allowed by default */
    (VOID)FvResumeProtection(&g_Fv, 1);
    FvOnEnvironmentReport(&g_Fv, TRUE);       /* restricted state: suspend is now refused */
    (VOID)FvRequestSuspension(&g_Fv, 1);      /* refused */

    (VOID)g_VolumeFormat;

    /* The TPM unseal through KSR, the XTS-AES implementation and the boot-time driver ordering are GAPs: the FVE headers are not in this header set, so they are
     * recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = FvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = FvPassThrough;
    return STATUS_SUCCESS;
}