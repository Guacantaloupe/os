/*
 * cnghwassist.c — Clean-room C reimplementation of Microsoft's cnghwassist.sys
 *                  ("CNG Hardware Assist algorithm provider")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "CNG Hardware Assist algorithm provider"; three DLLs -
 *    ntoskrnl, CEA.sys and cng.sys.
 * 2. Round 155 did cng.sys and found that the algorithm primitives come from SymCrypt while
 *    cng supplies the provider FRAMEWORK. This driver is a provider inside that framework:
 *    it offloads suitable algorithms to hardware - the CPU's AES and SHA extensions, or a
 *    dedicated crypto engine. The string "Microsoft Primitive Provider" is CNG's own term
 *    for a provider of cryptographic PRIMITIVES, as against key management.
 * 3. HardwareThreads is the key to reading the driver: the advantage of hardware crypto is
 *    not only that one operation is faster, but that SEVERAL ENGINES CAN RUN AT ONCE. The
 *    provider has to report its parallelism so CNG can decide how to split the work.
 *    ChainingModeECB matters for the same reason - ECB needs no IV chaining, so it is the
 *    mode most amenable to bulk parallel hardware.
 * 4. The CEA.sys import is a cross-driver connection worth recording: pdc imports CEA as
 *    the A/B EXPERIMENT framework (EA:AusterityExperiment). Seeing it here suggests the
 *    hardware-crypto path is also enabled experimentally on a subset of machines and
 *    measured, rather than switched on everywhere at once.
 * 5. One design constraint that differs from software: the same AES or SHA implementation
 *    can be slower or WRONG on particular CPU errata. A hardware provider therefore has to
 *    mask known-bad implementations by model and stepping, and fall back to SymCrypt when
 *    the hardware cannot be trusted.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The provider interface structures.
 *  - Hardware detection (CPUID, ACPI tables).
 *  - What parallelism is actually reported.
 *  - The errata list.
 *  - The exact CEA experiment switch.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_NOT_SUPPORTED
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CH_POOL_TAG 0x686e6363u   /* 'ccnh' */
#define CH_MAX_ALGORITHMS 8

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\CngHwAssist";
static const WCHAR g_ProviderName[] = L"Microsoft Primitive Provider";
static const WCHAR g_ValueObjectLength[] = L"ObjectLength";
static const WCHAR g_ValueHardwareThreads[] = L"HardwareThreads";
static const WCHAR g_ModeEcb[] = L"ChainingModeECB";

/* Which hardware instruction set a given algorithm can use. */
typedef enum _CH_ACCELERATOR {
    ChAccelNone = 0,
    ChAccelAesNi,               /* AES instructions */
    ChAccelShaExt,              /* SHA extensions */
    ChAccelDedicatedEngine      /* a separate crypto engine */
} CH_ACCELERATOR;

/* One algorithm the provider offers, and how it would be executed. */
typedef struct _CH_ALGORITHM {
    WCHAR           Name[24];
    CH_ACCELERATOR  Accelerator;
    ULONG           ObjectLength;
    ULONG           HardwareThreads;
    BOOLEAN         EcbCapable;
    BOOLEAN         MaskedByErrata;     /* a known CPU bug forbids this path */
    BOOLEAN         Registered;
} CH_ALGORITHM, *PCH_ALGORITHM;

typedef struct _CH_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    CH_ALGORITHM    Algorithms[CH_MAX_ALGORITHMS];
    ULONG           AlgorithmCount;
    ULONG           HardwareDispatches;
    ULONG           SoftwareFallbacks;
    BOOLEAN         CeaExperiment;
    BOOLEAN         ProviderRegistered;
    EX_RUNDOWN_REF  Rundown;
} CH_STATE, *PCH_STATE;

static CH_STATE g_Ch;

/* ------------------------------------------------------------------ */
/* Registration                                                      */
/* ------------------------------------------------------------------ */

/*
 * A provider advertises each algorithm with its object size and its parallelism. CNG uses
 * those two numbers to decide whether the hardware path is worth taking for a given request.
 * GAP: the provider registration call into cng.sys and the capability probe.
 */
static NTSTATUS
ChRegister(_Inout_ PCH_STATE State, _In_ PCWSTR Name, _In_ CH_ACCELERATOR Accelerator,
           _In_ ULONG ObjectLength, _In_ ULONG HardwareThreads)
{
    KIRQL irql;
    PCH_ALGORITHM algorithm;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->AlgorithmCount >= CH_MAX_ALGORITHMS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    algorithm = &State->Algorithms[State->AlgorithmCount++];
    RtlZeroMemory(algorithm, sizeof(*algorithm));
    for (i = 0; i < 23 && Name[i] != L'\0'; i++) {
        algorithm->Name[i] = Name[i];
    }
    algorithm->Accelerator = Accelerator;
    algorithm->ObjectLength = ObjectLength;
    algorithm->HardwareThreads = HardwareThreads;
    algorithm->Registered = TRUE;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ProviderName;
    (VOID)g_ValueObjectLength;
    (VOID)g_ValueHardwareThreads;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                          */
/* ------------------------------------------------------------------ */

/*
 * The dispatch decision is where the driver earns its name: use hardware when it is both
 * available and trustworthy, fall back to SymCrypt otherwise. Falling back is not a failure -
 * a slow correct answer beats a fast wrong one.
 * GAP: how a request arrives (the provider dispatch entry) and the ECB check.
 */
static NTSTATUS
ChDispatch(_Inout_ PCH_STATE State, _In_ PCWSTR AlgorithmName, _In_ BOOLEAN EcbRequested)
{
    ULONG i;

    for (i = 0; i < State->AlgorithmCount; i++) {
        PCH_ALGORITHM algorithm = &State->Algorithms[i];
        ULONG j;
        BOOLEAN match = TRUE;

        for (j = 0; j < 23; j++) {
            if (algorithm->Name[j] != AlgorithmName[j]) {
                match = FALSE;
                break;
            }
            if (AlgorithmName[j] == L'\0') {
                break;
            }
        }
        if (!match) {
            continue;
        }

        if (algorithm->Accelerator == ChAccelNone || algorithm->MaskedByErrata) {
            State->SoftwareFallbacks++;
            return STATUS_NOT_SUPPORTED;    /* cng will use SymCrypt */
        }
        if (EcbRequested && !algorithm->EcbCapable) {
            State->SoftwareFallbacks++;
            return STATUS_NOT_SUPPORTED;
        }

        State->HardwareDispatches++;
        return STATUS_SUCCESS;
    }

    State->SoftwareFallbacks++;
    return STATUS_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ */
/* Errata                                                            */
/* ------------------------------------------------------------------ */

/*
 * A hardware implementation can be wrong on particular steppings. Masking is the difference
 * between a fast machine and a machine that silently produces bad ciphertext.
 * GAP: the errata table itself.
 */
static VOID
ChApplyErrata(_Inout_ PCH_STATE State, _In_ ULONG Model, _In_ ULONG Stepping)
{
    ULONG i;

    for (i = 0; i < State->AlgorithmCount; i++) {
        /* GAP: look up (Model, Stepping) against the known-bad list. */
        (VOID)Model;
        (VOID)Stepping;
        State->Algorithms[i].MaskedByErrata = FALSE;
    }
}

static VOID
ChSetEcbCapable(_Inout_ PCH_STATE State, _In_ ULONG Index, _In_ BOOLEAN Capable)
{
    if (Index < State->AlgorithmCount) {
        State->Algorithms[Index].EcbCapable = Capable;
        (VOID)g_ModeEcb;
    }
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
ChPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ch, sizeof(g_Ch));
    KeInitializeSpinLock(&g_Ch.Lock);
    ExInitializeRundownProtection(&g_Ch.Rundown);
    RtlInitUnicodeString(&name, (PWSTR)g_DeviceName);

    status = IoCreateDevice(DriverObject, 0, &name, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ch.Self = deviceObject;

    /* Two primitives a modern CPU accelerates, with the parallelism it reports. */
    (VOID)ChRegister(&g_Ch, L"AES", ChAccelAesNi, 0x200, 4);
    (VOID)ChRegister(&g_Ch, L"SHA256", ChAccelShaExt, 0x100, 2);
    ChSetEcbCapable(&g_Ch, 0, TRUE);            /* AES-ECB is the bulk-friendly mode */
    ChSetEcbCapable(&g_Ch, 1, FALSE);           /* hashes have no chaining mode */
    ChApplyErrata(&g_Ch, 0x5E, 0x0A);           /* a hypothetical model/stepping */

    (VOID)ChDispatch(&g_Ch, L"AES", TRUE);
    (VOID)ChDispatch(&g_Ch, L"SHA256", FALSE);
    g_Ch.ProviderRegistered = TRUE;

    /* GAP: registration with cng.sys as a primitive provider, and the CEA experiment probe
     * (cea.sys is linked but its interface is not in this header set). */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ChPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ChPassThrough;
    return STATUS_SUCCESS;
}