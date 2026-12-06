/*
 * cldapi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 51, forwarders 0, EAT slots 51, ordinal-only 0
 */

typedef struct _CLDAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CLDAPI_EXPORT;

const char* const g_CLDAPI_ModuleName = "cldapi.dll";
const int g_CLDAPI_NamedCount = 51;
const int g_CLDAPI_SlotCount = 51;

const CLDAPI_EXPORT g_CLDAPI_Exports[] = {
    { "CfAbortOperation", 0 },
    { "CfCloseAppPolicy", 0 },
    { "CfCloseHandle", 0 },
    { "CfConnectSyncRoot", 0 },
    { "CfConvertToPlaceholder", 0 },
    { "CfCreatePlaceholders", 0 },
    { "CfDehydratePlaceholder", 0 },
    { "CfDehydratePlaceholderEx", 0 },
    { "CfDisconnectSyncRoot", 0 },
    { "CfEnumAppPolicy", 0 },
    { "CfExecute", 0 },
    { "CfGetCorrelationVector", 0 },
    { "CfGetLastSyncStatus", 0 },
    { "CfGetPlaceholderInfo", 0 },
    { "CfGetPlaceholderRangeInfo", 0 },
    { "CfGetPlaceholderRangeInfoForHydration", 0 },
    { "CfGetPlaceholderStateFromAttributeTag", 0 },
    { "CfGetPlaceholderStateFromFileInfo", 0 },
    { "CfGetPlaceholderStateFromFindData", 0 },
    { "CfGetPlatformInfo", 0 },
    { "CfGetSyncRootInfoByHandle", 0 },
    { "CfGetSyncRootInfoByPath", 0 },
    { "CfGetTransferKey", 0 },
    { "CfGetWin32HandleFromProtectedHandle", 0 },
    { "CfHydratePlaceholder", 0 },
    { "CfHydratePlaceholderWithAttributionPrivate", 0 },
    { "CfLockProperties", 0 },
    { "CfOpenAppPolicy", 0 },
    { "CfOpenFileWithOplock", 0 },
    { "CfOpenProgressEvent", 0 },
    { "CfQueryProgress", 0 },
    { "CfQuerySyncProviderStatus", 0 },
    { "CfReferenceProtectedHandle", 0 },
    { "CfRegisterSyncRoot", 0 },
    { "CfReleaseProtectedHandle", 0 },
    { "CfReleaseTransferKey", 0 },
    { "CfReportProviderProgress", 0 },
    { "CfReportProviderProgress2", 0 },
    { "CfReportSyncStatus", 0 },
    { "CfRetrieveProperties", 0 },
    { "CfRevertPlaceholder", 0 },
    { "CfSetAppPolicy", 0 },
    { "CfSetCorrelationVector", 0 },
    { "CfSetInSyncState", 0 },
    { "CfSetPinState", 0 },
    { "CfStoreProperties", 0 },
    { "CfTestToggleSyncMsgThreadWaitEvent", 0 },
    { "CfUnlockProperties", 0 },
    { "CfUnregisterSyncRoot", 0 },
    { "CfUpdatePlaceholder", 0 },
    { "CfUpdateSyncProviderStatus", 0 },
};

const int g_CLDAPI_ExportCount = 51;
