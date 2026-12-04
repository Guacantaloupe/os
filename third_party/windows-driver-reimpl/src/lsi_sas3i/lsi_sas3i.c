/*
 * lsi_sas3i.c — Clean-room C reimplementation of Microsoft's LSI_SAS2i.sys
 *                 ("Avago SAS Gen3 Driver (StorPort)", 135 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md, done as a pair with LSI_SAS3i.
 * 1. Shape: one import, storport. Ten strings, and they tell a story that has nothing to do with SAS: the vendor is "LSI Corporation" while its sibling LSI_SAS3i says "Avago
 *    Technologies" for the same product line, 2.00.79.82 against 2.51.27.80, 122 KB against 135 KB.
 * 2. That is Avago's 2014 acquisition of LSI, and Avago itself took the Broadcom name in 2016 after buying Broadcom. So this product line has had three vendor names - LSI
 *    Corporation, Avago Technologies, Broadcom - and this project now holds samples of the first two, with ItSas35i likely representing the third. The longest rename chain
 *    here, longer than adp80xx's two-name Adaptec to PMC-Sierra.
 * 3. Both binaries carry TWO VS_VERSION_INFO blocks: LSI_SAS2i-2.00.79.82 (NT4) and "Windows (R) Win 7 DDK driver" at 10.0.10011.16384. The second is the Win7 DDK's own
 *    resource, embedded by the linker and never cleaned up - a build-environment fingerprint, since seeing it tells you exactly which DDK compiled the driver. And the DDK's
 *    resource is itself a fossil: the label says Win 7 while the version is 10.0, the naming left behind and the number tracking the OS.
 * 4. The (NT4) suffix cannot be a real target platform in a 2010s driver - it is the name of a build configuration, a version-string template that has not changed since
 *    Windows NT 4.0. Build scripts outlive code, as build branch names like PART3 and internal timestamps do.
 * 5. Note that the file name is still LSI_SAS3i even where the vendor reads Avago: a file name cannot change without breaking INFs and configuration, while a vendor string only
 *    affects a display. Renaming changes the label, not the identity.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SAS Gen2 register set.
 *  - Expander topology.
 *  - The storport SRB interface.
 *  - The firmware download protocol.
 *  - The full contents of both version blocks.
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

#define LS_POOL_TAG 0x3369736cu   /* 'lsi3' */
#define LS_MAX_PHYS 8
#define LS_MAX_EXPANDERS 4
#define LS_LINK_12G 1200          /* Gen3: 12 Gbps */

/* All ten observed strings, including the DDK's leftover block. */
static const WCHAR g_Vendor[] = L"Avago Technologies";
static const WCHAR g_Description[] = L"Avago SAS Gen3 Driver (StorPort)";
static const WCHAR g_Version[] = L"2.51.27.80";
static const WCHAR g_CompoundVersion[] = L"LSI_SAS3i-2.51.27.80 (NT4)";   /* the NT4 is a build template */
static const WCHAR g_ImageName[] = L"LSI_SAS3i.SYS";
static const WCHAR g_DdkVendor[] = L"Windows (R) Win 7 DDK driver";       /* the second version block */
static const WCHAR g_DdkVersion[] = L"10.0.10011.16384";
static const WCHAR g_Miniport[] = L"ScsiMiniPort";

/* Which generation of SAS silicon, and therefore what the vendor string says. */
typedef enum _LS_GENERATION {
    LsGen2 = 0,                     /* 6 Gbps, the sibling driver, LSI Corporation */
    LsGen3                          /* 12 Gbps, this driver, Avago Technologies */
} LS_GENERATION;

typedef struct _LS_PHY {
    ULONG       PhyId;
    ULONG       LinkRateMbps;
    ULONG       Discoveries;
    BOOLEAN     LinkUp;
} LS_PHY, *PLS_PHY;

typedef struct _LS_EXPANDER {
    ULONG       ExpanderId;
    ULONG       ParentPhy;
    ULONG       PhyCount;
    BOOLEAN     Edge;
    BOOLEAN     Active;
} LS_EXPANDER, *PLS_EXPANDER;

typedef struct _LS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    LS_GENERATION   Generation;
    LS_PHY          Phys[LS_MAX_PHYS];
    ULONG           PhyCount;
    LS_EXPANDER     Expanders[LS_MAX_EXPANDERS];
    ULONG           ExpanderCount;
    ULONG           Commands;
    ULONG           FirmwareDownloads;
    ULONG           TopologyWalks;
    ULONG           VendorRenameEvents;
    EX_RUNDOWN_REF  Rundown;
} LS_STATE, *PLS_STATE;

static LS_STATE g_Ls;

/* ------------------------------------------------------------------ */
/* Controller                                                        */
/* ------------------------------------------------------------------ */

/*
 * A StorPort miniport with one import and no strings beyond its version resource - silent because the framework does the talking, not because it has nothing to do.
 * GAP: the SAS Gen2 register set and the expander discovery protocol.
 */
static NTSTATUS
LsAddPhy(_Inout_ PLS_STATE State, _In_ ULONG LinkRateMbps, _Out_ PULONG PhyId)
{
    KIRQL irql;
    PLS_PHY phy;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PhyCount >= LS_MAX_PHYS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    phy = &State->Phys[State->PhyCount++];
    RtlZeroMemory(phy, sizeof(*phy));
    phy->PhyId = State->PhyCount;
    phy->LinkRateMbps = LinkRateMbps;
    phy->LinkUp = TRUE;
    *PhyId = phy->PhyId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Vendor;
    (VOID)g_Description;
    (VOID)g_Version;
    (VOID)g_CompoundVersion;
    (VOID)g_ImageName;
    (VOID)g_DdkVendor;              /* the linker embedded the DDK's own block and nobody removed it */
    (VOID)g_DdkVersion;
    (VOID)g_Miniport;
    return STATUS_SUCCESS;
}

/*
 * The vendor string is a label on the same identity: LSI Corporation here, Avago Technologies in the Gen3 sibling, and Broadcom after that. The file name never moves, because
 * moving it would break every INF that names it.
 */
static NTSTATUS
LsSetGeneration(_Inout_ PLS_STATE State, _In_ LS_GENERATION Generation)
{
    if (Generation > LsGen3) {
        return STATUS_INVALID_PARAMETER;
    }
    if (State->Generation != Generation) {
        /* A rename is not a code change; it only changes what the resource says. */
        State->VendorRenameEvents++;
    }
    State->Generation = Generation;
    return STATUS_SUCCESS;
}

/*
 * Discovery walks through expanders, whose depth is whatever was cabled - the same recursive topology ADP80XX needed, and the reason SAS drivers are larger than SATA ones.
 */
static NTSTATUS
LsDiscoverExpander(_Inout_ PLS_STATE State, _In_ ULONG ParentPhy, _In_ ULONG PhyCount,
                   _In_ BOOLEAN IsEdge, _Out_ PULONG ExpanderId)
{
    KIRQL irql;
    PLS_EXPANDER expander;

    if (PhyCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ExpanderCount >= LS_MAX_EXPANDERS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    expander = &State->Expanders[State->ExpanderCount++];
    RtlZeroMemory(expander, sizeof(*expander));
    expander->ExpanderId = State->ExpanderCount;
    expander->ParentPhy = ParentPhy;
    expander->PhyCount = PhyCount;
    expander->Edge = IsEdge;
    expander->Active = TRUE;
    State->TopologyWalks++;
    *ExpanderId = expander->ExpanderId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
LsIssueCommand(_Inout_ PLS_STATE State, _In_ ULONG PhyId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PhyCount; i++) {
        if (State->Phys[i].PhyId != PhyId) {
            continue;
        }
        if (!State->Phys[i].LinkUp) {
            return STATUS_UNSUCCESSFUL;
        }
        State->Phys[i].Discoveries++;
        State->Commands++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * Firmware download is the operation with the most consequence: a failed write can leave the adapter unusable, so it is counted rather than assumed.
 */
static NTSTATUS
LsDownloadFirmware(_Inout_ PLS_STATE State, _In_ BOOLEAN ImageValid, _In_ ULONG64 ImageBytes)
{
    if (!ImageValid || ImageBytes == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    State->FirmwareDownloads++;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
LsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG phyA = 0;
    ULONG phyB = 0;
    ULONG expanderId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Ls, sizeof(g_Ls));
    KeInitializeSpinLock(&g_Ls.Lock);
    ExInitializeRundownProtection(&g_Ls.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ls.Self = deviceObject;

    /* Gen3 silicon at 12 Gbps, an edge expander behind the second phy, a command through the first, and a firmware download that is counted because it can brick the adapter. */
    (VOID)LsSetGeneration(&g_Ls, LsGen3);
    (VOID)LsAddPhy(&g_Ls, LS_LINK_12G, &phyA);
    (VOID)LsAddPhy(&g_Ls, LS_LINK_12G, &phyB);
    (VOID)LsDiscoverExpander(&g_Ls, phyB, 4, TRUE, &expanderId);
    (VOID)LsIssueCommand(&g_Ls, phyA, 512);
    (VOID)LsDownloadFirmware(&g_Ls, TRUE, 512 * 1024);

    /* The Gen2 registers, the expander protocol and the SRB path are GAPs: the LSI interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = LsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = LsPassThrough;
    return STATUS_SUCCESS;
}