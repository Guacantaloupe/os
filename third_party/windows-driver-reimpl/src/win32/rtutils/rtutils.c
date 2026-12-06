/*
 * rtutils.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 41, forwarders 0, EAT slots 41, ordinal-only 0
 */

typedef struct _RTUTILS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} RTUTILS_EXPORT;

const char* const g_RTUTILS_ModuleName = "rtutils.dll";
const int g_RTUTILS_NamedCount = 41;
const int g_RTUTILS_SlotCount = 41;

const RTUTILS_EXPORT g_RTUTILS_Exports[] = {
    { "LogErrorA", 0 },
    { "LogErrorW", 0 },
    { "LogEventA", 0 },
    { "LogEventW", 0 },
    { "MprSetupProtocolEnum", 0 },
    { "MprSetupProtocolFree", 0 },
    { "RouterAssert", 0 },
    { "RouterGetErrorStringA", 0 },
    { "RouterGetErrorStringW", 0 },
    { "RouterLogDeregisterA", 0 },
    { "RouterLogDeregisterW", 0 },
    { "RouterLogEventA", 0 },
    { "RouterLogEventDataA", 0 },
    { "RouterLogEventDataW", 0 },
    { "RouterLogEventExA", 0 },
    { "RouterLogEventExW", 0 },
    { "RouterLogEventStringA", 0 },
    { "RouterLogEventStringW", 0 },
    { "RouterLogEventValistExA", 0 },
    { "RouterLogEventValistExW", 0 },
    { "RouterLogEventW", 0 },
    { "RouterLogRegisterA", 0 },
    { "RouterLogRegisterW", 0 },
    { "TraceDeregisterA", 0 },
    { "TraceDeregisterExA", 0 },
    { "TraceDeregisterExW", 0 },
    { "TraceDeregisterW", 0 },
    { "TraceDumpExA", 0 },
    { "TraceDumpExW", 0 },
    { "TraceGetConsoleA", 0 },
    { "TraceGetConsoleW", 0 },
    { "TracePrintfA", 0 },
    { "TracePrintfExA", 0 },
    { "TracePrintfExW", 0 },
    { "TracePrintfW", 0 },
    { "TracePutsExA", 0 },
    { "TracePutsExW", 0 },
    { "TraceRegisterExA", 0 },
    { "TraceRegisterExW", 0 },
    { "TraceVprintfExA", 0 },
    { "TraceVprintfExW", 0 },
};

const int g_RTUTILS_ExportCount = 41;
