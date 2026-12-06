/*
 * slc.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 40, forwarders 31, EAT slots 40, ordinal-only 0
 */

typedef struct _SLC_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SLC_EXPORT;

const char* const g_SLC_ModuleName = "slc.dll";
const int g_SLC_NamedCount = 40;
const int g_SLC_SlotCount = 40;

const SLC_EXPORT g_SLC_Exports[] = {
    { "SLClose", "SPPC.SLClose" },
    { "SLConsumeRight", "SPPC.SLConsumeRight" },
    { "SLConsumeWindowsRight", 0 },
    { "SLDepositOfflineConfirmationId", "SPPC.SLDepositOfflineConfirmationId" },
    { "SLDepositOfflineConfirmationIdEx", "SPPC.SLDepositOfflineConfirmationIdEx" },
    { "SLFireEvent", "SPPC.SLFireEvent" },
    { "SLGenerateOfflineInstallationId", "SPPC.SLGenerateOfflineInstallationId" },
    { "SLGenerateOfflineInstallationIdEx", "SPPC.SLGenerateOfflineInstallationIdEx" },
    { "SLGetApplicationInformation", "SPPC.SLGetApplicationInformation" },
    { "SLGetGenuineInformation", "SPPC.SLGetGenuineInformation" },
    { "SLGetInstalledProductKeyIds", "SPPC.SLGetInstalledProductKeyIds" },
    { "SLGetLicense", "SPPC.SLGetLicense" },
    { "SLGetLicenseFileId", "SPPC.SLGetLicenseFileId" },
    { "SLGetLicenseInformation", "SPPC.SLGetLicenseInformation" },
    { "SLGetLicensingStatusInformation", "SPPC.SLGetLicensingStatusInformation" },
    { "SLGetPKeyId", "SPPC.SLGetPKeyId" },
    { "SLGetPKeyInformation", "SPPC.SLGetPKeyInformation" },
    { "SLGetPolicyInformation", "SPPC.SLGetPolicyInformation" },
    { "SLGetPolicyInformationDWORD", "SPPC.SLGetPolicyInformationDWORD" },
    { "SLGetProductSkuInformation", "SPPC.SLGetProductSkuInformation" },
    { "SLGetSLIDList", "SPPC.SLGetSLIDList" },
    { "SLGetServiceInformation", "SPPC.SLGetServiceInformation" },
    { "SLGetWindowsInformation", 0 },
    { "SLGetWindowsInformationDWORD", 0 },
    { "SLInstallLicense", "SPPC.SLInstallLicense" },
    { "SLInstallProofOfPurchase", "SPPC.SLInstallProofOfPurchase" },
    { "SLIsWindowsGenuineLocal", 0 },
    { "SLOpen", "SPPC.SLOpen" },
    { "SLReArmWindows", 0 },
    { "SLRegisterEvent", "SPPC.SLRegisterEvent" },
    { "SLRegisterWindowsEvent", 0 },
    { "SLSetCurrentProductKey", "SPPC.SLSetCurrentProductKey" },
    { "SLSetGenuineInformation", "SPPC.SLSetGenuineInformation" },
    { "SLUninstallLicense", "SPPC.SLUninstallLicense" },
    { "SLUninstallProofOfPurchase", "SPPC.SLUninstallProofOfPurchase" },
    { "SLUnregisterEvent", "SPPC.SLUnregisterEvent" },
    { "SLUnregisterWindowsEvent", 0 },
    { "SLpCheckProductKey", 0 },
    { "SLpGetGenuineLocal", "SPPC.SLpGetGenuineLocal" },
    { "SLpUpdateComponentTokens", 0 },
};

const int g_SLC_ExportCount = 40;
