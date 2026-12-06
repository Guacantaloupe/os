/*
 * dcomp.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 19, forwarders 0, EAT slots 1489, ordinal-only 1470
 */

typedef struct _DCOMP_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DCOMP_EXPORT;

const char* const g_DCOMP_ModuleName = "dcomp.dll";
const int g_DCOMP_NamedCount = 19;
const int g_DCOMP_SlotCount = 1489;

const DCOMP_EXPORT g_DCOMP_Exports[] = {
    { "CreatePresentationFactory", 0 },
    { "DCompositionAttachMouseDragToHwnd", 0 },
    { "DCompositionAttachMouseWheelToHwnd", 0 },
    { "DCompositionBoostCompositorClock", 0 },
    { "DCompositionCreateDevice", 0 },
    { "DCompositionCreateDevice2", 0 },
    { "DCompositionCreateDevice3", 0 },
    { "DCompositionCreateSharedVisualHandle", 0 },
    { "DCompositionCreateSurfaceHandle", 0 },
    { "DCompositionGetFrameId", 0 },
    { "DCompositionGetStatistics", 0 },
    { "DCompositionGetTargetStatistics", 0 },
    { "DCompositionWaitForCompositorClock", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "DwmEnableMMCSS", 0 },
    { "DwmFlush", 0 },
    { "DwmpEnableDDASupport", 0 },
};

const int g_DCOMP_ExportCount = 19;
