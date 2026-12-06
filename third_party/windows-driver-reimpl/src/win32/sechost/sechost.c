/*
 * sechost.c - SecHost: 243 exports, of which EXACTLY ONE is a forwarder.
 *
 * WHY THIS IS THE MODEL. For a library like secur32 the reverse-engineering result is the forwarding table. For sechost
 * the result is the opposite, and it is worth stating precisely because it contradicts the natural assumption:
 *
 *     sechost has 242 functions that are REAL CODE INSIDE ITS OWN IMAGE, and exactly one forwarder:
 *     RegisterTraceGuidsA -> NTDLL.EtwRegisterTraceGuidsA
 *
 * "SecHost" sounds like a thin shim in front of advapi32, and it is not one. The table below was extracted from the PE
 * export directory (a function whose RVA lands inside the export section is a forwarder, and the RVA is its target
 * string), and the harness re-verifies every row two ways:
 *
 *   forwarder : GetProcAddress(sechost, name) == GetProcAddress(targetDll, targetFunction)
 *   local     : the address lies INSIDE sechost's own image (base <= addr < base + SizeOfImage)
 *
 * The second check is the interesting one: it does not just say "resolved", it says "this code is in this DLL".
 */

typedef struct _SE_HOST_EXPORT {
    const char* Name;
    const char* ForwardTarget;   /* "DLL.Function", or 0 when the code lives in sechost itself */
} SE_HOST_EXPORT;

const SE_HOST_EXPORT g_sechostExports[] = {
    { "AuditComputeEffectivePolicyBySid", 0 },
    { "AuditEnumerateCategories", 0 },
    { "AuditEnumeratePerUserPolicy", 0 },
    { "AuditEnumerateSubCategories", 0 },
    { "AuditFree", 0 },
    { "AuditLookupCategoryNameW", 0 },
    { "AuditLookupSubCategoryNameW", 0 },
    { "AuditQueryGlobalSaclW", 0 },
    { "AuditQueryPerUserPolicy", 0 },
    { "AuditQuerySecurity", 0 },
    { "AuditQuerySystemPolicy", 0 },
    { "AuditSetGlobalSaclW", 0 },
    { "AuditSetPerUserPolicy", 0 },
    { "AuditSetSecurity", 0 },
    { "AuditSetSystemPolicy", 0 },
    { "BuildSecurityDescriptorForSharingAccess", 0 },
    { "BuildSecurityDescriptorForSharingAccessEx", 0 },
    { "CapabilityCheck", 0 },
    { "CapabilityCheckForSingleSessionSku", 0 },
    { "ChangeServiceConfig2A", 0 },
    { "ChangeServiceConfig2W", 0 },
    { "ChangeServiceConfigA", 0 },
    { "ChangeServiceConfigW", 0 },
    { "CloseServiceHandle", 0 },
    { "CloseTrace", 0 },
    { "ControlService", 0 },
    { "ControlServiceExA", 0 },
    { "ControlServiceExW", 0 },
    { "ControlTraceA", 0 },
    { "ControlTraceW", 0 },
    { "ConvertSDToStringSDRootDomainW", 0 },
    { "ConvertSecurityDescriptorToStringSecurityDescriptorW", 0 },
    { "ConvertSidToStringSidW", 0 },
    { "ConvertStringSDToSDDomainA", 0 },
    { "ConvertStringSDToSDDomainW", 0 },
    { "ConvertStringSDToSDRootDomainW", 0 },
    { "ConvertStringSecurityDescriptorToSecurityDescriptorW", 0 },
    { "ConvertStringSidToSidW", 0 },
    { "CreateIsolatedProcess", 0 },
    { "CreateIsolationContainer", 0 },
    { "CreateServiceA", 0 },
    { "CreateServiceEx", 0 },
    { "CreateServiceW", 0 },
    { "CredBackupCredentials", 0 },
    { "CredDeleteA", 0 },
    { "CredDeleteW", 0 },
    { "CredEncryptAndMarshalBinaryBlob", 0 },
    { "CredEnumerateA", 0 },
    { "CredEnumerateW", 0 },
    { "CredFindBestCredentialA", 0 },
    { "CredFindBestCredentialW", 0 },
    { "CredFree", 0 },
    { "CredGetSessionTypes", 0 },
    { "CredGetTargetInfoA", 0 },
    { "CredGetTargetInfoW", 0 },
    { "CredIsMarshaledCredentialW", 0 },
    { "CredIsProtectedA", 0 },
    { "CredIsProtectedW", 0 },
    { "CredMarshalCredentialA", 0 },
    { "CredMarshalCredentialW", 0 },
    { "CredParseUserNameWithType", 0 },
    { "CredProfileLoaded", 0 },
    { "CredProfileLoadedEx", 0 },
    { "CredProfileUnloaded", 0 },
    { "CredProtectA", 0 },
    { "CredProtectEx", 0 },
    { "CredProtectW", 0 },
    { "CredReadA", 0 },
    { "CredReadByTokenHandle", 0 },
    { "CredReadDomainCredentialsA", 0 },
    { "CredReadDomainCredentialsW", 0 },
    { "CredReadW", 0 },
    { "CredRestoreCredentials", 0 },
    { "CredUnmarshalCredentialA", 0 },
    { "CredUnmarshalCredentialW", 0 },
    { "CredUnprotectA", 0 },
    { "CredUnprotectEx", 0 },
    { "CredUnprotectW", 0 },
    { "CredWriteA", 0 },
    { "CredWriteDomainCredentialsA", 0 },
    { "CredWriteDomainCredentialsW", 0 },
    { "CredWriteW", 0 },
    { "CredpConvertCredential", 0 },
    { "CredpConvertOneCredentialSize", 0 },
    { "CredpConvertTargetInfo", 0 },
    { "CredpDecodeCredential", 0 },
    { "CredpEncodeCredential", 0 },
    { "CredpEncodeSecret", 0 },
    { "DecodeAttributeName", 0 },
    { "DeleteIsolationContainer", 0 },
    { "DeleteService", 0 },
    { "EnableTraceEx2", 0 },
    { "EncodeAttributeName", 0 },
    { "EnumDependentServicesW", 0 },
    { "EnumServicesStatusExW", 0 },
    { "EnumerateIdentityProviders", 0 },
    { "EnumerateTraceGuidsEx", 0 },
    { "EventAccessControl", 0 },
    { "EventAccessQuery", 0 },
    { "EventAccessRemove", 0 },
    { "FreeContainer", 0 },
    { "FreeOperandValue", 0 },
    { "FreeTransientObjectSecurityDescriptor", 0 },
    { "GetCharFromDigit", 0 },
    { "GetDefaultIdentityProvider", 0 },
    { "GetDigitFromChar", 0 },
    { "GetEmbeddedContainerIsolationPolicy", 0 },
    { "GetEmbeddedImageMitigationPolicy", 0 },
    { "GetIdentityProviderInfoByGUID", 0 },
    { "GetIdentityProviderInfoByName", 0 },
    { "GetOperandValue", 0 },
    { "GetOperatorCodeAtIndex", 0 },
    { "GetOperatorIndexByToken", 0 },
    { "GetOperatorUnaryAtIndex", 0 },
    { "GetPrintableOperandValue", 0 },
    { "GetServiceDirectory", 0 },
    { "GetServiceDisplayNameW", 0 },
    { "GetServiceKeyNameW", 0 },
    { "GetServiceProcessToken", 0 },
    { "GetServiceRegistryStateKey", 0 },
    { "GetSharedServiceDirectory", 0 },
    { "GetSharedServiceRegistryStateKey", 0 },
    { "I_QueryTagInformation", 0 },
    { "I_RegisterSvchostNotificationCallback", 0 },
    { "I_ScBroadcastServiceControlMessage", 0 },
    { "I_ScIsSecurityProcess", 0 },
    { "I_ScPnPGetServiceName", 0 },
    { "I_ScQueryServiceConfig", 0 },
    { "I_ScRegisterDeviceNotification", 0 },
    { "I_ScRegisterPreshutdownRestart", 0 },
    { "I_ScReparseServiceDatabase", 0 },
    { "I_ScRpcBindA", 0 },
    { "I_ScRpcBindW", 0 },
    { "I_ScSendPnPMessage", 0 },
    { "I_ScSendTSMessage", 0 },
    { "I_ScSetServiceBitsA", 0 },
    { "I_ScSetServiceBitsW", 0 },
    { "I_ScUnregisterDeviceNotification", 0 },
    { "I_ScValidatePnPService", 0 },
    { "IsArrayType", 0 },
    { "IsValueSizeFixed", 0 },
    { "LocalGetConditionForString", 0 },
    { "LocalGetReferencedTokenTypesForCondition", 0 },
    { "LocalGetSidForString", 0 },
    { "LocalGetStringForCondition", 0 },
    { "LocalGetStringForRelativeAttribute", 0 },
    { "LocalRpcBindingCreateWithSecurity", 0 },
    { "LocalRpcBindingSetAuthInfoEx", 0 },
    { "LookupAccountNameLocalA", 0 },
    { "LookupAccountNameLocalW", 0 },
    { "LookupAccountSidLocalA", 0 },
    { "LookupAccountSidLocalW", 0 },
    { "LsaAddAccountRights", 0 },
    { "LsaClose", 0 },
    { "LsaCreateSecret", 0 },
    { "LsaDelete", 0 },
    { "LsaEnumerateAccountRights", 0 },
    { "LsaEnumerateAccountsWithUserRight", 0 },
    { "LsaFreeMemory", 0 },
    { "LsaICLookupNames", 0 },
    { "LsaICLookupNamesWithCreds", 0 },
    { "LsaICLookupSids", 0 },
    { "LsaICLookupSidsWithCreds", 0 },
    { "LsaIOpenPolicyWithCreds", 0 },
    { "LsaLookupClose", 0 },
    { "LsaLookupFreeMemory", 0 },
    { "LsaLookupGetDomainInfo", 0 },
    { "LsaLookupManageSidNameMapping", 0 },
    { "LsaLookupNames2", 0 },
    { "LsaLookupOpenLocalPolicy", 0 },
    { "LsaLookupSids", 0 },
    { "LsaLookupSids2", 0 },
    { "LsaLookupTranslateNames", 0 },
    { "LsaLookupTranslateSids", 0 },
    { "LsaLookupUserAccountType", 0 },
    { "LsaOpenPolicy", 0 },
    { "LsaOpenSecret", 0 },
    { "LsaQueryInformationPolicy", 0 },
    { "LsaQuerySecret", 0 },
    { "LsaRemoveAccountRights", 0 },
    { "LsaRetrievePrivateData", 0 },
    { "LsaSetInformationPolicy", 0 },
    { "LsaSetSecret", 0 },
    { "LsaStorePrivateData", 0 },
    { "NotifyServiceStatusChange", 0 },
    { "NotifyServiceStatusChangeA", 0 },
    { "NotifyServiceStatusChangeW", 0 },
    { "OpenSCManagerA", 0 },
    { "OpenSCManagerW", 0 },
    { "OpenServiceA", 0 },
    { "OpenServiceW", 0 },
    { "OpenTraceFromBufferStream", 0 },
    { "OpenTraceFromFile", 0 },
    { "OpenTraceFromRealTimeLogger", 0 },
    { "OpenTraceFromRealTimeLoggerWithAllocationOptions", 0 },
    { "OpenTraceW", 0 },
    { "ProcessTrace", 0 },
    { "ProcessTraceAddBufferToBufferStream", 0 },
    { "ProcessTraceBufferDecrementReference", 0 },
    { "ProcessTraceBufferIncrementReference", 0 },
    { "QueryAllTracesA", 0 },
    { "QueryAllTracesW", 0 },
    { "QueryLocalUserServiceName", 0 },
    { "QueryServiceConfig2A", 0 },
    { "QueryServiceConfig2W", 0 },
    { "QueryServiceConfigA", 0 },
    { "QueryServiceConfigW", 0 },
    { "QueryServiceDynamicInformation", 0 },
    { "QueryServiceObjectSecurity", 0 },
    { "QueryServiceStatus", 0 },
    { "QueryServiceStatusEx", 0 },
    { "QueryTraceProcessingHandle", 0 },
    { "QueryTransientObjectSecurityDescriptor", 0 },
    { "QueryUserServiceName", 0 },
    { "QueryUserServiceNameForContext", 0 },
    { "RegisterServiceCtrlHandlerA", 0 },
    { "RegisterServiceCtrlHandlerExA", 0 },
    { "RegisterServiceCtrlHandlerExW", 0 },
    { "RegisterServiceCtrlHandlerW", 0 },
    { "RegisterTraceGuidsA", "NTDLL.EtwRegisterTraceGuidsA" },
    { "ReleaseIdentityProviderEnumContext", 0 },
    { "RemoveTraceCallback", 0 },
    { "ReparseServiceConfig", 0 },
    { "RpcClientCapabilityCheck", 0 },
    { "ScSendSynchronousPowerMessage", 0 },
    { "SetLocalRpcServerInterfaceSecurity", 0 },
    { "SetLocalRpcServerProtseqSecurity", 0 },
    { "SetServiceObjectSecurity", 0 },
    { "SetServiceStatus", 0 },
    { "SetTraceCallback", 0 },
    { "StartServiceA", 0 },
    { "StartServiceCtrlDispatcherA", 0 },
    { "StartServiceCtrlDispatcherW", 0 },
    { "StartServiceW", 0 },
    { "StartTraceA", 0 },
    { "StartTraceW", 0 },
    { "StopTraceW", 0 },
    { "SubscribeServiceChangeNotifications", 0 },
    { "TraceConfigureLastBranchRecord", 0 },
    { "TraceQueryInformation", 0 },
    { "TraceSetInformation", 0 },
    { "UnsubscribeServiceChangeNotifications", 0 },
    { "WaitServiceState", 0 },
};

const int g_sechostExportCount = (int)(sizeof(g_sechostExports) / sizeof(g_sechostExports[0]));

/* Bounded operator-token lookup helpers retained from the measured model. */
static const unsigned char g_SeOperatorCode[24] = {
    0x87, 0x8D, 0x80, 0x85, 0x81, 0x83, 0xA0, 0xA1,
    0xA3, 0x82, 0x84, 0x86, 0x8E, 0x88, 0x8F, 0xA2,
    0x89, 0x90, 0x8A, 0x91, 0x8B, 0x92, 0x8C, 0x93
};

unsigned int
SeGetOperatorCodeAtIndex(int Index)
{
    if (Index < 0 || Index >= 24) {
        return 0;
    }
    return (unsigned int)g_SeOperatorCode[Index];
}

unsigned int
SeGetOperatorIndexByToken(unsigned int Token)
{
    int i;
    for (i = 0; i < 24; i++) {
        if ((unsigned int)g_SeOperatorCode[i] == Token) {
            return (unsigned int)i;
        }
    }
    return 0xFFFFFFFFu;
}

int
SeGetOperatorUnaryAtIndex(int Index)
{
    if (Index < 0 || Index >= 24) {
        return 0;
    }
    return (Index <= 1 || Index >= 15) ? 1 : 0;
}
