/*
 * bcp47langs.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 71, forwarders 0, EAT slots 71, ordinal-only 0
 */

typedef struct _BCP47LANGS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} BCP47LANGS_EXPORT;

const char* const g_BCP47LANGS_ModuleName = "bcp47langs.dll";
const int g_BCP47LANGS_NamedCount = 71;
const int g_BCP47LANGS_SlotCount = 71;

const BCP47LANGS_EXPORT g_BCP47LANGS_Exports[] = {
    { "AppendUserLanguageInputMethods", 0 },
    { "AppendUserLanguageInternal", 0 },
    { "AppendUserLanguages", 0 },
    { "Bcp47BufferFromLcid", 0 },
    { "Bcp47FindClosestLanguage", 0 },
    { "Bcp47FromCompactTagInternal", 0 },
    { "Bcp47FromHkl", 0 },
    { "Bcp47FromLcid", 0 },
    { "Bcp47GetAbbreviation", 0 },
    { "Bcp47GetDirectionality", 0 },
    { "Bcp47GetDistance", 0 },
    { "Bcp47GetExtensionSingletons", 0 },
    { "Bcp47GetExtensionSubstring", 0 },
    { "Bcp47GetIsoLanguageCode", 0 },
    { "Bcp47GetIsoScriptCode", 0 },
    { "Bcp47GetLanguageName", 0 },
    { "Bcp47GetMuiForm", 0 },
    { "Bcp47GetNeutralForm", 0 },
    { "Bcp47GetNlsForm", 0 },
    { "Bcp47GetSubtagMapInternal", 0 },
    { "Bcp47GetUnIsoRegionCode", 0 },
    { "Bcp47IsWellFormed", 0 },
    { "Bcp47Normalize", 0 },
    { "ClearApplicationLanguageOverride", 0 },
    { "ClearApplicationManifestLanguages", 0 },
    { "ClearHttpAcceptLanguageOptOut", 0 },
    { "ClearUserDisplayLanguageOverride", 0 },
    { "ClearUserLocaleFromLanguageProfileOptOut", 0 },
    { "CompactTagFromBcp47Internal", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "GetApplicationLanguageOverride", 0 },
    { "GetApplicationLanguages", 0 },
    { "GetApplicationManifestLanguages", 0 },
    { "GetAppropriateUserLocaleForUserLanguages", 0 },
    { "GetAppropriateUserPreferredAndDisplayLanguagesForUser", 0 },
    { "GetClosestMatchingUserLanguage", 0 },
    { "GetDisplayLanguagesForAllUsers", 0 },
    { "GetFontFallbackLanguageList", 0 },
    { "GetHttpAcceptLanguageOptOut", 0 },
    { "GetInputMethodOverrideForUser", 0 },
    { "GetPendingUserDisplayLanguage", 0 },
    { "GetRelevantLocalesFromLanguageTags", 0 },
    { "GetSerializedUserLanguageProfile", 0 },
    { "GetSerializedUserLanguagesForUser", 0 },
    { "GetStartingUserDisplayLanguage", 0 },
    { "GetUnIsoRegionCode", 0 },
    { "GetUserDisplayLanguageOverride", 0 },
    { "GetUserLanguageInputMethods", 0 },
    { "GetUserLanguageInputMethodsForUser", 0 },
    { "GetUserLanguages", 0 },
    { "GetUserLanguagesForAllUsers", 0 },
    { "GetUserLanguagesForUser", 0 },
    { "GetUserLocaleFromLanguageProfileOptOut", 0 },
    { "IsTransientLcid", 0 },
    { "LanguageListAsMuiForm", 0 },
    { "LcidFromBcp47", 0 },
    { "RemoveInputsForAllLanguagesInternal", 0 },
    { "RemoveUserLanguageInputMethods", 0 },
    { "ResolveLanguages", 0 },
    { "SetApplicationLanguageOverride", 0 },
    { "SetApplicationManifestLanguages", 0 },
    { "SetHttpAcceptLanguageOptOut", 0 },
    { "SetInputMethodOverride", 0 },
    { "SetPreviousUserDisplayLanguages", 0 },
    { "SetStartingUserDisplayLanguage", 0 },
    { "SetUserDisplayLanguageOverride", 0 },
    { "SetUserLanguageInputMethods", 0 },
    { "SetUserLanguagesInternal", 0 },
    { "SetUserLanguagesInternalCore", 0 },
    { "SetUserLocaleFromLanguageProfileOptOut", 0 },
};

const int g_BCP47LANGS_ExportCount = 71;
