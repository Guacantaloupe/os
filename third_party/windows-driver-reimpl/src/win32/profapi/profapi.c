/*
 * profapi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 0, forwarders 0, EAT slots 17, ordinal-only 17
 */

typedef struct _PROFAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} PROFAPI_EXPORT;

const char* const g_PROFAPI_ModuleName = "profapi.dll";
const int g_PROFAPI_NamedCount = 0;
const int g_PROFAPI_SlotCount = 17;

const PROFAPI_EXPORT g_PROFAPI_Exports[] = {
    /* placeholder: this DLL has no named exports */
    { "", 0 },
};

const int g_PROFAPI_ExportCount = 0;
