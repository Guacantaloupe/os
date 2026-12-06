/*
 * ztrace_maps.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 19, forwarders 0, EAT slots 19, ordinal-only 0
 */

typedef struct _ZTRACE_MAPS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} ZTRACE_MAPS_EXPORT;

const char* const g_ZTRACE_MAPS_ModuleName = "ztrace_maps.dll";
const int g_ZTRACE_MAPS_NamedCount = 19;
const int g_ZTRACE_MAPS_SlotCount = 19;

const ZTRACE_MAPS_EXPORT g_ZTRACE_MAPS_Exports[] = {
    { "ZTraceClose", 0 },
    { "ZTraceEnabledHelper", 0 },
    { "ZTraceHelper", 0 },
    { "ZTraceHelperNoThis", 0 },
    { "ZTraceHelperV", 0 },
    { "ZTraceHelperVC", 0 },
    { "ZTraceInit", 0 },
    { "ZTraceReportIgnore", 0 },
    { "ZTraceReportIgnoreC", 0 },
    { "ZTraceReportIgnoreNoThis", 0 },
    { "ZTraceReportOrigination", 0 },
    { "ZTraceReportOriginationC", 0 },
    { "ZTraceReportOriginationNoThis", 0 },
    { "ZTraceReportPropagation", 0 },
    { "ZTraceReportPropagationC", 0 },
    { "ZTraceReportPropagationNoThis", 0 },
    { "ZTraceTestCopyTrace", 0 },
    { "ZTraceTestForceClose", 0 },
    { "ZTraceTestInit", 0 },
};

const int g_ZTRACE_MAPS_ExportCount = 19;
