/*
 * wkscli.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 29, forwarders 0, EAT slots 29, ordinal-only 0
 */

typedef struct _WKSCLI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WKSCLI_EXPORT;

const char* const g_WKSCLI_ModuleName = "wkscli.dll";
const int g_WKSCLI_NamedCount = 29;
const int g_WKSCLI_SlotCount = 29;

const WKSCLI_EXPORT g_WKSCLI_Exports[] = {
    { "NetAddAlternateComputerName", 0 },
    { "NetEnumerateComputerNames", 0 },
    { "NetGetJoinInformation", 0 },
    { "NetGetJoinableOUs", 0 },
    { "NetJoinDomain", 0 },
    { "NetRemoveAlternateComputerName", 0 },
    { "NetRenameMachineInDomain", 0 },
    { "NetSetPrimaryComputerName", 0 },
    { "NetUnjoinDomain", 0 },
    { "NetUseAdd", 0 },
    { "NetUseDel", 0 },
    { "NetUseEnum", 0 },
    { "NetUseGetInfo", 0 },
    { "NetValidateName", 0 },
    { "NetWkstaGetInfo", 0 },
    { "NetWkstaSetInfo", 0 },
    { "NetWkstaStatisticsGet", 0 },
    { "NetWkstaTransportAdd", 0 },
    { "NetWkstaTransportDel", 0 },
    { "NetWkstaTransportEnum", 0 },
    { "NetWkstaUserEnum", 0 },
    { "NetWkstaUserGetInfo", 0 },
    { "NetWkstaUserSetInfo", 0 },
    { "NetpWkstaClientCertificateMappingAdd", 0 },
    { "NetpWkstaClientCertificateMappingEnum", 0 },
    { "NetpWkstaClientCertificateMappingGet", 0 },
    { "NetpWkstaClientCertificateMappingModify", 0 },
    { "NetpWkstaClientCertificateMappingRemove", 0 },
    { "NetpWkstaClientSmbDirectModuleControl", 0 },
};

const int g_WKSCLI_ExportCount = 29;
