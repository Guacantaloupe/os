/*
 * atl.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 54, forwarders 0, EAT slots 54, ordinal-only 0
 */

typedef struct _ATL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} ATL_EXPORT;

const char* const g_ATL_ModuleName = "atl.dll";
const int g_ATL_NamedCount = 54;
const int g_ATL_SlotCount = 54;

const ATL_EXPORT g_ATL_Exports[] = {
    { "AtlAdvise", 0 },
    { "AtlAxAttachControl", 0 },
    { "AtlAxCreateControl", 0 },
    { "AtlAxCreateControlEx", 0 },
    { "AtlAxCreateDialogA", 0 },
    { "AtlAxCreateDialogW", 0 },
    { "AtlAxDialogBoxA", 0 },
    { "AtlAxDialogBoxW", 0 },
    { "AtlAxGetControl", 0 },
    { "AtlAxGetHost", 0 },
    { "AtlAxWinInit", 0 },
    { "AtlComPtrAssign", 0 },
    { "AtlComQIPtrAssign", 0 },
    { "AtlCreateTargetDC", 0 },
    { "AtlDevModeW2A", 0 },
    { "AtlFreeMarshalStream", 0 },
    { "AtlGetObjectSourceInterface", 0 },
    { "AtlGetVersion", 0 },
    { "AtlHiMetricToPixel", 0 },
    { "AtlIPersistPropertyBag_Load", 0 },
    { "AtlIPersistPropertyBag_Save", 0 },
    { "AtlIPersistStreamInit_GetSizeMax", 0 },
    { "AtlIPersistStreamInit_Load", 0 },
    { "AtlIPersistStreamInit_Save", 0 },
    { "AtlInternalQueryInterface", 0 },
    { "AtlMarshalPtrInProc", 0 },
    { "AtlModuleAddCreateWndData", 0 },
    { "AtlModuleAddTermFunc", 0 },
    { "AtlModuleExtractCreateWndData", 0 },
    { "AtlModuleGetClassObject", 0 },
    { "AtlModuleInit", 0 },
    { "AtlModuleLoadTypeLib", 0 },
    { "AtlModuleRegisterClassObjects", 0 },
    { "AtlModuleRegisterServer", 0 },
    { "AtlModuleRegisterTypeLib", 0 },
    { "AtlModuleRegisterWndClassInfoA", 0 },
    { "AtlModuleRegisterWndClassInfoW", 0 },
    { "AtlModuleRevokeClassObjects", 0 },
    { "AtlModuleTerm", 0 },
    { "AtlModuleUnRegisterTypeLib", 0 },
    { "AtlModuleUnregisterServer", 0 },
    { "AtlModuleUnregisterServerEx", 0 },
    { "AtlModuleUpdateRegistryFromResourceD", 0 },
    { "AtlPixelToHiMetric", 0 },
    { "AtlRegisterClassCategoriesHelper", 0 },
    { "AtlSetErrorInfo", 0 },
    { "AtlSetErrorInfo2", 0 },
    { "AtlUnadvise", 0 },
    { "AtlUnmarshalPtr", 0 },
    { "AtlWaitWithMessageLoop", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
};

const int g_ATL_ExportCount = 54;
