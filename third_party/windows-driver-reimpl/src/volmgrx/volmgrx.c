/*
 * volmgrx.c — Clean-room C reimplementation of Microsoft's volmgrx.sys
 *             ("Volume Manager Extension Driver", 431 KB)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape: FileDescription "Volume Manager Extension Driver"; exactly one import, ntoskrnl. Strings include PrimaryPackId, PendingPrimaryPackId, and a KSR registry
 *    subkey with a timestamp.
 * 2. Volume management has two layers here: volmgr holds the core - the volume table and mounting - and this extends it with dynamic disks, providing simple,
 *    spanned, striped, mirrored and RAID-5 volumes. So this is Windows' TRADITIONAL software RAID, predating Storage Spaces by a decade.
 * 3. PrimaryPackId and PendingPrimaryPackId are a two-phase configuration commit. The disk group's configuration must reach every disk before the primary copy
 *    switches, or a failure midway leaves the group unreadable - the same transactional discipline as CLFS and spaceport's journal, applied to the metadata of
 *    metadata.
 * 4. Configuration is written to EVERY dynamic disk, four copies for a four-disk group, and that redundancy matters more than data redundancy: losing data can be
 *    recovered from backup, while losing the configuration makes the whole group unreadable even though every byte is intact. Metadata needs more protection
 *    than data - the same reasoning as NTFS's $MFTMirr and ReFS's duplicated trees.
 * 5. The KSR subkey and KsrTime deserve an honest note. KSR as an API set means the protected messaging channel this project has seen in EhStorClass, tpm, NTFS
 *    and fvevol, but here it is a REGISTRY subkey, not an import - so it is a different concept wearing the same letters, most likely a key or signature record
 *    for identifying volumes. It is recorded as a gap rather than guessed, exactly as wtd's abbreviation was.
 * 6. The comparison with Storage Spaces is the useful part. Dynamic disks cannot expand after creation, have no thin provisioning and no tiering; Storage Spaces
 *    fixes all three via a redesign. Yet dynamic disks were never removed, because enterprises still run them - the fifth case of two generations coexisting in
 *    this project, after SerCx/SerCx2, NdisCap/PktMon, serial.sys/SerCx and mrxsmb/mrxsmb20. The reason is always the same: the old thing still works.
 * 7. Skeleton-level.
 *
 * Documented gaps (marked inline):
 *  - The configuration database format.
 *  - Volume signatures and identification.
 *  - RAID-5 parity handling.
 *  - The volmgr interface.
 *  - The actual meaning of the KSR key.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_INSUFFICIENT_RESOURCES
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif
#ifndef STATUS_DISK_CORRUPT_ERROR
#define STATUS_DISK_CORRUPT_ERROR ((NTSTATUS)0xC0000032L)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif
#ifndef POOL_FLAG_NON_PAGED
#define POOL_FLAG_NON_PAGED 0x00000040u
#endif

/* Not declared by the MinGW DDK headers (project convention). */
NTKERNELAPI PVOID ExAllocatePool2(ULONG64, SIZE_T, ULONG);

#define VM_POOL_TAG 0x7872676du   /* 'mgrx' */
#define VM_MAX_DISKS 4
#define VM_MAX_VOLUMES 4

/* Observed strings. */
static const WCHAR g_ValuePrimaryPack[] = L"PrimaryPackId";
static const WCHAR g_ValuePendingPack[] = L"PendingPrimaryPackId";
static const WCHAR g_KsrKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\VolMgrX\\KSR";
static const WCHAR g_ValueKsrTime[] = L"KsrTime";
static const WCHAR g_ServiceKey[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\VolMgrX";
static const WCHAR g_ValueTestMode[] = L"TestMode";
static const WCHAR g_DriverName[] = L"volmgrx";

/* The five dynamic-disk volume types. */
typedef enum _VM_VOLUME_TYPE {
    VmSimple = 0,
    VmSpanned,                      /* one volume across several disks, concatenated */
    VmStriped,                      /* RAID 0: interleaved, no redundancy */
    VmMirrored,                     /* RAID 1 */
    VmRaid5                         /* parity */
} VM_VOLUME_TYPE;

typedef struct _VM_DISK {
    ULONG       DiskId;
    ULONG64     SizeInSectors;
    ULONG64     Signature;          /* identifies the disk as a member of this group */
    BOOLEAN     HasConfigCopy;      /* every dynamic disk carries the group configuration */
    BOOLEAN     Present;
} VM_DISK, *PVM_DISK;

typedef struct _VM_VOLUME {
    ULONG           VolumeId;
    VM_VOLUME_TYPE  Type;
    ULONG           MemberCount;
    ULONG64         SizeInSectors;
    ULONG           Writes;
    BOOLEAN         Degraded;
} VM_VOLUME, *PVM_VOLUME;

typedef struct _VM_STATE {
    PDEVICE_OBJECT  Self;
    KSPIN_LOCK      Lock;
    VM_DISK         Disks[VM_MAX_DISKS];
    ULONG           DiskCount;
    VM_VOLUME       Volumes[VM_MAX_VOLUMES];
    ULONG           VolumeCount;
    ULONG64         PrimaryPackId;
    ULONG64         PendingPackId;
    ULONG64         KsrTime;
    ULONG           ConfigCommits;
    ULONG           ConfigRollbacks;   /* the commit failed and the old pack stayed */
    ULONG           ConfigCopies;
    ULONG           ParityWrites;
    BOOLEAN         TestMode;
    EX_RUNDOWN_REF  Rundown;
} VM_STATE, *PVM_STATE;

static VM_STATE g_Vm;

/* ------------------------------------------------------------------ */
/* Disks and configuration                                           */
/* ------------------------------------------------------------------ */

/*
 * Every dynamic disk carries a copy of the group configuration, and a commit writes the pending id to all of them before making it primary. Losing the
 * configuration makes the group unreadable even when every sector of data is intact, so it is protected harder than the data.
 * GAP: the configuration database format and the on-disk private header.
 */
static NTSTATUS
VmAddDisk(_Inout_ PVM_STATE State, _In_ ULONG64 SizeInSectors, _In_ ULONG64 Signature,
          _Out_ PULONG DiskId)
{
    KIRQL irql;
    PVM_DISK disk;

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->DiskCount >= VM_MAX_DISKS) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    disk = &State->Disks[State->DiskCount++];
    RtlZeroMemory(disk, sizeof(*disk));
    disk->DiskId = State->DiskCount;
    disk->SizeInSectors = SizeInSectors;
    disk->Signature = Signature;
    disk->HasConfigCopy = TRUE;     /* one copy per member, so any member can rebuild the group */
    disk->Present = TRUE;
    State->ConfigCopies++;
    *DiskId = disk->DiskId;
    KeReleaseSpinLock(&State->Lock, irql);

    (VOID)g_ValuePrimaryPack;
    (VOID)g_ServiceKey;
    (VOID)g_DriverName;
    return STATUS_SUCCESS;
}

/*
 * Two-phase commit: stage the pending id, write it everywhere, then promote. If any member cannot be written the promotion does not happen and the old primary
 * remains valid - which is the whole reason a pending value exists at all.
 */
static NTSTATUS
VmCommitConfiguration(_Inout_ PVM_STATE State, _In_ ULONG64 NewPackId, _In_ BOOLEAN AllMembersWritable)
{
    State->PendingPackId = NewPackId;
    (VOID)g_ValuePendingPack;

    if (!AllMembersWritable) {
        /* Roll back: the pending id is discarded and the primary is untouched. */
        State->PendingPackId = 0;
        State->ConfigRollbacks++;
        return STATUS_UNSUCCESSFUL;
    }

    /* Promote only now that every copy is written. */
    State->PrimaryPackId = State->PendingPackId;
    State->PendingPackId = 0;
    State->ConfigCommits++;
    (VOID)g_ValuePrimaryPack;
    return STATUS_SUCCESS;
}

static NTSTATUS
VmReadConfiguration(_Inout_ PVM_STATE State, _Out_ PULONG64 PackId, _Out_ PULONG CopiesUsed)
{
    ULONG i;
    ULONG available = 0;

    for (i = 0; i < State->DiskCount; i++) {
        if (State->Disks[i].Present && State->Disks[i].HasConfigCopy) {
            available++;
        }
    }
    if (available == 0) {
        /* No configuration anywhere: the group cannot be assembled at all. */
        return STATUS_DISK_CORRUPT_ERROR;
    }
    *PackId = State->PrimaryPackId;
    *CopiesUsed = available;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Volumes                                                           */
/* ------------------------------------------------------------------ */

/*
 * Five volume types over the same disk set. Note what dynamic disks cannot do: a volume cannot be extended once created, there is no thin provisioning and no
 * tiering - the three things Storage Spaces was built to fix.
 */
static NTSTATUS
VmCreateVolume(_Inout_ PVM_STATE State, _In_ VM_VOLUME_TYPE Type, _In_ ULONG MemberCount,
               _Out_ PULONG VolumeId)
{
    KIRQL irql;
    PVM_VOLUME volume;

    if (Type > VmRaid5 || MemberCount == 0) {
        return STATUS_INVALID_PARAMETER;
    }
    /* Redundancy needs members: a mirror needs two, parity needs three. */
    if ((Type == VmMirrored || Type == VmStriped || Type == VmSpanned) && MemberCount < 2) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Type == VmRaid5 && MemberCount < 3) {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&State->Lock, &irql);
    if (State->VolumeCount >= VM_MAX_VOLUMES) {
        KeReleaseSpinLock(&State->Lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    volume = &State->Volumes[State->VolumeCount++];
    RtlZeroMemory(volume, sizeof(*volume));
    volume->VolumeId = State->VolumeCount;
    volume->Type = Type;
    volume->MemberCount = MemberCount;
    *VolumeId = volume->VolumeId;
    KeReleaseSpinLock(&State->Lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
VmWrite(_Inout_ PVM_STATE State, _In_ ULONG VolumeId, _In_ ULONG64 Sectors)
{
    ULONG i;

    if (Sectors == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (i = 0; i < State->VolumeCount; i++) {
        PVM_VOLUME volume = &State->Volumes[i];

        if (volume->VolumeId != VolumeId) {
            continue;
        }
        if (volume->Type == VmStriped && volume->Degraded) {
            /* A stripe has no redundancy: a missing member makes the volume unreadable, not degraded. */
            return STATUS_DISK_CORRUPT_ERROR;
        }
        if (volume->Type == VmRaid5) {
            /* Parity requires reading the old data and parity first. */
            State->ParityWrites++;
        }
        volume->Writes++;
        volume->SizeInSectors += Sectors;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

/* ------------------------------------------------------------------ */
/* Volume identification                                             */
/* ------------------------------------------------------------------ */

/*
 * Each volume carries a recognition record so that a volume arriving on a new system is identified as its own rather than as a stranger. The registry key is named
 * KSR, which is NOT the KSR API set this project has seen elsewhere - the letters coincide, the meaning does not, and the exact expansion is recorded as a gap.
 */
static NTSTATUS
VmStampVolume(_Inout_ PVM_STATE State, _In_ ULONG64 Now)
{
    State->KsrTime = Now;
    (VOID)g_KsrKey;
    (VOID)g_ValueKsrTime;
    return STATUS_SUCCESS;
}

static VOID
VmSetTestMode(_Inout_ PVM_STATE State, _In_ BOOLEAN Enabled)
{
    State->TestMode = Enabled;
    (VOID)g_ValueTestMode;
}

/* ------------------------------------------------------------------ */
/* Entry                                                             */
/* ---------------------------------------------------------------- */static NTSTATUS NTAPI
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
    ULONG diskId = 0;
    ULONG volumeId = 0;
    ULONG64 packId = 0;
    ULONG copies = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g_Vm, sizeof(g_Vm));
    KeInitializeSpinLock(&g_Vm.Lock);
    ExInitializeRundownProtection(&g_Vm.Rundown);

    status = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_DISK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &deviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    g_Vm.Self = deviceObject;

    /* Three disks, a mirrored volume, a configuration commit that succeeds, then one that must roll back. */
    (VOID)VmAddDisk(&g_Vm, 1000000, 0x1111, &diskId);
    (VOID)VmAddDisk(&g_Vm, 1000000, 0x2222, &diskId);
    (VOID)VmAddDisk(&g_Vm, 1000000, 0x3333, &diskId);
    (VOID)VmCreateVolume(&g_Vm, VmMirrored, 2, &volumeId);
    (VOID)VmCommitConfiguration(&g_Vm, 0xABCD, TRUE);
    (VOID)VmCommitConfiguration(&g_Vm, 0xEF01, FALSE);   /* rolled back */
    (VOID)VmReadConfiguration(&g_Vm, &packId, &copies);
    (VOID)VmWrite(&g_Vm, volumeId, 2048);
    (VOID)VmStampVolume(&g_Vm, 0x1000);
    VmSetTestMode(&g_Vm, FALSE);

    /* The configuration database, the volume signatures and the RAID-5 engine are GAPs: the VolMgr internals are undocumented, so they are recorded rather than
     * stubbed. */

    DriverObject->MajorFunction[IRP_MJ_CREATE] = VmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VmPassThrough;
    return STATUS_SUCCESS;
}