/*
 * tdh.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 36, forwarders 0, EAT slots 36, ordinal-only 0
 */

typedef struct _TDH_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} TDH_EXPORT;

const char* const g_TDH_ModuleName = "tdh.dll";
const int g_TDH_NamedCount = 36;
const int g_TDH_SlotCount = 36;

const TDH_EXPORT g_TDH_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "TdhAggregatePayloadFilters", 0 },
    { "TdhApplyPayloadFilter", 0 },
    { "TdhCleanupPayloadEventFilterDescriptor", 0 },
    { "TdhCloseDecodingHandle", 0 },
    { "TdhCreatePayloadFilter", 0 },
    { "TdhDeletePayloadFilter", 0 },
    { "TdhEnumerateManifestProviderEvents", 0 },
    { "TdhEnumerateProviderFieldInformation", 0 },
    { "TdhEnumerateProviderFilters", 0 },
    { "TdhEnumerateProviders", 0 },
    { "TdhEnumerateProvidersForDecodingSource", 0 },
    { "TdhEnumerateRemoteWBEMProviderFieldInformation", 0 },
    { "TdhEnumerateRemoteWBEMProviders", 0 },
    { "TdhFormatProperty", 0 },
    { "TdhGetAllEventsInformation", 0 },
    { "TdhGetDecodingParameter", 0 },
    { "TdhGetEventInformation", 0 },
    { "TdhGetEventMapInformation", 0 },
    { "TdhGetManifestEventInformation", 0 },
    { "TdhGetProperty", 0 },
    { "TdhGetPropertyOffsetAndSize", 0 },
    { "TdhGetPropertySize", 0 },
    { "TdhGetWppMessage", 0 },
    { "TdhGetWppProperty", 0 },
    { "TdhLoadManifest", 0 },
    { "TdhLoadManifestFromBinary", 0 },
    { "TdhLoadManifestFromMemory", 0 },
    { "TdhOpenDecodingHandle", 0 },
    { "TdhQueryProviderFieldInformation", 0 },
    { "TdhQueryRemoteWBEMProviderFieldInformation", 0 },
    { "TdhSetDecodingParameter", 0 },
    { "TdhUnloadManifest", 0 },
    { "TdhUnloadManifestFromMemory", 0 },
    { "TdhValidatePayloadFilter", 0 },
};

const int g_TDH_ExportCount = 36;
