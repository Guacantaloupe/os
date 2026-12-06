/*
 * logoncli.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 90, forwarders 0, EAT slots 90, ordinal-only 0
 */

typedef struct _LOGONCLI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} LOGONCLI_EXPORT;

const char* const g_LOGONCLI_ModuleName = "logoncli.dll";
const int g_LOGONCLI_NamedCount = 90;
const int g_LOGONCLI_SlotCount = 90;

const LOGONCLI_EXPORT g_LOGONCLI_Exports[] = {
    { "AuthzrExtAccessCheck", 0 },
    { "AuthzrExtFreeContext", 0 },
    { "AuthzrExtFreeResourceManager", 0 },
    { "AuthzrExtGetInformationFromContext", 0 },
    { "AuthzrExtInitializeCompoundContext", 0 },
    { "AuthzrExtInitializeContextFromSid", 0 },
    { "AuthzrExtInitializeRemoteResourceManager", 0 },
    { "AuthzrExtModifyClaims", 0 },
    { "DsAddressToSiteNamesA", 0 },
    { "DsAddressToSiteNamesExA", 0 },
    { "DsAddressToSiteNamesExW", 0 },
    { "DsAddressToSiteNamesW", 0 },
    { "DsDeregisterDnsHostRecordsA", 0 },
    { "DsDeregisterDnsHostRecordsW", 0 },
    { "DsEnumerateDomainTrustsA", 0 },
    { "DsEnumerateDomainTrustsW", 0 },
    { "DsGetDcCloseW", 0 },
    { "DsGetDcNameA", 0 },
    { "DsGetDcNameW", 0 },
    { "DsGetDcNameWithAccountA", 0 },
    { "DsGetDcNameWithAccountW", 0 },
    { "DsGetDcNextA", 0 },
    { "DsGetDcNextW", 0 },
    { "DsGetDcOpenA", 0 },
    { "DsGetDcOpenW", 0 },
    { "DsGetDcSiteCoverageA", 0 },
    { "DsGetDcSiteCoverageW", 0 },
    { "DsGetForestTrustInformationW", 0 },
    { "DsGetSiteNameA", 0 },
    { "DsGetSiteNameW", 0 },
    { "DsMergeForestTrustInformationW", 0 },
    { "DsValidateSubnetNameA", 0 },
    { "DsValidateSubnetNameW", 0 },
    { "I_DsUpdateReadOnlyServerDnsRecords", 0 },
    { "I_NetAccountDeltas", 0 },
    { "I_NetAccountSync", 0 },
    { "I_NetChainSetClientAttributes", 0 },
    { "I_NetChainSetClientAttributes2", 0 },
    { "I_NetDatabaseDeltas", 0 },
    { "I_NetDatabaseRedo", 0 },
    { "I_NetDatabaseSync", 0 },
    { "I_NetDatabaseSync2", 0 },
    { "I_NetExtendMachinePasswordExpirationTimeout", 0 },
    { "I_NetGetDCList", 0 },
    { "I_NetGetForestTrustInformation", 0 },
    { "I_NetLogonControl", 0 },
    { "I_NetLogonControl2", 0 },
    { "I_NetLogonGetCapabilities", 0 },
    { "I_NetLogonGetDomainInfo", 0 },
    { "I_NetLogonSamLogoff", 0 },
    { "I_NetLogonSamLogon", 0 },
    { "I_NetLogonSamLogonEx", 0 },
    { "I_NetLogonSamLogonWithFlags", 0 },
    { "I_NetLogonSendToSam", 0 },
    { "I_NetLogonUasLogoff", 0 },
    { "I_NetLogonUasLogon", 0 },
    { "I_NetQueryLocatorNameMappings", 0 },
    { "I_NetQuerySecureChannelDCInfo", 0 },
    { "I_NetRequestLocatorNameMappingsUpdate", 0 },
    { "I_NetServerAuthenticate", 0 },
    { "I_NetServerAuthenticate2", 0 },
    { "I_NetServerAuthenticate3", 0 },
    { "I_NetServerAuthenticateKerberos", 0 },
    { "I_NetServerGetTrustInfo", 0 },
    { "I_NetServerPasswordGet", 0 },
    { "I_NetServerPasswordSet", 0 },
    { "I_NetServerPasswordSet2", 0 },
    { "I_NetServerReqChallenge", 0 },
    { "I_NetServerTrustPasswordsGet", 0 },
    { "I_NetlogonComputeClientDigest", 0 },
    { "I_NetlogonComputeClientSignature", 0 },
    { "I_NetlogonComputeServerDigest", 0 },
    { "I_NetlogonComputeServerSignature", 0 },
    { "I_NetlogonGetTrustRid", 0 },
    { "I_RpcExtInitializeExtensionPoint", 0 },
    { "NetAddServiceAccount", 0 },
    { "NetEnumerateServiceAccounts", 0 },
    { "NetEnumerateTrustedDomains", 0 },
    { "NetGetAnyDCName", 0 },
    { "NetGetDCName", 0 },
    { "NetIsServiceAccount", 0 },
    { "NetIsServiceAccount2", 0 },
    { "NetLogonGetTimeServiceParentDomain", 0 },
    { "NetLogonSetServiceBits", 0 },
    { "NetQueryServiceAccount", 0 },
    { "NetRemoveServiceAccount", 0 },
    { "NlBindingAddServerToCache", 0 },
    { "NlBindingRemoveServerFromCache", 0 },
    { "NlBindingSetAuthInfo", 0 },
    { "NlSetDsIsCloningPDC", 0 },
};

const int g_LOGONCLI_ExportCount = 90;
