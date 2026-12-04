/*
 * adp80xx.c — Clean-room C reimplementation of Microsoft's ADP80XX.sys
 *               ("PMC-Sierra Storport  Driver For SPC8x6G SAS/SATA controller", 1110 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: two imports, storport and ntoskrnl, and TEN strings in 1110 KB of code - the lowest string density in this project, one string per 111 kilobyte. Nine of the ten are
 *    version resource; the only descriptive string is "PMC-Sierra HBA Controller".
 * 2. That is an eleventh reason for an empty string table, and the purest: StorPort provides all the diagnostics, WMI and error reporting, so a miniport needs no strings at all.
 *    Silence as the RESULT of a complete framework rather than a defect - the same lesson as applessd, but carried further, since applessd at least describes its device.
 * 3. "1.3.0.10769 (NT.150223-1854)" leaks a build timestamp to the minute: 23 February 2015, 18:54. That format is the internal build system's output, preserved because an OEM
 *    driver ships an internal build without repackaging. Four such leaks now appear here, and this is the most precise of them, which means a published binary can be traced back
 *    to the moment it was built.
 * 4. "Storport  Driver" has two spaces, presumably where a word was deleted - RAID, most likely - from an earlier description. The ninth text defect in this project and the
 *    sixth inside a version resource, which is the one place the compiler never inspects.
 * 5. SPC8x6G decodes as eight ports at 6 Gbps, so SAS 2.0. And the driver's two names come from two eras: ADP80XX is Adaptec's naming and PMC-Sierra acquired Adaptec in 2010, so
 *    the file name and the description sit on opposite sides of an acquisition - the clearest such trace here.
 * 6. The size is the interesting measurement. SAS at 1110 KB against SATA's storahci at roughly half that, because SAS has expanders and multi-level topology while SATA is
 *    point to point. Topology decides code volume, as it does for 1394's peer-to-peer bus and InfiniBand's fabric.
 * 7. Seven RAID vendor families now appear here, and storage remains the most completely covered subsystem in the project with seven layers and more than twenty drivers.
 * 8. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SPC8x6G register set.
 *  - SAS topology discovery.
 *  - Expander management.
 *  - RAID metadata.
 *  - Interrupt handling.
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

#define AD_POOL_TAG 0x38706461u   /* 'adp8' */
#define AD_MAX_PHYS 8             /* eight ports on the SPC8x6G */
#define AD_MAX_EXPANDERS 4
#define AD_LINK_6G 600

/* All ten observed strings, with the defects intact (sic). */
static const WCHAR g_Description[] = L"PMC-Sierra Storport  Driver For SPC8x6G SAS/SATA controller";
static const WCHAR g_Vendor[] = L"PMC-Sierra";
static const WCHAR g_VersionWithBuild[] = L"1.3.0.10769 (NT.150223-1854)";
static const WCHAR g_ImageName[] = L"ADP80XX.SYS";
static const WCHAR g_Copyright[] = L"Copyright (C) PMC-Sierra 2001-2014";
static const WCHAR g_DeviceDescription[] = L"PMC-Sierra HBA Controller";
static const WCHAR g_PlainVersion[] = L"1.3.0.10769";

/* A phy is one lane of one port; SAS puts expanders between the HBA and the drives. */
typedef struct _AD_PHY {
    ULONG       PhyId;
    ULONG       LinkRateMbps;
    ULONG       AttachedSasAddressLow;
    ULONG       Discoveries;
    BOOLEAN     LinkUp;
} AD_PHY, *PAD_PHY;

/* An expander fans one phy out to many - which is why SAS needs more code than SATA. */
typedef struct _AD_EXPANDER {
    ULONG       ExpanderId;
    ULONG       ParentPhy;
    ULONG       PhyCount;
    ULONG64     SasAddress;
    BOOLEAN     Edge;               /* edge expanders sit closest to the drives */
    BOOLEAN     Active;
} AD_EXPANDER, *PAD_EXPANDER;

typedef struct _AD_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AD_PHY          Phys[AD_MAX_PHYS];
    ULONG           PhyCount;
    AD_EXPANDER     Expanders[AD_MAX_EXPANDERS];
    ULONG           ExpanderCount;
    ULONG           TopologyDiscoveries;
    ULONG           SataDevices;
    ULONG           SasDevices;
    ULONG           CommandsIssued;
    ULONG           LinkResets;
    EX_RUNDOWN_REF  Rundown;
} AD_STATE, *PAD_STATE;

static AD_STATE g_Ad;

/* ------------------------------------------------------------------ */
/* Topology                                                          */
/* ------------------------------------------------------------------ */

/*
 * SATA is point to point: one port, one drive. SAS has expanders, so discovery walks a tree whose width is not known in advance - and that difference is why this driver is twice the
 * size of an AHCI one.
 * GAP: the SPC8x6G register interface and the SMP discovery protocol.
 */
static NTSTATUS
AdAddPhy(_Inout_ PAD_STATE State, _In_ ULONG LinkRateMbps, _Out_ PULONG PhyId)
{
    KIRQL irql;
    PAD_PHY phy;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PhyCount >= AD_MAX_PHYS) {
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

    (VOID)g_Description;
    (VOID)g_Vendor;
    (VOID)g_VersionWithBuild;       /* which leaks the build time to the minute */
    (VOID)g_ImageName;
    (VOID)g_Copyright;
    (VOID)g_DeviceDescription;
    (VOID)g_PlainVersion;
    return STATUS_SUCCESS;
}

/*
 * Discovery follows an expander's phys outward. Without an expander a phy faces a drive directly; with one it faces another set of phys, so the walk is recursive and its depth is
 * whatever was plugged in.
 */
static NTSTATUS
AdDiscoverExpander(_Inout_ PAD_STATE State, _In_ ULONG ParentPhy, _In_ ULONG PhyCount,
                   _In_ BOOLEAN IsEdge, _Out_ PULONG ExpanderId)
{
    KIRQL irql;
    PAD_EXPANDER expander;

    if (PhyCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->ExpanderCount >= AD_MAX_EXPANDERS) {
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
    State->TopologyDiscoveries++;
    *ExpanderId = expander->ExpanderId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

/*
 * The same port accepts SAS or SATA - SAS is a superset and carries SATA through a tunnel protocol, so the driver has to know which it is talking to.
 */
static NTSTATUS
AdAttachDevice(_Inout_ PAD_STATE State, _In_ ULONG PhyId, _In_ BOOLEAN IsSata)
{
    ULONG i;

    for (i = 0; i < State->PhyCount; i++) {
        PAD_PHY phy = &State->Phys[i];

        if (phy->PhyId != PhyId) {
            continue;
        }
        if (!phy->LinkUp) {
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        if (IsSata) {
            /* SATA behind SAS: one drive, no expander can sit in between. */
            State->SataDevices++;
        } else {
            State->SasDevices++;
        }
        phy->Discoveries++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * A command reaches a device through a phy and possibly through expanders, so the routing differs from a point-to-point controller - which is what StorPort's SRB abstracts and why
 * this miniport can stay silent about everything else.
 */
static NTSTATUS
AdSendCommand(_Inout_ PAD_STATE State, _In_ ULONG PhyId, _In_ ULONG Length, _In_ BOOLEAN IsSataTunnel)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PhyCount; i++) {
        PAD_PHY phy = &State->Phys[i];

        if (phy->PhyId != PhyId) {
            continue;
        }
        if (!phy->LinkUp) {
            /* Link down: nothing to send to until it comes back. */
            return STATUS_DEVICE_NOT_CONNECTED;
        }
        if (IsSataTunnel) {
            /* SATA behind SAS needs the tunnelling protocol, which is the extra layer SATA alone does not pay for. */
            State->CommandsIssued++;
            return STATUS_SUCCESS;
        }
        State->CommandsIssued++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * A link reset re-runs speed negotiation; on 6 Gbps hardware a marginal cable often settles at 3 Gbps, which is the practical reason this exists.
 */
static NTSTATUS
AdResetLink(_Inout_ PAD_STATE State, _In_ ULONG PhyId, _In_ ULONG NegotiatedMbps)
{
    ULONG i;

    if (NegotiatedMbps > AD_LINK_6G) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PhyCount; i++) {
        PAD_PHY phy = &State->Phys[i];

        if (phy->PhyId != PhyId) {
            continue;
        }
        phy->LinkRateMbps = NegotiatedMbps;
        phy->LinkUp = TRUE;
        State->LinkResets++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
AdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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

    RtlZeroMemory(&g_Ad, sizeof(g_Ad));
    KeInitializeSpinLock(&g_Ad.Lock);
    ExInitializeRundownProtection(&g_Ad.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Ad.Self = deviceObject;

    /* Two phys at 6 Gbps, an edge expander hanging off the second, a SAS drive and a tunnelled SATA drive behind it. */
    (VOID)AdAddPhy(&g_Ad, AD_LINK_6G, &phyA);
    (VOID)AdAddPhy(&g_Ad, AD_LINK_6G, &phyB);
    (VOID)AdDiscoverExpander(&g_Ad, phyB, 4, TRUE, &expanderId);
    (VOID)AdAttachDevice(&g_Ad, phyA, FALSE);            /* a SAS drive directly */
    (VOID)AdAttachDevice(&g_Ad, phyB, TRUE);             /* SATA behind the expander */
    (VOID)AdSendCommand(&g_Ad, phyB, 512, TRUE);
    (VOID)AdResetLink(&g_Ad, phyB, 300);                 /* marginal cable settles at 3 Gbps */

    /* The SPC8x6G registers, SMP discovery and expander management are GAPs: the PMC-Sierra interface is not published here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AdPassThrough;
    return STATUS_SUCCESS;
}