/*
 * virtdisk.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 29, forwarders 0, EAT slots 29, ordinal-only 0
 */

typedef struct _VIRTDISK_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} VIRTDISK_EXPORT;

const char* const g_VIRTDISK_ModuleName = "virtdisk.dll";
const int g_VIRTDISK_NamedCount = 29;
const int g_VIRTDISK_SlotCount = 29;

const VIRTDISK_EXPORT g_VIRTDISK_Exports[] = {
    { "AddVirtualDiskParent", 0 },
    { "ApplySnapshotVhdSet", 0 },
    { "AttachVirtualDisk", 0 },
    { "BreakMirrorVirtualDisk", 0 },
    { "CompactVirtualDisk", 0 },
    { "CompleteForkVirtualDisk", 0 },
    { "CreateVirtualDisk", 0 },
    { "DeleteSnapshotVhdSet", 0 },
    { "DeleteVirtualDiskMetadata", 0 },
    { "DetachVirtualDisk", 0 },
    { "EnumerateVirtualDiskMetadata", 0 },
    { "ExpandVirtualDisk", 0 },
    { "ForkVirtualDisk", 0 },
    { "GetAllAttachedVirtualDiskPhysicalPaths", 0 },
    { "GetStorageDependencyInformation", 0 },
    { "GetVirtualDiskInformation", 0 },
    { "GetVirtualDiskMetadata", 0 },
    { "GetVirtualDiskOperationProgress", 0 },
    { "GetVirtualDiskPhysicalPath", 0 },
    { "MergeVirtualDisk", 0 },
    { "MirrorVirtualDisk", 0 },
    { "ModifyVhdSet", 0 },
    { "OpenVirtualDisk", 0 },
    { "QueryChangesVirtualDisk", 0 },
    { "RawSCSIVirtualDisk", 0 },
    { "ResizeVirtualDisk", 0 },
    { "SetVirtualDiskInformation", 0 },
    { "SetVirtualDiskMetadata", 0 },
    { "TakeSnapshotVhdSet", 0 },
};

const int g_VIRTDISK_ExportCount = 29;
