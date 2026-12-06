/*
 * srvcli.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 67, forwarders 0, EAT slots 67, ordinal-only 0
 */

typedef struct _SRVCLI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SRVCLI_EXPORT;

const char* const g_SRVCLI_ModuleName = "srvcli.dll";
const int g_SRVCLI_NamedCount = 67;
const int g_SRVCLI_SlotCount = 67;

const SRVCLI_EXPORT g_SRVCLI_Exports[] = {
    { "I_NetDfsGetVersion", 0 },
    { "I_NetServerSetServiceBits", 0 },
    { "I_NetServerSetServiceBitsEx", 0 },
    { "LocalAliasGet", 0 },
    { "LocalFileClose", 0 },
    { "LocalFileEnum", 0 },
    { "LocalFileEnumEx", 0 },
    { "LocalFileGetInfo", 0 },
    { "LocalFileGetInfoEx", 0 },
    { "LocalServerAlternativePortEnum", 0 },
    { "LocalServerAlternativePortUpdate", 0 },
    { "LocalServerCertificateMappingAceAdd", 0 },
    { "LocalServerCertificateMappingAceRemove", 0 },
    { "LocalServerCertificateMappingAdd", 0 },
    { "LocalServerCertificateMappingEnum", 0 },
    { "LocalServerCertificateMappingGet", 0 },
    { "LocalServerCertificateMappingModify", 0 },
    { "LocalServerCertificateMappingRemove", 0 },
    { "LocalServerSmbDirectModuleControl", 0 },
    { "LocalSessionDel", 0 },
    { "LocalSessionEnum", 0 },
    { "LocalSessionEnumEx", 0 },
    { "LocalSessionGetInfo", 0 },
    { "LocalSessionGetInfoEx", 0 },
    { "LocalShareAdd", 0 },
    { "LocalShareDelEx", 0 },
    { "LocalShareEnum", 0 },
    { "LocalShareEnumEx", 0 },
    { "LocalShareGetInfo", 0 },
    { "LocalShareGetInfoEx", 0 },
    { "LocalShareSetInfo", 0 },
    { "NetConnectionEnum", 0 },
    { "NetFileClose", 0 },
    { "NetFileEnum", 0 },
    { "NetFileGetInfo", 0 },
    { "NetRemoteTOD", 0 },
    { "NetServerAliasAdd", 0 },
    { "NetServerAliasDel", 0 },
    { "NetServerAliasEnum", 0 },
    { "NetServerComputerNameAdd", 0 },
    { "NetServerComputerNameDel", 0 },
    { "NetServerDiskEnum", 0 },
    { "NetServerGetInfo", 0 },
    { "NetServerSetInfo", 0 },
    { "NetServerStatisticsGet", 0 },
    { "NetServerTransportAdd", 0 },
    { "NetServerTransportAddEx", 0 },
    { "NetServerTransportDel", 0 },
    { "NetServerTransportEnum", 0 },
    { "NetSessionDel", 0 },
    { "NetSessionEnum", 0 },
    { "NetSessionGetInfo", 0 },
    { "NetShareAdd", 0 },
    { "NetShareCheck", 0 },
    { "NetShareDel", 0 },
    { "NetShareDelEx", 0 },
    { "NetShareDelSticky", 0 },
    { "NetShareEnum", 0 },
    { "NetShareEnumSticky", 0 },
    { "NetShareGetInfo", 0 },
    { "NetShareSetInfo", 0 },
    { "NetpsNameCanonicalize", 0 },
    { "NetpsNameCompare", 0 },
    { "NetpsNameValidate", 0 },
    { "NetpsPathCanonicalize", 0 },
    { "NetpsPathCompare", 0 },
    { "NetpsPathType", 0 },
};

const int g_SRVCLI_ExportCount = 67;
