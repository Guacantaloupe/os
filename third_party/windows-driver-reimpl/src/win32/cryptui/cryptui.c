/*
 * cryptui.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 56, forwarders 0, EAT slots 56, ordinal-only 0
 */

typedef struct _CRYPTUI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CRYPTUI_EXPORT;

const char* const g_CRYPTUI_ModuleName = "cryptui.dll";
const int g_CRYPTUI_NamedCount = 56;
const int g_CRYPTUI_SlotCount = 56;

const CRYPTUI_EXPORT g_CRYPTUI_Exports[] = {
    { "ACUIProviderInvokeUI", 0 },
    { "AddChainToStore", 0 },
    { "CertDllLogMismatchPinRules", 0 },
    { "CertDllProtectedRootMessageBox", 0 },
    { "CertSelectionGetSerializedBlob", 0 },
    { "CommonInit", 0 },
    { "CompareCertificate", 0 },
    { "CryptDllProtectPrompt", 0 },
    { "CryptUIDlgAddPolicyServer", 0 },
    { "CryptUIDlgAddPolicyServerWithPriority", 0 },
    { "CryptUIDlgCertMgr", 0 },
    { "CryptUIDlgFreeCAContext", 0 },
    { "CryptUIDlgFreePolicyServerContext", 0 },
    { "CryptUIDlgPropertyPolicy", 0 },
    { "CryptUIDlgSelectCA", 0 },
    { "CryptUIDlgSelectCertificateA", 0 },
    { "CryptUIDlgSelectCertificateFromStore", 0 },
    { "CryptUIDlgSelectCertificateW", 0 },
    { "CryptUIDlgSelectPolicyServer", 0 },
    { "CryptUIDlgSelectStoreA", 0 },
    { "CryptUIDlgSelectStoreW", 0 },
    { "CryptUIDlgViewCRLA", 0 },
    { "CryptUIDlgViewCRLW", 0 },
    { "CryptUIDlgViewCTLA", 0 },
    { "CryptUIDlgViewCTLW", 0 },
    { "CryptUIDlgViewCertificateA", 0 },
    { "CryptUIDlgViewCertificatePropertiesA", 0 },
    { "CryptUIDlgViewCertificatePropertiesW", 0 },
    { "CryptUIDlgViewCertificateW", 0 },
    { "CryptUIDlgViewContext", 0 },
    { "CryptUIDlgViewSignerInfoA", 0 },
    { "CryptUIDlgViewSignerInfoW", 0 },
    { "CryptUIFreeCertificatePropertiesPagesA", 0 },
    { "CryptUIFreeCertificatePropertiesPagesW", 0 },
    { "CryptUIFreeViewSignaturesPagesA", 0 },
    { "CryptUIFreeViewSignaturesPagesW", 0 },
    { "CryptUIGetCertificatePropertiesPagesA", 0 },
    { "CryptUIGetCertificatePropertiesPagesW", 0 },
    { "CryptUIGetViewSignaturesPagesA", 0 },
    { "CryptUIGetViewSignaturesPagesW", 0 },
    { "CryptUIStartCertMgr", 0 },
    { "CryptUIViewExpiringCerts", 0 },
    { "CryptUIWizBuildCTL", 0 },
    { "CryptUIWizDigitalSign", 0 },
    { "CryptUIWizExport", 0 },
    { "CryptUIWizFreeDigitalSignContext", 0 },
    { "CryptUIWizImport", 0 },
    { "CryptUIWizImportInternal", 0 },
    { "DisplayHtmlHelp", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "FormatDateStringAutoLayout", 0 },
    { "GetUnknownErrorString", 0 },
    { "InvokeHelpLink", 0 },
    { "IsWizardExtensionAvailable", 0 },
    { "MyFormatEnhancedKeyUsageString", 0 },
};

const int g_CRYPTUI_ExportCount = 56;
