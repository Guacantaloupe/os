/*
 * dmenrollengine.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 68, forwarders 0, EAT slots 68, ordinal-only 0
 */

typedef struct _DMENROLLENGINE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DMENROLLENGINE_EXPORT;

const char* const g_DMENROLLENGINE_ModuleName = "dmenrollengine.dll";
const int g_DMENROLLENGINE_NamedCount = 68;
const int g_DMENROLLENGINE_SlotCount = 68;

const DMENROLLENGINE_EXPORT g_DMENROLLENGINE_Exports[] = {
    { "AutoEnrollMDM", 0 },
    { "BeginEnrollmentScope", 0 },
    { "CleanupExpiredOMADMSessions", 0 },
    { "DiscoverEndpoint", 0 },
    { "DiscoverEndpointEx", 0 },
    { "DiscoverEndpointEx2", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "EnableLogging", 0 },
    { "EnrollEngineInitialize", 0 },
    { "FindDiscoveryService", 0 },
    { "FindDiscoveryServiceEx", 0 },
    { "FreeMmpcDiscoveryResultsData", 0 },
    { "GetCertificatePolicy", 0 },
    { "GetDatabaseManagerInstance", 0 },
    { "GetEnrollmentAadResourceUrl", 0 },
    { "GetEnrollmentAadSendDeviceToken", 0 },
    { "GetEnrollmentAltitude", 0 },
    { "GetEnrollmentAuthPolicy", 0 },
    { "GetEnrollmentCertStore", 0 },
    { "GetEnrollmentClientCertThumbprint", 0 },
    { "GetEnrollmentClientContext", 0 },
    { "GetEnrollmentCurCryptoProvider", 0 },
    { "GetEnrollmentDiscoveryService", 0 },
    { "GetEnrollmentEntDmId", 0 },
    { "GetEnrollmentForceAadToken", 0 },
    { "GetEnrollmentLinkedEnrollmentHasPriority", 0 },
    { "GetEnrollmentLinkedEnrollmentId", 0 },
    { "GetEnrollmentLinkedEnrollmentLockedToMMPC", 0 },
    { "GetEnrollmentPartnerOpaqueID", 0 },
    { "GetEnrollmentResourceCache", 0 },
    { "GetEnrollmentSID", 0 },
    { "GetEnrollmentState", 0 },
    { "GetEnrollmentTenantID", 0 },
    { "GetEnrollmentType", 0 },
    { "GetEnrollmentUPN", 0 },
    { "GetEnrollmentsOfTypes", 0 },
    { "GetFirstEnrollmentGuidOfTypes", 0 },
    { "GetIsRecoveryAllowed", 0 },
    { "GetMmpcEnrollmentFlag", 0 },
    { "GetProviderID", 0 },
    { "GetRecoveryInitiatedByServer", 0 },
    { "GetRecoveryRetryCount", 0 },
    { "GetRecoveryStatusEnum", 0 },
    { "GetWasPrivateKeyBrokenByRenew", 0 },
    { "IsLockedToMmpc", 0 },
    { "MmpcDiscoverEndpoint", 0 },
    { "OpenEnrollmentsHKEY", 0 },
    { "SetEnrollState", 0 },
    { "SetEnrollmentAadResourceUrl", 0 },
    { "SetEnrollmentAadSendDeviceToken", 0 },
    { "SetEnrollmentDormant", 0 },
    { "SetEnrollmentForceAadToken", 0 },
    { "SetEnrollmentPartnerOpaqueID", 0 },
    { "SetEnrollmentResourceCache", 0 },
    { "SetEnrollmentUPN", 0 },
    { "SetIsRecoveryAllowed", 0 },
    { "SetMmpcEnrollmentFlag", 0 },
    { "SetProviderID", 0 },
    { "SetRecoveryInitiatedByServer", 0 },
    { "SetRecoveryRetryCount", 0 },
    { "SetRecoveryStateAndErrorCode", 0 },
    { "SetWasPrivateKeyBrokenByRenew", 0 },
    { "SwitchAADLinkedEnrollment", 0 },
    { "SysprepGeneralize", 0 },
    { "VerifyServerIsMmpcEx", 0 },
    { "_IsManagementRegistrationAllowed", 0 },
};

const int g_DMENROLLENGINE_ExportCount = 68;
