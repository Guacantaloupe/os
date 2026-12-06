/*
 * dmiso8601utils.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 4, forwarders 0, EAT slots 4, ordinal-only 0
 */

typedef struct _DMISO8601UTILS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DMISO8601UTILS_EXPORT;

const char* const g_DMISO8601UTILS_ModuleName = "dmiso8601utils.dll";
const int g_DMISO8601UTILS_NamedCount = 4;
const int g_DMISO8601UTILS_SlotCount = 4;

const DMISO8601UTILS_EXPORT g_DMISO8601UTILS_Exports[] = {
    { "FileTimeToISO8601String", 0 },
    { "ISO8601StringToFileTime", 0 },
    { "ISO8601StringToSystemTime", 0 },
    { "SystemTimeToISO8601String", 0 },
};

const int g_DMISO8601UTILS_ExportCount = 4;
