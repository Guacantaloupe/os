/*
 * combase.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 466, forwarders 0
 */

typedef struct _COMBASE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} COMBASE_EXPORT;

const char* const g_COMBASE_ModuleName = "combase.dll";

const COMBASE_EXPORT g_COMBASE_Exports[] = {
    { "CLIPFORMAT_UserFree", 0 },
    { "CLIPFORMAT_UserFree64", 0 },
    { "CLIPFORMAT_UserMarshal", 0 },
    { "CLIPFORMAT_UserMarshal64", 0 },
    { "CLIPFORMAT_UserSize", 0 },
    { "CLIPFORMAT_UserSize64", 0 },
    { "CLIPFORMAT_UserUnmarshal", 0 },
    { "CLIPFORMAT_UserUnmarshal64", 0 },
    { "CLSIDFromOle1Class", 0 },
    { "CLSIDFromProgID", 0 },
    { "CLSIDFromProgIDEx", 0 },
    { "CLSIDFromString", 0 },
    { "CStdAsyncStubBuffer2_Connect", 0 },
    { "CStdAsyncStubBuffer2_Disconnect", 0 },
    { "CStdAsyncStubBuffer2_Release", 0 },
    { "CStdAsyncStubBuffer_AddRef", 0 },
    { "CStdAsyncStubBuffer_Connect", 0 },
    { "CStdAsyncStubBuffer_Disconnect", 0 },
    { "CStdAsyncStubBuffer_Invoke", 0 },
    { "CStdAsyncStubBuffer_QueryInterface", 0 },
    { "CStdAsyncStubBuffer_Release", 0 },
    { "CStdStubBuffer2_Connect", 0 },
    { "CStdStubBuffer2_CountRefs", 0 },
    { "CStdStubBuffer2_Disconnect", 0 },
    { "CStdStubBuffer2_QueryInterface", 0 },
    { "CStdStubBuffer_AddRef", 0 },
    { "CStdStubBuffer_Connect", 0 },
    { "CStdStubBuffer_CountRefs", 0 },
    { "CStdStubBuffer_DebugServerQueryInterface", 0 },
    { "CStdStubBuffer_DebugServerRelease", 0 },
    { "CStdStubBuffer_Disconnect", 0 },
    { "CStdStubBuffer_Invoke", 0 },
    { "CStdStubBuffer_IsIIDSupported", 0 },
    { "CStdStubBuffer_QueryInterface", 0 },
    { "CleanupComl2StateInAllTls", 0 },
    { "CleanupOleStateInAllTls", 0 },
    { "CleanupTlsComl2State", 0 },
    { "CleanupTlsOleState", 0 },
    { "ClearCleanupFlag", 0 },
    { "CoAddComDependencyOnPackage", 0 },
    { "CoAddRefServerProcess", 0 },
    { "CoAllowUnmarshalerCLSID", 0 },
    { "CoCancelCall", 0 },
    { "CoCopyProxy", 0 },
    { "CoCreateErrorInfo", 0 },
    { "CoCreateFreeThreadedMarshaler", 0 },
    { "CoCreateGuid", 0 },
    { "CoCreateInstance", 0 },
    { "CoCreateInstanceEx", 0 },
    { "CoCreateInstanceExFromPackage", 0 },
    { "CoCreateInstanceFromApp", 0 },
    { "CoCreateInstanceFromPackage", 0 },
    { "CoCreateObjectInContext", 0 },
    { "CoDeactivateObject", 0 },
    { "CoDecodeProxy", 0 },
    { "CoDecrementMTAUsage", 0 },
    { "CoDisableCallCancellation", 0 },
    { "CoDisconnectContext", 0 },
    { "CoDisconnectObject", 0 },
    { "CoEnableCallCancellation", 0 },
    { "CoFileTimeNow", 0 },
    { "CoFreeUnusedLibraries", 0 },
    { "CoFreeUnusedLibrariesEx", 0 },
    { "CoGetActivationState", 0 },
    { "CoGetApartmentID", 0 },
    { "CoGetApartmentType", 0 },
    { "CoGetCallContext", 0 },
    { "CoGetCallState", 0 },
    { "CoGetCallerTID", 0 },
    { "CoGetCancelObject", 0 },
    { "CoGetClassObject", 0 },
    { "CoGetClassObjectFromPackage", 0 },
    { "CoGetClassVersion", 0 },
    { "CoGetContextToken", 0 },
    { "CoGetCurrentLogicalThreadId", 0 },
    { "CoGetCurrentProcess", 0 },
    { "CoGetDefaultContext", 0 },
    { "CoGetErrorInfo", 0 },
    { "CoGetInstanceFromFile", 0 },
    { "CoGetInstanceFromIStorage", 0 },
    { "CoGetInterfaceAndReleaseStream", 0 },
    { "CoGetMalloc", 0 },
    { "CoGetMarshalSizeMax", 0 },
    { "CoGetModuleArchitecture", 0 },
    { "CoGetModuleType", 0 },
    { "CoGetObjectContext", 0 },
    { "CoGetPSClsid", 0 },
    { "CoGetProcessIdentifier", 0 },
    { "CoGetStandardMarshal", 0 },
    { "CoGetStdMarshalEx", 0 },
    { "CoGetSystemSecurityPermissions", 0 },
    { "CoGetTreatAsClass", 0 },
    { "CoImpersonateClient", 0 },
    { "CoIncrementMTAUsage", 0 },
    { "CoInitializeEx", 0 },
    { "CoInitializeSecurity", 0 },
    { "CoInitializeWOW", 0 },
    { "CoInvalidateRemoteMachineBindings", 0 },
    { "CoIsHandlerConnected", 0 },
    { "CoIsOle1Class", 0 },
    { "CoLockObjectExternal", 0 },
    { "CoMarshalHresult", 0 },
    { "CoMarshalInterThreadInterfaceInStream", 0 },
    { "CoMarshalInterface", 0 },
    { "CoPopServiceDomain", 0 },
    { "CoPushServiceDomain", 0 },
    { "CoQueryAuthenticationServices", 0 },
    { "CoQueryClientBlanket", 0 },
    { "CoQueryProxyBlanket", 0 },
    { "CoReactivateObject", 0 },
    { "CoRegisterActivationFilter", 0 },
    { "CoRegisterClassObject", 0 },
    { "CoRegisterConsoleHandles", 0 },
    { "CoRegisterDeviceCatalog", 0 },
    { "CoRegisterInitializeSpy", 0 },
    { "CoRegisterMallocSpy", 0 },
    { "CoRegisterMessageFilter", 0 },
    { "CoRegisterPSClsid", 0 },
    { "CoRegisterRacActivationToken", 0 },
    { "CoRegisterSurrogate", 0 },
    { "CoRegisterSurrogateEx", 0 },
    { "CoReleaseMarshalData", 0 },
    { "CoReleaseServerProcess", 0 },
    { "CoResumeClassObjects", 0 },
    { "CoRetireServer", 0 },
    { "CoRevertToSelf", 0 },
    { "CoRevokeClassObject", 0 },
    { "CoRevokeConsoleHandles", 0 },
    { "CoRevokeDeviceCatalog", 0 },
    { "CoRevokeInitializeSpy", 0 },
    { "CoRevokeMallocSpy", 0 },
    { "CoRevokeRacActivationToken", 0 },
    { "CoSetCancelObject", 0 },
    { "CoSetErrorInfo", 0 },
    { "CoSetOutgoingCallState", 0 },
    { "CoSetProxyBlanket", 0 },
    { "CoSuspendClassObjects", 0 },
    { "CoSwitchCallContext", 0 },
    { "CoTaskMemAlloc", 0 },
    { "CoTaskMemFree", 0 },
    { "CoTaskMemRealloc", 0 },
    { "CoTestCancel", 0 },
    { "CoTreatAsClass", 0 },
    { "CoUninitialize", 0 },
    { "CoUnloadingWOW", 0 },
    { "CoUnmarshalHresult", 0 },
    { "CoUnmarshalInterface", 0 },
    { "CoVrfCheckThreadState", 0 },
    { "CoVrfGetThreadState", 0 },
    { "CoVrfReleaseThreadState", 0 },
    { "CoWaitForMultipleHandles", 0 },
    { "CoWaitForMultipleObjects", 0 },
    { "CreateErrorInfo", 0 },
    { "CreateStreamOnHGlobal", 0 },
    { "DcomChannelSetHResult", 0 },
    { "DllDebugObjectRPCHook", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "EnableHookObject", 0 },
    { "FreePropVariantArray", 0 },
    { "FreePropVariantArrayWorker", 0 },
    { "GetCatalogHelper", 0 },
    { "GetErrorInfo", 0 },
    { "GetFuncDescs", 0 },
    { "GetHGlobalFromStream", 0 },
    { "GetHookInterface", 0 },
    { "GetRestrictedErrorInfo", 0 },
    { "HACCEL_UserFree", 0 },
    { "HACCEL_UserFree64", 0 },
    { "HACCEL_UserMarshal", 0 },
    { "HACCEL_UserMarshal64", 0 },
    { "HACCEL_UserSize", 0 },
    { "HACCEL_UserSize64", 0 },
    { "HACCEL_UserUnmarshal", 0 },
    { "HACCEL_UserUnmarshal64", 0 },
    { "HBITMAP_UserFree", 0 },
    { "HBITMAP_UserFree64", 0 },
    { "HBITMAP_UserMarshal", 0 },
    { "HBITMAP_UserMarshal64", 0 },
    { "HBITMAP_UserSize", 0 },
    { "HBITMAP_UserSize64", 0 },
    { "HBITMAP_UserUnmarshal", 0 },
    { "HBITMAP_UserUnmarshal64", 0 },
    { "HBRUSH_UserFree", 0 },
    { "HBRUSH_UserFree64", 0 },
    { "HBRUSH_UserMarshal", 0 },
    { "HBRUSH_UserMarshal64", 0 },
    { "HBRUSH_UserSize", 0 },
    { "HBRUSH_UserSize64", 0 },
    { "HBRUSH_UserUnmarshal", 0 },
    { "HBRUSH_UserUnmarshal64", 0 },
    { "HDC_UserFree", 0 },
    { "HDC_UserFree64", 0 },
    { "HDC_UserMarshal", 0 },
    { "HDC_UserMarshal64", 0 },
    { "HDC_UserSize", 0 },
    { "HDC_UserSize64", 0 },
    { "HDC_UserUnmarshal", 0 },
    { "HDC_UserUnmarshal64", 0 },
    { "HGLOBAL_UserFree", 0 },
    { "HGLOBAL_UserFree64", 0 },
    { "HGLOBAL_UserMarshal", 0 },
    { "HGLOBAL_UserMarshal64", 0 },
    { "HGLOBAL_UserSize", 0 },
    { "HGLOBAL_UserSize64", 0 },
    { "HGLOBAL_UserUnmarshal", 0 },
    { "HGLOBAL_UserUnmarshal64", 0 },
    { "HICON_UserFree", 0 },
    { "HICON_UserFree64", 0 },
    { "HICON_UserMarshal", 0 },
    { "HICON_UserMarshal64", 0 },
    { "HICON_UserSize", 0 },
    { "HICON_UserSize64", 0 },
    { "HICON_UserUnmarshal", 0 },
    { "HICON_UserUnmarshal64", 0 },
    { "HMENU_UserFree", 0 },
    { "HMENU_UserFree64", 0 },
    { "HMENU_UserMarshal", 0 },
    { "HMENU_UserMarshal64", 0 },
    { "HMENU_UserSize", 0 },
    { "HMENU_UserSize64", 0 },
    { "HMENU_UserUnmarshal", 0 },
    { "HMENU_UserUnmarshal64", 0 },
    { "HMONITOR_UserFree", 0 },
    { "HMONITOR_UserFree64", 0 },
    { "HMONITOR_UserMarshal", 0 },
    { "HMONITOR_UserMarshal64", 0 },
    { "HMONITOR_UserSize", 0 },
    { "HMONITOR_UserSize64", 0 },
    { "HMONITOR_UserUnmarshal", 0 },
    { "HMONITOR_UserUnmarshal64", 0 },
    { "HPALETTE_UserFree", 0 },
    { "HPALETTE_UserFree64", 0 },
    { "HPALETTE_UserMarshal", 0 },
    { "HPALETTE_UserMarshal64", 0 },
    { "HPALETTE_UserSize", 0 },
    { "HPALETTE_UserSize64", 0 },
    { "HPALETTE_UserUnmarshal", 0 },
    { "HPALETTE_UserUnmarshal64", 0 },
    { "HRGN_UserFree", 0 },
    { "HRGN_UserFree64", 0 },
    { "HRGN_UserMarshal", 0 },
    { "HRGN_UserMarshal64", 0 },
    { "HRGN_UserSize", 0 },
    { "HRGN_UserSize64", 0 },
    { "HRGN_UserUnmarshal", 0 },
    { "HRGN_UserUnmarshal64", 0 },
    { "HSTRING_UserFree", 0 },
    { "HSTRING_UserFree64", 0 },
    { "HSTRING_UserMarshal", 0 },
    { "HSTRING_UserMarshal64", 0 },
    { "HSTRING_UserSize", 0 },
    { "HSTRING_UserSize64", 0 },
    { "HSTRING_UserUnmarshal", 0 },
    { "HSTRING_UserUnmarshal64", 0 },
    { "HWND_UserFree", 0 },
    { "HWND_UserFree64", 0 },
    { "HWND_UserMarshal", 0 },
    { "HWND_UserMarshal64", 0 },
    { "HWND_UserSize", 0 },
    { "HWND_UserSize64", 0 },
    { "HWND_UserUnmarshal", 0 },
    { "HWND_UserUnmarshal64", 0 },
    { "HkOleRegisterObject", 0 },
    { "IIDFromString", 0 },
    { "InternalAppInvokeExceptionFilter", 0 },
    { "InternalCAggIdRelease", 0 },
    { "InternalCAggIdSetHandler", 0 },
    { "InternalCCFreeUnused", 0 },
    { "InternalCCGetClassInformationForDde", 0 },
    { "InternalCCGetClassInformationFromKey", 0 },
    { "InternalCCSetDdeServerWindow", 0 },
    { "InternalCMLSendReceive", 0 },
    { "InternalCMLSendReceive2", 0 },
    { "InternalCStdIdentityGetIProxyManager", 0 },
    { "InternalCStdIdentityGetInternalUnk", 0 },
    { "InternalCStdIdentityUpdateFlags", 0 },
    { "InternalCallAsProxyExceptionFilter", 0 },
    { "InternalCallFrameExceptionFilter", 0 },
    { "InternalCallerIsAppContainer", 0 },
    { "InternalCanMakeOutCall", 0 },
    { "InternalCanMakeOutCall2", 0 },
    { "InternalCoIsSurrogateProcess", 0 },
    { "InternalCoRegisterDisconnectCallback", 0 },
    { "InternalCoRegisterSurrogatedObject", 0 },
    { "InternalCoStdMarshalObject", 0 },
    { "InternalCoUnregisterDisconnectCallback", 0 },
    { "InternalCompleteObjRef", 0 },
    { "InternalCreateCAggId", 0 },
    { "InternalCreateIdentityHandler", 0 },
    { "InternalDoATClassCreate", 0 },
    { "InternalFillLocalOXIDInfo", 0 },
    { "InternalFreeObjRef", 0 },
    { "InternalGetWindowPropInterface", 0 },
    { "InternalGetWindowPropInterface2", 0 },
    { "InternalIrotEnumRunning", 0 },
    { "InternalIrotEnumRunning2", 0 },
    { "InternalIrotGetObject", 0 },
    { "InternalIrotGetObject2", 0 },
    { "InternalIrotGetObject3", 0 },
    { "InternalIrotGetTimeOfLastChange", 0 },
    { "InternalIrotGetTimeOfLastChange2", 0 },
    { "InternalIrotIsRunning", 0 },
    { "InternalIrotIsRunning2", 0 },
    { "InternalIrotNoteChangeTime", 0 },
    { "InternalIrotRegister", 0 },
    { "InternalIrotRevoke", 0 },
    { "InternalIsApartmentInitialized", 0 },
    { "InternalIsProcessInitialized", 0 },
    { "InternalMarshalObjRef", 0 },
    { "InternalNotifyDDStartOrStop", 0 },
    { "InternalOle1ClassFromCLSID2", 0 },
    { "InternalOleModalLoopBlockFn", 0 },
    { "InternalRegOpenClassKey", 0 },
    { "InternalRegisterWindowPropInterface", 0 },
    { "InternalRegisterWindowPropInterface2", 0 },
    { "InternalReleaseMarshalObjRef", 0 },
    { "InternalRevokeWindowPropInterface", 0 },
    { "InternalSTAInvoke", 0 },
    { "InternalServerExceptionFilter", 0 },
    { "InternalSetAptCallCtrlOnTlsIfRequired", 0 },
    { "InternalSetOleThunkWowPtr", 0 },
    { "InternalStubInvoke", 0 },
    { "InternalTlsAllocData", 0 },
    { "InternalUnmarshalObjRef", 0 },
    { "IsErrorPropagationEnabled", 0 },
    { "NdrCStdStubBuffer2_Release", 0 },
    { "NdrCStdStubBuffer_Release", 0 },
    { "NdrExtStubInitialize", 0 },
    { "NdrOleDllGetClassObject", 0 },
    { "NdrOleInitializeExtension", 0 },
    { "NdrProxyForwardingFunction10", 0 },
    { "NdrProxyForwardingFunction11", 0 },
    { "NdrProxyForwardingFunction12", 0 },
    { "NdrProxyForwardingFunction13", 0 },
    { "NdrProxyForwardingFunction14", 0 },
    { "NdrProxyForwardingFunction15", 0 },
    { "NdrProxyForwardingFunction16", 0 },
    { "NdrProxyForwardingFunction17", 0 },
    { "NdrProxyForwardingFunction18", 0 },
    { "NdrProxyForwardingFunction19", 0 },
    { "NdrProxyForwardingFunction20", 0 },
    { "NdrProxyForwardingFunction21", 0 },
    { "NdrProxyForwardingFunction22", 0 },
    { "NdrProxyForwardingFunction23", 0 },
    { "NdrProxyForwardingFunction24", 0 },
    { "NdrProxyForwardingFunction25", 0 },
    { "NdrProxyForwardingFunction26", 0 },
    { "NdrProxyForwardingFunction27", 0 },
    { "NdrProxyForwardingFunction28", 0 },
    { "NdrProxyForwardingFunction29", 0 },
    { "NdrProxyForwardingFunction3", 0 },
    { "NdrProxyForwardingFunction30", 0 },
    { "NdrProxyForwardingFunction31", 0 },
    { "NdrProxyForwardingFunction32", 0 },
    { "NdrProxyForwardingFunction4", 0 },
    { "NdrProxyForwardingFunction5", 0 },
    { "NdrProxyForwardingFunction6", 0 },
    { "NdrProxyForwardingFunction7", 0 },
    { "NdrProxyForwardingFunction8", 0 },
    { "NdrProxyForwardingFunction9", 0 },
    { "NdrpFindInterface", 0 },
    { "ObjectStublessClient10", 0 },
    { "ObjectStublessClient11", 0 },
    { "ObjectStublessClient12", 0 },
    { "ObjectStublessClient13", 0 },
    { "ObjectStublessClient14", 0 },
    { "ObjectStublessClient15", 0 },
    { "ObjectStublessClient16", 0 },
    { "ObjectStublessClient17", 0 },
    { "ObjectStublessClient18", 0 },
    { "ObjectStublessClient19", 0 },
    { "ObjectStublessClient20", 0 },
    { "ObjectStublessClient21", 0 },
    { "ObjectStublessClient22", 0 },
    { "ObjectStublessClient23", 0 },
    { "ObjectStublessClient24", 0 },
    { "ObjectStublessClient25", 0 },
    { "ObjectStublessClient26", 0 },
    { "ObjectStublessClient27", 0 },
    { "ObjectStublessClient28", 0 },
    { "ObjectStublessClient29", 0 },
    { "ObjectStublessClient3", 0 },
    { "ObjectStublessClient30", 0 },
    { "ObjectStublessClient31", 0 },
    { "ObjectStublessClient32", 0 },
    { "ObjectStublessClient4", 0 },
    { "ObjectStublessClient5", 0 },
    { "ObjectStublessClient6", 0 },
    { "ObjectStublessClient7", 0 },
    { "ObjectStublessClient8", 0 },
    { "ObjectStublessClient9", 0 },
    { "ProgIDFromCLSID", 0 },
    { "PropVariantClear", 0 },
    { "PropVariantCopy", 0 },
    { "ReleaseFuncDescs", 0 },
    { "RoActivateInstance", 0 },
    { "RoCaptureErrorContext", 0 },
    { "RoClearError", 0 },
    { "RoFailFastWithErrorContext", 0 },
    { "RoFailFastWithErrorContextInternal", 0 },
    { "RoFailFastWithErrorContextInternal2", 0 },
    { "RoFreeParameterizedTypeExtra", 0 },
    { "RoGetActivatableClassRegistration", 0 },
    { "RoGetActivationFactory", 0 },
    { "RoGetAgileReference", 0 },
    { "RoGetApartmentIdentifier", 0 },
    { "RoGetErrorReportingFlags", 0 },
    { "RoGetMatchingRestrictedErrorInfo", 0 },
    { "RoGetParameterizedTypeInstanceIID", 0 },
    { "RoGetServerActivatableClasses", 0 },
    { "RoInitialize", 0 },
    { "RoInspectCapturedStackBackTrace", 0 },
    { "RoInspectThreadErrorInfo", 0 },
    { "RoOriginateError", 0 },
    { "RoOriginateErrorW", 0 },
    { "RoOriginateLanguageException", 0 },
    { "RoParameterizedTypeExtraGetTypeSignature", 0 },
    { "RoRegisterActivationFactories", 0 },
    { "RoRegisterForApartmentShutdown", 0 },
    { "RoReportCapabilityCheckFailure", 0 },
    { "RoReportFailedDelegate", 0 },
    { "RoReportUnhandledError", 0 },
    { "RoResolveRestrictedErrorInfoReference", 0 },
    { "RoRevokeActivationFactories", 0 },
    { "RoSetErrorReportingFlags", 0 },
    { "RoTransformError", 0 },
    { "RoTransformErrorW", 0 },
    { "RoUninitialize", 0 },
    { "RoUnregisterForApartmentShutdown", 0 },
    { "SetCleanupFlag", 0 },
    { "SetErrorInfo", 0 },
    { "SetRestrictedErrorInfo", 0 },
    { "StringFromCLSID", 0 },
    { "StringFromGUID2", 0 },
    { "StringFromIID", 0 },
    { "UpdateDCOMSettings", 0 },
    { "UpdateProcessTracing", 0 },
    { "WdtpInterfacePointer_UserFree", 0 },
    { "WdtpInterfacePointer_UserFree64", 0 },
    { "WdtpInterfacePointer_UserMarshal", 0 },
    { "WdtpInterfacePointer_UserMarshal64", 0 },
    { "WdtpInterfacePointer_UserSize", 0 },
    { "WdtpInterfacePointer_UserSize64", 0 },
    { "WdtpInterfacePointer_UserUnmarshal", 0 },
    { "WdtpInterfacePointer_UserUnmarshal64", 0 },
    { "WindowsCompareStringOrdinal", 0 },
    { "WindowsConcatString", 0 },
    { "WindowsCreateString", 0 },
    { "WindowsCreateStringReference", 0 },
    { "WindowsDeleteString", 0 },
    { "WindowsDeleteStringBuffer", 0 },
    { "WindowsDuplicateString", 0 },
    { "WindowsGetStringLen", 0 },
    { "WindowsGetStringRawBuffer", 0 },
    { "WindowsInspectString", 0 },
    { "WindowsInspectString2", 0 },
    { "WindowsIsStringEmpty", 0 },
    { "WindowsPreallocateStringBuffer", 0 },
    { "WindowsPromoteStringBuffer", 0 },
    { "WindowsReplaceString", 0 },
    { "WindowsStringHasEmbeddedNull", 0 },
    { "WindowsSubstring", 0 },
    { "WindowsSubstringWithSpecifiedLength", 0 },
    { "WindowsTrimStringEnd", 0 },
    { "WindowsTrimStringStart", 0 },
};

const int g_COMBASE_ExportCount = (int)(sizeof(g_COMBASE_Exports) / sizeof(g_COMBASE_Exports[0]));
/* ================================================================== */
/* Part 2: the HSTRING layout, recovered by dumping memory.            */
/*                                                                     */
/* Combas'e HSTRING API cannot be modelled by "returning the right     */
/* string" - the handle is opaque. But the handle is a POINTER to a    */
/* structure whose layout can be read off the bytes:                   */
/*                                                                     */
/*   +0   UINT32  unused                                                */
/*   +4   UINT32  LENGTH in characters                                  */
/*   +8   8 bytes unused / cached                                       */
/*   +16  void*   pointer to +28  (the buffer)                          */
/*   +24  UINT32  flags (1 for a normal string)                         */
/*   +28  WCHAR   the characters, NOT necessarily NUL terminated        */
/*                                                                     */
/* measured:  "A"          handle ...D60  raw ...D7C   (+0x1C)  len 1   */
/*            "ABCD"       handle ...9D0  raw ...9EC   (+0x1C)  len 4   */
/*            "hello world"handle ...180  raw ...19C   (+0x1C)  len 11  */
/*                                                                     */
/* So the model reads the REAL structure instead of building its own - */
/* which is what makes the comparison meaningful: both sides see the    */
/* same bytes and must agree about what they mean.                     */
/*                                                                     */
/* MEASURED: an EMPTY string creates a NULL handle, and WindowsGetStringLen(NULL) is 0. */
/* ================================================================== */

typedef struct _CB_HSTRING {
    unsigned long Unused;      /* +0  */
    unsigned long Length;      /* +4  */
    unsigned long Pad0;        /* +8  */
    unsigned long Pad1;        /* +12 */
    void*         Buffer;      /* +16 */
    unsigned long Flags;       /* +24 */
    /* the characters follow at +28 */
} CB_HSTRING;

#define CB_HSTRING_DATA_OFFSET 28

static const unsigned short g_cbEmptyString[1] = { 0 };

void*
CbWindowsGetStringRawBuffer(const void* Handle, unsigned long* Length)
{
    const CB_HSTRING* h = (const CB_HSTRING*)Handle;
    if (h == 0) {
        if (Length != 0) {
            *Length = 0;
        }
        return (void*)g_cbEmptyString;
    }
    if (Length != 0) {
        *Length = h->Length;
    }
    return (void*)((const unsigned char*)h + CB_HSTRING_DATA_OFFSET);
}

unsigned long
CbWindowsGetStringLen(const void* Handle)
{
    const CB_HSTRING* h = (const CB_HSTRING*)Handle;
    if (h == 0) {
        return 0;
    }
    return h->Length;
}

int
CbWindowsIsStringEmpty(const void* Handle)
{
    const CB_HSTRING* h = (const CB_HSTRING*)Handle;
    if (h == 0) {
        return 1;
    }
    return (h->Length == 0) ? 1 : 0;
}

/* MEASURED: the answer reports whether a NUL appears BEFORE the declared length. */
unsigned long
CbWindowsStringHasEmbeddedNull(const void* Handle, int* HasEmbeddedNull)
{
    const CB_HSTRING* h = (const CB_HSTRING*)Handle;
    unsigned long i;
    const unsigned short* data;

    if (HasEmbeddedNull != 0) {
        *HasEmbeddedNull = 0;
    }
    if (h == 0) {
        return 0;
    }
    data = (const unsigned short*)((const unsigned char*)h + CB_HSTRING_DATA_OFFSET);
    for (i = 0; i < h->Length; i++) {
        if (data[i] == 0) {
            if (HasEmbeddedNull != 0) {
                *HasEmbeddedNull = 1;
            }
            break;
        }
    }
    return 0;
}

/* A character-by-character compare with the documented return convention: -1 / 0 / 1 in *Result. */
unsigned long
CbWindowsCompareStringOrdinal(const void* Left, const void* Right, int* Result)
{
    const CB_HSTRING* a = (const CB_HSTRING*)Left;
    const CB_HSTRING* b = (const CB_HSTRING*)Right;
    unsigned long la;
    unsigned long lb;
    unsigned long i;
    unsigned long shorter;

    if (Result == 0) {
        return 0x80070057ul;   /* E_INVALIDARG */
    }
    la = (a == 0) ? 0 : a->Length;
    lb = (b == 0) ? 0 : b->Length;
    shorter = (la < lb) ? la : lb;
    for (i = 0; i < shorter; i++) {
        unsigned short ca = 0;
        unsigned short cbv = 0;
        if (a != 0) {
            ca = ((const unsigned short*)((const unsigned char*)a + CB_HSTRING_DATA_OFFSET))[i];
        }
        if (b != 0) {
            cbv = ((const unsigned short*)((const unsigned char*)b + CB_HSTRING_DATA_OFFSET))[i];
        }
        if (ca != cbv) {
            *Result = (ca < cbv) ? -1 : 1;
            return 0;
        }
    }
    if (la == lb) {
        *Result = 0;
    } else {
        *Result = (la < lb) ? -1 : 1;
    }
    return 0;
}
