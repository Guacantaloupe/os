/*
 * wpprecorderum.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 5, forwarders 0, EAT slots 5, ordinal-only 0
 */

typedef struct _WPPRECORDERUM_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WPPRECORDERUM_EXPORT;

const char* const g_WPPRECORDERUM_ModuleName = "wpprecorderum.dll";
const int g_WPPRECORDERUM_NamedCount = 5;
const int g_WPPRECORDERUM_SlotCount = 5;

const WPPRECORDERUM_EXPORT g_WPPRECORDERUM_Exports[] = {
    { "WppAutoLogGetDefaultHandle", 0 },
    { "WppAutoLogStart", 0 },
    { "WppAutoLogStop", 0 },
    { "WppAutoLogTrace", 0 },
    { "imp_WppRecorderLogDumpLiveData", 0 },
};

const int g_WPPRECORDERUM_ExportCount = 5;
