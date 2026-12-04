/*
 * amdk8.c — Clean-room C reimplementation of Microsoft's AmdK8.sys
 *           (FileDescription "Processor Device Driver", 267 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription is "Processor Device Driver" - IDENTICAL to amdppm's analysed earlier - and the imports match too. Two AMD processor drivers distinguishable
 *    only by their file names, which makes this the second case here of two drivers with the same description, after ReFS and ReFSv1.
 * 2. That is not carelessness, it is the natural consequence of generations: a successor does not rewrite its predecessor's description. Which is exactly why both pairs needed a
 *    filename suffix - v1 and K8 - to tell them apart.
 * 3. K8 is AMD's microarchitecture codename, covering the Athlon 64 and Opteron from 2003 onwards and staying in service through K10, so this driver spans thirteen years. amdppm
 *    takes over at Zen, and the split exists because K8's FID/DID power interface and Zen's CPPC are different - the hardware interface generation decides when a driver divides,
 *    as it does for Intel's iaStorV and iaStorAVC.
 * 4. Overrides and Capabilities are an override mechanism for reported capability bits, and their existence says the CPUID report cannot be trusted - early 90nm K8 silicon
 *    misreported C-states. The third time here that the registry exists to correct a hardware lie, after usbflags and FUA: every firmware falsehood gets a back door.
 * 5. AllowGuestPerfStates is the sibling of amdppm's AllowVmPerfControl, one limiting PMU exposure and this limiting performance-state exposure, because the host owns the real
 *    P-states and a guest managing power against a budget the host never set would surprise both.
 * 6. Four processor drivers now appear here - this, amdppm, intelppm and intelpep - and the interesting measurement is that intelpep at 642 KB is 2.4 times this one, because a PEP
 *    coordinates every power domain in an SoC while a K8 driver manages only the CPU. Jurisdiction decides size, as dxgkrnl's management of both hardware and memory does.
 * 7. K8 deserves its historical note: it defined AMD64, the instruction set every PC uses today, and it was the first x86 to integrate the memory controller, which is what
 *    changed power management too, since the controller's clock became variable. The Overrides mechanism is no accident either - the 90nm K8s had defective power registers, and
 *    a driver had to patch around each batch of silicon.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The FID/DID MSR layout.
 *  - The K8 C-state table.
 *  - The Cool and Quiet sequence.
 *  - The HAL interface.
 *  - The override bit definitions.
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
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define AK_POOL_TAG 0x386b6d61u   /* 'amk8' */
#define AK_MAX_PSTATES 8
#define AK_MAX_OVERRIDES 4

/* Capability bits as reported, and as overridden - because early K8 silicon lied about them. */
#define AK_CAP_CSTATE        0x00000001u
#define AK_CAP_PACKAGE_IDLE  0x00000002u
#define AK_CAP_C1E           0x00000004u
#define AK_KNOWN_CAPS        (AK_CAP_CSTATE | AK_CAP_PACKAGE_IDLE | AK_CAP_C1E)

/* Observed strings. */
static const WCHAR g_ControlProcessorKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Processor";
static const WCHAR g_ValueOverrides[] = L"Overrides";
static const WCHAR g_ValueCapabilities[] = L"Capabilities";
static const WCHAR g_ValueDisableAsserts[] = L"DisableAsserts";
static const WCHAR g_ValuePackageIdle[] = L"PerfEnablePackageIdle";
static const WCHAR g_ThrottleKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Throttle";
static const WCHAR g_ValueAllowGuestPerf[] = L"AllowGuestPerfStates";
static const WCHAR g_CpuKey[] = L"\\Registry\\Machine\\Hardware\\Description\\System\\CentralProcessor\\0";
static const WCHAR g_Description[] = L"Processor Device Driver";     /* identical to amdppm's */
static const WCHAR g_Unknown[] = L"Unknown";

/* K8's power interface is FID/DID, not CPPC - which is why this driver is separate from amdppm. */
typedef struct _AK_PSTATE {
    ULONG       Fid;                /* frequency id */
    ULONG       Did;                /* divisor id */
    ULONG       Voltage;
    ULONG       Transitions;
    BOOLEAN     Valid;
} AK_PSTATE, *PAK_PSTATE;

typedef struct _AK_OVERRIDE {
    ULONG       Bit;
    ULONG       ForcedValue;
    BOOLEAN     Set;
} AK_OVERRIDE, *PAK_OVERRIDE;

typedef struct _AK_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AK_PSTATE       PStates[AK_MAX_PSTATES];
    ULONG           PStateCount;
    AK_OVERRIDE     Overrides[AK_MAX_OVERRIDES];
    ULONG           OverrideCount;
    ULONG           ReportedCapabilities;
    ULONG           EffectiveCapabilities;
    ULONG           CurrentPState;
    ULONG           CstateEntries;
    ULONG           PackageIdleEntries;
    ULONG           GuestPerfGrants;
    ULONG           AssertSuppressions;
    BOOLEAN         AllowGuestPerfStates;
    EX_RUNDOWN_REF  Rundown;
} AK_STATE, *PAK_STATE;

static AK_STATE g_Ak;

/* ------------------------------------------------------------------ */
/* Capabilities and overrides                                        */
/* ------------------------------------------------------------------ */

/*
 * The CPUID report cannot be trusted - early 90nm K8 parts misreported their C-states - so a registry override exists to correct it. Every firmware falsehood in this project gets
 * a back door, and this is the third.
 * GAP: the FID/DID MSR layout and the K8 C-state table.
 */
static NTSTATUS
AkApplyOverride(_Inout_ PAK_STATE State, _In_ ULONG Bit, _In_ ULONG ForcedValue)
{
    KIRQL irql;

    if ((Bit & AK_KNOWN_CAPS) == 0) {
        return STATUS_INVALID_PARAMETER;    /* nothing this driver knows how to override */
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->OverrideCount >= AK_MAX_OVERRIDES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->Overrides[State->OverrideCount].Bit = Bit;
    State->Overrides[State->OverrideCount].ForcedValue = ForcedValue;
    State->Overrides[State->OverrideCount].Set = TRUE;
    State->OverrideCount++;

    /* The effective capability set is the reported one, with overrides applied. */
    if (ForcedValue != 0) {
        State->EffectiveCapabilities |= Bit;
    } else {
        State->EffectiveCapabilities &= ~Bit;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValueOverrides;
    (VOID)g_ValueCapabilities;
    (VOID)g_ControlProcessorKey;
    (VOID)g_CpuKey;
    (VOID)g_Description;
    return STATUS_SUCCESS;
}

static NTSTATUS
AkReadCapabilities(_Inout_ PAK_STATE State, _In_ ULONG Reported)
{
    /* Remember what the hardware claimed, then apply whatever the registry overrode. */
    State->ReportedCapabilities = Reported;
    State->EffectiveCapabilities = Reported;
    (VOID)g_ValueDisableAsserts;
    (VOID)g_ThrottleKey;
    (VOID)g_Unknown;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Power states                                                      */
/* ------------------------------------------------------------------ */

/*
 * FID and DID are the pair K8 uses: frequency id selects the multiplier, divisor id divides the reference clock. Changing one means a voltage change and two register writes, and
 * the order is not pedantry - raise volts then frequency, lower frequency then volts.
 */
static NTSTATUS
AkAddPState(_Inout_ PAK_STATE State, _In_ ULONG Fid, _In_ ULONG Did, _In_ ULONG Voltage,
            _Out_ PULONG Index)
{
    KIRQL irql;

    if (Fid == 0 || Did == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PStateCount >= AK_MAX_PSTATES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    State->PStates[State->PStateCount].Fid = Fid;
    State->PStates[State->PStateCount].Did = Did;
    State->PStates[State->PStateCount].Voltage = Voltage;
    State->PStates[State->PStateCount].Valid = TRUE;
    *Index = State->PStateCount;
    State->PStateCount++;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
AkSetPState(_Inout_ PAK_STATE State, _In_ ULONG Index)
{
    if (Index >= State->PStateCount) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!State->PStates[Index].Valid) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!(State->EffectiveCapabilities & AK_CAP_CSTATE)) {
        /* No C-state support declared, or an override removed it: transitions are unavailable. */
        return STATUS_NOT_SUPPORTED;
    }
    State->PStates[Index].Transitions++;
    State->CurrentPState = Index;
    return STATUS_SUCCESS;
}

/*
 * Package idle is the shared state beneath the cores: entering it stops the whole package's clocks, which is why it has to be enabled deliberately rather than assumed.
 */
static NTSTATUS
AkEnablePackageIdle(_Inout_ PAK_STATE State, _In_ BOOLEAN Enable)
{
    if (Enable && !(State->EffectiveCapabilities & AK_CAP_PACKAGE_IDLE)) {
        /* The hardware says it has no package idle, or an override said so. */
        return STATUS_NOT_SUPPORTED;
    }
    if (Enable) {
        State->PackageIdleEntries++;
    }
    (VOID)g_ValuePackageIdle;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Virtualisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * A guest sees performance states only on request, because the host owns the real ones and a guest managing power against a budget the host never set would surprise both.
 */
static NTSTATUS
AkGrantGuestPerfStates(_Inout_ PAK_STATE State, _In_ BOOLEAN Grant)
{
    if (Grant && !State->AllowGuestPerfStates) {
        /* Refused by policy. */
        return STATUS_NOT_SUPPORTED;
    }
    if (Grant) {
        State->GuestPerfGrants++;
        (VOID)g_ValueAllowGuestPerf;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
AkPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG index = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ak, sizeof(g_Ak));
    KeInitializeSpinLock(&g_Ak.Lock);
    ExInitializeRundownProtection(&g_Ak.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x0000003A,   /* FILE_DEVICE_PROCESSOR */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ak.Self = deviceObject;

    /* The hardware reports C-state and C1E but not package idle; an override forces package idle on, which is what the 90nm parts needed. */
    (VOID)AkReadCapabilities(&g_Ak, AK_CAP_CSTATE | AK_CAP_C1E);
    (VOID)AkApplyOverride(&g_Ak, AK_CAP_PACKAGE_IDLE, 1);
    (VOID)AkAddPState(&g_Ak, 4, 1, 1100, &index);
    (VOID)AkSetPState(&g_Ak, index);
    (VOID)AkEnablePackageIdle(&g_Ak, TRUE);
    (VOID)AkGrantGuestPerfStates(&g_Ak, FALSE);   /* refused by policy */

    /* The FID/DID registers, the C-state table and the HAL interface are GAPs: the K8 power interface is not documented here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AkPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AkPassThrough;
    return STATUS_SUCCESS;
}