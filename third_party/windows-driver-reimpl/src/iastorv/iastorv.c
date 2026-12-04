/*
 * iastorv.c — Clean-room C reimplementation of Microsoft's iaStorV.sys
 *              ("Intel Matrix Storage Manager driver - x64", 403 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Intel Matrix Storage Manager driver - x64"; only TWO imports, ntoskrnl and HAL - no StorPort at all. Strings include port interface names, a
 *    compatibility-mode setting, APM and AAM, and FUA.
 * 2. The description still carries the old brand. Intel's storage line was Matrix Storage Manager until 2009 and Rapid Storage Technology afterwards, so this is the generation
 *    before the rename, while the file name kept the older "iaStor" stem. Brand changes leave both traces in the binary.
 * 3. Importing HAL rather than StorPort is the structural marker: this driver talks to a specific chipset family directly, with its ports laid out as interface names rather than
 *    enumerated. Every Intel storage driver after it uses StorPort.
 * 4. AtapiOnPrimary and PrimaryCPI are the compatibility mode, where an ICH chipset presents native SATA ports as the two old ATA channels so that an OS with no AHCI driver can
 *    still boot. New hardware imitating an old interface for the sake of software that will never be updated.
 * 5. APM and AAM are both ATA SET FEATURES subcommands, and only the driver can issue them. Note how their fates differ: power management is still widely used on laptops,
 *    while acoustic management has effectively vanished because SSDs make no noise. AAM's presence here is a fossil of the spinning-disk era.
 * 6. FUAEnable is the consequential one. Force Unit Access means "write this to the media, not to your cache", and without it a journalled file system's assurance that the log
 *    reached the disk is simply false. It needs a switch because some drives claim FUA and silently ignore it - so the driver cannot trust the drive, and the switch exists to
 *    work around the lie. Write guarantees from the bottom up: FUA, then cache flush, then filter-level ordering.
 * 7. Intel's naming here is the most confusing in the project: iastor, iaStorV, iaStorAV, iaStorA, iaStorAVC and iaStorAC across four generations, differing by a letter or two,
 *    with nothing in the name indicating whether a given one is AHCI or RAID. That is worse than amdppm's merely generic description - it is not missing information but
 *    actively misleading, and it is the strongest case here for never trusting a file name over a string table.
 * 8. Six RAID vendor families are represented in this project now, and this is the only one that does not use StorPort. Six names, four eras.
 * 9. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The ICH register set.
 *  - Port mapping.
 *  - MSM's RAID metadata format.
 *  - FUA handling.
 *  - The compatibility-mode switch.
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

#define IV_POOL_TAG 0x76747369u   /* 'istv' */
#define IV_MAX_PORTS 6
#define IV_MAX_DEVICES 8

/* Observed strings. */
static const WCHAR g_ValueAtapiOnPrimary[] = L"AtapiOnPrimary";
static const WCHAR g_ValuePrimaryCpi[] = L"PrimaryCPI";
static const WCHAR g_ValuePrimaryApm[] = L"PrimaryMasterAPM";
static const WCHAR g_ValueSecondaryApm[] = L"SecondaryMasterAPM";
static const WCHAR g_ValueSecondaryAam[] = L"SecondaryMasterAAM";
static const WCHAR g_ValueFuaEnable[] = L"FUAEnable";
static const WCHAR g_PortNames[] = L"\\Port11";
static const WCHAR g_PortName12[] = L"\\Port12";
static const WCHAR g_PortName13[] = L"\\Port13";
static const WCHAR g_PortName14[] = L"\\Port14";
static const WCHAR g_PortName15[] = L"\\Port15";
static const WCHAR g_ValueMinorVersion[] = L"MinorVersion";

/* The two modes an ICH chipset can present. */
typedef enum _IV_MODE {
    IvModeCompatibility = 0,        /* two old ATA channels, for an OS with no AHCI driver */
    IvModeAhci                      /* native SATA ports */
} IV_MODE;

typedef enum _IV_DEVICE_KIND {
    IvDeviceAta = 0,
    IvDeviceAtapi                   /* an optical drive: hence AtapiOnPrimary */
} IV_DEVICE_KIND;

typedef struct _IV_PORT {
    ULONG       PortId;
    ULONG       Channel;            /* 0 primary, 1 secondary in compatibility mode */
    ULONG       LegacyNumber;       /* the 0-3 numbering the old interface expects */
    ULONG       Reads;
    ULONG       Writes;
    ULONG       FuaWrites;
    BOOLEAN     Occupied;
} IV_PORT, *PIV_PORT;

typedef struct _IV_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    IV_PORT         Ports[IV_MAX_PORTS];
    ULONG           PortCount;
    IV_MODE         Mode;
    ULONG           ApmSetting;     /* still meaningful on laptops */
    ULONG           AamSetting;     /* a fossil: SSDs make no noise */
    ULONG           AhciSwitches;
    ULONG           FuaRefusals;    /* drives claiming FUA and ignoring it */
    BOOLEAN         FuaEnabled;
    BOOLEAN         AtapiOnPrimary;
    EX_RUNDOWN_REF  Rundown;
} IV_STATE, *PIV_STATE;

static IV_STATE g_Iv;

/* ------------------------------------------------------------------ */
/* Ports                                                             */
/* ------------------------------------------------------------------ */

/*
 * Ports are named rather than enumerated because this driver is written for one chipset family - hence HAL instead of StorPort. In compatibility mode a native SATA port is
 * presented as one of the four legacy ATA positions, so that an OS with no AHCI driver can still boot.
 * GAP: the ICH register interface and the RAID metadata format.
 */
static NTSTATUS
IvAddPort(_Inout_ PIV_STATE State, _In_ ULONG Channel, _In_ ULONG LegacyNumber,
          _Out_ PULONG PortId)
{
    KIRQL irql;
    PIV_PORT port;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->PortCount >= IV_MAX_PORTS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    port = &State->Ports[State->PortCount++];
    RtlZeroMemory(port, sizeof(*port));
    port->PortId = State->PortCount;
    port->Channel = Channel;
    port->LegacyNumber = LegacyNumber;
    port->Occupied = TRUE;
    *PortId = port->PortId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_PortNames;
    (VOID)g_PortName12;
    (VOID)g_PortName13;
    (VOID)g_PortName14;
    (VOID)g_PortName15;
    (VOID)g_ValueMinorVersion;
    return STATUS_SUCCESS;
}

/*
 * Switching to AHCI mode is the moment the legacy mapping disappears - and a boot device attached through that mapping would vanish with it, which is why the switch is not taken
 * casually.
 */
static NTSTATUS
IvSetMode(_Inout_ PIV_STATE State, _In_ IV_MODE Mode)
{
    if (Mode > IvModeAhci) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Mode == IvModeAhci && State->Mode == IvModeCompatibility) {
        State->AhciSwitches++;
    }
    State->Mode = Mode;
    (VOID)g_ValuePrimaryCpi;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* ATA features                                                      */
/* ------------------------------------------------------------------ */

/*
 * APM and AAM are both SET FEATURES subcommands that only a driver can issue. Power management still matters on a laptop; acoustic management has all but disappeared because
 * there is nothing to quieten in an SSD.
 */
static NTSTATUS
IvSetApm(_Inout_ PIV_STATE State, _In_ ULONG Level)
{
    if (Level > 255) {
        return STATUS_INVALID_PARAMETER;
    }
    State->ApmSetting = Level;
    (VOID)g_ValuePrimaryApm;
    (VOID)g_ValueSecondaryApm;
    return STATUS_SUCCESS;
}

static NTSTATUS
IvSetAam(_Inout_ PIV_STATE State, _In_ ULONG Level, _In_ BOOLEAN IsRotational)
{
    if (!IsRotational) {
        /* No seek noise to manage: the feature is meaningless on solid state. */
        return STATUS_NOT_SUPPORTED;
    }
    if (Level > 254) {
        return STATUS_INVALID_PARAMETER;
    }
    State->AamSetting = Level;
    (VOID)g_ValueSecondaryAam;
    return STATUS_SUCCESS;
}

/*
 * Force Unit Access is the only thing that makes a journalled file system's promise true - without it, "the log is on disk" may only mean "the log is in the drive's cache". It
 * needs a switch because some drives claim FUA and ignore it, so the driver cannot trust the drive.
 */
static NTSTATUS
IvWrite(_Inout_ PIV_STATE State, _In_ ULONG PortId, _In_ ULONG Length, _In_ BOOLEAN NeedsFua)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->PortCount; i++) {
        PIV_PORT port = &State->Ports[i];

        if (port->PortId != PortId) {
            continue;
        }
        if (NeedsFua) {
            if (!State->FuaEnabled) {
                /* The drive is not trusted with FUA: fall back to a cache flush. */
                State->FuaRefusals++;
                (VOID)g_ValueFuaEnable;
            } else {
                port->FuaWrites++;
            }
        }
        port->Writes++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
IvRead(_Inout_ PIV_STATE State, _In_ ULONG PortId, _In_ ULONG Length)
{
    ULONG i;

    if (Length == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < State->PortCount; i++) {
        if (State->Ports[i].PortId != PortId) {
            continue;
        }
        State->Ports[i].Reads++;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/*
 * An ATAPI drive on the primary channel is the arrangement that breaks some boot loaders, which is why it is a recorded setting rather than something discovered.
 */
static VOID
IvConfigure(_Inout_ PIV_STATE State, _In_ BOOLEAN AtapiOnPrimary, _In_ BOOLEAN FuaEnabled)
{
    State->AtapiOnPrimary = AtapiOnPrimary;
    State->FuaEnabled = FuaEnabled;
    (VOID)g_ValueAtapiOnPrimary;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
IvPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG portA = 0;
    ULONG portB = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Iv, sizeof(g_Iv));
    KeInitializeSpinLock(&g_Iv.Lock);
    ExInitializeRundownProtection(&g_Iv.Rundown);
    IvConfigure(&g_Iv, TRUE, FALSE);   /* ATAPI on primary, FUA not trusted */

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Iv.Self = deviceObject;

    /* Two ports, compatibility mode, power and acoustic settings, then a write that needs FUA on a drive not trusted with it. */
    (VOID)IvAddPort(&g_Iv, 0, 0, &portA);
    (VOID)IvAddPort(&g_Iv, 1, 2, &portB);
    (VOID)IvSetMode(&g_Iv, IvModeCompatibility);
    (VOID)IvSetApm(&g_Iv, 128);
    (VOID)IvSetAam(&g_Iv, 128, TRUE);
    (VOID)IvWrite(&g_Iv, portA, 4096, TRUE);      /* FUA refused: falls back to flush */
    (VOID)IvRead(&g_Iv, portA, 4096);

    /* The ICH registers, the port mapping and MSM's RAID metadata are GAPs: the chipset interface is not published here, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = IvPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = IvPassThrough;
    return STATUS_SUCCESS;
}