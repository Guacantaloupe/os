/*
 * amdppm.c — Clean-room C reimplementation of Microsoft's amdppm.sys
 *             (FileDescription "Processor Device Driver", 279 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: the FileDescription says only "Processor Device Driver" and never mentions AMD - the file name does. Four DLLs: ntoskrnl, HAL, WppRecorder and WDFLDR. The strings are
 *    about performance states, PMU exposure in virtual machines and PEP delegation.
 * 2. This is intelppm's AMD counterpart, and the generic description is itself informative: it was almost certainly derived from the Intel driver's frame with the description left
 *    generic. With metadata unhelpful, the evidence has to come from the file name, the string table and the imports - exactly the multi-source cross-check that MsSecFlt's
 *    "ProductName" defect taught.
 * 3. AllowVmPerfControl is PMU exposure in a virtual machine. Performance counters are the host's resource and can reveal host activity, so they are withheld from a guest by default;
 *    an explicit switch exists because profiling tools inside a guest need them. Hardware features exposed to a VM only on request, like SR-IOV in vpcivsp and nested
 *    virtualisation in l1vhlwf - exposure widens the attack surface, so the default is closed.
 * 4. AllowPepPerfStates decides who owns P-states: this driver writing MSRs directly, or the PEP doing it through the power management controller. Older mechanism and new
 *    coexisting behind a switch, the same pattern as EhStorClass enabling native OPAL alongside 1667 and mrxsmb20 negotiating dialects.
 * 5. CentralProcessor\0 and Capabilities matter because the P-state interface differs by CPU generation: K8 and K10 use the FID/DID MSRs while Zen uses CPPC. So the driver reads
 *    the CPU's capabilities and picks an interface - choosing an implementation from what the hardware reports, as storahci does from the DET field.
 * 6. Four generations of frequency control are all represented here: the OS writing MSRs directly, hardware autonomous speed control, HWP and CPPC where hardware drives and the OS
 *    hints, and PEP coordinating power domains across the SoC. One driver spanning four generations is why it is 279 KB, and it is the same reason serial.sys spans from the 16550
 *    to modern UARTs - compatibility is where the code goes.
 * 7. CPU power is one of only two places in this project where two vendors implement the same interface separately, the other being ATA with iastor and amdsata. Two pairs, and in
 *    both the AMD side came second, following the interface Microsoft defined.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The CPPC MSR interface.
 *  - Switching between four P-state generations.
 *  - The pdc and PEP interfaces.
 *  - PMU virtualisation.
 *  - The Capabilities bit definitions.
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

#define AP_POOL_TAG 0x70706d61u   /* 'ampp' */
#define AP_MAX_PSTATES 8

/* Observed strings. */
static const WCHAR g_CpuDescriptionKey[] = L"\\Registry\\Machine\\Hardware\\Description\\System\\CentralProcessor\\0";
static const WCHAR g_ValueAllowVmPerf[] = L"AllowVmPerfControl";
static const WCHAR g_ValueAllowPepPerf[] = L"AllowPepPerfStates";
static const WCHAR g_ProcessorControlKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Processor";
static const WCHAR g_ValueCapabilities[] = L"Capabilities";
static const WCHAR g_ValueDisableAsserts[] = L"DisableAsserts";
static const WCHAR g_ThrottleKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Session Manager\\Throttle";

/* Four generations of frequency control, all still supported. */
typedef enum _AP_GENERATION {
    ApGenMsrLegacy = 0,             /* the OS writes FID/DID directly */
    ApGenAutonomous,                /* hardware throttles itself */
    ApGenCppc,                      /* hardware drives, the OS hints: Zen */
    ApGenPep                        /* the SoC's power domains are coordinated */
} AP_GENERATION;

typedef struct _AP_CPU {
    ULONG           CpuIndex;
    AP_GENERATION   Generation;
    ULONG           PStateCount;
    ULONG           CurrentPState;
    ULONG           Transitions;
    BOOLEAN         CapabilitiesKnown;
    BOOLEAN         PepDelegated;
} AP_CPU, *PAP_CPU;

typedef struct _AP_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AP_CPU          Cpus[AP_MAX_PSTATES];
    ULONG           CpuCount;
    ULONG           GenerationSwitches;
    ULONG           PmvVirtualizations;   /* PMU exposure decisions */
    ULONG           UnsupportedRequests;
    ULONG           AssertSuppressions;
    BOOLEAN         AllowVmPerf;
    BOOLEAN         AllowPepPerfStates;
    EX_RUNDOWN_REF  Rundown;
} AP_STATE, *PAP_STATE;

static AP_STATE g_Ap;

/* ------------------------------------------------------------------ */
/* Capabilities                                                      */
/* ------------------------------------------------------------------ */

/*
 * Which P-state interface to use is decided by what the CPU reports: K8 and K10 use FID/DID MSRs, Zen uses CPPC, and if a PEP is present the whole thing may be delegated to it.
 * GAP: reading the capability bits and the MSR definitions.
 */
static NTSTATUS
ApDetectGeneration(_Inout_ PAP_STATE State, _In_ ULONG CpuIndex, _In_ BOOLEAN SupportsCppc,
                   _In_ BOOLEAN PepPresent, _Out_ AP_GENERATION* Generation)
{
    ULONG i;

    for (i = 0; i < State->CpuCount; i++) {
        PAP_CPU cpu = &State->Cpus[i];

        if (cpu->CpuIndex != CpuIndex) {
            continue;
        }
        if (SupportsCppc && PepPresent && State->AllowPepPerfStates) {
            /* Newest path: the SoC coordinates, the driver only observes. */
            cpu->Generation = ApGenPep;
            cpu->PepDelegated = TRUE;
        } else if (SupportsCppc) {
            /* Hardware drives the frequency and the OS hints. */
            cpu->Generation = ApGenCppc;
        } else {
            /* Legacy: this driver writes the MSRs itself. */
            cpu->Generation = ApGenMsrLegacy;
        }
        cpu->CapabilitiesKnown = TRUE;
        State->GenerationSwitches++;
        *Generation = cpu->Generation;
        (VOID)g_CpuDescriptionKey;
        (VOID)g_ValueCapabilities;
        (VOID)g_ProcessorControlKey;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
ApAddCpu(_Inout_ PAP_STATE State, _In_ ULONG PStateCount, _Out_ PULONG CpuIndex)
{
    KIRQL irql;
    PAP_CPU cpu;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->CpuCount >= AP_MAX_PSTATES || PStateCount == 0 || PStateCount > AP_MAX_PSTATES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    cpu = &State->Cpus[State->CpuCount++];
    RtlZeroMemory(cpu, sizeof(*cpu));
    cpu->CpuIndex = State->CpuCount - 1;
    cpu->PStateCount = PStateCount;
    *CpuIndex = cpu->CpuIndex;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Performance states                                                */
/* ------------------------------------------------------------------ */

/*
 * A transition is tiny from outside - set a P-state - but it takes a different path per generation: an MSR write, a hint to autonomous hardware, a CPPC request or a message to
 * the PEP.
 */
static NTSTATUS
ApSetPState(_Inout_ PAP_STATE State, _In_ ULONG CpuIndex, _In_ ULONG PState)
{
    ULONG i;

    for (i = 0; i < State->CpuCount; i++) {
        PAP_CPU cpu = &State->Cpus[i];

        if (cpu->CpuIndex != CpuIndex) {
            continue;
        }
        if (!cpu->CapabilitiesKnown) {
            return STATUS_UNSUCCESSFUL;     /* nothing known about this processor */
        }
        if (PState >= cpu->PStateCount) {
            State->UnsupportedRequests++;
            return STATUS_INVALID_PARAMETER;
        }
        if (cpu->PepDelegated) {
            /* The PEP decides; the driver only asks. */
            cpu->Transitions++;
            return STATUS_SUCCESS;
        }
        switch (cpu->Generation) {
        case ApGenMsrLegacy:
            /* GAP: the FID/DID MSR write. */
            break;
        case ApGenCppc:
            /* GAP: the CPPC request register. */
            break;
        case ApGenAutonomous:
            /* Hardware is in charge: a hint is all that can be given. */
            break;
        default:
            return STATUS_NOT_SUPPORTED;
        }
        cpu->CurrentPState = PState;
        cpu->Transitions++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Virtualisation                                                    */
/* ------------------------------------------------------------------ */

/*
 * Performance counters belong to the host and can reveal its activity, so a guest does not see them unless someone says so. Exposure only on request, because widening it widens
 * the attack surface.
 */
static NTSTATUS
ApSetPmuExposure(_Inout_ PAP_STATE State, _In_ BOOLEAN Expose)
{
    if (Expose && !State->AllowVmPerf) {
        /* Refused: the policy does not permit exposing counters to a guest. */
        State->UnsupportedRequests++;
        (VOID)g_ValueAllowVmPerf;
        return STATUS_NOT_SUPPORTED;
    }
    State->PmvVirtualizations++;
    return STATUS_SUCCESS;
}

static VOID
ApLoadOptions(_Inout_ PAP_STATE State, _In_ BOOLEAN AllowVmPerf, _In_ BOOLEAN AllowPepPerf,
              _In_ BOOLEAN DisableAsserts)
{
    State->AllowVmPerf = AllowVmPerf;
    State->AllowPepPerfStates = AllowPepPerf;
    if (DisableAsserts) {
        State->AssertSuppressions++;
        (VOID)g_ValueDisableAsserts;
    }
    (VOID)g_ValueAllowPepPerf;
    (VOID)g_ThrottleKey;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
ApPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG cpuIndex = 0;
    AP_GENERATION generation = ApGenMsrLegacy;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ap, sizeof(g_Ap));
    KeInitializeSpinLock(&g_Ap.Lock);
    ExInitializeRundownProtection(&g_Ap.Rundown);
    ApLoadOptions(&g_Ap, FALSE, TRUE, FALSE);

    status = IoCreateDevice(DriverObject, 0, NULL, 0x0000003A,   /* FILE_DEVICE_PROCESSOR, absent from the MinGW headers */
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ap.Self = deviceObject;

    /* One processor with CPPC and a PEP present: delegated. A P-state request, a PMU exposure refused by policy. */
    (VOID)ApAddCpu(&g_Ap, 4, &cpuIndex);
    (VOID)ApDetectGeneration(&g_Ap, cpuIndex, TRUE, TRUE, &generation);
    (VOID)ApSetPState(&g_Ap, cpuIndex, 1);
    (VOID)ApSetPmuExposure(&g_Ap, TRUE);    /* refused: AllowVmPerfControl is off */

    /* The CPPC registers, the MSR definitions and the PEP interface are GAPs: the AMD P-state interface is not documented here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ApPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ApPassThrough;
    return STATUS_SUCCESS;
}