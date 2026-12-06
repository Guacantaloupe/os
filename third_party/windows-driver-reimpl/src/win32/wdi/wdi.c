/*
 * wdi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 53, forwarders 0, EAT slots 53, ordinal-only 0
 */

typedef struct _WDI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WDI_EXPORT;

const char* const g_WDI_ModuleName = "wdi.dll";
const int g_WDI_NamedCount = 53;
const int g_WDI_SlotCount = 53;

const WDI_EXPORT g_WDI_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "ServiceMain", 0 },
    { "WdiAddFileToInstance", 0 },
    { "WdiAddParameter", 0 },
    { "WdiCancel", 0 },
    { "WdiCloseInstance", 0 },
    { "WdiCreateInstance", 0 },
    { "WdiDeleteQueuedResolution", 0 },
    { "WdiDiagnose", 0 },
    { "WdiGetClientActivityId", 0 },
    { "WdiGetClientLCID", 0 },
    { "WdiGetDiagnosticModuleId", 0 },
    { "WdiGetEvent", 0 },
    { "WdiGetInstanceFilePath", 0 },
    { "WdiGetInstanceId", 0 },
    { "WdiGetLoggerSnapshotPath", 0 },
    { "WdiGetParameterByIndex", 0 },
    { "WdiGetParameterByName", 0 },
    { "WdiGetParameterCount", 0 },
    { "WdiGetParameterData", 0 },
    { "WdiGetParameterDataLength", 0 },
    { "WdiGetParameterDiagnosticModuleId", 0 },
    { "WdiGetParameterFlags", 0 },
    { "WdiGetParameterName", 0 },
    { "WdiGetProgress", 0 },
    { "WdiGetQueuedResolutionAudience", 0 },
    { "WdiGetQueuedResolutionExpirationDate", 0 },
    { "WdiGetQueuedResolutionId", 0 },
    { "WdiGetQueuedResolutionName", 0 },
    { "WdiGetQueuedResolutionPriority", 0 },
    { "WdiGetResult", 0 },
    { "WdiGetScenarioIcon", 0 },
    { "WdiGetScenarioInfo", 0 },
    { "WdiGetScenarioInstanceCreatedDate", 0 },
    { "WdiGetScenarioInstanceFilePath", 0 },
    { "WdiGetScenarioInstanceId", 0 },
    { "WdiGetScenarioInstances", 0 },
    { "WdiGetScenarioSourceName", 0 },
    { "WdiGetScenarioTypeName", 0 },
    { "WdiImpersonateClient", 0 },
    { "WdiIsQueuedResolutionAdmin", 0 },
    { "WdiLaunchQueuedResolution", 0 },
    { "WdiOpenInstance", 0 },
    { "WdiQueueCurrentResolution", 0 },
    { "WdiResolve", 0 },
    { "WdiRevertToSelf", 0 },
    { "WdiSetFeedback", 0 },
    { "WdiSetProblemDetectionResult", 0 },
    { "WdiSetProgress", 0 },
    { "WdiSetResolution", 0 },
    { "WdipLaunchLocalHost", 0 },
    { "WdipLaunchRunDLLUserHost", 0 },
};

const int g_WDI_ExportCount = 53;
