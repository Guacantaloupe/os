/*
 * dsreg.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 56, forwarders 0, EAT slots 56, ordinal-only 0
 */

typedef struct _DSREG_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DSREG_EXPORT;

const char* const g_DSREG_ModuleName = "dsreg.dll";
const int g_DSREG_NamedCount = 56;
const int g_DSREG_SlotCount = 56;

const DSREG_EXPORT g_DSREG_Exports[] = {
    { "DsrBeginDelegatedWorkplaceJoin", 0 },
    { "DsrBeginDeviceAndResourceAccountJoin", 0 },
    { "DsrBeginDeviceAndResourceAccountJoinEx", 0 },
    { "DsrBeginDeviceJoin", 0 },
    { "DsrBeginDeviceJoinEx", 0 },
    { "DsrBeginDeviceUnjoin", 0 },
    { "DsrBeginDeviceUpdate", 0 },
    { "DsrBeginDiscover", 0 },
    { "DsrBeginPreprovisionedDeviceJoin", 0 },
    { "DsrBeginPreprovisionedDeviceJoinEx", 0 },
    { "DsrBeginRecovery", 0 },
    { "DsrBeginWorkplaceJoin", 0 },
    { "DsrBeginWorkplaceUnjoin", 0 },
    { "DsrBeginWorkplaceUpdate", 0 },
    { "DsrBeginWorkplaceUpdateAik", 0 },
    { "DsrCLI", 0 },
    { "DsrCanCurrentUserProvisionNgcKey", 0 },
    { "DsrCanCurrentUserResetNgcKey", 0 },
    { "DsrDeviceHostNameUpdate", 0 },
    { "DsrEndRecovery", 0 },
    { "DsrFreeCxhScenarioInfo", 0 },
    { "DsrFreeDiscoveryMetadata", 0 },
    { "DsrFreeJoinInfo", 0 },
    { "DsrFreeJoinInfoEx", 0 },
    { "DsrGetCurrentUserNgcProvisionStatus", 0 },
    { "DsrGetCxhScenarioInfo", 0 },
    { "DsrGetDomainRegistrationConfig", 0 },
    { "DsrGetJoinInfo", 0 },
    { "DsrGetJoinInfoEx", 0 },
    { "DsrGetPrtAuthorityInfo", 0 },
    { "DsrGetResourceAccount", 0 },
    { "DsrGetResourceAccountInfo", 0 },
    { "DsrIsDeviceJoined", 0 },
    { "DsrIsDeviceJoinedEx", 0 },
    { "DsrIsWorkplaceJoined", 0 },
    { "DsrProvisionResourceAccountCredentials", 0 },
    { "DsrRemoveResourceAccountCredentials", 0 },
    { "DsrSaveDeviceTokenProperties", 0 },
    { "DsrSaveWorkplaceTokenProperties", 0 },
    { "DsrWriteAutoJoinSvcAdminEvent", 0 },
    { "DsrWriteAutoJoinSvcDebugEvent", 0 },
    { "DsrWriteAutoJoinSvcTriggerEvent", 0 },
    { "FidoDeregisterKey", 0 },
    { "FidoRegisterKey", 0 },
    { "NgcDeregisterKey", 0 },
    { "NgcGetKeyId", 0 },
    { "NgcGetLogonCertPolicy", 0 },
    { "NgcGetStatistics", 0 },
    { "NgcIncrementPinRetryAttempts", 0 },
    { "NgcNeedProvision", 0 },
    { "NgcNeedProvisionForAccount", 0 },
    { "NgcReadRegistryValue", 0 },
    { "NgcRegisterKey", 0 },
    { "NgcResetPinRetryAttempts", 0 },
    { "NgcUpdateCertEnrollStatistics", 0 },
    { "NgcUpdateStatistics", 0 },
};

const int g_DSREG_ExportCount = 56;
