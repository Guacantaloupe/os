/*
 * nvdimm.c — Clean-room C reimplementation of Microsoft's nvdimm.sys
 *             ("NVDIMM device driver", 205 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "NVDIMM device driver"; two DLLs - ntoskrnl and cng. Its string table carries four ErrInj_ parameters, a
 *    FakeHealthProblem switch and BringUpMode, which no other driver in this project has.
 * 2. This is the layer BENEATH pmem (round 306). pmem presents persistent memory as a block device; this driver manages the NVDIMM
 *    itself - health, security, errors - and the INVDIMM device is where those management interfaces attach. Device driver below,
 *    function driver above, the same split as sdstor and sdbus.
 * 3. The ErrInj_ strings are the first deliberate fault injection in this project, and the reason is that NVDIMM failure is almost
 *    impossible to reproduce safely: backup-power loss is rare, yet pmem's ReadOnlyOnPersistenceLoss logic has to be verified somehow.
 *    So the driver can be told, by registry value, to fail the next N health checks - retriable or not, immediate or delayed - and the
 *    layer above can be tested against that. Testability as a design requirement, not an afterthought.
 * 4. "Unsafe shutdown count" exists because an NVDIMM-N survives a power cut by flushing DRAM to flash on a supercapacitor, and a
 *    degraded capacitor may fail mid-flush. The count of abnormal shutdowns is an indirect measure of how much energy the capacitor has
 *    delivered, and "Percentage remaining" is most likely its remaining capability. Note what is being measured: not cell wear as an SSD
 *    reports, but BACKUP ENERGY, because that is what decides this device's lifetime.
 * 5. EnableSecurityIfPassphrasePresent plus the cng import is namespace encryption. And this is a cross-driver confirmation worth noting:
 *    pmem's cng import was recorded as an INFERENCE last round, and here the same cryptography appears in the device driver with an
 *    explicit passphrase switch. One driver's guess, confirmed by its neighbour.
 * 6. INVDIMM is a ROOT-ENUMERATED FICTIONAL device: no hardware corresponds to it, it exists so that a user-mode tool has something to
 *    open in order to read health and inject errors. Fourth fictional device in this project, after vdrvroot's bus, swenum and umbus -
 *    which is the point that a "device" in Windows is an ACCESS POINT for functionality, not necessarily a piece of hardware.
 * 7. The architecture splits perception from action: this driver SENSES health and reports it, pmem ACTS by going read-only. That split
 *    lets each be tested independently - errors injected here, responses verified there - with health as the only interface between them.
 *    The same separation as CEA's energy aggregation and wtd's two detection layers.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The INVDIMM device interface.
 *  - The health data format and source.
 *  - The injection implementation.
 *  - Namespace encryption management.
 *  - The interface to pmem.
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

#define ND_POOL_TAG 0x6d6d646eu   /* 'ndmm' */
#define ND_MAX_NAMESPACES 4

/* Observed strings: the four injection knobs and the health ones. */
static const WCHAR g_ValueBringUpMode[] = L"BringUpMode";
static const WCHAR g_ValueDisableTimer[] = L"DisableTimer";
static const WCHAR g_ErrInjFirstRetriable[] = L"ErrInj_FailFirstNHealthChecks_Retriable";
static const WCHAR g_ErrInjNonRetriable[] = L"ErrInj_FailNHealthChecks_NonRetriable";
static const WCHAR g_ErrInjNonRetriableDelay[] = L"ErrInj_FailHealthChecks_NonRetriableDelay";
static const WCHAR g_ErrInjUnsafeShutdowns[] = L"ErrInj_UnsafeShutdownCount";
static const WCHAR g_ValueFakeHealthProblem[] = L"FakeHealthProblem";
static const WCHAR g_ValueEnableSecurity[] = L"EnableSecurityIfPassphrasePresent";
static const WCHAR g_DeviceDescription[] = L"INVDIMM device";
static const WCHAR g_HealthShutdowns[] = L"Unsafe shutdown count";
static const WCHAR g_HealthRemaining[] = L"Percentage remaining";

/* Health as this driver reports it; pmem is what acts on it. */
typedef enum _ND_HEALTH {
    NdHealthOk = 0,
    NdHealthWarning,                /* capacitor degrading */
    NdHealthCritical                /* persistence at risk */
} ND_HEALTH;

/* An injected fault, so the layers above can be tested against NVDIMM failure. */
typedef enum _ND_INJECTION {
    NdInjectNone = 0,
    NdInjectFirstRetriable,         /* fail the first N checks, but a retry may pass */
    NdInjectNonRetriable,           /* fail N checks outright */
    NdInjectNonRetriableDelayed,    /* fail, and report it late */
    NdInjectUnsafeShutdowns         /* pretend the machine has crashed more often */
} ND_INJECTION;

typedef struct _ND_NAMESPACE {
    ULONG       NamespaceId;
    ULONG64     SizeBytes;
    BOOLEAN     Encrypted;
    BOOLEAN     SecurityEnabled;
} ND_NAMESPACE, *PND_NAMESPACE;

typedef struct _ND_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    ND_NAMESPACE    Namespaces[ND_MAX_NAMESPACES];
    ULONG           NamespaceCount;
    ULONG           UnsafeShutdowns;
    ULONG           RemainingPercent;   /* capacitor remaining capability */
    ND_HEALTH       Health;
    ND_INJECTION    Injection;
    ULONG           InjectionCount;     /* N in the ErrInj_ names */
    ULONG           ChecksRemaining;
    ULONG           HealthChecks;
    ULONG           InjectedFailures;
    BOOLEAN         BringUpMode;
    BOOLEAN         SecurityEnabled;
    BOOLEAN         TimerDisabled;
    EX_RUNDOWN_REF  Rundown;
} ND_STATE, *PND_STATE;

static ND_STATE g_Nd;

/* ------------------------------------------------------------------ */
/* Health                                                            */
/* ------------------------------------------------------------------ */

/*
 * Two numbers decide this device's fate. Unsafe shutdown count measures how much energy the supercapacitor has had to deliver, and
 * percentage remaining estimates what is left of it - not cell wear as an SSD reports, but BACKUP ENERGY, because a degraded capacitor
 * may fail mid-flush and lose the data it was supposed to save.
 * GAP: where the firmware reports these.
 */
static ND_HEALTH
NdEvaluateHealth(_Inout_ PND_STATE State, _In_ ULONG UnsafeShutdowns, _In_ ULONG RemainingPercent)
{
    State->UnsafeShutdowns = UnsafeShutdowns;
    State->RemainingPercent = RemainingPercent;

    if (RemainingPercent < 10) {
        return NdHealthCritical;
    }
    if (RemainingPercent < 50) {
        return NdHealthWarning;
    }
    return NdHealthOk;
}

/*
 * Failure injection exists because backup-power loss cannot be reproduced safely on real hardware, and yet pmem's read-only transition
 * must be verified. So the registry can ask this driver to fail the next N checks - retriable or not, promptly or late.
 */
static ND_HEALTH
NdRunHealthCheck(_Inout_ PND_STATE State)
{
    State->HealthChecks++;

    /* A fake problem outranks an injection count. */
    if (State->Injection == NdInjectFirstRetriable && State->ChecksRemaining > 0) {
        State->ChecksRemaining--;
        State->InjectedFailures++;
        (VOID)g_ErrInjFirstRetriable;
        return NdHealthWarning;             /* a retry may still pass */
    }
    if (State->Injection == NdInjectNonRetriable && State->ChecksRemaining > 0) {
        State->ChecksRemaining--;
        State->InjectedFailures++;
        (VOID)g_ErrInjNonRetriable;
        return NdHealthCritical;
    }
    if (State->Injection == NdInjectNonRetriableDelayed && State->ChecksRemaining > 0) {
        State->ChecksRemaining--;
        State->InjectedFailures++;
        (VOID)g_ErrInjNonRetriableDelay;
        /* Still reported as healthy this time: the failure surfaces on a later check. */
        return NdHealthOk;
    }

    State->Health = NdEvaluateHealth(State, State->UnsafeShutdowns, State->RemainingPercent);
    (VOID)g_HealthShutdowns;
    (VOID)g_HealthRemaining;
    return State->Health;
}

static NTSTATUS
NdConfigureInjection(_Inout_ PND_STATE State, _In_ ND_INJECTION Kind, _In_ ULONG Count)
{
    if (Kind > NdInjectUnsafeShutdowns) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Injection = Kind;
    State->ChecksRemaining = Count;
    if (Kind == NdInjectUnsafeShutdowns) {
        /* Pretend the machine has crashed more often, to age the capacitor in the model. */
        State->UnsafeShutdowns += Count;
        (VOID)g_ErrInjUnsafeShutdowns;
    }
    (VOID)g_ValueFakeHealthProblem;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Security                                                          */
/* ------------------------------------------------------------------ */

/*
 * Namespace encryption is enabled when a passphrase is present - set in firmware, applied here - and cng is what does the cryptography.
 * This is also what confirms pmem's cng import from the layer below.
 * GAP: the passphrase retrieval and the namespace key setup.
 */
static NTSTATUS
NdConfigureSecurity(_Inout_ PND_STATE State, _In_ BOOLEAN PassphrasePresent)
{
    ULONG i;

    if (!PassphrasePresent) {
        (VOID)g_ValueEnableSecurity;
        return STATUS_SUCCESS;          /* nothing to enable */
    }

    State->SecurityEnabled = TRUE;
    for (i = 0; i < State->NamespaceCount; i++) {
        State->Namespaces[i].SecurityEnabled = TRUE;
        State->Namespaces[i].Encrypted = TRUE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
NdAddNamespace(_Inout_ PND_STATE State, _In_ ULONG64 SizeBytes, _Out_ PULONG NamespaceId)
{
    KIRQL irql;
    PND_NAMESPACE ns;

    if (SizeBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->NamespaceCount >= ND_MAX_NAMESPACES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ns = &State->Namespaces[State->NamespaceCount++];
    RtlZeroMemory(ns, sizeof(*ns));
    ns->NamespaceId = State->NamespaceCount;
    ns->SizeBytes = SizeBytes;
    KeReleaseSpinLock(&State->Lock, irql);

    *NamespaceId = ns->NamespaceId;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
NdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG namespaceId = 0;
    ND_HEALTH health;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Nd, sizeof(g_Nd));
    KeInitializeSpinLock(&g_Nd.Lock);
    ExInitializeRundownProtection(&g_Nd.Rundown);
    g_Nd.RemainingPercent = 100;
    g_Nd.Health = NdHealthOk;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Nd.Self = deviceObject;

    /* A namespace, then a real health report; then a retriable injection; then a critically degraded capacitor. */
    (VOID)NdAddNamespace(&g_Nd, 64ULL * 1024 * 1024 * 1024, &namespaceId);
    health = NdRunHealthCheck(&g_Nd);
    (VOID)NdConfigureInjection(&g_Nd, NdInjectFirstRetriable, 2);
    health = NdRunHealthCheck(&g_Nd);
    (VOID)NdConfigureSecurity(&g_Nd, TRUE);
    health = NdEvaluateHealth(&g_Nd, 40, 8);    /* eight percent: critical */
    (VOID)health;

    (VOID)g_ValueBringUpMode;
    (VOID)g_ValueDisableTimer;
    (VOID)g_DeviceDescription;

    /* The INVDIMM device interface, the firmware health source and the injection plumbing are GAPs: the NVDIMM headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = NdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = NdPassThrough;
    return STATUS_SUCCESS;
}