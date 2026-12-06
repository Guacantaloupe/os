/*
 * iertutil.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 40, forwarders 0, EAT slots 901, ordinal-only 861
 */

typedef struct _IERTUTIL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} IERTUTIL_EXPORT;

const char* const g_IERTUTIL_ModuleName = "iertutil.dll";
const int g_IERTUTIL_NamedCount = 40;
const int g_IERTUTIL_SlotCount = 901;

const IERTUTIL_EXPORT g_IERTUTIL_Exports[] = {
    { "CreateIUriBuilder", 0 },
    { "CreateStringHashN", 0 },
    { "CreateUri", 0 },
    { "CreateUriFromMultiByteString", 0 },
    { "CreateUriPriv", 0 },
    { "CreateUriWithFragment", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "FastMimeGetFileExtension", 0 },
    { "FastMimeGetIsMimeFilterEnabled", 0 },
    { "FastMimeLookupKnownType", 0 },
    { "FastMimeSetIsMimeFilterEnabled", 0 },
    { "GetIDNSettingsForIE", 0 },
    { "GetIUriPriv", 0 },
    { "GetIUriPriv2", 0 },
    { "GetPortFromUrlScheme", 0 },
    { "GetPropertyFromName", 0 },
    { "GetPropertyName", 0 },
    { "IEGetFrameUtilExports", 0 },
    { "IEGetProcessModule", 0 },
    { "IEGetTabWindowExports", 0 },
    { "IUriBuilderInternalCreateDomain", 0 },
    { "ImpersonateUser", 0 },
    { "IntlPercentEncodeNormalize", 0 },
    { "IsDWORDProperty", 0 },
    { "IsDriveAndNotIPv6", 0 },
    { "IsStringProperty", 0 },
    { "OutOfProcessExceptionEventCallback", 0 },
    { "OutOfProcessExceptionEventDebuggerLaunchCallback", 0 },
    { "OutOfProcessExceptionEventSignatureCallback", 0 },
    { "PrivateCoInternetCanonicalizeIUri", 0 },
    { "PrivateCoInternetCombineIUri", 0 },
    { "PrivateCoInternetParseIUri", 0 },
    { "ResetIDNLanguageData", 0 },
    { "ResetIEExtensibility", 0 },
    { "ResetIERegistrySettings", 0 },
    { "RetiredOrdinal", 0 },
    { "RevertImpersonate", 0 },
    { "UriFromHostAndScheme", 0 },
};

const int g_IERTUTIL_ExportCount = 40;
