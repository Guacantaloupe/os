/*
 * wwapi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 67, forwarders 0, EAT slots 67, ordinal-only 0
 */

typedef struct _WWAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WWAPI_EXPORT;

const char* const g_WWAPI_ModuleName = "wwapi.dll";
const int g_WWAPI_NamedCount = 67;
const int g_WWAPI_SlotCount = 67;

const WWAPI_EXPORT g_WWAPI_Exports[] = {
    { "Wwan2CloseDeviceServiceCommandSession", 0 },
    { "Wwan2CloseDeviceServiceDataSession", 0 },
    { "Wwan2CloseHandle", 0 },
    { "Wwan2EnumerateDeviceServices", 0 },
    { "Wwan2OpenDeviceServiceCommandSession", 0 },
    { "Wwan2OpenDeviceServiceDataSession", 0 },
    { "Wwan2OpenHandle", 0 },
    { "Wwan2QueryDeviceServiceSupportedCommands", 0 },
    { "Wwan2QueryInterfaces", 0 },
    { "Wwan2RegisterNotification", 0 },
    { "Wwan2SendDeviceServiceCommand", 0 },
    { "Wwan2SubscribePowerStateEvents", 0 },
    { "Wwan2WriteDeviceServiceData", 0 },
    { "WwanAcquireOnDemandConnection", 0 },
    { "WwanActivateNotification", 0 },
    { "WwanAllocateMemory", 0 },
    { "WwanAuthChallenge", 0 },
    { "WwanCloseHandle", 0 },
    { "WwanConnect", 0 },
    { "WwanConnectAdditionalPdpContext", 0 },
    { "WwanConnectByActivityId", 0 },
    { "WwanConvertToInterfaceObject", 0 },
    { "WwanDeleteDMConfigProfile", 0 },
    { "WwanDeleteProfile", 0 },
    { "WwanDisconnect", 0 },
    { "WwanEnumerateInterfaces", 0 },
    { "WwanFreeMemory", 0 },
    { "WwanGetDMConfigBinary", 0 },
    { "WwanGetDMConfigProfile", 0 },
    { "WwanGetDMConfigProfileList", 0 },
    { "WwanGetInfGuidAndProfileByProfileIndex", 0 },
    { "WwanGetInterfaceGuid", 0 },
    { "WwanGetProfile", 0 },
    { "WwanGetProfileHomeProviderName", 0 },
    { "WwanGetProfileIndex", 0 },
    { "WwanGetProfileIstream", 0 },
    { "WwanGetProfileList", 0 },
    { "WwanGetProfileListByPurpose", 0 },
    { "WwanGetProfileMetaData", 0 },
    { "WwanGetProfileState", 0 },
    { "WwanGetTrafficDescriptorList", 0 },
    { "WwanModemLogging", 0 },
    { "WwanOpenHandle", 0 },
    { "WwanQueryIPv6eHRPDControl", 0 },
    { "WwanQueryInterface", 0 },
    { "WwanQueryInterfaceEx", 0 },
    { "WwanRegister", 0 },
    { "WwanRegisterNotification", 0 },
    { "WwanReleaseOnDemandConnection", 0 },
    { "WwanScan", 0 },
    { "WwanSearchProfile", 0 },
    { "WwanSetDMConfigBinary", 0 },
    { "WwanSetDMConfigProfile", 0 },
    { "WwanSetIPv6eHRPDControl", 0 },
    { "WwanSetInterface", 0 },
    { "WwanSetNetworkQuietMode", 0 },
    { "WwanSetProfile", 0 },
    { "WwanSetProfileMetaData", 0 },
    { "WwanSetSmsConfiguration", 0 },
    { "WwanSmsDelete", 0 },
    { "WwanSmsRead", 0 },
    { "WwanSmsSend", 0 },
    { "WwanUiccCloseChannel", 0 },
    { "WwanUiccOpenChannel", 0 },
    { "WwanUiccSendApdu", 0 },
    { "WwanUiccSetTerminalCapability", 0 },
    { "WwanUssdRequest", 0 },
};

const int g_WWAPI_ExportCount = 67;
