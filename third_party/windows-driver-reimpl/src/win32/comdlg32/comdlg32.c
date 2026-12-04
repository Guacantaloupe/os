/*
 * comdlg32.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 28, forwarders 0
 */

typedef struct _COMDLG32_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} COMDLG32_EXPORT;

const char* const g_COMDLG32_ModuleName = "comdlg32.dll";

const COMDLG32_EXPORT g_COMDLG32_Exports[] = {
    { "ChooseColorA", 0 },
    { "ChooseColorW", 0 },
    { "ChooseFontA", 0 },
    { "ChooseFontW", 0 },
    { "CommDlgExtendedError", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "FindTextA", 0 },
    { "FindTextW", 0 },
    { "GetFileTitleA", 0 },
    { "GetFileTitleW", 0 },
    { "GetOpenFileNameA", 0 },
    { "GetOpenFileNameW", 0 },
    { "GetSaveFileNameA", 0 },
    { "GetSaveFileNameW", 0 },
    { "LoadAlterBitmap", 0 },
    { "PageSetupDlgA", 0 },
    { "PageSetupDlgW", 0 },
    { "PrintDlgA", 0 },
    { "PrintDlgExA", 0 },
    { "PrintDlgExW", 0 },
    { "PrintDlgW", 0 },
    { "ReplaceTextA", 0 },
    { "ReplaceTextW", 0 },
    { "Ssync_ANSI_UNICODE_Struct_For_WOW", 0 },
    { "WantArrows", 0 },
    { "dwLBSubclass", 0 },
    { "dwOKSubclass", 0 },
};

const int g_COMDLG32_ExportCount = (int)(sizeof(g_COMDLG32_Exports) / sizeof(g_COMDLG32_Exports[0]));
/* ================================================================== */
/* Part 2: GetFileTitleA - the "title" of a path.                      */
/*                                                                     */
/* MEASURED, and the name is misleading: the result KEEPS the          */
/* extension. "C:\dir\file.txt" gives "file.txt", not "file".          */
/*                                                                     */
/*   "C:\dir\file.txt"      -> 0,      "file.txt"                      */
/*   "file.txt"             -> 0,      "file.txt"                      */
/*   "C:\dir\"              -> 0,      "dir"      (trailing separator skipped) */
/*   "C:\dir\.hidden"       -> 0,      ".hidden"                       */
/*   "a.b.c"                -> 0,      "a.b.c"                         */
/*   "\\server\share\x.doc" -> 0,      "x.doc"                         */
/*   "C:file.txt"           -> 0,      "C:file.txt"   (a colon is NOT a separator) */
/*   ""                     -> -10                                     */
/*   NULL arguments         -> -10                                     */
/*   buffer too small       -> the REQUIRED size, buffer untouched     */
/* ================================================================== */

short
CdGetFileTitleA(const char* Source, char* Dest, unsigned short Size)
{
    unsigned long length = 0;
    unsigned long start = 0;
    unsigned long i;

    /*
     * MEASURED: a ZERO size is not an error - it behaves like any other too-small buffer and reports the required size.
     * Only the pointers being NULL gives -10.
     */
    if (Source == 0 || Dest == 0) {
        return -10;
    }
    while (Source[length] != '\0') {
        length++;
    }
    if (length == 0) {
        return -10;
    }
    /* Trailing separators are skipped first, so "C:\dir\" resolves to "dir". */
    while (length > 0 && (Source[length - 1] == '\\' || Source[length - 1] == '/')) {
        length--;
    }
    /*
     * MEASURED, AND THE REAL FUNCTION IS INTERNALLY INCONSISTENT HERE:
     *   copy path      splits at '\' only  -> "C:/dir/file.txt" is returned WHOLE (a '/' is not a separator)
     *   size query     also splits at ':'  -> "C:file.txt" reports a required size of 9 ("file.txt" + NUL)
     * So for a drive-relative path the answer to "how big is the title" and the title that gets copied do not agree.
     * The model reproduces both halves rather than tidying them up.
     */
    for (i = 0; i < length; i++) {
        if (Source[i] == '\\') {
            start = i + 1;
        }
    }
    {
        unsigned long sizeStart = 0;
        for (i = 0; i < length; i++) {
            if (Source[i] == '\\' || Source[i] == ':' || Source[i] == '/') {
                sizeStart = i + 1;
            }
        }
        if (length - sizeStart + 1 > (unsigned long)Size) {
            return (short)(length - sizeStart + 1);
        }
    }
    for (i = start; i < length; i++) {
        Dest[i - start] = Source[i];
    }
    Dest[length - start] = '\0';
    return 0;
}
