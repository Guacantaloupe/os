/*
 * msctf.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 78, forwarders 0
 */

typedef struct _MSCTF_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MSCTF_EXPORT;

const char* const g_MSCTF_ModuleName = "msctf.dll";

const MSCTF_EXPORT g_MSCTF_Exports[] = {
    { "CtfImeAssociateFocus", 0 },
    { "CtfImeConfigure", 0 },
    { "CtfImeConversionList", 0 },
    { "CtfImeCreateInputContext", 0 },
    { "CtfImeCreateThreadMgr", 0 },
    { "CtfImeDestroy", 0 },
    { "CtfImeDestroyInputContext", 0 },
    { "CtfImeDestroyThreadMgr", 0 },
    { "CtfImeDispatchDefImeMessage", 0 },
    { "CtfImeEnumRegisterWord", 0 },
    { "CtfImeEscape", 0 },
    { "CtfImeEscapeEx", 0 },
    { "CtfImeGetGuidAtom", 0 },
    { "CtfImeGetRegisterWordStyle", 0 },
    { "CtfImeInquire", 0 },
    { "CtfImeInquireExW", 0 },
    { "CtfImeIsGuidMapEnable", 0 },
    { "CtfImeIsIME", 0 },
    { "CtfImeProcessCicHotkey", 0 },
    { "CtfImeProcessKey", 0 },
    { "CtfImeRegisterWord", 0 },
    { "CtfImeSelect", 0 },
    { "CtfImeSelectEx", 0 },
    { "CtfImeSetActiveContext", 0 },
    { "CtfImeSetCompositionString", 0 },
    { "CtfImeSetFocus", 0 },
    { "CtfImeToAsciiEx", 0 },
    { "CtfImeUnregisterWord", 0 },
    { "CtfNotifyIME", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "GetHandwritingStrokeIdForPointer", 0 },
    { "GetLogonUserSid", 0 },
    { "HasDeferredInputForCoreDispatcher", 0 },
    { "InputFocusMonitorCreate", 0 },
    { "RegisterHandwritingInputRoutingCallback", 0 },
    { "SetInputScope", 0 },
    { "SetInputScopeXML", 0 },
    { "SetInputScopes", 0 },
    { "SetInputScopes2", 0 },
    { "TF_CUASAppFix", 0 },
    { "TF_CanUninitialize", 0 },
    { "TF_CleanUpPrivateMessages", 0 },
    { "TF_CreateCategoryMgr", 0 },
    { "TF_CreateCicLoadMutex", 0 },
    { "TF_CreateCicLoadWinStaMutex", 0 },
    { "TF_CreateDisplayAttributeMgr", 0 },
    { "TF_CreateInputProcessorProfiles", 0 },
    { "TF_CreateLangBarItemMgr", 0 },
    { "TF_CreateLangBarMgr", 0 },
    { "TF_CreateThreadMgr", 0 },
    { "TF_GetAppCompatFlags", 0 },
    { "TF_GetCompatibleKeyboardLayout", 0 },
    { "TF_GetGlobalCompartment", 0 },
    { "TF_GetInitSystemFlags", 0 },
    { "TF_GetInputScope", 0 },
    { "TF_GetShowFloatingStatus", 0 },
    { "TF_GetThreadFlags", 0 },
    { "TF_GetThreadMgr", 0 },
    { "TF_InitSystem", 0 },
    { "TF_InvalidAssemblyListCacheIfExist", 0 },
    { "TF_IsCtfmonRunning", 0 },
    { "TF_IsLanguageBarEnabled", 0 },
    { "TF_IsThreadWithFlags", 0 },
    { "TF_MapCompatibleHKL", 0 },
    { "TF_MapCompatibleKeyboardTip", 0 },
    { "TF_Notify", 0 },
    { "TF_PostAllThreadMsg", 0 },
    { "TF_RunInputCPL", 0 },
    { "TF_SendLangBandMsg", 0 },
    { "TF_SetDefaultRemoteKeyboardLayout", 0 },
    { "TF_SetShowFloatingStatus", 0 },
    { "TF_SetThreadFlags", 0 },
    { "TF_UninitSystem", 0 },
    { "TF_WaitForInitialized", 0 },
    { "TextInputClientWrapperCreate", 0 },
};

const int g_MSCTF_ExportCount = (int)(sizeof(g_MSCTF_Exports) / sizeof(g_MSCTF_Exports[0]));