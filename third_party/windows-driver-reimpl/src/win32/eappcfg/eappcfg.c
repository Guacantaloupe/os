/*
 * eappcfg.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 15, forwarders 0, EAT slots 15, ordinal-only 0
 */

typedef struct _EAPPCFG_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} EAPPCFG_EXPORT;

const char* const g_EAPPCFG_ModuleName = "eappcfg.dll";
const int g_EAPPCFG_NamedCount = 15;
const int g_EAPPCFG_SlotCount = 15;

const EAPPCFG_EXPORT g_EAPPCFG_Exports[] = {
    { "EapHostPeerConfigBlob2Xml", 0 },
    { "EapHostPeerConfigXml2Blob", 0 },
    { "EapHostPeerCreateMethodConfiguration", 0 },
    { "EapHostPeerCredentialsXml2Blob", 0 },
    { "EapHostPeerFreeErrorMemory", 0 },
    { "EapHostPeerFreeMemory", 0 },
    { "EapHostPeerGetMethodProperties", 0 },
    { "EapHostPeerGetMethods", 0 },
    { "EapHostPeerInvokeConfigUI", 0 },
    { "EapHostPeerInvokeIdentityUI", 0 },
    { "EapHostPeerInvokeInteractiveUI", 0 },
    { "EapHostPeerQueryCredentialInputFields", 0 },
    { "EapHostPeerQueryInteractiveUIInputFields", 0 },
    { "EapHostPeerQueryUIBlobFromInteractiveUIInputFields", 0 },
    { "EapHostPeerQueryUserBlobFromCredentialInputFields", 0 },
};

const int g_EAPPCFG_ExportCount = 15;
