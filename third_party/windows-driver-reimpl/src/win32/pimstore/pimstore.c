/*
 * pimstore.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 89, forwarders 0, EAT slots 89, ordinal-only 0
 */

typedef struct _PIMSTORE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} PIMSTORE_EXPORT;

const char* const g_PIMSTORE_ModuleName = "pimstore.dll";
const int g_PIMSTORE_NamedCount = 89;
const int g_PIMSTORE_SlotCount = 89;

const PIMSTORE_EXPORT g_PIMSTORE_Exports[] = {
    { "?Submit@AccountProviderHostJobBase@@QEAAJPEAK@Z", 0 },
    { "?SubmitSynchronously@AccountProviderHostJobBase@@QEAAJPEAXKPEAT_SNJobOutParams@@@Z", 0 },
    { "BuildDisplayName", 0 },
    { "BuildYomiDisplayName", 0 },
    { "CanonicalizedComparePropVal", 0 },
    { "ClearPreferenceAndOverride", 0 },
    { "CompareEmailAddresses", 0 },
    { "CopyCEPROPVAL", 0 },
    { "CreateAttendeeList", 0 },
    { "CreateCategoryDBManager", 0 },
    { "CreateContactSettingsRegKey", 0 },
    { "CreateItemInDefaultFolder", 0 },
    { "CreateOutlookApp", 0 },
    { "CreateRecurrenceFromData", 0 },
    { "DestroyNameParser", 0 },
    { "DisableLocalPoom", 0 },
    { "DisableLocalPoomEx", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "EnableLocalPoom", 0 },
    { "EnableLocalPoomEx", 0 },
    { "EscapePoomRestrictionValues", 0 },
    { "FindAllMatchingAggregates", 0 },
    { "FindAllMatchingContactsEx", 0 },
    { "FindAllMatchingContactsEx2", 0 },
    { "FindAllMatchingContactsEx3", 0 },
    { "FindMatchingContactEx", 0 },
    { "FindMatchingContactEx2", 0 },
    { "GetActiveOutlookApp", 0 },
    { "GetAggregateCache", 0 },
    { "GetAggregateCacheGeneration", 0 },
    { "GetAppointmentFromUniqueId", 0 },
    { "GetAppointmentUniqueId", 0 },
    { "GetBlankName", 0 },
    { "GetContactDisplayAndSortPropertiesFromRegistry", 0 },
    { "GetDefaultFolderFromStore", 0 },
    { "GetDefaultFolderFromStoreEx", 0 },
    { "GetDefaultStoreFilter", 0 },
    { "GetDefaultStoreId", 0 },
    { "GetDefaultStoreItemId", 0 },
    { "GetDefaultUSStore", 0 },
    { "GetDisplayBy", 0 },
    { "GetFloatingTime", 0 },
    { "GetFullName", 0 },
    { "GetGivenName", 0 },
    { "GetHighestUSStoreBit", 0 },
    { "GetMeetingNotificationFromMessage", 0 },
    { "GetMiddle", 0 },
    { "GetNewNameParser", 0 },
    { "GetNickname", 0 },
    { "GetPartnerGUID", 0 },
    { "GetSortBy", 0 },
    { "GetStartAndEndDate", 0 },
    { "GetSuffix", 0 },
    { "GetSurname", 0 },
    { "GetTitle", 0 },
    { "GetYomiDisplayName", 0 },
    { "GetYomiGivenName", 0 },
    { "GetYomiSurname", 0 },
    { "HandleMeetingResponseForAppointment", 0 },
    { "HandleMeetingResponseForMeetingNotification", 0 },
    { "HasAllBlobBitsSet", 0 },
    { "HasSameStoreFilter", 0 },
    { "IsDefaultStore", 0 },
    { "IsEmptyProp", 0 },
    { "IsFEString", 0 },
    { "OlDefaultFoldersToOlItemType", 0 },
    { "OlItemTypeToOlDefaultFolders", 0 },
    { "OlObjectTypeFromOLITEMID", 0 },
    { "POutlookAppManager_CreateInstance", 0 },
    { "ParseName", 0 },
    { "PimBinaryBodyToString", 0 },
    { "PimCreateGlobalObjId", 0 },
    { "RebuildName", 0 },
    { "SendPictureUpdateNotification", 0 },
    { "SetDisplayBy", 0 },
    { "SetFullName", 0 },
    { "SetGiven", 0 },
    { "SetIncludeMiddle", 0 },
    { "SetMiddle", 0 },
    { "SetNickname", 0 },
    { "SetSortBy", 0 },
    { "SetSuffix", 0 },
    { "SetSurname", 0 },
    { "SetTitle", 0 },
    { "SetYomiGiven", 0 },
    { "SetYomiSurname", 0 },
    { "StopNotifications", 0 },
    { "TextToTag", 0 },
};

const int g_PIMSTORE_ExportCount = 89;
