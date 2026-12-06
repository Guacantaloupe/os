/*
 * mpr.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 85, forwarders 0, EAT slots 85, ordinal-only 0
 */

typedef struct _MPR_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MPR_EXPORT;

const char* const g_MPR_ModuleName = "mpr.dll";
const int g_MPR_NamedCount = 85;
const int g_MPR_SlotCount = 85;

const MPR_EXPORT g_MPR_Exports[] = {
    { "DoBroadcastSystemMessage", 0 },
    { "DoCommandLinePrompt", 0 },
    { "DoPasswordDialog", 0 },
    { "DoProfileErrorDialog", 0 },
    { "I_MprSaveConn", 0 },
    { "MultinetGetConnectionPerformanceA", 0 },
    { "MultinetGetConnectionPerformanceW", 0 },
    { "MultinetGetErrorTextA", 0 },
    { "MultinetGetErrorTextW", 0 },
    { "ShowReconnectDialog", 0 },
    { "ShowReconnectDialogEnd", 0 },
    { "ShowReconnectDialogUI", 0 },
    { "WNetAddConnection2A", 0 },
    { "WNetAddConnection2W", 0 },
    { "WNetAddConnection3A", 0 },
    { "WNetAddConnection3W", 0 },
    { "WNetAddConnection4A", 0 },
    { "WNetAddConnection4W", 0 },
    { "WNetAddConnectionA", 0 },
    { "WNetAddConnectionW", 0 },
    { "WNetCancelConnection2A", 0 },
    { "WNetCancelConnection2W", 0 },
    { "WNetCancelConnectionA", 0 },
    { "WNetCancelConnectionW", 0 },
    { "WNetClearConnections", 0 },
    { "WNetCloseEnum", 0 },
    { "WNetConnectionDialog", 0 },
    { "WNetConnectionDialog1A", 0 },
    { "WNetConnectionDialog1W", 0 },
    { "WNetConnectionDialog2", 0 },
    { "WNetDirectoryNotifyA", 0 },
    { "WNetDirectoryNotifyW", 0 },
    { "WNetDisconnectDialog", 0 },
    { "WNetDisconnectDialog1A", 0 },
    { "WNetDisconnectDialog1W", 0 },
    { "WNetDisconnectDialog2", 0 },
    { "WNetEnumResourceA", 0 },
    { "WNetEnumResourceW", 0 },
    { "WNetFormatNetworkNameA", 0 },
    { "WNetFormatNetworkNameW", 0 },
    { "WNetGetConnection2A", 0 },
    { "WNetGetConnection2W", 0 },
    { "WNetGetConnection3A", 0 },
    { "WNetGetConnection3W", 0 },
    { "WNetGetConnectionA", 0 },
    { "WNetGetConnectionW", 0 },
    { "WNetGetDirectoryTypeA", 0 },
    { "WNetGetDirectoryTypeW", 0 },
    { "WNetGetHomeDirectoryW", 0 },
    { "WNetGetLastErrorA", 0 },
    { "WNetGetLastErrorW", 0 },
    { "WNetGetNetworkInformationA", 0 },
    { "WNetGetNetworkInformationW", 0 },
    { "WNetGetPropertyTextA", 0 },
    { "WNetGetPropertyTextW", 0 },
    { "WNetGetProviderNameA", 0 },
    { "WNetGetProviderNameW", 0 },
    { "WNetGetProviderTypeA", 0 },
    { "WNetGetProviderTypeW", 0 },
    { "WNetGetResourceInformationA", 0 },
    { "WNetGetResourceInformationW", 0 },
    { "WNetGetResourceParentA", 0 },
    { "WNetGetResourceParentW", 0 },
    { "WNetGetSearchDialog", 0 },
    { "WNetGetUniversalNameA", 0 },
    { "WNetGetUniversalNameW", 0 },
    { "WNetGetUserA", 0 },
    { "WNetGetUserW", 0 },
    { "WNetLogonNotify", 0 },
    { "WNetOpenEnumA", 0 },
    { "WNetOpenEnumW", 0 },
    { "WNetPasswordChangeNotify", 0 },
    { "WNetPropertyDialogA", 0 },
    { "WNetPropertyDialogW", 0 },
    { "WNetRestoreAllConnectionsW", 0 },
    { "WNetRestoreSingleConnectionW", 0 },
    { "WNetSetConnectionA", 0 },
    { "WNetSetConnectionW", 0 },
    { "WNetSetLastErrorA", 0 },
    { "WNetSetLastErrorW", 0 },
    { "WNetSupportGlobalEnum", 0 },
    { "WNetUseConnection4A", 0 },
    { "WNetUseConnection4W", 0 },
    { "WNetUseConnectionA", 0 },
    { "WNetUseConnectionW", 0 },
};

const int g_MPR_ExportCount = 85;
