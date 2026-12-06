/*
 * winnsi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 15, forwarders 0, EAT slots 15, ordinal-only 0
 */

typedef struct _WINNSI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WINNSI_EXPORT;

const char* const g_WINNSI_ModuleName = "winnsi.dll";
const int g_WINNSI_NamedCount = 15;
const int g_WINNSI_SlotCount = 15;

const WINNSI_EXPORT g_WINNSI_Exports[] = {
    { "NsiConnectToServer", 0 },
    { "NsiDisconnectFromServer", 0 },
    { "NsiRpcDeregisterChangeNotification", 0 },
    { "NsiRpcDeregisterChangeNotificationEx", 0 },
    { "NsiRpcEnumerateObjectsAllParameters", 0 },
    { "NsiRpcGetAllParameters", 0 },
    { "NsiRpcGetAllParametersEx", 0 },
    { "NsiRpcGetParameter", 0 },
    { "NsiRpcGetParameterEx", 0 },
    { "NsiRpcRegisterChangeNotification", 0 },
    { "NsiRpcRegisterChangeNotificationEx", 0 },
    { "NsiRpcSetAllParameters", 0 },
    { "NsiRpcSetAllParametersEx", 0 },
    { "NsiRpcSetParameter", 0 },
    { "NsiRpcSetParameterEx", 0 },
};

const int g_WINNSI_ExportCount = 15;
