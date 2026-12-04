/*
 * cdrom.c — Clean-room C reimplementation of Microsoft's cdrom.sys
 *            ("SCSI CD-ROM Driver")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "SCSI CD-ROM Driver"; four DLLs - ntoskrnl, HAL,
 *    WppRecorder and WDFLDR. The string table contains "KmdfLibrary", so unlike
 *    almost every other driver in this project this one is a KMDF driver. It is
 *    still a classpnp miniport: the string "Classpnp" is a dependency.
 * 2. Mechanism - the string table is essentially the feature list:
 *      ZeroPowerODDSetPower plus "Zero Power ODD power on start." and
 *          "Zero Power ODD power on stop." - an optical drive can be taken to
 *          ZERO watts, and both directions are logged because re-powering a drive
 *          takes seconds and the user notices.
 *      DefaultDvdRegion - the DVD region is cached (it may only be changed a
 *          handful of times, so the driver tracks it).
 *      NoTypeOneGetConfig - skip GET CONFIGURATION for Type-1 (audio CD) devices,
 *          because some of them hang.
 *      NonMmcVendorSpecificProfile - vendor-specific profile handling for devices
 *          that are not MMC compliant.
 *      MediaChangeNotification / AlwaysEnableMCN / AlwaysDisableMCN /
 *          AutoRunAlwaysDisable - the same override set classpnp uses.
 *      TimeOutValue, RestorePerfAtCount, UserRemovalPolicy,
 *          WriteCacheEnableOverride.
 *      ETW channel Microsoft-Windows-CDROM/Operational.
 * 3. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The zero-power ODD state machine and its power sequencing.
 *  - Where the region code cache lives.
 *  - The exact non-compliance tests behind NoTypeOneGetConfig and friends.
 *  - TOC / track reading.
 *  - The bridge between the KMDF queues and classpnp SRBs.
 *  - KMDF registration itself: wdf.h is absent from this DDK header set, so
 *    WdfDriverCreate and friends are recorded rather than faked.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_INVALID_DEVICE_REQUEST
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define CD_POOL_TAG 0x6d726463u   /* 'cdrm' */

/* Observed strings. */
static const WCHAR g_ValueZeroPowerOdd[] = L"ZeroPowerODDSetPower";
static const WCHAR g_MsgZeroPowerOn[] = L"Zero Power ODD power on start.";
static const WCHAR g_MsgZeroPowerOff[] = L"Zero Power ODD power on stop.";
static const WCHAR g_ValueDefaultRegion[] = L"DefaultDvdRegion";
static const WCHAR g_ValueNoTypeOne[] = L"NoTypeOneGetConfig";
static const WCHAR g_ValueNonMmc[] = L"NonMmcVendorSpecificProfile";
static const WCHAR g_ValueMcnEnable[] = L"AlwaysEnableMCN";
static const WCHAR g_ValueMcnDisable[] = L"AlwaysDisableMCN";
static const WCHAR g_ValueAutoRun[] = L"AutoRunAlwaysDisable";
static const WCHAR g_ValueTimeout[] = L"TimeOutValue";
static const WCHAR g_ValueRestorePerf[] = L"RestorePerfAtCount";
static const WCHAR g_ValueRemovalPolicy[] = L"UserRemovalPolicy";
static const WCHAR g_ValueWriteCache[] = L"WriteCacheEnableOverride";
static const WCHAR g_ProviderName[] = L"Microsoft-Windows-CDROM/Operational";

/* Media type, which selects the MMC command profile. */
typedef enum _CD_MEDIA {
    CdMediaNone = 0,
    CdMediaAudio,               /* Type-1: audio CD, GET CONFIGURATION may hang */
    CdMediaData,
    CdMediaDvd
} CD_MEDIA;

typedef struct _CD_DEVICE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;        /* classpnp */
    IO_REMOVE_LOCK  RemoveLock;
    KSPIN_LOCK      Lock;
    KTIMER          PowerTimer;
    KDPC            PowerDpc;
    ULONG           DvdRegion;          /* DefaultDvdRegion */
    ULONG           TimeoutValue;
    ULONG           RestorePerfAtCount;
    ULONG           OperationCount;
    CD_MEDIA        Media;
    BOOLEAN         ZeroPowerEnabled;   /* ZeroPowerODDSetPower */
    BOOLEAN         InZeroPower;
    BOOLEAN         NoTypeOneGetConfig;
    BOOLEAN         NonMmcVendorProfile;
    BOOLEAN         McnEnabled;
    BOOLEAN         McnDisabled;
    BOOLEAN         AutoRunDisabled;
    BOOLEAN         WriteCacheOverride;
    BOOLEAN         UserRemovalPolicy;
} CD_DEVICE, *PCD_DEVICE;

static CD_DEVICE g_Cd;

/* ------------------------------------------------------------------ */
/* Zero-power ODD                                                     */
/* ------------------------------------------------------------------ */

/*
 * Taking an optical drive to zero watts is the distinguishing feature here. Both
 * directions are logged, because bringing the drive back takes seconds and the
 * user sees that delay.
 * GAP: the actual power sequencing and the timeout that triggers it.
 */
static NTSTATUS
CdSetZeroPower(_Inout_ PCD_DEVICE Device, _In_ BOOLEAN Enable)
{
    if (!Device->ZeroPowerEnabled) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    if (Enable == Device->InZeroPower) {
        return STATUS_SUCCESS;
    }

    if (Enable) {
        /* "Zero Power ODD power on stop." */
        Device->InZeroPower = TRUE;
        (VOID)g_MsgZeroPowerOff;
    } else {
        /* "Zero Power ODD power on start." - this is the slow direction. */
        Device->InZeroPower = FALSE;
        (VOID)g_MsgZeroPowerOn;
    }

    (VOID)g_ValueZeroPowerOdd;
    (VOID)g_ProviderName;
    return STATUS_SUCCESS;
}

static VOID
CdPowerIdleDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID Arg1, _In_opt_ PVOID Arg2)
{
    PCD_DEVICE device = (PCD_DEVICE)Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    if (device != NULL && device->OperationCount == 0) {
        (VOID)CdSetZeroPower(device, TRUE);
    }
}

/* ------------------------------------------------------------------ */
/* Device compliance workarounds                                     */
/* ------------------------------------------------------------------ */

/*
 * Three separate workarounds for drives that do not follow MMC. Audio CDs are
 * the usual offender: GET CONFIGURATION on a Type-1 device can hang, so it is
 * skipped.
 * GAP: the detection conditions.
 */
static BOOLEAN
CdShouldIssueGetConfig(_In_ PCD_DEVICE Device)
{
    if (Device->Media == CdMediaAudio && Device->NoTypeOneGetConfig) {
        return FALSE;
    }
    return TRUE;
}

static ULONG
CdSelectProfile(_In_ PCD_DEVICE Device)
{
    if (Device->NonMmcVendorProfile) {
        return 0xFFFF;              /* vendor specific profile */
    }
    switch (Device->Media) {
    case CdMediaAudio:
        return 0x0008;              /* CD-Audio profile */
    case CdMediaDvd:
        return 0x0010;              /* DVD-ROM profile */
    case CdMediaData:
        return 0x0009;              /* CD-ROM profile */
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Region code                                                       */
/* ------------------------------------------------------------------ */

/*
 * The DVD region can only be changed a few times, so the driver caches the
 * current value instead of asking the drive every time.
 * GAP: where the cache is persisted.
 */
static NTSTATUS
CdSetDvdRegion(_Inout_ PCD_DEVICE Device, _In_ ULONG Region)
{
    if (Region > 8) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    Device->DvdRegion = Region;
    (VOID)g_ValueDefaultRegion;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Cache and removal policy                                          */
/* ------------------------------------------------------------------ */

/*
 * Optical drives normally run with the write cache OFF; the override exists for
 * the few that do not.
 */
static BOOLEAN
CdWriteCacheEnabled(_In_ PCD_DEVICE Device)
{
    if (Device->WriteCacheOverride) {
        return TRUE;
    }
    return FALSE;                   /* the optical default */
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
CdDeviceControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCD_DEVICE device = (PCD_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(stack);

    device->OperationCount++;

    /* GAP: the CD/DVD specific IOCTLs (TOC, track info, region, speed). */

    if (device->OperationCount > 0) {
        device->OperationCount--;
    }
    if (device->OperationCount >= device->RestorePerfAtCount &&
        device->RestorePerfAtCount != 0) {
        /* RestorePerfAtCount reached: re-enable the performance settings. */
        device->OperationCount = 0;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI
CdPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PCD_DEVICE device = (PCD_DEVICE)DeviceObject->DeviceExtension;

    if (device->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(device->LowerDevice, Irp);
    }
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

    RtlZeroMemory(&g_Cd, sizeof(g_Cd));
    KeInitializeSpinLock(&g_Cd.Lock);
    IoInitializeRemoveLockEx(&g_Cd.RemoveLock, CD_POOL_TAG, 0, 1, sizeof(IO_REMOVE_LOCK));
    KeInitializeTimer(&g_Cd.PowerTimer);
    KeInitializeDpc(&g_Cd.PowerDpc, CdPowerIdleDpc, &g_Cd);

    status = IoCreateDevice(DriverObject, sizeof(CD_DEVICE), NULL,
                            FILE_DEVICE_CD_ROM, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Cd.Self = deviceObject;
    deviceObject->DeviceExtension = &g_Cd;

    /* Defaults; the registry values override them. */
    g_Cd.ZeroPowerEnabled = TRUE;
    g_Cd.NoTypeOneGetConfig = TRUE;
    g_Cd.NonMmcVendorProfile = FALSE;
    g_Cd.TimeoutValue = 10;
    g_Cd.RestorePerfAtCount = 0;
    g_Cd.UserRemovalPolicy = TRUE;
    g_Cd.Media = CdMediaData;
    (VOID)CdSetDvdRegion(&g_Cd, 1);

    /* KMDF registration is a GAP: wdf.h is not in this DDK header set, so
     * WdfDriverCreate / WdfDeviceCreate are recorded rather than approximated. */

    (VOID)&CdShouldIssueGetConfig;
    (VOID)&CdSelectProfile;
    (VOID)&CdWriteCacheEnabled;
    (VOID)g_ValueMcnEnable;
    (VOID)g_ValueMcnDisable;
    (VOID)g_ValueAutoRun;
    (VOID)g_ValueTimeout;
    (VOID)g_ValueNoTypeOne;
    (VOID)g_ValueNonMmc;
    (VOID)g_ValueRestorePerf;
    (VOID)g_ValueRemovalPolicy;
    (VOID)g_ValueWriteCache;
    (VOID)PoRegisterPowerSettingCallback;
    (VOID)IoRegisterPlugPlayNotification;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = CdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = CdPassThrough;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = CdDeviceControl;
    return STATUS_SUCCESS;
}