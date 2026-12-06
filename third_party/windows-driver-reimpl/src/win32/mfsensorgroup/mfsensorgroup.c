/*
 * mfsensorgroup.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 52, forwarders 0, EAT slots 52, ordinal-only 0
 */

typedef struct _MFSENSORGROUP_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MFSENSORGROUP_EXPORT;

const char* const g_MFSENSORGROUP_ModuleName = "mfsensorgroup.dll";
const int g_MFSENSORGROUP_NamedCount = 52;
const int g_MFSENSORGROUP_SlotCount = 52;

const MFSENSORGROUP_EXPORT g_MFSENSORGROUP_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "MFCheckProcessCapabilities", 0 },
    { "MFCleanupVirtualCameraEntries", 0 },
    { "MFCloneSensorProfile", 0 },
    { "MFCreateCameraControlMonitor", 0 },
    { "MFCreateCameraOcclusionStateMonitor", 0 },
    { "MFCreateConfigurationEntry", 0 },
    { "MFCreatePackageFamilyNameTag", 0 },
    { "MFCreatePassthroughTranslatedMediaType", 0 },
    { "MFCreateRelativePanelWatcher", 0 },
    { "MFCreateSensorActivityMonitor", 0 },
    { "MFCreateSensorDeviceBlobByObject", 0 },
    { "MFCreateSensorGroup", 0 },
    { "MFCreateSensorGroupById", 0 },
    { "MFCreateSensorGroupCollection", 0 },
    { "MFCreateSensorGroupIdManager", 0 },
    { "MFCreateSensorGroupWithOptions", 0 },
    { "MFCreateSensorProfile", 0 },
    { "MFCreateSensorProfileCollection", 0 },
    { "MFCreateSensorProfileWithFlags", 0 },
    { "MFCreateSensorStream", 0 },
    { "MFCreateTranslatedMediaType", 0 },
    { "MFCreateTranslatedMediaType2", 0 },
    { "MFCreateTranslatedMediaType3", 0 },
    { "MFCreateVirtualCamera", 0 },
    { "MFDeleteSensorGroupById", 0 },
    { "MFGenerateAndPublishCameraTelemetry", 0 },
    { "MFGetCameraKLibInformation", 0 },
    { "MFGetDeviceFromFSUniqueId", 0 },
    { "MFGetDeviceFromSGHash", 0 },
    { "MFGetSGCH", 0 },
    { "MFGetSensorDeviceProperty", 0 },
    { "MFGetSensorDeviceRegistryProperty", 0 },
    { "MFGetSensorGroupAttributesFromId", 0 },
    { "MFGetSensorGroupIdFromDeviceName", 0 },
    { "MFGetSensorGroupPropertyName", 0 },
    { "MFGetSensorOrientation", 0 },
    { "MFInitializeSensorGroupStore", 0 },
    { "MFIsCameraDShowBridged", 0 },
    { "MFIsSensorGroupName", 0 },
    { "MFIsStreamAvailableToAppPackage", 0 },
    { "MFIsVirtualCameraTypeSupported", 0 },
    { "MFIsWindowsStudioEffectAvailable", 0 },
    { "MFLoadSensorGroupFromRegistry", 0 },
    { "MFLoadSensorProfiles", 0 },
    { "MFPublishSensorProfiles", 0 },
    { "MFSensorProfileParseFilterSetString", 0 },
    { "MFValidateSensorProfile", 0 },
    { "MFWriteSensorGroupDataToRegistry", 0 },
};

const int g_MFSENSORGROUP_ExportCount = 52;
