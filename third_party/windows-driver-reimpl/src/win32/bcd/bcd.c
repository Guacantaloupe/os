/*
 * bcd.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 75, forwarders 0, EAT slots 75, ordinal-only 0
 */

typedef struct _BCD_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} BCD_EXPORT;

const char* const g_BCD_ModuleName = "bcd.dll";
const int g_BCD_NamedCount = 75;
const int g_BCD_SlotCount = 75;

const BCD_EXPORT g_BCD_Exports[] = {
    { "BcdCloseObject", 0 },
    { "BcdCloseStore", 0 },
    { "BcdCopyObject", 0 },
    { "BcdCopyObjectEx", 0 },
    { "BcdCopyObjects", 0 },
    { "BcdCreateObject", 0 },
    { "BcdCreateStore", 0 },
    { "BcdDeleteElement", 0 },
    { "BcdDeleteObject", 0 },
    { "BcdDeleteObjectReferences", 0 },
    { "BcdDeleteSystemStore", 0 },
    { "BcdEnumerateAndUnpackElements", 0 },
    { "BcdEnumerateElementTypes", 0 },
    { "BcdEnumerateElements", 0 },
    { "BcdEnumerateElementsWithFlags", 0 },
    { "BcdEnumerateObjects", 0 },
    { "BcdExportStore", 0 },
    { "BcdExportStoreEx", 0 },
    { "BcdFlushStore", 0 },
    { "BcdForciblyUnloadStore", 0 },
    { "BcdGetElementData", 0 },
    { "BcdGetElementDataWithFlags", 0 },
    { "BcdGetSystemStorePath", 0 },
    { "BcdImportStore", 0 },
    { "BcdImportStoreWithFlags", 0 },
    { "BcdMarkAsSystemStore", 0 },
    { "BcdMigrateObjectElementValues", 0 },
    { "BcdOpenObject", 0 },
    { "BcdOpenStore", 0 },
    { "BcdOpenStoreFromFile", 0 },
    { "BcdOpenSystemStore", 0 },
    { "BcdQueryObject", 0 },
    { "BcdSetElementData", 0 },
    { "BcdSetElementDataWithFlags", 0 },
    { "BcdSetLogging", 0 },
    { "BcdSetSystemStoreDevice", 0 },
    { "GUID_BAD_MEMORY_GROUP", 0 },
    { "GUID_BOOT_LOADER_SETTINGS_GROUP", 0 },
    { "GUID_CURRENT_BOOT_ENTRY", 0 },
    { "GUID_DEBUGGER_SETTINGS_GROUP", 0 },
    { "GUID_DEFAULT_BOOT_ENTRY", 0 },
    { "GUID_EMS_SETTINGS_GROUP", 0 },
    { "GUID_FIRMWARE_BOOTMGR", 0 },
    { "GUID_GLOBAL_SETTINGS_GROUP", 0 },
    { "GUID_HYPERVISOR_SETTINGS_GROUP", 0 },
    { "GUID_KERNEL_DEBUGGER_SETTINGS_GROUP", 0 },
    { "GUID_RESUME_LOADER_SETTINGS_GROUP", 0 },
    { "GUID_VHD_BOOT_OPTIONS", 0 },
    { "GUID_WINDOWS_BOOTMGR", 0 },
    { "GUID_WINDOWS_LEGACY_NTLDR", 0 },
    { "GUID_WINDOWS_MEMORY_TESTER", 0 },
    { "GUID_WINDOWS_OS_TARGET_TEMPLATE_EFI", 0 },
    { "GUID_WINDOWS_OS_TARGET_TEMPLATE_PCAT", 0 },
    { "GUID_WINDOWS_RESUME_TARGET_TEMPLATE_EFI", 0 },
    { "GUID_WINDOWS_RESUME_TARGET_TEMPLATE_PCAT", 0 },
    { "GUID_WINDOWS_SETUP_EFI", 0 },
    { "GUID_WINDOWS_SETUP_PCAT", 0 },
    { "GUID_WINDOWS_SETUP_RAMDISK_OPTIONS", 0 },
    { "PARTITION_BASIC_DATA_GUID", 0 },
    { "PARTITION_CLUSTER_GUID", 0 },
    { "PARTITION_ENTRY_UNUSED_GUID", 0 },
    { "PARTITION_LDM_DATA_GUID", 0 },
    { "PARTITION_LDM_METADATA_GUID", 0 },
    { "PARTITION_MSFT_RECOVERY_GUID", 0 },
    { "PARTITION_MSFT_RESERVED_GUID", 0 },
    { "PARTITION_MSFT_SNAPSHOT_GUID", 0 },
    { "PARTITION_SPACES_GUID", 0 },
    { "PARTITION_SYSTEM_GUID", 0 },
    { "SyspartDirectGetSystemDisk", 0 },
    { "SyspartDirectGetSystemPartition", 0 },
    { "SyspartDirectSetSystemDevice", 0 },
    { "SyspartGetPhysicalPartitions", 0 },
    { "SyspartGetSystemDisk", 0 },
    { "SyspartGetSystemPartition", 0 },
    { "SyspartIsSpace", 0 },
};

const int g_BCD_ExportCount = 75;
