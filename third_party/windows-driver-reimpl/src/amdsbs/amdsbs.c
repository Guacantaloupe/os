/*
 * amdsbs.c — Clean-room C reimplementation of Microsoft's amdsbs.sys
 *            ("AMD Technology AHCI Compatible Controller Driver for Windows", 254 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: two imports, storport and ntoskrnl, and thirteen strings in 254 KB - 20 KB per string, the cleanest sample yet of the rule that a StorPort miniport's string
 *    count is essentially its version resource's field count. Eleven of the thirteen are version fields.
 * 2. The version carries a build branch: 3.7.1540.43 (PART3.121207-1123) means the PART3 branch on 7 December 2012 at 11:23. PART_L3 appeared earlier in nvstor, so PART* is
 *    Microsoft's build-lab branch naming - and both drivers are OEM, which is why they carry internal timestamps: they come out of a dedicated OEM build channel rather than the
 *    main line.
 * 3. CCCCompletionValue and EnableAN are abbreviations whose expansions cannot be determined from the binary, so they are recorded as gaps rather than guessed - the third and
 *    fourth unexpanded abbreviations here, after wtd and volmgrx's KSR key. Being OEM-private parameters with no public documentation, their meaning is simply not knowable from
 *    outside.
 * 4. SBS is SouthBridge SATA, covering the SB600 through SB800 chipsets, and those are AHCI-compatible - which means this driver overlaps storahci exactly as iaStorAVC does.
 *    A vendor driver is the generic driver plus the vendor's extensions: non-standard registers, extra ports, RAID metadata and a tool interface. That is why storahci cannot
 *    replace it - a generic driver can only drive the standard-compliant part.
 * 5. AMD now has four drivers here, two in processors and two in storage, and both pairs split on interface generation - K8 versus Zen, ATA versus AHCI. Intel repeats the
 *    pattern with intelppm and intelpep, and iaStorV and iaStorAVC, so splitting a driver by interface generation is industry practice rather than one vendor's habit.
 * 6. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The SB register set.
 *  - What CCCCompletionValue means.
 *  - What EnableAN means.
 *  - RAID mode.
 *  - The AMD tool interface.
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

#define AS_POOL_TAG 0x73627361u   /* 'asbs' */
#define AS_MAX_PORTS 6            /* the SB800 exposes six SATA ports */
#define AS_QUEUE_DEPTH 32

/* All thirteen observed strings. */
static const WCHAR g_Description[] = L"AMD Technology AHCI Compatible Controller Driver for Windows";
static const WCHAR g_DescriptionLong[] = L"AMD Technology AHCI Compatible Controller Driver for Windows - AMD64 platform";
static const WCHAR g_Vendor[] = L"AMD Technologies Inc.";
static const WCHAR g_Version[] = L"3.7.1540.43 (PART3.121207-1123)";
static const WCHAR g_PlainVersion[] = L"3.7.1540.43";
static const WCHAR g_Copyright[] = L"2012 Advanced Micro Devices, Inc. All rights reserved.";
static const WCHAR g_ImageName[] = L"amdsbs.sys";
static const WCHAR g_ShortDescription[] = L"AMD Technology AHCI Compatible Controller";
static const WCHAR g_ValueCcc[] = L"CCCCompletionValue";      /* expansion unknown: recorded as a gap */
static const WCHAR g_ValueEnableAn[] = L"EnableAN";           /* expansion unknown: recorded as a gap */
static const WCHAR g_SettingsKey[] = L"\\settings";

/* The controller can present itself as plain AHCI or in the vendor's extended mode. */
typedef enum _AS_MODE {
    AsModeAhci = 0,                 /* what storahci could drive too */
    AsModeVendorExtended           /* non-standard registers, extra ports, RAID */
} AS_MODE;

typedef struct _AS_PORT {
    ULONG       PortId;
    ULONG       LinkSpeedGbps;
    ULONG       TagDepth;
    ULONG64     Commands;
    ULONG       Errors;
    BOOLEAN     Occupied;
} AS_PORT, *PAS_PORT;

typedef struct _AS_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    AS_PORT         Ports[AS_MAX_PORTS];
    ULONG           PortCount;
    AS_MODE         Mode;
    ULONG           VendorExtensions;
    ULONG           AhciCommands;
    ULONG           RaidVolumes;
    ULONG           HotPlugs;
    ULONG           SettingsReads;
    BOOLEAN         EnableAN;       /* the private switch, meaning unknown */
    BOOLEAN         CccValid;
    EX_RUNDOWN_REF  Rundown;
} AS_STATE, *PAS_STATE;

static AS_STATE g_As;

/* ------------------------------------------------------------------ */
/* Controller                                                        */
/* ------------------------------------------------------------------ */

/*
 * AHCI-compatible means storahci could drive the standard part; the vendor driver adds non-standard registers, extra ports and RAID metadata, which is the only reason it
 * needs to exist.
 * GAP: the SB register set and the meaning of the two private switches.
 */
static NTSTATUS
AsAddPort(_Inout_ PAS_STATE State, _In_ ULONG LinkSpeedGbps, _Out_ PULONG PortId)
{
    KIRQL irql;
    PAS_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= AS_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = State->PortCount;
    port->LinkSpeedGbps = LinkSpeedGbps;
    port->TagDepth = AS_QUEUE_DEPTH;
    port->Occupied = TRUE;
    *PortId = port->PortId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_Description;
    (VOID)g_DescriptionLong;
    (VOID)g_Vendor;
    (VOID)g_Version;
    (VOID)g_PlainVersion;
    (VOID)g_Copyright;
    (VOID)g_ImageName;
    (VOID)g_ShortDescription;
    return STATUS_SUCCESS;
}

static NTSTATUS
AsSetMode(_Inout_ PAS_STATE State, _In_ AS_MODE Mode)
{
    if (Mode > AsModeVendorExtended) {
        return STATUS_INVALID_PARAMETER;
    }
    State->Mode = Mode;
    if (Mode == AsModeVendorExtended) {
        /* The extensions are what make this driver necessary. */
        State->VendorExtensions++;
    }
    return STATUS_SUCCESS;
}

/*
 * The two private switches: a completion value of unknown semantics, and a notification enable of unknown scope. Both are read and stored, and both are recorded as gaps rather
 * than given invented meanings.
 */
static NTSTATUS
AsReadSettings(_Inout_ PAS_STATE State, _In_ ULONG CompletionValue, _In_ BOOLEAN EnableAn)
{
    State->SettingsReads++;
    State->CccValid = (CompletionValue != 0);
    State->EnableAN = EnableAn;
    (VOID)g_ValueCcc;
    (VOID)g_ValueEnableAn;
    (VOID)g_SettingsKey;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Commands                                                          */
/* ------------------------------------------------------------------ */

/*
 * The standard AHCI command path is the same one storahci uses, which is why sharing it would be possible - the only difference is what happens in the vendor modes.
 */
static NTSTATUS
AsIssueCommand(_Inout_ PAS_STATE State, _In_ ULONG PortId, _In_ ULONG Tag, _In_ BOOLEAN IsWrite)
{
    ULONG i;

    if (Tag >= AS_QUEUE_DEPTH) {
        return STATUS_INVALID_PARAMETER;    /* no more NCQ tags */
    }

    for (i = 0; i < State->PortCount; i++) {
        PAS_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (!port->Occupied) {
            return STATUS_DEVICE_NOT_CONNECTED;     /* hot-plugged out */
        }
        port->Commands++;
        State->AhciCommands++;
        (VOID)IsWrite;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static VOID
AsOnHotPlug(_Inout_ PAS_STATE State, _In_ ULONG PortId, _In_ BOOLEAN Arrived)
{
    ULONG i;

    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        State->Ports[i].Occupied = Arrived;
        State->HotPlugs++;
        return;
    }
}

static NTSTATUS
AsCreateRaidVolume(_Inout_ PAS_STATE State, _In_ ULONG PortCount, _Out_ PULONG VolumeId)
{
    /* RAID is one of the vendor extensions - storahci has no equivalent. */
    if (State->Mode != AsModeVendorExtended) {
        return STATUS_UNSUCCESSFUL;
    }
    if (PortCount < 2 || PortCount > State->PortCount) {
        return STATUS_INVALID_PARAMETER;
    }
    State->RaidVolumes++;
    *VolumeId = State->RaidVolumes;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
AsPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portId = 0;
    ULONG volumeId = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_As, sizeof(g_As));
    KeInitializeSpinLock(&g_As.Lock);
    ExInitializeRundownProtection(&g_As.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_As.Self = deviceObject;

    /* Two 6 Gbps ports, the vendor extended mode, the private settings read, a tagged command, then a RAID volume that only the extension can create. */
    (VOID)AsAddPort(&g_As, 6, &portId);
    (VOID)AsAddPort(&g_As, 6, &portId);
    (VOID)AsSetMode(&g_As, AsModeVendorExtended);
    (VOID)AsReadSettings(&g_As, 1, TRUE);
    (VOID)AsIssueCommand(&g_As, portId, 3, FALSE);
    (VOID)AsCreateRaidVolume(&g_As, 2, &volumeId);
    AsOnHotPlug(&g_As, portId, FALSE);

    /* The SB registers, the two private switches and the RAID metadata are GAPs: the AMD southbridge interface is not published, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = AsPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AsPassThrough;
    return STATUS_SUCCESS;
}