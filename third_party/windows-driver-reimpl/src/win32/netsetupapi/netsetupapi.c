/*
 * netsetupapi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 28, forwarders 0, EAT slots 28, ordinal-only 0
 */

typedef struct _NETSETUPAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} NETSETUPAPI_EXPORT;

const char* const g_NETSETUPAPI_ModuleName = "netsetupapi.dll";
const int g_NETSETUPAPI_NamedCount = 28;
const int g_NETSETUPAPI_SlotCount = 28;

const NETSETUPAPI_EXPORT g_NETSETUPAPI_Exports[] = {
    { "NetSetupClose", 0 },
    { "NetSetupCloseObjectQuery", 0 },
    { "NetSetupCommit", 0 },
    { "NetSetupCreateObject", 0 },
    { "NetSetupCreateObjectQuery", 0 },
    { "NetSetupDeleteObject", 0 },
    { "NetSetupFreeObjectProperties", 0 },
    { "NetSetupFreeObjects", 0 },
    { "NetSetupFreeSerializedFilter", 0 },
    { "NetSetupGetFilterClassBottomDriver", 0 },
    { "NetSetupGetFilterClassTopDriver", 0 },
    { "NetSetupGetObjectProperties", 0 },
    { "NetSetupGetObjectPropertyKeys", 0 },
    { "NetSetupGetObjects", 0 },
    { "NetSetupInitialize", 0 },
    { "NetSetupOpenAdvancedPropertyKey", 0 },
    { "NetSetupResetFilterClassBottomDriver", 0 },
    { "NetSetupResetFilterClassTopDriver", 0 },
    { "NetSetupRollback", 0 },
    { "NetSetupSerializeFilter", 0 },
    { "NetSetupSetFilterClassBottomDriver", 0 },
    { "NetSetupSetFilterClassTopDriver", 0 },
    { "NetSetupSetKeywordValue", 0 },
    { "NetSetupSetObjectProperties", 0 },
    { "NetSetupSynchronizeDevices", 0 },
    { "NetSetupValidateTransaction", 0 },
    { "OnMachineUILanguageInit", 0 },
    { "OnMachineUILanguageSwitch", 0 },
};

const int g_NETSETUPAPI_ExportCount = 28;
