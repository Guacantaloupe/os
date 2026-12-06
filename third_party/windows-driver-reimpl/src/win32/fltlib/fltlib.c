/*
 * fltlib.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 29, forwarders 0, EAT slots 29, ordinal-only 0
 */

typedef struct _FLTLIB_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} FLTLIB_EXPORT;

const char* const g_FLTLIB_ModuleName = "fltlib.dll";
const int g_FLTLIB_NamedCount = 29;
const int g_FLTLIB_SlotCount = 29;

const FLTLIB_EXPORT g_FLTLIB_Exports[] = {
    { "FilterAttach", 0 },
    { "FilterAttachAtAltitude", 0 },
    { "FilterClose", 0 },
    { "FilterConnectCommunicationPort", 0 },
    { "FilterCreate", 0 },
    { "FilterDetach", 0 },
    { "FilterFindClose", 0 },
    { "FilterFindFirst", 0 },
    { "FilterFindNext", 0 },
    { "FilterGetDosName", 0 },
    { "FilterGetInformation", 0 },
    { "FilterGetMessage", 0 },
    { "FilterInstanceClose", 0 },
    { "FilterInstanceCreate", 0 },
    { "FilterInstanceFindClose", 0 },
    { "FilterInstanceFindFirst", 0 },
    { "FilterInstanceFindNext", 0 },
    { "FilterInstanceGetInformation", 0 },
    { "FilterLoad", 0 },
    { "FilterReplyMessage", 0 },
    { "FilterSendMessage", 0 },
    { "FilterUnload", 0 },
    { "FilterVolumeClose", 0 },
    { "FilterVolumeFindClose", 0 },
    { "FilterVolumeFindFirst", 0 },
    { "FilterVolumeFindNext", 0 },
    { "FilterVolumeInstanceFindClose", 0 },
    { "FilterVolumeInstanceFindFirst", 0 },
    { "FilterVolumeInstanceFindNext", 0 },
};

const int g_FLTLIB_ExportCount = 29;
