/*
 * vrfcore.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 45, forwarders 0, EAT slots 45, ordinal-only 0
 */

typedef struct _VRFCORE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} VRFCORE_EXPORT;

const char* const g_VRFCORE_ModuleName = "vrfcore.dll";
const int g_VRFCORE_NamedCount = 45;
const int g_VRFCORE_SlotCount = 45;

const VRFCORE_EXPORT g_VRFCORE_Exports[] = {
    { "AVrfAPILookupCallback", 0 },
    { "VerifierAreStaticDllsInitialized", 0 },
    { "VerifierChainDuplicateHooks", 0 },
    { "VerifierCloseLayerProperties", 0 },
    { "VerifierConfigureStopOptions", 0 },
    { "VerifierCreateLayerProperties", 0 },
    { "VerifierDisableFaultInjectionExclusionRange", 0 },
    { "VerifierDisableFaultInjectionTargetRange", 0 },
    { "VerifierDisableLayer", 0 },
    { "VerifierDisableVerifier", 0 },
    { "VerifierEnableFaultInjectionExclusionRange", 0 },
    { "VerifierEnableFaultInjectionTargetRange", 0 },
    { "VerifierEnableLayer", 0 },
    { "VerifierGetAppCallerAddress", 0 },
    { "VerifierGetInfoForException", 0 },
    { "VerifierGetLoggingDirectory", 0 },
    { "VerifierGetRecursionTlsSlot", 0 },
    { "VerifierHandleVerifierStopException", 0 },
    { "VerifierIsDllEntryActive", 0 },
    { "VerifierIsInsideVerifierStop", 0 },
    { "VerifierIsLayerEnabled", 0 },
    { "VerifierLdrGetProcedureAddress", 0 },
    { "VerifierOpenLayerProperties", 0 },
    { "VerifierQueryGlobalProperties", 0 },
    { "VerifierQueryLayerBreak", 0 },
    { "VerifierQueryLayerBreaks", 0 },
    { "VerifierQueryLayerProperties", 0 },
    { "VerifierQueryLayerProperty", 0 },
    { "VerifierQueryRegisteredLayers", 0 },
    { "VerifierRegisterFaultInjectProvider", 0 },
    { "VerifierRegisterLayer", 0 },
    { "VerifierRegisterLayerEx", 0 },
    { "VerifierRegisterProvider", 0 },
    { "VerifierResetFaultInjectionAddressRanges", 0 },
    { "VerifierSetAPIClassName", 0 },
    { "VerifierSetFaultInjectionProbability", 0 },
    { "VerifierSetFaultInjectionSeed", 0 },
    { "VerifierSetLayerBreak", 0 },
    { "VerifierSetLayerProperty", 0 },
    { "VerifierShouldFaultInject", 0 },
    { "VerifierStopMessageEx", 0 },
    { "VerifierSuspendFaultInjection", 0 },
    { "VerifierTlsGetValue", 0 },
    { "VerifierTlsSetValue", 0 },
    { "VerifierUnregisterLayer", 0 },
};

const int g_VRFCORE_ExportCount = 45;
