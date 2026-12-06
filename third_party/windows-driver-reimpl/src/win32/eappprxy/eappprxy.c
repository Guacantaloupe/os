/*
 * eappprxy.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 18, forwarders 0, EAT slots 18, ordinal-only 0
 */

typedef struct _EAPPPRXY_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} EAPPPRXY_EXPORT;

const char* const g_EAPPPRXY_ModuleName = "eappprxy.dll";
const int g_EAPPPRXY_NamedCount = 18;
const int g_EAPPPRXY_SlotCount = 18;

const EAPPPRXY_EXPORT g_EAPPPRXY_Exports[] = {
    { "EapHostPeerBeginSession", 0 },
    { "EapHostPeerClearConnection", 0 },
    { "EapHostPeerEndSession", 0 },
    { "EapHostPeerFreeEapError", 0 },
    { "EapHostPeerFreeRuntimeMemory", 0 },
    { "EapHostPeerGetAuthStatus", 0 },
    { "EapHostPeerGetDataToUnplumbCredentials", 0 },
    { "EapHostPeerGetEncryptedPassword", 0 },
    { "EapHostPeerGetIdentity", 0 },
    { "EapHostPeerGetResponseAttributes", 0 },
    { "EapHostPeerGetResult", 0 },
    { "EapHostPeerGetSendPacket", 0 },
    { "EapHostPeerGetUIContext", 0 },
    { "EapHostPeerInitialize", 0 },
    { "EapHostPeerProcessReceivedPacket", 0 },
    { "EapHostPeerSetResponseAttributes", 0 },
    { "EapHostPeerSetUIContext", 0 },
    { "EapHostPeerUninitialize", 0 },
};

const int g_EAPPPRXY_ExportCount = 18;
