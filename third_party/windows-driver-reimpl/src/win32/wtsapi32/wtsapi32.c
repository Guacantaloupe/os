/*
 * wtsapi32.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 78, forwarders 0, EAT slots 78, ordinal-only 0
 */

typedef struct _WTSAPI32_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WTSAPI32_EXPORT;

const char* const g_WTSAPI32_ModuleName = "wtsapi32.dll";
const int g_WTSAPI32_NamedCount = 78;
const int g_WTSAPI32_SlotCount = 78;

const WTSAPI32_EXPORT g_WTSAPI32_Exports[] = {
    { "EXPERIMENTAL_WTSCreateHeadlessSession", 0 },
    { "EXPERIMENTAL_WTSStopHeadlessSession", 0 },
    { "IsInteractiveUserSession", 0 },
    { "QueryActiveSession", 0 },
    { "QueryUserToken", 0 },
    { "RegisterUsertokenForNoWinlogon", 0 },
    { "WTSActiveSessionExists", 0 },
    { "WTSCloseServer", 0 },
    { "WTSCloudAuthClose", 0 },
    { "WTSCloudAuthConvertAssertionToSerializedUserCredential", 0 },
    { "WTSCloudAuthDuplicateSerializedUserCredential", 0 },
    { "WTSCloudAuthGetServerNonce", 0 },
    { "WTSCloudAuthNetworkLogonWithSerializedCredential", 0 },
    { "WTSCloudAuthOpen", 0 },
    { "WTSConnectSessionA", 0 },
    { "WTSConnectSessionW", 0 },
    { "WTSCreateListenerA", 0 },
    { "WTSCreateListenerW", 0 },
    { "WTSDisconnectSession", 0 },
    { "WTSEnableChildSessions", 0 },
    { "WTSEnumerateListenersA", 0 },
    { "WTSEnumerateListenersW", 0 },
    { "WTSEnumerateProcessesA", 0 },
    { "WTSEnumerateProcessesExA", 0 },
    { "WTSEnumerateProcessesExW", 0 },
    { "WTSEnumerateProcessesW", 0 },
    { "WTSEnumerateServersA", 0 },
    { "WTSEnumerateServersW", 0 },
    { "WTSEnumerateSessionsA", 0 },
    { "WTSEnumerateSessionsExA", 0 },
    { "WTSEnumerateSessionsExW", 0 },
    { "WTSEnumerateSessionsW", 0 },
    { "WTSFreeMemory", 0 },
    { "WTSFreeMemoryExA", 0 },
    { "WTSFreeMemoryExW", 0 },
    { "WTSGetChildSessionId", 0 },
    { "WTSGetListenerSecurityA", 0 },
    { "WTSGetListenerSecurityW", 0 },
    { "WTSIsChildSessionsEnabled", 0 },
    { "WTSLogoffSession", 0 },
    { "WTSOpenServerA", 0 },
    { "WTSOpenServerExA", 0 },
    { "WTSOpenServerExW", 0 },
    { "WTSOpenServerW", 0 },
    { "WTSQueryListenerConfigA", 0 },
    { "WTSQueryListenerConfigW", 0 },
    { "WTSQuerySessionInformationA", 0 },
    { "WTSQuerySessionInformationW", 0 },
    { "WTSQueryUserConfigA", 0 },
    { "WTSQueryUserConfigW", 0 },
    { "WTSQueryUserToken", 0 },
    { "WTSRegisterSessionNotification", 0 },
    { "WTSRegisterSessionNotificationEx", 0 },
    { "WTSSendMessageA", 0 },
    { "WTSSendMessageW", 0 },
    { "WTSSetListenerSecurityA", 0 },
    { "WTSSetListenerSecurityW", 0 },
    { "WTSSetRenderHint", 0 },
    { "WTSSetSessionInformationA", 0 },
    { "WTSSetSessionInformationW", 0 },
    { "WTSSetUserConfigA", 0 },
    { "WTSSetUserConfigW", 0 },
    { "WTSShutdownSystem", 0 },
    { "WTSStartRemoteControlSessionA", 0 },
    { "WTSStartRemoteControlSessionW", 0 },
    { "WTSStopRemoteControlSession", 0 },
    { "WTSTerminateProcess", 0 },
    { "WTSUnRegisterSessionNotification", 0 },
    { "WTSUnRegisterSessionNotificationEx", 0 },
    { "WTSVirtualChannelClose", 0 },
    { "WTSVirtualChannelOpen", 0 },
    { "WTSVirtualChannelOpenEx", 0 },
    { "WTSVirtualChannelPurgeInput", 0 },
    { "WTSVirtualChannelPurgeOutput", 0 },
    { "WTSVirtualChannelQuery", 0 },
    { "WTSVirtualChannelRead", 0 },
    { "WTSVirtualChannelWrite", 0 },
    { "WTSWaitSystemEvent", 0 },
};

const int g_WTSAPI32_ExportCount = 78;
