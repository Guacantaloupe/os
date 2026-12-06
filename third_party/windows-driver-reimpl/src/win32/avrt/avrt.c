/*
 * avrt.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 20, forwarders 0, EAT slots 20, ordinal-only 0
 */

typedef struct _AVRT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} AVRT_EXPORT;

const char* const g_AVRT_ModuleName = "avrt.dll";
const int g_AVRT_NamedCount = 20;
const int g_AVRT_SlotCount = 20;

const AVRT_EXPORT g_AVRT_Exports[] = {
    { "AvCreateTaskIndex", 0 },
    { "AvQuerySystemResponsiveness", 0 },
    { "AvQueryTaskIndexValue", 0 },
    { "AvRevertMmThreadCharacteristics", 0 },
    { "AvRtCreateThreadOrderingGroup", 0 },
    { "AvRtCreateThreadOrderingGroupExA", 0 },
    { "AvRtCreateThreadOrderingGroupExW", 0 },
    { "AvRtDeleteThreadOrderingGroup", 0 },
    { "AvRtJoinThreadOrderingGroup", 0 },
    { "AvRtLeaveThreadOrderingGroup", 0 },
    { "AvRtWaitOnThreadOrderingGroup", 0 },
    { "AvSetMmMaxThreadCharacteristicsA", 0 },
    { "AvSetMmMaxThreadCharacteristicsW", 0 },
    { "AvSetMmThreadCharacteristicsA", 0 },
    { "AvSetMmThreadCharacteristicsW", 0 },
    { "AvSetMmThreadPriority", 0 },
    { "AvSetMultimediaMode", 0 },
    { "AvTaskIndexYield", 0 },
    { "AvTaskIndexYieldCancel", 0 },
    { "AvThreadOpenTaskIndex", 0 },
};

const int g_AVRT_ExportCount = 20;
