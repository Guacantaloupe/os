/*
 * phoneutil.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 64, forwarders 0, EAT slots 65, ordinal-only 1
 */

typedef struct _PHONEUTIL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} PHONEUTIL_EXPORT;

const char* const g_PHONEUTIL_ModuleName = "phoneutil.dll";
const int g_PHONEUTIL_NamedCount = 64;
const int g_PHONEUTIL_SlotCount = 65;

const PHONEUTIL_EXPORT g_PHONEUTIL_Exports[] = {
    { "AsyncWorkDispatcher_CreateInstance", 0 },
    { "CauseCode_GetCodeFriendlyText", 0 },
    { "CellularApiHelper_CreateInstance", 0 },
    { "CellularApiHelper_FreeCountedModemArray", 0 },
    { "CellularApiHelper_FreeCountedRegistrationStatusArray", 0 },
    { "CellularApiHelper_FreeCountedSimAppArray", 0 },
    { "CellularApiHelper_FreeCountedSimArray", 0 },
    { "CellularApiHelper_FreeCountedSimLineArray", 0 },
    { "CellularApiHelper_FreeCountedSlotArray", 0 },
    { "CellularApiHelper_FreeCountedSlotCanAssociationArray", 0 },
    { "CheckIfShellReady", 0 },
    { "ComparePhoneNumbers", 0 },
    { "ConvertPhoneNumberToUINT64", 0 },
    { "CreatePerUserSecurityPolicy", 0 },
    { "CreatePerUserSecurityToken", 0 },
    { "CreatePerUserSecurityTokenForRpcClient", 0 },
    { "DuplicateSidIfValid", 0 },
    { "FreeTextReplyPresetMessages", 0 },
    { "GetAppUserModelIdFromPkgFamilyNameAndUser", 0 },
    { "GetCchTailMin", 0 },
    { "GetDefaultWiFiCallingBranding", 0 },
    { "GetDialStringFromTelUri", 0 },
    { "GetDialableNumber", 0 },
    { "GetDialableNumberAndDTMF", 0 },
    { "GetDialableNumberEtc", 0 },
    { "GetDisplayNameFromCallInformation", 0 },
    { "GetDisplayNumberWithLeftToRightMarker", 0 },
    { "GetRpcClientUser", 0 },
    { "GetSidForUserToken", 0 },
    { "GetSignedInUserForAppActivation", 0 },
    { "GetTelUriFromDialString", 0 },
    { "GetTextReplyPresetMessages", 0 },
    { "GetTimeDeltaFormat", 0 },
    { "GetUserContextTokenForUser", 0 },
    { "GetUserSecurityIdentifierForToken", 0 },
    { "GetUserTokenForUser", 0 },
    { "GetZerothCellularPhoneLineId", 0 },
    { "ImpersonateSignedInUser", 0 },
    { "IsCellularVoiceCapableDevice", 0 },
    { "IsDialableChar", 0 },
    { "IsDialableCharEx", 0 },
    { "IsEqualWnfStateNameHelper", 0 },
    { "IsNumberDialable", 0 },
    { "IsUserAccountLoggedOn", 0 },
    { "IsValidCharacterForCharset", 0 },
    { "MaskPhoneNumber", 0 },
    { "MaskPhoneUri", 0 },
    { "MaskString", 0 },
    { "OneShotTimer_CreateInstance", 0 },
    { "OptimizedReverseNumberCompare", 0 },
    { "PhoneLineIdToString", 0 },
    { "Phone_FmtText", 0 },
    { "Phone_FmtText_GlobalFormat", 0 },
    { "Phone_FmtText_NonDialerFormat", 0 },
    { "RemoveMetadataFromNumber", 0 },
    { "StringToPhoneLineId", 0 },
    { "StripNonDtmfChars", 0 },
    { "UrlEscapeString", 0 },
    { "ValidPhoneNumberInplaceStripInvalidCharacters", 0 },
    { "VoipAppIdentityUtilities_GetApplicationByAumid", 0 },
    { "VoipAppIdentityUtilities_GetApplicationResourceResolverFromApplication", 0 },
    { "VoipAppIdentityUtilities_GetLifecycleManagerPolicy", 0 },
    { "VoipAppIdentityUtilities_GetRpcClientApplicationUserModelId", 0 },
    { "VoipAppIdentityUtilities_GetVoipAppAUMIDFromPFN", 0 },
};

const int g_PHONEUTIL_ExportCount = 64;
