/*
 * oleacc.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 28, forwarders 0
 */

typedef struct _OLEACC_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} OLEACC_EXPORT;

const char* const g_OLEACC_ModuleName = "oleacc.dll";

const OLEACC_EXPORT g_OLEACC_Exports[] = {
    { "AccGetRunningUtilityState", 0 },
    { "AccNotifyTouchInteraction", 0 },
    { "AccSetRunningUtilityState", 0 },
    { "AccessibleChildren", 0 },
    { "AccessibleObjectFromEvent", 0 },
    { "AccessibleObjectFromPoint", 0 },
    { "AccessibleObjectFromWindow", 0 },
    { "AccessibleObjectFromWindowTimeout", 0 },
    { "CreateStdAccessibleObject", 0 },
    { "CreateStdAccessibleProxyA", 0 },
    { "CreateStdAccessibleProxyW", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "GetOleaccVersionInfo", 0 },
    { "GetProcessHandleFromHwnd", 0 },
    { "GetRoleTextA", 0 },
    { "GetRoleTextW", 0 },
    { "GetStateTextA", 0 },
    { "GetStateTextW", 0 },
    { "IID_IAccessible", 0 },
    { "IID_IAccessibleHandler", 0 },
    { "LIBID_Accessibility", 0 },
    { "LresultFromObject", 0 },
    { "ObjectFromLresult", 0 },
    { "PropMgrClient_LookupProp", 0 },
    { "WindowFromAccessibleObject", 0 },
};

const int g_OLEACC_ExportCount = (int)(sizeof(g_OLEACC_Exports) / sizeof(g_OLEACC_Exports[0]));