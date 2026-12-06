/*
 * moshostclient.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 56, forwarders 0, EAT slots 56, ordinal-only 0
 */

typedef struct _MOSHOSTCLIENT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MOSHOSTCLIENT_EXPORT;

const char* const g_MOSHOSTCLIENT_ModuleName = "moshostclient.dll";
const int g_MOSHOSTCLIENT_NamedCount = 56;
const int g_MOSHOSTCLIENT_SlotCount = 56;

const MOSHOSTCLIENT_EXPORT g_MOSHOSTCLIENT_Exports[] = {
    { "MapsPackageAddMapPackageAsync", 0 },
    { "MapsPackageClose", 0 },
    { "MapsPackageFindNearbyPackagesAsync", 0 },
    { "MapsPackageFree", 0 },
    { "MapsPackageGetPackages", 0 },
    { "MapsPackageOpen", 0 },
    { "MapsStorageClose", 0 },
    { "MapsStorageFree", 0 },
    { "MapsStorageGetCurrentLocation", 0 },
    { "MapsStorageGetDataDirectory", 0 },
    { "MapsStorageGetLocations", 0 },
    { "MapsStorageGetMigrationState", 0 },
    { "MapsStorageOpen", 0 },
    { "MapsStorageQueueSwitchToDefaultExternalStorage", 0 },
    { "MapsStorageUseDefaultExternalStorage", 0 },
    { "MapsStorageValidateLocationAsync", 0 },
    { "MosCacheStateGetSizes", 0 },
    { "MosCacheStateSetMaxSize", 0 },
    { "MosCacheStateSetSlotSize", 0 },
    { "MosCacheStateSnapshot", 0 },
    { "MosCacheStateUnuseSlot", 0 },
    { "MosCacheStateUseSlot", 0 },
    { "MosDeleteDataAsyncOperation", 0 },
    { "MosGetBrowseCacheSizeInMBytes", 0 },
    { "MosGetCopyrightString", 0 },
    { "MosGetDataAsync", 0 },
    { "MosGetDataAsyncOperation", 0 },
    { "MosGetDataDirectory", 0 },
    { "MosGetResourceDirectory", 0 },
    { "MosHostClose", 0 },
    { "MosHostFree", 0 },
    { "MosHostOpen", 0 },
    { "MosReportCacheMiss", 0 },
    { "MosRequestResourceLock", 0 },
    { "MosRequestResourceUnlock", 0 },
    { "OdmlAddMapPackages", 0 },
    { "OdmlCancelMapDataMigration", 0 },
    { "OdmlCancelMapPackage", 0 },
    { "OdmlClose", 0 },
    { "OdmlDeleteAllMaps", 0 },
    { "OdmlFindNearbyPackagesAsync", 0 },
    { "OdmlFree", 0 },
    { "OdmlGetAutoUpdateEnabled", 0 },
    { "OdmlGetAvailablePackages", 0 },
    { "OdmlGetCopyrightString", 0 },
    { "OdmlGetIsStorageStateValid", 0 },
    { "OdmlGetShouldUseWlanString", 0 },
    { "OdmlGetUpdateOnlyOnWifi", 0 },
    { "OdmlGetUserPackages", 0 },
    { "OdmlOpen", 0 },
    { "OdmlRemoveMapPackages", 0 },
    { "OdmlSetAutoUpdateEnabled", 0 },
    { "OdmlSetUpdateOnlyOnWifi", 0 },
    { "OdmlStartCheckForUpdates", 0 },
    { "OdmlStartInstallUpdate", 0 },
    { "OdmlStartMapDataMigration", 0 },
};

const int g_MOSHOSTCLIENT_ExportCount = 56;
