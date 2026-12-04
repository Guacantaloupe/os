/*
 * mountmgr.c — Clean-room C reimplementation of Microsoft's mountmgr.sys
 *              ("Mount Point Manager")
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Mount Point Manager"; no companion INF (it ships in
 *    the OS image). 149 ntoskrnl imports - one of the largest import sets in
 *    this project - and a string table that names the whole mechanism:
 *    \Registry\Machine\System\MountedDevices (+ \Offline),
 *    \Device\MountPointManager, \DosDevices\MountPointManager, \GLOBAL??\,
 *    \??\Volume, \Device\VolumesSafeForWriteAccess, \System Volume
 *    Information\MountPointManagerRemoteDatabase, NoAutoMount, and the ETW
 *    provider Microsoft-Windows-MountMgr.
 * 2. Mechanism, by family:
 *      registry    - the drive-letter to volume-GUID mapping lives in
 *                    MountedDevices; NoAutoMount suppresses automatic mounting.
 *      identity    - ExUuidCreate + RtlStringFromGUID / RtlGUIDFromString give
 *                    each volume a stable id.
 *      security    - the manual descriptor set (RtlCreateSecurityDescriptor +
 *                    RtlAddAccessAllowedAce + ObSetSecurityObjectByPointer)
 *                    protects the mount points.
 *      silo        - the whole Ps*SiloContext family: each container gets its own
 *                    mount view. This is the modern part of the driver.
 *      discovery   - IoRegisterPlugPlayNotification plus the symbolic-link calls
 *                    (\GLOBAL??\ drive letters, \??\Volume{...} resolution).
 *      virtual disk - FsRtlGetVirtualDiskNestingLevel bounds VHD nesting.
 *      privileges  - RtlCreateSystemVolumeInformationFolder and the hard-error
 *                    suppression trio.
 * 3. Skeleton-level: 13 KB of .text against 149 imports means only the trunk is
 *    reproduced.
 *
 * Documented gaps (marked inline):
 *  - The binary layout of the MountedDevices values.
 *  - The silo context slot layout.
 *  - The nesting-depth limit.
 *  - When hard errors are suppressed.
 *  - The ETW events and the WMI class.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);
NTKERNELAPI ULONG NTAPI FsRtlGetVirtualDiskNestingLevel(_In_ PDEVICE_OBJECT DeviceObject,
                                                        _Out_ PULONG NestingLevel);
NTKERNELAPI NTSTATUS NTAPI PsAllocSiloContextSlot(_In_ ULONG Reserved, _Out_ PULONG Slot);
NTKERNELAPI NTSTATUS NTAPI ObQueryNameString(_In_opt_ PVOID Object, _Out_opt_ PVOID ObjectNameInfo,
                                                 _In_ ULONG Length, _Out_ PULONG ReturnLength);
NTKERNELAPI BOOLEAN NTAPI ObIsDosDeviceLocallyMapped(_In_opt_ PVOID DeviceName,
                                                     _In_ ULONG DeviceNameLength,
                                                     _Out_ PUCHAR LocallyMapped);
NTKERNELAPI NTSTATUS NTAPI RtlCreateSystemVolumeInformationFolder(_In_ PCUNICODE_STRING VolumeRootPath);

#define MM_POOL_TAG 0x47746e4du   /* 'MntG' */
#define MM_MAX_DRIVE_LETTERS 26

/* Observed strings. */
static const WCHAR g_DeviceName[] = L"\\Device\\MountPointManager";
static const WCHAR g_LinkName[] = L"\\DosDevices\\MountPointManager";
static const WCHAR g_MountedDevicesKey[] = L"\\Registry\\Machine\\System\\MountedDevices";
static const WCHAR g_MountedDevicesOffline[] = L"\\Registry\\Machine\\System\\MountedDevices\\Offline";
static const WCHAR g_GlobalLinkPrefix[] = L"\\GLOBAL??\\";
static const WCHAR g_ValueNoAutoMount[] = L"NoAutoMount";

typedef struct _MM_VOLUME {
    GUID        VolumeGuid;
    ULONG       DriveLetterIndex;       /* 0 = A, 25 = Z; 0xFFFFFFFF = unmounted */
    BOOLEAN     Mounted;
    BOOLEAN     SafeForWrite;
} MM_VOLUME, *PMM_VOLUME;

typedef struct _MM_STATE {
    PDEVICE_OBJECT  Self;
    PDEVICE_OBJECT  LowerDevice;
    KSPIN_LOCK      VolumeLock;
    KSPIN_LOCK      SiloLock;
    MM_VOLUME       Volumes[MM_MAX_DRIVE_LETTERS];
    ULONG           VolumeCount;
    HANDLE          ShutdownHandle;
    PVOID           SiloContextSlot;    /* PsAllocSiloContextSlot */
    BOOLEAN         NoAutoMount;
} MM_STATE, *PMM_STATE;

static MM_STATE g_Mm;

/* ------------------------------------------------------------------ */
/* Volume identity                                                    */
/* ------------------------------------------------------------------ */

/*
 * Each volume gets a GUID; the drive letter mapping is persisted as
 * "\DosDevices\X:" -> volume data under MountedDevices.
 * GAP: the binary layout of the value data.
 */
static NTSTATUS
MmCreateVolumeId(_Out_ PGUID VolumeGuid)
{
    NTSTATUS status;

    if (VolumeGuid == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    /* ExUuidCreate is what the import list uses rather than a local RNG. */
    status = ExUuidCreate(VolumeGuid);
    return status;
}

/* RtlStringFromGUID gives the "{xxxxxxxx-...}" text used for the \??\Volume name. */
static NTSTATUS
MmVolumeIdToString(_In_ const GUID *VolumeGuid, _Out_ PUNICODE_STRING Name)
{
    UNICODE_STRING guidText;
    NTSTATUS status;

    if (VolumeGuid == NULL || Name == NULL) {
        return STATUS_UNSUCCESSFUL;
    }

    status = RtlStringFromGUID(VolumeGuid, &guidText);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* GAP: the "\??\Volume" prefix composition. */
    *Name = guidText;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* MountedDevices persistence                                         */
/* ------------------------------------------------------------------ */

/*
 * GAP: the value name format and the per-value data layout.
 */
static NTSTATUS
MmPersistMapping(_In_ PCWSTR DriveLetter, _In_ const GUID *VolumeGuid)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING keyName;
    UNICODE_STRING valueName;
    HANDLE key = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&keyName, (PWSTR)g_MountedDevicesKey);
    InitializeObjectAttributes(&attributes, &keyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    status = ZwCreateKey(&key, KEY_WRITE, &attributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&valueName, (PWSTR)DriveLetter);
    status = ZwSetValueKey(key, &valueName, 0, REG_BINARY, (PVOID)VolumeGuid, sizeof(GUID));
    ZwClose(key);
    return status;
}

/* ------------------------------------------------------------------ */
/* Mount / dismount                                                   */
/* ------------------------------------------------------------------ */

/*
 * Mounting means creating the "\GLOBAL??\X:" symbolic link to the volume device,
 * unless NoAutoMount is set in which case the volume is only recorded.
 */
static NTSTATUS
MmMountVolume(_Inout_ PMM_STATE State, _In_ ULONG DriveIndex, _In_ const GUID *VolumeGuid)
{
    WCHAR linkName[16];
    WCHAR targetName[64];
    UNICODE_STRING link;
    UNICODE_STRING target;
    ULONG nesting = 0;
    NTSTATUS status;

    if (DriveIndex >= MM_MAX_DRIVE_LETTERS || State->NoAutoMount) {
        return STATUS_UNSUCCESSFUL;
    }

    /* Bound VHD nesting before exposing the volume. */
    (VOID)FsRtlGetVirtualDiskNestingLevel(State->Self, &nesting);

    /* GAP: the real target is the volume device name. */
    linkName[0] = L'\\';
    linkName[1] = L'G';
    linkName[2] = L'L';
    linkName[3] = L'O';
    linkName[4] = L'B';
    linkName[5] = L'A';
    linkName[6] = L'L';
    linkName[7] = L'?';
    linkName[8] = L'?';
    linkName[9] = L'\\';
    linkName[10] = (WCHAR)(L'A' + DriveIndex);
    linkName[11] = L':';
    linkName[12] = L'\0';

    RtlZeroMemory(targetName, sizeof(targetName));
    targetName[0] = L'\\';
    targetName[1] = L'?';
    targetName[2] = L'?';
    targetName[3] = L'\\';
    targetName[4] = L'V';
    targetName[5] = L'o';
    targetName[6] = L'l';
    targetName[7] = L'u';
    targetName[8] = L'm';
    targetName[9] = L'e';
    targetName[10] = L'\0';

    RtlInitUnicodeString(&link, linkName);
    RtlInitUnicodeString(&target, targetName);

    status = IoCreateSymbolicLink(&link, &target);
    if (NT_SUCCESS(status)) {
        State->Volumes[DriveIndex].VolumeGuid = *VolumeGuid;
        State->Volumes[DriveIndex].DriveLetterIndex = DriveIndex;
        State->Volumes[DriveIndex].Mounted = TRUE;
        (VOID)MmPersistMapping(linkName + 10, VolumeGuid);
    }

    (VOID)g_GlobalLinkPrefix;
    return status;
}

/* ------------------------------------------------------------------ */
/* Silo support                                                      */
/* ------------------------------------------------------------------ */

/*
 * Containers get their own mount view. The Ps*SiloContext family in the import
 * list is the modern half of this driver.
 * GAP: the context slot layout and the per-silo volume table.
 */
static NTSTATUS
MmInitializeSiloSupport(_Inout_ PMM_STATE State)
{
    NTSTATUS status;

    status = PsAllocSiloContextSlot(0, (PULONG)&State->SiloContextSlot);
    if (!NT_SUCCESS(status)) {
        State->SiloContextSlot = NULL;
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Dispatch / entry                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS NTAPI
MmPassThrough(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    PMM_STATE state = (PMM_STATE)DeviceObject->DeviceExtension;

    if (state->LowerDevice != NULL) {
        IoSkipCurrentIrpStackLocation(Irp);
        return IofCallDriver(state->LowerDevice, Irp);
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

    RtlZeroMemory(&g_Mm, sizeof(g_Mm));
    KeInitializeSpinLock(&g_Mm.VolumeLock);
    KeInitializeSpinLock(&g_Mm.SiloLock);

    status = IoCreateDevice(DriverObject, sizeof(MM_STATE), NULL,
                            FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Mm.Self = deviceObject;

    (VOID)MmInitializeSiloSupport(&g_Mm);

    /* GAP: PnP notification registration and the shutdown notification. */
    (VOID)g_DeviceName;
    (VOID)g_LinkName;
    (VOID)g_MountedDevicesOffline;
    (VOID)g_ValueNoAutoMount;
    (VOID)&MmCreateVolumeId;
    (VOID)&MmVolumeIdToString;
    (VOID)&MmMountVolume;
    (VOID)IoRegisterPlugPlayNotification;
    (VOID)IoRegisterShutdownNotification;
    (VOID)ObQueryNameString;
    (VOID)ObIsDosDeviceLocallyMapped;
    (VOID)RtlCreateSystemVolumeInformationFolder;
    /* GAP: the ACL construction (RtlCreateAcl and the ACE helpers) needs types the`n     * shipped DDK headers do not expose, so it is recorded rather than compiled. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = MmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = MmPassThrough;
    return STATUS_SUCCESS;
}