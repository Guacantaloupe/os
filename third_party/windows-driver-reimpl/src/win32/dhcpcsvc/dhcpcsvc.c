/*
 * dhcpcsvc.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 71, forwarders 0, EAT slots 71, ordinal-only 0
 */

typedef struct _DHCPCSVC_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DHCPCSVC_EXPORT;

const char* const g_DHCPCSVC_ModuleName = "dhcpcsvc.dll";
const int g_DHCPCSVC_NamedCount = 71;
const int g_DHCPCSVC_SlotCount = 71;

const DHCPCSVC_EXPORT g_DHCPCSVC_Exports[] = {
    { "DhcpAcquireParameters", 0 },
    { "DhcpAcquireParametersByBroadcast", 0 },
    { "DhcpCApiCleanup", 0 },
    { "DhcpCApiInitialize", 0 },
    { "DhcpClient_Generalize", 0 },
    { "DhcpDeRegisterConnectionStateNotification", 0 },
    { "DhcpDeRegisterOptions", 0 },
    { "DhcpDeRegisterParamChange", 0 },
    { "DhcpDelPersistentRequestParams", 0 },
    { "DhcpEnableDhcp", 0 },
    { "DhcpEnableDhcpAdvanced", 0 },
    { "DhcpEnableTracing", 0 },
    { "DhcpEnumClasses", 0 },
    { "DhcpEnumInterfaces", 0 },
    { "DhcpFallbackRefreshParams", 0 },
    { "DhcpFreeCachedParamsData", 0 },
    { "DhcpFreeEnumeratedInterfaces", 0 },
    { "DhcpFreeLeaseInfo", 0 },
    { "DhcpFreeLeaseInfoArray", 0 },
    { "DhcpFreeMem", 0 },
    { "DhcpGetClassId", 0 },
    { "DhcpGetClientId", 0 },
    { "DhcpGetDhcpServicedConnections", 0 },
    { "DhcpGetFallbackParams", 0 },
    { "DhcpGetNotificationStatus", 0 },
    { "DhcpGetOriginalSubnetMask", 0 },
    { "DhcpGetTraceArray", 0 },
    { "DhcpGlobalIsShuttingDown", 0 },
    { "DhcpGlobalServiceSyncEvent", 0 },
    { "DhcpGlobalTerminateEvent", 0 },
    { "DhcpHandlePnPEvent", 0 },
    { "DhcpIsEnabled", 0 },
    { "DhcpIsMeteredDetected", 0 },
    { "DhcpLeaseIpAddress", 0 },
    { "DhcpLeaseIpAddressEx", 0 },
    { "DhcpNotifyConfigChange", 0 },
    { "DhcpNotifyConfigChangeEx", 0 },
    { "DhcpNotifyMediaReconnected", 0 },
    { "DhcpOpenGlobalEvent", 0 },
    { "DhcpPersistentRequestParams", 0 },
    { "DhcpQueryLeaseInfo", 0 },
    { "DhcpQueryLeaseInfoArray", 0 },
    { "DhcpQueryLeaseInfoEx", 0 },
    { "DhcpRegisterConnectionStateNotification", 0 },
    { "DhcpRegisterOptions", 0 },
    { "DhcpRegisterParamChange", 0 },
    { "DhcpReleaseIpAddressLease", 0 },
    { "DhcpReleaseIpAddressLeaseEx", 0 },
    { "DhcpReleaseParameters", 0 },
    { "DhcpRemoveDNSRegistrations", 0 },
    { "DhcpRenewIpAddressLease", 0 },
    { "DhcpRenewIpAddressLeaseEx", 0 },
    { "DhcpRequestCachedParams", 0 },
    { "DhcpRequestOptions", 0 },
    { "DhcpRequestParams", 0 },
    { "DhcpRetrieveOptionsViaInform", 0 },
    { "DhcpSetClassId", 0 },
    { "DhcpSetClientId", 0 },
    { "DhcpSetFallbackParams", 0 },
    { "DhcpSetMSFTVendorSpecificOptions", 0 },
    { "DhcpStaticRefreshParams", 0 },
    { "DhcpUndoRequestParams", 0 },
    { "Dhcpv4CheckServerAvailability", 0 },
    { "Dhcpv4EnableDhcpEx", 0 },
    { "McastApiCleanup", 0 },
    { "McastApiStartup", 0 },
    { "McastEnumerateScopes", 0 },
    { "McastGenUID", 0 },
    { "McastReleaseAddress", 0 },
    { "McastRenewAddress", 0 },
    { "McastRequestAddress", 0 },
};

const int g_DHCPCSVC_ExportCount = 71;
