/*
 * vsmraid.c — Clean-room C reimplementation of VIA's vsmraid.sys
 *              ("VIA RAID DRIVER FOR AMD-X86-64", 164 KB, 7.0.9600,6352)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "VIA RAID DRIVER FOR AMD-X86-64"; vendor VIA Technologies Inc.,Ltd; version "7.0.9600,6352" - with a COMMA,
 *    which is not the four-dot format Windows expects; copyright 1992-2007. Only storport and ntoskrnl are imported, and the string table
 *    holds nothing but MOFDATA, twice.
 * 2. 1992 to 2007 makes this the oldest code line in the project, older than lsi_sas's NT 4 vintage. Yet the version's 9600 is Windows 8, so
 *    the driver was recompiled in that era on top of sixteen-year-old code.
 * 3. MOFDATA is the only clue and it is a good one: MOF is Managed Object Format, the binary form in which WMI class descriptions are embedded.
 *    So this driver exposes its RAID information through WMI with the class data compiled in, and the twice-repeated string is most likely two
 *    classes - controller and logical drive. That gives a TENTH cause for an almost-empty string table: the metadata is binary MOF rather than
 *    text.
 * 4. The comma in the version is the fifth defect of this kind here and the first that is a FORMAT error rather than a misspelling. Its
 *    consequence is real - a version comparison tool expecting four dot-separated numbers may fail to parse it - and it illustrates that the
 *    version resource is filled in by each vendor, so format errors are inevitable and the loader has to tolerate them.
 * 5. VIA's trajectory parallels NVIDIA's but earlier: VIA left the chipset business around 2007-2010, NVIDIA around 2010-2011, while AMD and
 *    Intel remain. The chipset vendor as a category is disappearing because CPU makers folded the chipset into the SoC, which leaves these
 *    RAID drivers as living fossils - barely running on new systems and gaining no features.
 * 6. VIA's RAID supports only 0, 1, 0+1 and JBOD, with no RAID 5 or 6, because parity needs a XOR engine and a low-cost southbridge has none;
 *    computing parity in software would be too slow, so the feature is simply absent. Hardware capability deciding software features - the
 *    exact opposite of SmartSAMD, where PQI supports every level. One label, "RAID driver", covering very different capability.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The VIA register interface.
 *  - RAID metadata format.
 *  - The WMI class definitions.
 *  - Hot spare and rebuild.
 *  - The storport interface.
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

#define VS_POOL_TAG 0x726d7376u   /* 'vsmr' */
#define VS_MAX_ARRAYS 4

/* Observed strings: only the version resource and this, so metadata is binary MOF. */
static const WCHAR g_MofData[] = L"MOFDATA";
static const WCHAR g_ProductName[] = L"VIA RAID driver";
static const WCHAR g_FileDescription[] = L"VIA RAID DRIVER FOR AMD-X86-64";
static const WCHAR g_VendorName[] = L"VIA Technologies Inc.,Ltd";
static const WCHAR g_Copyright[] = L"Copyright (C) VIA Technologies 1992-2007";
static const WCHAR g_VersionString[] = L"7.0.9600,6352";       /* sic: a comma, not the four-dot form */

/* Only what a low-cost southbridge can do - no parity engine, so no RAID 5 or 6. */
typedef enum _VS_RAID {
    VsJbod = 0,
    VsRaid0,
    VsRaid1,
    VsRaid01
} VS_RAID;

typedef struct _VS_ARRAY {
    ULONG       ArrayId;
    VS_RAID     Level;
    ULONG       MemberCount;
    ULONG64     CapacityBytes;
    ULONG       Rebuilds;
    BOOLEAN     Degraded;
    BOOLEAN     ReportedToWmi;
} VS_ARRAY, *PVS_ARRAY;

typedef struct _VS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VS_ARRAY        Arrays[VS_MAX_ARRAYS];
    ULONG           ArrayCount;
    ULONG           MofClasses;         /* two WMI classes, hence MOFDATA twice */
    ULONG           UnsupportedLevelRefusals;
    ULONG           WmiQueries;
    BOOLEAN         WmiRegistered;
    EX_RUNDOWN_REF  Rundown;
} VS_STATE, *PVS_STATE;

static VS_STATE g_Vs;

/* ------------------------------------------------------------------ */
/* Arrays                                                            */
/* ------------------------------------------------------------------ */

/*
 * RAID 5 and 6 are refused rather than emulated in software: a southbridge with no XOR engine would make parity calculation slower than the disk
 * it protects. The limitation is honest, and it is a hardware one.
 * GAP: reading the VIA metadata on the member disks.
 */
static NTSTATUS
VsCreateArray(_Inout_ PVS_STATE State, _In_ VS_RAID Level, _In_ ULONG MemberCount,
              _In_ ULONG64 CapacityBytes, _Out_ PULONG ArrayId)
{
    KIRQL irql;
    PVS_ARRAY array;

    if (Level > VsRaid01) {
        /* Anything with parity is out of reach for this hardware. */
        State->UnsupportedLevelRefusals++;
        return STATUS_INVALID_PARAMETER;
    }
    if (MemberCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Stripe and mirror need at least two members. */
    if ((Level == VsRaid0 || Level == VsRaid1 || Level == VsRaid01) && MemberCount < 2) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ArrayCount >= VS_MAX_ARRAYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    array = &State->Arrays[State->ArrayCount++];
    RtlZeroMemory(array, sizeof(*array));
    array->ArrayId = State->ArrayCount;
    array->Level = Level;
    array->MemberCount = MemberCount;
    array->CapacityBytes = CapacityBytes;
    KeReleaseSpinLock(&State->Lock, irql);

    *ArrayId = array->ArrayId;
    return STATUS_SUCCESS;
}

static NTSTATUS
VsRebuild(_Inout_ PVS_STATE State, _In_ ULONG ArrayId)
{
    ULONG i;

    for (i = 0; i < State->ArrayCount; i++) {
        PVS_ARRAY array = &State->Arrays[i];

        if (array->ArrayId != ArrayId) {
            continue;
        }
        if (array->Level == VsRaid0) {
            /* A stripe has no redundancy: there is nothing to rebuild from. */
            return STATUS_UNSUCCESSFUL;
        }
        array->Rebuilds++;
        array->Degraded = FALSE;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* WMI                                                               */
/* ------------------------------------------------------------------ */

/*
 * The class metadata is compiled in as binary MOF, which is why the string table is almost empty - there is no text to read. Two classes: the
 * controller and the logical drives.
 * GAP: the MOF data and the WMI registration.
 */
static NTSTATUS
VsRegisterWmi(_Inout_ PVS_STATE State)
{
    State->WmiRegistered = TRUE;
    State->MofClasses = 2;
    (VOID)g_MofData;
    (VOID)g_ProductName;
    (VOID)g_FileDescription;
    (VOID)g_VendorName;
    (VOID)g_Copyright;
    (VOID)g_VersionString;
    return STATUS_SUCCESS;
}

static NTSTATUS
VsQueryWmi(_Inout_ PVS_STATE State, _In_ ULONG ArrayId, _Out_ PULONG Level, _Out_ PULONG64 Capacity)
{
    ULONG i;

    if (!State->WmiRegistered) {
        return STATUS_UNSUCCESSFUL;
    }
    State->WmiQueries++;

    for (i = 0; i < State->ArrayCount; i++) {
        if (State->Arrays[i].ArrayId != ArrayId) {
            continue;
        }
        State->Arrays[i].ReportedToWmi = TRUE;
        *Level = (ULONG)State->Arrays[i].Level;
        *Capacity = State->Arrays[i].CapacityBytes;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG arrayId = 0;
    ULONG level = 0;
    ULONG64 capacity = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vs, sizeof(g_Vs));
    KeInitializeSpinLock(&g_Vs.Lock);
    ExInitializeRundownProtection(&g_Vs.Rundown);
    (VOID)VsRegisterWmi(&g_Vs);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vs.Self = deviceObject;

    /* A two-disk mirror, a RAID 5 request refused, a rebuild, then a WMI query answers. */
    (VOID)VsCreateArray(&g_Vs, VsRaid1, 2, 500ULL * 1024 * 1024 * 1024, &arrayId);
    (VOID)VsCreateArray(&g_Vs, (VS_RAID)4, 3, 0, &arrayId);   /* RAID 5: refused */
    (VOID)VsRebuild(&g_Vs, arrayId);
    (VOID)VsQueryWmi(&g_Vs, arrayId, &level, &capacity);

    /* The VIA registers, the metadata parse and the WMI plumbing are GAPs: VIA never published this interface and there are no public symbols, so
     * they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VsPassThrough;
    return STATUS_SUCCESS;
}