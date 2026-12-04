/*
 * oledlg.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 23, forwarders 0
 */

typedef struct _OLEDLG_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} OLEDLG_EXPORT;

const char* const g_OLEDLG_ModuleName = "oledlg.dll";

const OLEDLG_EXPORT g_OLEDLG_Exports[] = {
    { "OleUIAddVerbMenuA", 0 },
    { "OleUIAddVerbMenuW", 0 },
    { "OleUIBusyA", 0 },
    { "OleUIBusyW", 0 },
    { "OleUICanConvertOrActivateAs", 0 },
    { "OleUIChangeIconA", 0 },
    { "OleUIChangeIconW", 0 },
    { "OleUIChangeSourceA", 0 },
    { "OleUIChangeSourceW", 0 },
    { "OleUIConvertA", 0 },
    { "OleUIConvertW", 0 },
    { "OleUIEditLinksA", 0 },
    { "OleUIEditLinksW", 0 },
    { "OleUIInsertObjectA", 0 },
    { "OleUIInsertObjectW", 0 },
    { "OleUIObjectPropertiesA", 0 },
    { "OleUIObjectPropertiesW", 0 },
    { "OleUIPasteSpecialA", 0 },
    { "OleUIPasteSpecialW", 0 },
    { "OleUIPromptUserA", 0 },
    { "OleUIPromptUserW", 0 },
    { "OleUIUpdateLinksA", 0 },
    { "OleUIUpdateLinksW", 0 },
};

const int g_OLEDLG_ExportCount = (int)(sizeof(g_OLEDLG_Exports) / sizeof(g_OLEDLG_Exports[0]));