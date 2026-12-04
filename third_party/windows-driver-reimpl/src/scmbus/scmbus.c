/*
 * scmbus.c — Clean-room C reimplementation of Microsoft's scmbus.sys
 *             ("Storage Class Memory Bus Driver", 267 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Storage Class Memory Bus Driver"; three DLLs - ntoskrnl, HAL and cng. Strings name FIVE root devices, three of them simulated, plus an NFIT validation
 *    switch.
 * 2. SCM is storage-class memory, the middle ground between memory and storage that pmem and nvdimm already cover in this project - but ScmCxlRoot is CXL, Compute Express Link,
 *    which is the newest technology here by a decade: memory attached over PCIe, and potentially pooled across machines. The storage timeline now runs FAT, NVDIMM, NVMe and CXL
 *    across forty years, and this is the latest.
 * 3. Three of the five roots are simulations - SimulatedScmRoot, SimulatedScmSpmRoot and RamdiskScmRoot - plus SimulatedNfit to fake the ACPI table. SCM hardware is rare, so a
 *    developer without a supported server could otherwise not test this code at all, and rather than ship a test-only build Microsoft made simulation a first-class product
 *    feature. That is testability taken further than anything else here: nvdimm injects failures, this injects ENTIRE HARDWARE.
 * 4. NfitValidateAllowUnalignedSPAs is the eighteenth bypass switch for a firmware defect. The NFIT specification requires system physical addresses to be page aligned and some
 *    firmware does not comply; since a misaligned span would corrupt page tables, the check must be strict by default and the switch exists for the hardware that gets it wrong.
 * 5. IgnoreLabels allows ignoring the on-media namespace labels if they are damaged or incompatible, falling back to a default layout - the SCM equivalent of a partition table.
 *    And PersistentMemory-MaxTotalSize exists because a CXL pool can be terabytes, and mapping all of it into the system address space would exhaust the page tables: address
 *    space is itself a scarce resource here.
 * 6. Seven storage layers now appear in this project, from file systems down through volumes, software RAID, partitions, transports and media to encryption - more than twenty
 *    drivers, and this one at the very bottom touching the medium. The most completely covered subsystem here, ahead of networking with six layers and Bluetooth with seven.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The CXL enumeration protocol.
 *  - Full NFIT parsing.
 *  - The label format.
 *  - SPA mapping.
 *  - How the simulated devices are implemented.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DEVICE_NOT_CONNECTED
#define STATUS_DEVICE_NOT_CONNECTED ((NTSTATUS)0xC000009FL)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define SC_POOL_TAG 0x73636d73u   /* 's mcs' */
#define SC_MAX_ROOTS 4
#define SC_MAX_REGIONS 8
#define SC_PAGE_ALIGN 4096

/* Observed strings: five root devices, three of them simulated. */
static const WCHAR g_RootReal[] = L"\\Device\\ScmRoot";
static const WCHAR g_RootCxl[] = L"\\Device\\ScmCxlRoot";
static const WCHAR g_RootSimulated[] = L"\\Device\\SimulatedScmRoot";
static const WCHAR g_RootSimulatedSpm[] = L"\\Device\\SimulatedScmSpmRoot";
static const WCHAR g_RootRamdisk[] = L"\\Device\\RamdiskScmRoot";
static const WCHAR g_ValueSimulatedNfit[] = L"SimulatedNfit";
static const WCHAR g_ValueCreateRamdisk[] = L"CreateSimulatedRamdiskRootDevice";
static const WCHAR g_ValueRamdiskSize[] = L"RamdiskSizeInBytes";
static const WCHAR g_ValueAllowUnaligned[] = L"NfitValidateAllowUnalignedSPAs";
static const WCHAR g_ValueMaxTotalSize[] = L"PersistentMemory-MaxTotalSize";
static const WCHAR g_ValueIgnoreLabels[] = L"IgnoreLabels";
static const WCHAR g_DriverName[] = L"ScmBus";

/* What a root is backed by, which decides whether it can be tested on a normal machine. */
typedef enum _SC_BACKING {
    ScBackingReal = 0,              /* actual SCM hardware: rare */
    ScBackingCxl,                   /* memory over PCIe: the newest option */
    ScBackingSimulated,             /* faked root, for development */
    ScBackingSimulatedSpm,
    ScBackingRamdisk                /* a RAM disk pretending to be SCM */
} SC_BACKING;

typedef struct _SC_ROOT {
    ULONG       RootId;
    SC_BACKING  Backing;
    ULONG64     TotalBytes;
    ULONG       RegionCount;
    BOOLEAN     Online;
} SC_ROOT, *PSC_ROOT;

typedef struct _SC_REGION {
    ULONG       RegionId;
    ULONG       RootId;
    ULONG64     SpaBase;            /* system physical address */
    ULONG64     Length;
    ULONG       Namespaces;
    BOOLEAN     Aligned;
    BOOLEAN     LabelsValid;
} SC_REGION, *PSC_REGION;

typedef struct _SC_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    SC_ROOT         Roots[SC_MAX_ROOTS];
    ULONG           RootCount;
    SC_REGION       Regions[SC_MAX_REGIONS];
    ULONG           RegionCount;
    ULONG64         MaxTotalSize;
    ULONG64         MappedBytes;
    ULONG           UnalignedAccepted;
    ULONG           SizeCapRefusals;
    ULONG           LabelBypasses;
    ULONG           SimulatedRoots;
    BOOLEAN         AllowUnaligned;
    BOOLEAN         IgnoreLabels;
    EX_RUNDOWN_REF  Rundown;
} SC_STATE, *PSC_STATE;

static SC_STATE g_Sc;

/* ------------------------------------------------------------------ */
/* Roots                                                             */
/* ------------------------------------------------------------------ */

/*
 * A root is the top of one SCM medium, and three of the five kinds are simulated - because without hardware there would be nothing to test against. Simulation as a product
 * feature rather than a test build.
 * GAP: the CXL enumeration and the simulated root implementation.
 */
static NTSTATUS
ScAddRoot(_Inout_ PSC_STATE State, _In_ SC_BACKING Backing, _In_ ULONG64 TotalBytes,
          _Out_ PULONG RootId)
{
    KIRQL irql;
    PSC_ROOT root;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RootCount >= SC_MAX_ROOTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    root = &State->Roots[State->RootCount++];
    RtlZeroMemory(root, sizeof(*root));
    root->RootId = State->RootCount;
    root->Backing = Backing;
    root->TotalBytes = TotalBytes;
    root->Online = TRUE;
    if (Backing >= ScBackingSimulated) {
        State->SimulatedRoots++;
    }
    *RootId = root->RootId;

    switch (Backing) {
    case ScBackingReal:
        (VOID)g_RootReal;
        break;
    case ScBackingCxl:
        (VOID)g_RootCxl;
        break;
    case ScBackingSimulated:
        (VOID)g_RootSimulated;
        break;
    case ScBackingSimulatedSpm:
        (VOID)g_RootSimulatedSpm;
        break;
    case ScBackingRamdisk:
        (VOID)g_RootRamdisk;
        break;
    default:
        break;
    }
    (VOID)g_ValueSimulatedNfit;
    (VOID)g_ValueCreateRamdisk;
    (VOID)g_ValueRamdiskSize;
    (VOID)g_DriverName;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* NFIT regions                                                      */
/* ------------------------------------------------------------------ */

/*
 * The NFIT requires page-aligned system physical addresses and some firmware does not comply. A misaligned span would corrupt page tables, so strictness is right by default and
 * the switch admits the hardware that gets it wrong.
 */
static NTSTATUS
ScAddRegion(_Inout_ PSC_STATE State, _In_ ULONG RootId, _In_ ULONG64 SpaBase, _In_ ULONG64 Length,
            _In_ BOOLEAN LabelsValid, _Out_ PULONG RegionId)
{
    KIRQL irql;
    PSC_REGION region;
    BOOLEAN aligned;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    aligned = ((SpaBase % SC_PAGE_ALIGN) == 0) ? TRUE : FALSE;
    if (!aligned && !State->AllowUnaligned) {
        /* Refuse: a misaligned span will corrupt the page tables. */
        return STATUS_DEVICE_NOT_CONNECTED;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->RegionCount >= SC_MAX_REGIONS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* Address space is scarce too: a CXL pool can be terabytes. */
    if (State->MappedBytes + Length > State->MaxTotalSize) {
        State->SizeCapRefusals++;
        KeReleaseSpinLock(&State->Lock, irql);
        (VOID)g_ValueMaxTotalSize;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    region = &State->Regions[State->RegionCount++];
    RtlZeroMemory(region, sizeof(*region));
    region->RegionId = State->RegionCount;
    region->RootId = RootId;
    region->SpaBase = SpaBase;
    region->Length = Length;
    region->Aligned = aligned;
    region->LabelsValid = LabelsValid;
    if (!aligned) {
        State->UnalignedAccepted++;
        (VOID)g_ValueAllowUnaligned;
    }
    State->MappedBytes += Length;
    *RegionId = region->RegionId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Labels                                                            */
/* ------------------------------------------------------------------ */

/*
 * Labels record the namespace layout on the medium - SCM's partition table. If they are damaged or incompatible the layout can be defaulted rather than the device being declared
 * unusable.
 */
static NTSTATUS
ScReadLabels(_Inout_ PSC_STATE State, _In_ ULONG RegionId, _In_ BOOLEAN LabelsIntact,
             _Out_ PULONG NamespaceCount)
{
    ULONG i;

    for (i = 0; i < State->RegionCount; i++) {
        PSC_REGION region = &State->Regions[i];

        if (region->RegionId != RegionId) {
            continue;
        }
        if (LabelsIntact) {
            *NamespaceCount = region->Namespaces;
            return STATUS_SUCCESS;
        }
        if (State->IgnoreLabels) {
            /* Damaged labels, but the config says to carry on with a default layout. */
            State->LabelBypasses++;
            (VOID)g_ValueIgnoreLabels;
            *NamespaceCount = 1;
            return STATUS_SUCCESS;
        }
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
ScConfigure(_Inout_ PSC_STATE State, _In_ BOOLEAN AllowUnaligned, _In_ BOOLEAN IgnoreLabels,
            _In_ ULONG64 MaxTotalSize)
{
    State->AllowUnaligned = AllowUnaligned;
    State->IgnoreLabels = IgnoreLabels;
    State->MaxTotalSize = MaxTotalSize;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
ScPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG cxlRoot = 0;
    ULONG simRoot = 0;
    ULONG ramRoot = 0;
    ULONG regionId = 0;
    ULONG namespaces = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Sc, sizeof(g_Sc));
    KeInitializeSpinLock(&g_Sc.Lock);
    ExInitializeRundownProtection(&g_Sc.Rundown);
    ScConfigure(&g_Sc, FALSE, FALSE, 1ULL * 1024 * 1024 * 1024 * 1024);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Sc.Self = deviceObject;

    /* A CXL root, a simulated root and a ramdisk root - the three ways this driver is exercised without SCM hardware. */
    (VOID)ScAddRoot(&g_Sc, ScBackingCxl, 256ULL * 1024 * 1024 * 1024, &cxlRoot);
    (VOID)ScAddRoot(&g_Sc, ScBackingSimulated, 64ULL * 1024 * 1024 * 1024, &simRoot);
    (VOID)ScAddRoot(&g_Sc, ScBackingRamdisk, 1024ULL * 1024 * 1024, &ramRoot);
    (VOID)ScAddRegion(&g_Sc, cxlRoot, 0x10000000ULL, 1024ULL * 1024 * 1024, TRUE, &regionId);
    (VOID)ScAddRegion(&g_Sc, simRoot, 0x10000100ULL, 1024 * 1024, TRUE, &regionId);   /* unaligned, refused */
    (VOID)ScReadLabels(&g_Sc, regionId, FALSE, &namespaces);                          /* labels damaged, no bypass yet */

    /* The CXL enumeration, the NFIT parser and the simulated root implementations are GAPs: the SCM headers are not in this header set, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = ScPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = ScPassThrough;
    return STATUS_SUCCESS;
}