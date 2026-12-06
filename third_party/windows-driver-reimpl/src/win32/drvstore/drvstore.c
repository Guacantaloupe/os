/*
 * drvstore.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 62, forwarders 0, EAT slots 62, ordinal-only 0
 */

typedef struct _DRVSTORE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DRVSTORE_EXPORT;

const char* const g_DRVSTORE_ModuleName = "drvstore.dll";
const int g_DRVSTORE_NamedCount = 62;
const int g_DRVSTORE_SlotCount = 62;

const DRVSTORE_EXPORT g_DRVSTORE_Exports[] = {
    { "DriverPackageClose", 0 },
    { "DriverPackageEnumClassesW", 0 },
    { "DriverPackageEnumComponentsW", 0 },
    { "DriverPackageEnumConfigurationsW", 0 },
    { "DriverPackageEnumDevicesW", 0 },
    { "DriverPackageEnumDriversW", 0 },
    { "DriverPackageEnumEventAutoLoggersW", 0 },
    { "DriverPackageEnumEventProvidersW", 0 },
    { "DriverPackageEnumFileSignatureAttributesW", 0 },
    { "DriverPackageEnumFilesW", 0 },
    { "DriverPackageEnumFiltersW", 0 },
    { "DriverPackageEnumInterfacesW", 0 },
    { "DriverPackageEnumOsVersionsW", 0 },
    { "DriverPackageEnumPropertiesW", 0 },
    { "DriverPackageEnumRegKeysW", 0 },
    { "DriverPackageEnumServicesW", 0 },
    { "DriverPackageEnumSoftwareW", 0 },
    { "DriverPackageGetPropertyW", 0 },
    { "DriverPackageGetVersionInfoW", 0 },
    { "DriverPackageOpenW", 0 },
    { "DriverStoreClose", 0 },
    { "DriverStoreConfigureW", 0 },
    { "DriverStoreCopyW", 0 },
    { "DriverStoreDeleteW", 0 },
    { "DriverStoreDriverPackageResolveCallbackW", 0 },
    { "DriverStoreEnumDeviceDriversW", 0 },
    { "DriverStoreEnumNodesW", 0 },
    { "DriverStoreEnumObjectsW", 0 },
    { "DriverStoreEnumRelatedDriversW", 0 },
    { "DriverStoreEnumW", 0 },
    { "DriverStoreFindW", 0 },
    { "DriverStoreGetObjectPropertyKeysW", 0 },
    { "DriverStoreGetObjectPropertyW", 0 },
    { "DriverStoreGetParameter", 0 },
    { "DriverStoreImportW", 0 },
    { "DriverStoreMountNodeW", 0 },
    { "DriverStoreOfflineAddDriverPackageA", 0 },
    { "DriverStoreOfflineAddDriverPackageW", 0 },
    { "DriverStoreOfflineDeleteDriverPackageA", 0 },
    { "DriverStoreOfflineDeleteDriverPackageW", 0 },
    { "DriverStoreOfflineEnumDriverPackageA", 0 },
    { "DriverStoreOfflineEnumDriverPackageW", 0 },
    { "DriverStoreOfflineFindDriverPackageA", 0 },
    { "DriverStoreOfflineFindDriverPackageW", 0 },
    { "DriverStoreOpenW", 0 },
    { "DriverStorePublishW", 0 },
    { "DriverStoreReflectCriticalW", 0 },
    { "DriverStoreReflectW", 0 },
    { "DriverStoreRunDllW", 0 },
    { "DriverStoreSelectNodeW", 0 },
    { "DriverStoreSetLogContext", 0 },
    { "DriverStoreSetObjectPropertyW", 0 },
    { "DriverStoreSetParameter", 0 },
    { "DriverStoreUnconfigureW", 0 },
    { "DriverStoreUnmountNodeW", 0 },
    { "DriverStoreUnpublishW", 0 },
    { "DriverStoreUnreflectCriticalW", 0 },
    { "DriverStoreUnreflectW", 0 },
    { "DriverStoreUpdateDevicesW", 0 },
    { "DriverStoreVerifyIntegrityW", 0 },
    { "pServerDeleteDriverPackage", 0 },
    { "pServerImportDriverPackage", 0 },
};

const int g_DRVSTORE_ExportCount = 62;
