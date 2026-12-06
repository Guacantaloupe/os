/*
 * coremessaging.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 31, forwarders 0, EAT slots 31, ordinal-only 0
 */

typedef struct _COREMESSAGING_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} COREMESSAGING_EXPORT;

const char* const g_COREMESSAGING_ModuleName = "coremessaging.dll";
const int g_COREMESSAGING_NamedCount = 31;
const int g_COREMESSAGING_SlotCount = 31;

const COREMESSAGING_EXPORT g_COREMESSAGING_Exports[] = {
    { "CoreUICallComputeMaximumMessageSize", 0 },
    { "CoreUICallCreateConversationHost", 0 },
    { "CoreUICallCreateEndpointHost", 0 },
    { "CoreUICallCreateEndpointHostWithSendPriority", 0 },
    { "CoreUICallGetAddressOfParameterInBuffer", 0 },
    { "CoreUICallReceive", 0 },
    { "CoreUICallSend", 0 },
    { "CoreUICallSendVaList", 0 },
    { "CoreUIConfigureTestHost", 0 },
    { "CoreUIConfigureUserIntegration", 0 },
    { "CoreUICreate", 0 },
    { "CoreUICreateAnonymousStream", 0 },
    { "CoreUICreateEx", 0 },
    { "CoreUIInitializeTestService", 0 },
    { "CoreUIOpenExisting", 0 },
    { "CoreUIRouteToTestRegistrar", 0 },
    { "CoreUIUninitializeTestService", 0 },
    { "CreateDispatcherQueueController", 0 },
    { "CreateDispatcherQueueForCurrentThread", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "GetDispatcherQueueForCurrentThread", 0 },
    { "MsgBlobCreateShared", 0 },
    { "MsgBlobCreateStack", 0 },
    { "MsgBufferShare", 0 },
    { "MsgRelease", 0 },
    { "MsgStringCreateShared", 0 },
    { "MsgStringCreateStack", 0 },
    { "ServiceMain", 0 },
    { "SvchostPushServiceGlobals", 0 },
};

const int g_COREMESSAGING_ExportCount = 31;
