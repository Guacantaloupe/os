/*
 * tpm.c — Clean-room C reimplementation of Microsoft's tpm.sys
 *          ("TPM Device Driver", 375 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "TPM Device Driver"; three DLLs - ntoskrnl, cng and WDFLDR. Strings include the MeasuredBoot log path, WBCLTrustpoint and
 *    WBCLDrtm, "Microsoft Primitive Provider", AllowDeviceRemoval and OsResumeCount.
 * 2. A TPM is a separate cryptographic processor that holds keys, takes measurements and vouches for platform integrity, and TPM 2.0 is the TCG
 *    standard that replaced 1.2. This driver talks to the chip, exposes its commands upward and records what was measured.
 * 3. \SystemRoot\Logs\MeasuredBoot is the most important string here. Each boot stage extends a PCR with its own hash, but a PCR is only a hash -
 *    it proves the chain did not change without saying what the chain was. The log records each stage's name and digest so a verifier can recompute
 *    the PCR and compare; if the two agree, the log is a faithful description of what booted. Measurement plus log, recorded by this driver.
 * 4. WBCLDrtm points at DRTM, the Dynamic Root of Trust for Measurement: the ability to RE-ESTABLISH a measurement root at runtime. That is what
 *    VBS and HVCI rely on - a clean measurement starting point for the hypervisor even after the OS has been running - so this driver connects
 *    directly to WindowsTrustedRT and hvservice, already done here.
 * 5. "Microsoft Primitive Provider" is a name this project has seen before: it appears in KSecPkg's list of SSPI packages. So the TPM driver uses
 *    cng's primitive provider for the arithmetic around its own commands - combining several PCR values into one digest, for instance - while
 *    leaving the cryptography itself to the chip. A driver that does not implement algorithms, like storport using ksecdd's BCrypt.
 * 6. AllowDeviceRemoval is odd for a device that is soldered down, and sensible for a virtual TPM. It matters because losing the TPM makes BitLocker
 *    decide the trusted platform is gone and demand recovery, which is why the default is to refuse removal. The fifteenth override in this project,
 *    and the same trade as EhStorTcgDrv's activation policy: security given up for availability.
 * 7. The trust chain is now complete end to end in this project: firmware measured into PCRs, the boot manager measured, kernel and drivers verified
 *    by code integrity, DRTM resetting the measurement for the hypervisor, VTLs isolating the secure kernel, and keys unsealed from the TPM. This
 *    driver is the one that KEEPS THE RECORD.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - TPM command marshalling.
 *  - PCR extension ordering.
 *  - The measurement log format.
 *  - DRTM implementation.
 *  - The interface to TBS.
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

#define TP_POOL_TAG 0x6d706d74u   /* 'tpmm' */
#define TP_MAX_PCRS 8              /* abstracted from 24 */
#define TP_MAX_LOG 8

/* Observed strings. */
static const WCHAR g_MeasuredBootLog[] = L"\\SystemRoot\\Logs\\MeasuredBoot";
static const WCHAR g_ValueLogPath[] = L"TpmDriverLogPath";
static const WCHAR g_ValueTrustpoint[] = L"WBCLTrustpoint";
static const WCHAR g_ValueDrtm[] = L"WBCLDrtm";
static const WCHAR g_ValuePrimitiveProvider[] = L"Microsoft Primitive Provider";
static const WCHAR g_ValueAllowRemoval[] = L"AllowDeviceRemoval";
static const WCHAR g_ValueOsResume[] = L"OsResumeCount";
static const WCHAR g_ValueIgnoreLocal[] = L"IgnoreLocalList";
static const WCHAR g_ValueIgnoreDefault[] = L"IgnoreDefaultList";
static const WCHAR g_AutoStartComplete[] = L"\\BaseNamedObjects\\SC_AutoStartComplete";

/* What a measurement is attributed to. */
typedef enum _TP_STAGE {
    TpStageFirmware = 0,
    TpStageBootManager,
    TpStageKernel,
    TpStageDriver,
    TpStageDrtm                    /* the dynamic root: measurement restarts here */
} TP_STAGE;

/* One measurement: the PCR it extends and the digest it extends with. */
typedef struct _TP_MEASUREMENT {
    ULONG       PcrIndex;
    TP_STAGE    Stage;
    ULONG       DigestLength;
    ULONG64     DigestLow;          /* the first eight bytes, for the skeleton */
    BOOLEAN     Logged;             /* a PCR alone does not say WHAT was measured */
    BOOLEAN     Extended;
} TP_MEASUREMENT, *PTP_MEASUREMENT;

typedef struct _TP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    TP_MEASUREMENT  Log[TP_MAX_LOG];
    ULONG           LogCount;
    ULONG           PcrCount;
    ULONG           Resumes;
    ULONG           DrtmSessions;
    ULONG           CommandCount;
    ULONG           RemovalRefusals;
    ULONG           UnloggedPcrs;    /* extended without a log entry: unverifiable */
    BOOLEAN         DeviceRemovalAllowed;
    BOOLEAN         Ready;
    EX_RUNDOWN_REF  Rundown;
} TP_STATE, *PTP_STATE;

static TP_STATE g_Tp;

/* ------------------------------------------------------------------ */
/* Measurement                                                       */
/* ------------------------------------------------------------------ */

/*
 * Extend the PCR and write the log, always both. A PCR value proves the chain did not change; only the log says what the chain was, and a verifier
 * needs both to conclude anything. Extending without logging produces evidence that cannot be interpreted.
 * GAP: the TPM2_PCR_Extend command and the log file format.
 */
static NTSTATUS
TpExtendPcr(_Inout_ PTP_STATE State, _In_ ULONG PcrIndex, _In_ TP_STAGE Stage,
            _In_ ULONG DigestLength, _In_ ULONG64 DigestLow, _In_ BOOLEAN CanLog)
{
    KIRQL irql;
    PTP_MEASUREMENT entry;

    if (PcrIndex >= TP_MAX_PCRS || DigestLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->LogCount >= TP_MAX_LOG) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry = &State->Log[State->LogCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->PcrIndex = PcrIndex;
    entry->Stage = Stage;
    entry->DigestLength = DigestLength;
    entry->DigestLow = DigestLow;
    entry->Extended = TRUE;

    if (CanLog) {
        entry->Logged = TRUE;
    } else {
        /* Extended anyway - and therefore unverifiable. Counted, not hidden. */
        State->UnloggedPcrs++;
    }
    State->PcrCount++;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_MeasuredBootLog;
    (VOID)g_ValueLogPath;
    (VOID)g_ValuePrimitiveProvider;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* DRTM                                                              */
/* ------------------------------------------------------------------ */

/*
 * DRTM re-establishes a measurement root at runtime. That is what lets the hypervisor be measured from a clean starting point after the OS has
 * already booted - the basis of VBS and HVCI - and it is why the trust point has a name of its own.
 */
static NTSTATUS
TpStartDrtm(_Inout_ PTP_STATE State, _In_ BOOLEAN PlatformSupportsDrtm)
{
    if (!PlatformSupportsDrtm) {
        return STATUS_UNSUCCESSFUL;     /* no dynamic root on this platform */
    }
    State->DrtmSessions++;
    (VOID)g_ValueDrtm;
    (VOID)g_ValueTrustpoint;
    (VOID)g_AutoStartComplete;

    /* Measurement after this point belongs to a new root. */
    return TpExtendPcr(State, 0, TpStageDrtm, 32, 0, TRUE);
}

/* ------------------------------------------------------------------ */
/* Device lifecycle                                                  */
/* ------------------------------------------------------------------ */

/*
 * Losing the TPM makes BitLocker conclude the trusted platform is gone and demand a recovery key, so removal is refused by default. Allowing it is an
 * option for virtual TPMs and test rigs, and a dangerous one.
 */
static NTSTATUS
TpRequestRemoval(_Inout_ PTP_STATE State)
{
    if (!State->DeviceRemovalAllowed) {
        State->RemovalRefusals++;
        return STATUS_ACCESS_DENIED;
    }
    State->Ready = FALSE;
    (VOID)g_ValueAllowRemoval;
    return STATUS_SUCCESS;
}

/*
 * A resume does not re-run the boot measurements but does need the TPM re-initialised, which is why resumes are counted rather than ignored.
 */
static VOID
TpOnResume(_Inout_ PTP_STATE State)
{
    State->Resumes++;
    State->Ready = TRUE;
    (VOID)g_ValueOsResume;
    (VOID)g_ValueIgnoreLocal;
    (VOID)g_ValueIgnoreDefault;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

static NTSTATUS
TpSubmitCommand(_Inout_ PTP_STATE State, _In_ ULONG CommandCode, _In_ ULONG InputLength)
{
    if (!State->Ready) {
        return STATUS_UNSUCCESSFUL;
    }
    if (CommandCode == 0 || InputLength == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* GAP: the TPM 2.0 command marshalling and the response parse. */
    State->CommandCount++;
    return STATUS_SUCCESS;
}

static ULONG
TpCountLoggedMeasurements(_Inout_ PTP_STATE State)
{
    ULONG i;
    ULONG logged = 0;

    for (i = 0; i < State->LogCount; i++) {
        if (State->Log[i].Logged) {
            logged++;
        }
    }
    return logged;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
TpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Tp, sizeof(g_Tp));
    KeInitializeSpinLock(&g_Tp.Lock);
    ExInitializeRundownProtection(&g_Tp.Rundown);
    g_Tp.Ready = TRUE;
    g_Tp.DeviceRemovalAllowed = FALSE;  /* removal implies losing BitLocker's trust anchor */

    status = IoCreateDevice(DriverObject, 0, NULL, 0x00000048,   /* FILE_DEVICE_SECURITY, absent from the MinGW headers */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Tp.Self = deviceObject;

    /* Firmware measured, boot manager measured, DRTM establishes a new root and measures the hypervisor, then a removal is refused. */
    (VOID)TpExtendPcr(&g_Tp, 0, TpStageFirmware, 32, 0x1111111111111111ULL, TRUE);
    (VOID)TpExtendPcr(&g_Tp, 4, TpStageBootManager, 32, 0x2222222222222222ULL, TRUE);
    (VOID)TpStartDrtm(&g_Tp, TRUE);
    (VOID)TpSubmitCommand(&g_Tp, 0x0000014A /* TPM2_Hash */, 8);
    TpOnResume(&g_Tp);
    (VOID)TpRequestRemoval(&g_Tp);      /* refused */
    (VOID)TpCountLoggedMeasurements(&g_Tp);

    /* The TIS/CRB registers, the PCR extend command and the log writer are GAPs: the TPM headers are not in this header set, so they are recorded
     * rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = TpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TpPassThrough;
    return STATUS_SUCCESS;
}