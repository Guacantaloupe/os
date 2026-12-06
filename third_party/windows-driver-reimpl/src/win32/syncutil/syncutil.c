/*
 * syncutil.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 0, forwarders 0, EAT slots 748, ordinal-only 656
 */

typedef struct _SYNCUTIL_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SYNCUTIL_EXPORT;

const char* const g_SYNCUTIL_ModuleName = "syncutil.dll";
const int g_SYNCUTIL_NamedCount = 0;
const int g_SYNCUTIL_SlotCount = 748;

const SYNCUTIL_EXPORT g_SYNCUTIL_Exports[] = {
    /* placeholder: this DLL has no named exports */
    { "", 0 },
};

const int g_SYNCUTIL_ExportCount = 0;
