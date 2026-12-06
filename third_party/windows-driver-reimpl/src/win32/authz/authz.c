/*
 * authz.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 68, forwarders 0, EAT slots 68, ordinal-only 0
 */

typedef struct _AUTHZ_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} AUTHZ_EXPORT;

const char* const g_AUTHZ_ModuleName = "authz.dll";
const int g_AUTHZ_NamedCount = 68;
const int g_AUTHZ_SlotCount = 68;

const AUTHZ_EXPORT g_AUTHZ_Exports[] = {
    { "AuthzAccessCheck", 0 },
    { "AuthzAddSidsToContext", 0 },
    { "AuthzCachedAccessCheck", 0 },
    { "AuthzComputeEffectivePermission", 0 },
    { "AuthzEnumerateSecurityEventSources", 0 },
    { "AuthzEvaluateSacl", 0 },
    { "AuthzFreeAuditEvent", 0 },
    { "AuthzFreeCentralAccessPolicyCache", 0 },
    { "AuthzFreeContext", 0 },
    { "AuthzFreeHandle", 0 },
    { "AuthzFreeResourceManager", 0 },
    { "AuthzGetInformationFromContext", 0 },
    { "AuthzInitializeCompoundContext", 0 },
    { "AuthzInitializeContextFromAuthzContext", 0 },
    { "AuthzInitializeContextFromSid", 0 },
    { "AuthzInitializeContextFromToken", 0 },
    { "AuthzInitializeObjectAccessAuditEvent", 0 },
    { "AuthzInitializeObjectAccessAuditEvent2", 0 },
    { "AuthzInitializeRemoteAccessCheck", 0 },
    { "AuthzInitializeRemoteResourceManager", 0 },
    { "AuthzInitializeResourceManager", 0 },
    { "AuthzInitializeResourceManagerEx", 0 },
    { "AuthzInstallSecurityEventSource", 0 },
    { "AuthzModifyClaims", 0 },
    { "AuthzModifySecurityAttributes", 0 },
    { "AuthzModifySids", 0 },
    { "AuthzOpenObjectAudit", 0 },
    { "AuthzRegisterCapChangeNotification", 0 },
    { "AuthzRegisterSecurityEventSource", 0 },
    { "AuthzReportSecurityEvent", 0 },
    { "AuthzReportSecurityEventFromParams", 0 },
    { "AuthzSetAppContainerInformation", 0 },
    { "AuthzShutdownRemoteAccessCheck", 0 },
    { "AuthzUninstallSecurityEventSource", 0 },
    { "AuthzUnregisterCapChangeNotification", 0 },
    { "AuthzUnregisterSecurityEventSource", 0 },
    { "AuthziAccessCheckEx", 0 },
    { "AuthziAllocateAuditParams", 0 },
    { "AuthziCheckContextMembership", 0 },
    { "AuthziFreeAuditEventType", 0 },
    { "AuthziFreeAuditParams", 0 },
    { "AuthziFreeAuditQueue", 0 },
    { "AuthziGenerateAdminAlertAuditW", 0 },
    { "AuthziInitializeAuditEvent", 0 },
    { "AuthziInitializeAuditEventType", 0 },
    { "AuthziInitializeAuditParams", 0 },
    { "AuthziInitializeAuditParamsFromArray", 0 },
    { "AuthziInitializeAuditParamsWithRM", 0 },
    { "AuthziInitializeAuditQueue", 0 },
    { "AuthziInitializeContextFromSid", 0 },
    { "AuthziLogAuditEvent", 0 },
    { "AuthziModifyAuditEvent", 0 },
    { "AuthziModifyAuditEvent2", 0 },
    { "AuthziModifyAuditEventType", 0 },
    { "AuthziModifyAuditQueue", 0 },
    { "AuthziModifySecurityAttributes", 0 },
    { "AuthziQuerySecurityAttributes", 0 },
    { "AuthziSourceAudit", 0 },
    { "FreeClaimDefinitions", 0 },
    { "FreeClaimDictionary", 0 },
    { "GenerateNewCAPID", 0 },
    { "GetCentralAccessPoliciesByCapID", 0 },
    { "GetCentralAccessPoliciesByDN", 0 },
    { "GetClaimDefinitions", 0 },
    { "GetClaimDomainInfo", 0 },
    { "GetDefaultCAPESecurityDescriptor", 0 },
    { "InitializeClaimDictionary", 0 },
    { "RefreshClaimDictionary", 0 },
};

const int g_AUTHZ_ExportCount = 68;
