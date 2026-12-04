/*
 * intelppm.c — Clean-room C reimplementation of Microsoft's intelppm.sys
 *               ("Processor Device Driver" 10.0.26100.9818)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Processor Device Driver"; service group Extended
 *    Base, demand start. Five DLLs, 118 imports: ntoskrnl (107), WppRecorder (4),
 *    HAL (2), WDFLDR (5). The WDFLDR imports are the KMDF dynamic-loader pattern
 *    (WdfVersionBind + WdfLdrQueryInterface), so this is a KMDF driver. .text is
 *    64503 bytes.
 * 2. What it is: the Intel platform's processor power management (PPM) driver. It
 *    reads and writes P-states and reports them through PoFx. (amdppm is the AMD
 *    counterpart.) It does NOT import __readmsr/__writemsr - those come through
 *    the HAL dispatch tables.
 * 3. Mechanism:
 *      the affinity ALGEBRA - the most complete set in this project:
 *          KeAddProcessorAffinityEx, KeOrAffinityEx2, KeAndAffinityEx2,
 *          KeCopyAffinityEx2, KeCountSetBitsAffinityEx, KeIsEmptyAffinityEx,
 *          KeIsEqualAffinityEx, KeCheckProcessorAffinityEx,
 *          KeRemoveProcessorAffinityEx. Once a machine has more than 64 logical
 *          processors, "which CPUs need to change frequency" can only be answered
 *          with group-aware set arithmetic.
 *      HVL (hypervisor) performance-state counters - HvlReadPerformanceStateCounters,
 *          HvlUpdatePerformanceStateCountersForLp, HvlGetLpIndexFromApicId. Inside
 *          a Hyper-V guest the MSRs are virtual, so P-state accounting has to come
 *          from the hypervisor.
 *      PoFx with PoFxProcessorNotification - the processor-specific notification.
 *      energy model - PoEnergyEstimationEnabled and EmClientQueryRuleState.
 * 4. Strings show the organisation: an instance is named
 *    "%s_Package%d_Core%d_%s" - package and core are the two levels, which is how
 *    CPU power is structured. EfficiencyClass with PowerCurve means chips that
 *    differ in quality get their own frequency/power curve; PowerEnvelope and
 *    FrequencyPercent are the limits and the unit; ENERGY_UNIT is the ACPI unit.
 * 5. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The MSR encoding of the P-state table.
 *  - The power-curve interpolation.
 *  - How the efficiency class is determined (fuse? model?).
 *  - The power-envelope constraint solver.
 *  - Converting HVL counters to a frequency.
 *  - The mapping between KMDF objects and PoFx components.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define IP_POOL_TAG 0x70697069u   /* 'ipip' */
#define IP_MAX_PACKAGES 8
#define IP_MAX_CORES 64
#define IP_MAX_CURVE_POINTS 16

/* Observed strings. */
static const WCHAR g_CpuInfoKey[] =
    L"\\Registry\\Machine\\Hardware\\Description\\System\\CentralProcessor\\0";
static const WCHAR g_InstanceFormat[] = L"%s_Package%d_Core%d_%s";
static const WCHAR g_EnergyUnit[] = L"ENERGY_UNIT";
static const WCHAR g_ValuePowerEnvelope[] = L"PowerEnvelope";
static const WCHAR g_ValueFrequencyPercent[] = L"FrequencyPercent";
static const WCHAR g_ValuePointCount[] = L"PointCount";
static const WCHAR g_CurveFormat[] = L"%s\\EfficiencyClass\\%d\\PowerCurve";
static const WCHAR g_EnergyKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Power\\EnergyEstimation\\CPU";

/*
 * A processor affinity set. The kernel's EX_AFFINITY uses a bitmap whose size
 * depends on the group; this fixed-size form matches the 64-bit-per-group case,
 * and the group-aware API is what the original calls.
 */
typedef struct _IP_AFFINITY {
    ULONGLONG Mask;
    USHORT    Group;
} IP_AFFINITY, *PIP_AFFINITY;

/* One point on the frequency/power curve. */
typedef struct _IP_CURVE_POINT {
    ULONG FrequencyPercent;         /* of maximum */
    ULONG PowerMilliwatts;
} IP_CURVE_POINT, *PIP_CURVE_POINT;

typedef struct _IP_PACKAGE {
    ULONG           PackageId;
    ULONG           CoreCount;
    ULONG           EfficiencyClass;
    IP_CURVE_POINT  Curve[IP_MAX_CURVE_POINTS];
    ULONG           PointCount;
    ULONG           PowerEnvelope;      /* package power ceiling */
    PVOID           PoHandle;           /* PoFxRegisterDevice */
    ULONG           CurrentFrequencyPercent;
} IP_PACKAGE, *PIP_PACKAGE;

typedef struct _IP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IP_PACKAGE      Packages[IP_MAX_PACKAGES];
    ULONG           PackageCount;
    ULONG           EnergyUnit;         /* ACPI ENERGY_UNIT */
    IP_AFFINITY     ManagedCpus;        /* which CPUs this driver drives */
    BOOLEAN         EnergyEstimationEnabled;
    EX_RUNDOWN_REF  Rundown;
} IP_STATE, *PIP_STATE;

static IP_STATE g_Ip;

/* ------------------------------------------------------------------ */
/* Affinity algebra                                                  */
/* ------------------------------------------------------------------ */

/*
 * "Which CPUs does this change affect" is set arithmetic over affinity masks.
 * The kernel exposes a whole family for it; these four operations are the ones
 * the decision path actually needs.
 * GAP: the group-boundary behaviour when a set spans two groups.
 */
static VOID
IpAffinityOr(_Inout_ PIP_AFFINITY Target, _In_ const IP_AFFINITY *Source)
{
    if (Target->Group == Source->Group) {
        Target->Mask |= Source->Mask;
    }
}

static VOID
IpAffinityAnd(_Inout_ PIP_AFFINITY Target, _In_ const IP_AFFINITY *Source)
{
    if (Target->Group == Source->Group) {
        Target->Mask &= Source->Mask;
    } else {
        Target->Mask = 0;           /* different group: empty intersection */
    }
}

static ULONG
IpAffinityCount(_In_ const IP_AFFINITY *Set)
{
    ULONGLONG mask = Set->Mask;
    ULONG count = 0;

    while (mask != 0) {
        count += (ULONG)(mask & 1);
        mask >>= 1;
    }
    return count;
}

static BOOLEAN
IpAffinityIsEmpty(_In_ const IP_AFFINITY *Set)
{
    return (Set->Mask == 0) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* Power curve                                                       */
/* ------------------------------------------------------------------ */

/*
 * A package's curve is a list of (frequency percent, power) points taken from the
 * registry under its efficiency class. Interpolation between points is a gap; what
 * is reproduced is the lookup and the envelope check.
 * GAP: the interpolation and how the efficiency class is chosen.
 */
static ULONG
IpPowerAtFrequency(_In_ PIP_PACKAGE Package, _In_ ULONG FrequencyPercent)
{
    ULONG i;
    ULONG best = 0;

    for (i = 0; i < Package->PointCount; i++) {
        if (Package->Curve[i].FrequencyPercent <= FrequencyPercent) {
            best = Package->Curve[i].PowerMilliwatts;
        }
    }
    return best;
}

static BOOLEAN
IpWithinEnvelope(_In_ PIP_PACKAGE Package, _In_ ULONG FrequencyPercent)
{
    ULONG power = IpPowerAtFrequency(Package, FrequencyPercent);

    if (Package->PowerEnvelope == 0) {
        return TRUE;                /* no envelope configured */
    }
    return (power <= Package->PowerEnvelope) ? TRUE : FALSE;
}

/* ------------------------------------------------------------------ */
/* P-state request                                                   */
/* ------------------------------------------------------------------ */

/*
 * Changing a package's frequency affects only the managed set. Note the envelope
 * check: the requested frequency is refused rather than clamped, because silently
 * clamping hides a thermal problem.
 * GAP: the MSR encoding and the actually-negotiated state.
 */
static NTSTATUS
IpSetFrequency(_Inout_ PIP_PACKAGE Package, _In_ ULONG FrequencyPercent)
{
    if (FrequencyPercent > 100) {
        return STATUS_UNSUCCESSFUL;
    }
    if (!IpWithinEnvelope(Package, FrequencyPercent)) {
        return STATUS_UNSUCCESSFUL;
    }
    Package->CurrentFrequencyPercent = FrequencyPercent;
    (VOID)g_ValueFrequencyPercent;
    (VOID)g_ValuePowerEnvelope;
    (VOID)g_ValuePointCount;
    (VOID)g_EnergyUnit;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Package discovery                                                 */
/* ------------------------------------------------------------------ */

/*
 * Packages are found from the processor topology, then each is named
 * "%s_Package%d_Core%d_%s" - package and core being the two levels CPU power is
 * organised on.
 */
static NTSTATUS
IpAddPackage(_Inout_ PIP_STATE State, _In_ ULONG PackageId, _In_ ULONG CoreCount)
{
    KIRQL irql;
    PIP_PACKAGE package;
    ULONG i;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PackageCount >= IP_MAX_PACKAGES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    package = &State->Packages[State->PackageCount++];
    RtlZeroMemory(package, sizeof(*package));
    package->PackageId = PackageId;
    package->CoreCount = CoreCount;

    /* A flat default curve: linear from 40% at idle to 100% at full. */
    package->PointCount = 4;
    for (i = 0; i < package->PointCount; i++) {
        package->Curve[i].FrequencyPercent = 40 + i * 20;
        package->Curve[i].PowerMilliwatts = (40 + i * 20) * 100;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_InstanceFormat;
    (VOID)g_CurveFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
IpDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* GAP: the PROCESSORWMI IOCTL surface. */
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS NTAPI
IpPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ip, sizeof(g_Ip));
    KeInitializeSpinLock(&g_Ip.Lock);
    ExInitializeRundownProtection(&g_Ip.Rundown);
    g_Ip.EnergyUnit = 1;
    g_Ip.ManagedCpus.Group = 0;
    g_Ip.ManagedCpus.Mask = 0;
    g_Ip.EnergyEstimationEnabled = FALSE;

    status = IoCreateDevice(DriverObject, 0, NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ip.Self = deviceObject;

    (VOID)IpAddPackage(&g_Ip, 0, 8);

    {
        IP_AFFINITY all;
        PIP_PACKAGE first = &g_Ip.Packages[0];

        all.Group = 0;
        all.Mask = 0xFF;                /* eight cores in this fake package */
        IpAffinityOr(&g_Ip.ManagedCpus, &all);
        if (!IpAffinityIsEmpty(&g_Ip.ManagedCpus)) {
            (VOID)IpSetFrequency(first, 60);
        }
        (VOID)IpAffinityCount(&g_Ip.ManagedCpus);
    }

    {
        IP_AFFINITY intersection;

        intersection.Group = 0;
        intersection.Mask = 0x0F;
        IpAffinityAnd(&g_Ip.ManagedCpus, &intersection);
    }

    (VOID)g_CpuInfoKey;
    (VOID)g_EnergyKey;
    /* PoFxRegisterDevice / PoFxProcessorNotification,
     * HvlReadPerformanceStateCounters / HvlUpdatePerformanceStateCountersForLp and
     * EmClientQueryRuleState are imported by the original but not declared in this
     * header set, so they are recorded rather than stubbed with invented
     * signatures. The envelope and affinity logic above is the part that can be
     * verified. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IpPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = IpDeviceControl;
    return STATUS_SUCCESS;
}