/*
 * devobj.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 52, forwarders 0, EAT slots 52, ordinal-only 0
 */

typedef struct _DEVOBJ_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DEVOBJ_EXPORT;

const char* const g_DEVOBJ_ModuleName = "devobj.dll";
const int g_DEVOBJ_NamedCount = 52;
const int g_DEVOBJ_SlotCount = 52;

const DEVOBJ_EXPORT g_DEVOBJ_Exports[] = {
    { "DevObjBuildClassInfoList", 0 },
    { "DevObjChangeState", 0 },
    { "DevObjClassGuidsFromName", 0 },
    { "DevObjClassNameFromGuid", 0 },
    { "DevObjCreateClassDeviceInfoList", 0 },
    { "DevObjCreateDevRegKey", 0 },
    { "DevObjCreateDeviceInfo", 0 },
    { "DevObjCreateDeviceInfoList", 0 },
    { "DevObjCreateDeviceInterface", 0 },
    { "DevObjCreateDeviceInterfaceRegKey", 0 },
    { "DevObjDeleteAllInterfacesForDevice", 0 },
    { "DevObjDeleteDevRegKey", 0 },
    { "DevObjDeleteDevice", 0 },
    { "DevObjDeleteDeviceInfo", 0 },
    { "DevObjDeleteDeviceInterfaceData", 0 },
    { "DevObjDeleteDeviceInterfaceRegKey", 0 },
    { "DevObjDestroyDeviceInfoList", 0 },
    { "DevObjEnumDeviceInfo", 0 },
    { "DevObjEnumDeviceInterfaces", 0 },
    { "DevObjGetClassDescription", 0 },
    { "DevObjGetClassDevs", 0 },
    { "DevObjGetClassProperty", 0 },
    { "DevObjGetClassPropertyKeys", 0 },
    { "DevObjGetClassRegistryProperty", 0 },
    { "DevObjGetDeviceInfoDetail", 0 },
    { "DevObjGetDeviceInfoListClass", 0 },
    { "DevObjGetDeviceInfoListDetail", 0 },
    { "DevObjGetDeviceInstanceId", 0 },
    { "DevObjGetDeviceInterfaceAlias", 0 },
    { "DevObjGetDeviceInterfaceDetail", 0 },
    { "DevObjGetDeviceInterfaceProperty", 0 },
    { "DevObjGetDeviceInterfacePropertyKeys", 0 },
    { "DevObjGetDeviceProperty", 0 },
    { "DevObjGetDevicePropertyKeys", 0 },
    { "DevObjGetDeviceRegistryProperty", 0 },
    { "DevObjLocateDevice", 0 },
    { "DevObjOpenClassRegKey", 0 },
    { "DevObjOpenDevRegKey", 0 },
    { "DevObjOpenDeviceInfo", 0 },
    { "DevObjOpenDeviceInterface", 0 },
    { "DevObjOpenDeviceInterfaceRegKey", 0 },
    { "DevObjRegisterDeviceInfo", 0 },
    { "DevObjRemoveDeviceInterface", 0 },
    { "DevObjRestartDevices", 0 },
    { "DevObjSetClassProperty", 0 },
    { "DevObjSetClassRegistryProperty", 0 },
    { "DevObjSetDeviceInfoDetail", 0 },
    { "DevObjSetDeviceInterfaceDefault", 0 },
    { "DevObjSetDeviceInterfaceProperty", 0 },
    { "DevObjSetDeviceProperty", 0 },
    { "DevObjSetDeviceRegistryProperty", 0 },
    { "DevObjUninstallDevice", 0 },
};

const int g_DEVOBJ_ExportCount = 52;
