/*
 * volmgr.c — Clean-room C reimplementation of Microsoft's volmgr.sys
 *            ("Volume Manager Driver", 139 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Volume Manager Driver"; two DLLs - ntoskrnl and WMILIB.
 * 2. It is the layer that creates \Device\HarddiskVolumeN - exactly the names FsDepends (round 259) tracks
 *    dependencies for. The stack runs disk driver, then volmgr creating the volume devices, then volmgrx for dynamic
 *    volumes, then the file systems. So this is the bridge from "physical disk" to "file system".
 * 3. "Dynamic volumes not supported" is the string that reveals the boundary: dynamic volumes - spanned, striped,
 *    mirrored, RAID-5 - belong to volmgrx, and if that is absent or the metadata is corrupt, this driver says so
 *    plainly instead of silently doing nothing. Failures deserve names, the same principle as cdfs refusing writes and
 *    3ware tracing seventeen categories.
 * 4. The Hotplug family is a security design and the most interesting part of this file. HotplugSecurityDescriptor,
 *    HotplugSecureOpen and Deny_Execute together say that a newly inserted disk gets a specific security descriptor
 *    with EXECUTE explicitly denied - because removable media is an attack surface, and a crafted volume should not be
 *    able to get code run from it automatically. That is default-deny applied to storage, and importantly it is
 *    enforced IN THE DRIVER, so bypassing a user-mode service does not remove it.
 * 5. GptAttributeRevertEntries points at a table of GPT attributes to clear. Each GPT partition carries 64 bits of
 *    attributes - read-only, hidden, no-automount, required - and vendors set them wrongly, so the driver needs a way
 *    to revert. Firmware data is not trusted; the same theme as CmBatt validating ACPI readings and bthmini checking
 *    HCI event lengths.
 * 6. Architecturally this is where the namespace begins: disk, then partition (HarddiskVolumeN, created here), then
 *    volume (C: as a symbolic link to it), then files. Before this point everything is sectors; after it everything is
 *    files. Compare vdrvroot (round 258), which invents DEVICES - here we invent VOLUMES, a different naming layer.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The full partition table parse.
 *  - When volumes are mounted.
 *  - The content of the hotplug security descriptor.
 *  - The GPT revert rules.
 *  - The interface to volmgrx.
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

#define VM_POOL_TAG 0x676d6c76u   /* 'vlmg' */
#define VM_MAX_VOLUMES 8

/* Observed strings. */
static const WCHAR g_VolumeName[] = L"\\Device\\HarddiskVolume";
static const WCHAR g_VolumeNameFormat[] = L"\\Device\\HarddiskVolume%d";
static const WCHAR g_NoDynamic[] = L"Dynamic volumes not supported";
static const WCHAR g_ValueGptRevert[] = L"GptAttributeRevertEntries";
static const WCHAR g_ValueHotplugSd[] = L"HotplugSecurityDescriptor";
static const WCHAR g_ValueHotplugSecureOpen[] = L"HotplugSecureOpen";
static const WCHAR g_ValueDenyExecute[] = L"Deny_Execute";
static const WCHAR g_StorageKey[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\Storage";

/* Partition table formats. */
typedef enum _VM_PARTITION_STYLE {
    VmStyleMbr = 0,
    VmStyleGpt
} VM_PARTITION_STYLE;

/* A volume: one partition seen as a device. */
typedef struct _VM_VOLUME {
    ULONG               VolumeNumber;
    ULONG               DiskNumber;
    ULONG               PartitionNumber;
    VM_PARTITION_STYLE  Style;
    ULONG64             StartLba;
    ULONG64             SectorCount;
    ULONG64             GptAttributes;
    ULONG               GptAttributesReverted;
    BOOLEAN             Hotplug;        /* arrived after boot: execute is denied */
    BOOLEAN             ExecuteDenied;
    BOOLEAN             Mounted;
} VM_VOLUME, *PVM_VOLUME;

typedef struct _VM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VM_VOLUME       Volumes[VM_MAX_VOLUMES];
    ULONG           VolumeCount;
    ULONG           GptVolumes;
    ULONG           MbrVolumes;
    ULONG           HotplugVolumes;
    ULONG           DynamicVolumeRequests;   /* and refusals */
    BOOLEAN         SecureOpenEnabled;
    EX_RUNDOWN_REF  Rundown;
} VM_STATE, *PVM_STATE;

static VM_STATE g_Vm;

/* ------------------------------------------------------------------ */
/* Volumes                                                           */
/* ------------------------------------------------------------------ */

/*
 * Every partition becomes a device with a number, and that number is what everything above refers to. Creating it is
 * the whole job: before this point the world is sectors, after it the world is volumes.
 * GAP: the partition table read and the PDO creation.
 */
static NTSTATUS
VmCreateVolume(_Inout_ PVM_STATE State, _In_ ULONG DiskNumber, _In_ ULONG PartitionNumber,
               _In_ VM_PARTITION_STYLE Style, _In_ ULONG64 StartLba, _In_ ULONG64 SectorCount,
               _In_ BOOLEAN Hotplug, _Out_ PULONG VolumeNumber)
{
    KIRQL irql;
    PVM_VOLUME volume;

    if (SectorCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VolumeCount >= VM_MAX_VOLUMES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    volume = &State->Volumes[State->VolumeCount++];
    RtlZeroMemory(volume, sizeof(*volume));
    volume->VolumeNumber = State->VolumeCount;
    volume->DiskNumber = DiskNumber;
    volume->PartitionNumber = PartitionNumber;
    volume->Style = Style;
    volume->StartLba = StartLba;
    volume->SectorCount = SectorCount;
    volume->Hotplug = Hotplug;
    if (Style == VmStyleGpt) {
        State->GptVolumes++;
    } else {
        State->MbrVolumes++;
    }
    if (Hotplug) {
        State->HotplugVolumes++;
    }
    KeReleaseSpinLock(&State->Lock, irql);

    *VolumeNumber = volume->VolumeNumber;
    (VOID)g_VolumeName;
    (VOID)g_VolumeNameFormat;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Hotplug security                                                  */
/* ------------------------------------------------------------------ */

/*
 * A disk inserted after boot is treated as hostile: its volumes get a security descriptor that denies execute, so a
 * crafted volume cannot get code run from it automatically. This is enforced here, in the driver, so no user-mode
 * component can turn it off by being bypassed.
 * GAP: the security descriptor itself and the assignment.
 */
static NTSTATUS
VmApplyHotplugSecurity(_Inout_ PVM_STATE State, _In_ ULONG VolumeNumber)
{
    ULONG i;

    for (i = 0; i < State->VolumeCount; i++) {
        PVM_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeNumber != VolumeNumber) {
            continue;
        }
        if (!volume->Hotplug) {
            return STATUS_SUCCESS;          /* boot volumes keep normal rights */
        }
        if (!State->SecureOpenEnabled) {
            return STATUS_UNSUCCESSFUL;     /* policy off: nothing applied */
        }
        volume->ExecuteDenied = TRUE;       /* Deny_Execute */
        (VOID)g_ValueHotplugSd;
        (VOID)g_ValueHotplugSecureOpen;
        (VOID)g_ValueDenyExecute;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* GPT attributes                                                    */
/* ------------------------------------------------------------------ */

/*
 * Every GPT partition carries 64 attribute bits - read-only, hidden, no-automount, required - and vendors set them
 * wrongly often enough that a revert table exists. Reverting a "required" bit someone set by mistake is what keeps a
 * healthy disk from being treated as a system disk it is not.
 */
static NTSTATUS
VmRevertGptAttributes(_Inout_ PVM_STATE State, _In_ ULONG VolumeNumber, _In_ ULONG64 BadBits)
{
    ULONG i;

    if (BadBits == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VolumeCount; i++) {
        PVM_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeNumber != VolumeNumber) {
            continue;
        }
        if (volume->Style != VmStyleGpt) {
            return STATUS_UNSUCCESSFUL;     /* MBR has no attributes */
        }
        volume->GptAttributes &= ~BadBits;
        volume->GptAttributesReverted++;
        (VOID)g_ValueGptRevert;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Dynamic volumes                                                   */
/* ------------------------------------------------------------------ */

/*
 * Dynamic volumes belong to volmgrx. When that is missing the request is refused with a name rather than ignored, so the
 * user learns why their disk did not mount.
 */
static NTSTATUS
VmRequestDynamicVolume(_Inout_ PVM_STATE State)
{
    State->DynamicVolumeRequests++;
    (VOID)g_NoDynamic;
    (VOID)g_StorageKey;
    return STATUS_UNSUCCESSFUL;
}

/* ------------------------------------------------------------------ */
/* Mount                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS
VmMount(_Inout_ PVM_STATE State, _In_ ULONG VolumeNumber)
{
    ULONG i;

    for (i = 0; i < State->VolumeCount; i++) {
        if (State->Volumes[i].VolumeNumber == VolumeNumber) {
            State->Volumes[i].Mounted = TRUE;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
VmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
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
    ULONG volumeNumber = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vm, sizeof(g_Vm));
    KeInitializeSpinLock(&g_Vm.Lock);
    ExInitializeRundownProtection(&g_Vm.Rundown);
    g_Vm.SecureOpenEnabled = TRUE;

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vm.Self = deviceObject;

    /* An EFI system partition from boot, then a USB stick arriving later: execute denied on the second. */
    (VOID)VmCreateVolume(&g_Vm, 0, 1, VmStyleGpt, 2048, 204800, FALSE, &volumeNumber);
    (VOID)VmRevertGptAttributes(&g_Vm, volumeNumber, 0x8000000000000000ULL);
    (VOID)VmMount(&g_Vm, volumeNumber);

    (VOID)VmCreateVolume(&g_Vm, 1, 1, VmStyleMbr, 63, 4096000, TRUE, &volumeNumber);
    (VOID)VmApplyHotplugSecurity(&g_Vm, volumeNumber);
    (VOID)VmRequestDynamicVolume(&g_Vm);

    /* The I/O manager registration and the volmgrx interface are GAPs: the volume manager headers are not in this
     * header set, so they are recorded rather than stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VmPassThrough;
    return STATUS_SUCCESS;
}