/*
 * mi.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 2, forwarders 0, EAT slots 2, ordinal-only 0
 */

typedef struct _MI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MI_EXPORT;

const char* const g_MI_ModuleName = "mi.dll";
const int g_MI_NamedCount = 2;
const int g_MI_SlotCount = 2;

const MI_EXPORT g_MI_Exports[] = {
    { "MI_Application_InitializeV1", 0 },
    { "mi_clientFT_V1", 0 },
};

const int g_MI_ExportCount = 2;
