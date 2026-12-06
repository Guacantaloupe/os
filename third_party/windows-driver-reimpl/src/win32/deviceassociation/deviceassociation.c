/*
 * deviceassociation.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 33, forwarders 0, EAT slots 33, ordinal-only 0
 */

typedef struct _DEVICEASSOCIATION_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DEVICEASSOCIATION_EXPORT;

const char* const g_DEVICEASSOCIATION_ModuleName = "deviceassociation.dll";
const int g_DEVICEASSOCIATION_NamedCount = 33;
const int g_DEVICEASSOCIATION_SlotCount = 33;

const DEVICEASSOCIATION_EXPORT g_DEVICEASSOCIATION_Exports[] = {
    { "DafAepExport", 0 },
    { "DafAepImport", 0 },
    { "DafChallengeDevicePresence", 0 },
    { "DafCloseAssociationContext", 0 },
    { "DafCloseChallengeContext", 0 },
    { "DafCloseImportExportContext", 0 },
    { "DafCloseInboundContext", 0 },
    { "DafCreateAssociationContext", 0 },
    { "DafCreateAssociationContextForApp", 0 },
    { "DafCreateAssociationContextFromOobBlob", 0 },
    { "DafCreateAssociationSetContextForAep", 0 },
    { "DafCreateAssociationSetContexts", 0 },
    { "DafCreateChallengeContext", 0 },
    { "DafCreateDeviceChallengeContext", 0 },
    { "DafCreateDeviceInterfaceChallengeContext", 0 },
    { "DafCreateImportExportContext", 0 },
    { "DafCreateInboundContext", 0 },
    { "DafGenerateProvider", 0 },
    { "DafGetInboundAssociationResultForAppActivation", 0 },
    { "DafMemFree", 0 },
    { "DafRegisterForInboundAssociationsAppActivation", 0 },
    { "DafRegisterProvider", 0 },
    { "DafSelectCeremony", 0 },
    { "DafStartAepExport", 0 },
    { "DafStartAepImport", 0 },
    { "DafStartDeviceStatusNotification", 0 },
    { "DafStartEnumCeremonies", 0 },
    { "DafStartFinalize", 0 },
    { "DafStartListenForInboundAssociations", 0 },
    { "DafStartReadCeremonyData", 0 },
    { "DafStartRemoveAssociation", 0 },
    { "DafStartWriteCeremonyData", 0 },
    { "DafUnregisterProvider", 0 },
};

const int g_DEVICEASSOCIATION_ExportCount = 33;
