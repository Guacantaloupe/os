/*
 * activeds.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 29, forwarders 10, EAT slots 29, ordinal-only 0
 */

typedef struct _ACTIVEDS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} ACTIVEDS_EXPORT;

const char* const g_ACTIVEDS_ModuleName = "activeds.dll";
const int g_ACTIVEDS_NamedCount = 29;
const int g_ACTIVEDS_SlotCount = 29;

const ACTIVEDS_EXPORT g_ACTIVEDS_Exports[] = {
    { "ADsBuildEnumerator", 0 },
    { "ADsBuildVarArrayInt", 0 },
    { "ADsBuildVarArrayStr", 0 },
    { "ADsDecodeBinaryData", "ADSLDPC.ADsDecodeBinaryData" },
    { "ADsEncodeBinaryData", "ADSLDPC.ADsEncodeBinaryData" },
    { "ADsEnumerateNext", 0 },
    { "ADsFreeEnumerator", 0 },
    { "ADsGetLastError", "ADSLDPC.ADsGetLastError" },
    { "ADsGetObject", 0 },
    { "ADsOpenObject", 0 },
    { "ADsSetLastError", "ADSLDPC.ADsSetLastError" },
    { "AdsFreeAdsValues", 0 },
    { "AdsTypeToPropVariant", 0 },
    { "AdsTypeToPropVariant2", 0 },
    { "AllocADsMem", "ADSLDPC.AllocADsMem" },
    { "AllocADsStr", "ADSLDPC.AllocADsStr" },
    { "BinarySDToSecurityDescriptor", 0 },
    { "ConvertSecDescriptorToVariant", 0 },
    { "ConvertSecurityDescriptorToSecDes", 0 },
    { "ConvertTrusteeToSid", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "FreeADsMem", "ADSLDPC.FreeADsMem" },
    { "FreeADsStr", "ADSLDPC.FreeADsStr" },
    { "PropVariantToAdsType", 0 },
    { "PropVariantToAdsType2", 0 },
    { "ReallocADsMem", "ADSLDPC.ReallocADsMem" },
    { "ReallocADsStr", "ADSLDPC.ReallocADsStr" },
    { "SecurityDescriptorToBinarySD", 0 },
};

const int g_ACTIVEDS_ExportCount = 29;
