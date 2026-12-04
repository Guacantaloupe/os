/*
 * dwrite.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 1, forwarders 0
 */

typedef struct _DWRITE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DWRITE_EXPORT;

const char* const g_DWRITE_ModuleName = "dwrite.dll";

const DWRITE_EXPORT g_DWRITE_Exports[] = {
    { "DWriteCreateFactory", 0 },
};

const int g_DWRITE_ExportCount = (int)(sizeof(g_DWRITE_Exports) / sizeof(g_DWRITE_Exports[0]));