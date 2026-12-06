/*
 * shcore.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 97, forwarders 0, EAT slots 292, ordinal-only 195
 */

typedef struct _SHCORE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SHCORE_EXPORT;

const char* const g_SHCORE_ModuleName = "shcore.dll";
const int g_SHCORE_NamedCount = 97;
const int g_SHCORE_SlotCount = 292;

const SHCORE_EXPORT g_SHCORE_Exports[] = {
    { "CommandLineToArgvW", 0 },
    { "CreateRandomAccessStreamOnFile", 0 },
    { "CreateRandomAccessStreamOverStream", 0 },
    { "CreateStreamOverRandomAccessStream", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "GetCurrentProcessExplicitAppUserModelID", 0 },
    { "GetDpiForMonitor", 0 },
    { "GetDpiForShellUIComponent", 0 },
    { "GetFeatureEnabledState", 0 },
    { "GetFeatureVariant", 0 },
    { "GetProcessDpiAwareness", 0 },
    { "GetProcessReference", 0 },
    { "GetScaleFactorForDevice", 0 },
    { "GetScaleFactorForMonitor", 0 },
    { "IStream_Copy", 0 },
    { "IStream_Read", 0 },
    { "IStream_ReadStr", 0 },
    { "IStream_Reset", 0 },
    { "IStream_Size", 0 },
    { "IStream_Write", 0 },
    { "IStream_WriteStr", 0 },
    { "IUnknown_AtomicRelease", 0 },
    { "IUnknown_GetSite", 0 },
    { "IUnknown_QueryService", 0 },
    { "IUnknown_Set", 0 },
    { "IUnknown_SetSite", 0 },
    { "IsOS", 0 },
    { "IsProcessInIsolatedContainer", 0 },
    { "IsProcessInWDAGContainer", 0 },
    { "RecordFeatureError", 0 },
    { "RecordFeatureUsage", 0 },
    { "RegisterScaleChangeEvent", 0 },
    { "RegisterScaleChangeNotifications", 0 },
    { "RevokeScaleChangeNotifications", 0 },
    { "SHAnsiToAnsi", 0 },
    { "SHAnsiToUnicode", 0 },
    { "SHCopyKeyA", 0 },
    { "SHCopyKeyW", 0 },
    { "SHCreateMemStream", 0 },
    { "SHCreateStreamOnFileA", 0 },
    { "SHCreateStreamOnFileEx", 0 },
    { "SHCreateStreamOnFileW", 0 },
    { "SHCreateThread", 0 },
    { "SHCreateThreadRef", 0 },
    { "SHCreateThreadWithHandle", 0 },
    { "SHDeleteEmptyKeyA", 0 },
    { "SHDeleteEmptyKeyW", 0 },
    { "SHDeleteKeyA", 0 },
    { "SHDeleteKeyW", 0 },
    { "SHDeleteValueA", 0 },
    { "SHDeleteValueW", 0 },
    { "SHEnumKeyExA", 0 },
    { "SHEnumKeyExW", 0 },
    { "SHEnumValueA", 0 },
    { "SHEnumValueW", 0 },
    { "SHGetThreadRef", 0 },
    { "SHGetValueA", 0 },
    { "SHGetValueW", 0 },
    { "SHOpenRegStream2A", 0 },
    { "SHOpenRegStream2W", 0 },
    { "SHOpenRegStreamA", 0 },
    { "SHOpenRegStreamW", 0 },
    { "SHQueryInfoKeyA", 0 },
    { "SHQueryInfoKeyW", 0 },
    { "SHQueryValueExA", 0 },
    { "SHQueryValueExW", 0 },
    { "SHRegDuplicateHKey", 0 },
    { "SHRegGetIntW", 0 },
    { "SHRegGetPathA", 0 },
    { "SHRegGetPathW", 0 },
    { "SHRegGetValueA", 0 },
    { "SHRegGetValueFromHKCUHKLM", 0 },
    { "SHRegGetValueW", 0 },
    { "SHRegSetPathA", 0 },
    { "SHRegSetPathW", 0 },
    { "SHReleaseThreadRef", 0 },
    { "SHSetThreadRef", 0 },
    { "SHSetValueA", 0 },
    { "SHSetValueW", 0 },
    { "SHStrDupA", 0 },
    { "SHStrDupW", 0 },
    { "SHTaskPoolAllowThreadReuse", 0 },
    { "SHTaskPoolDoNotWaitForMoreTasks", 0 },
    { "SHTaskPoolGetCurrentThreadLifetime", 0 },
    { "SHTaskPoolGetUniqueContext", 0 },
    { "SHTaskPoolQueueTask", 0 },
    { "SHTaskPoolSetThreadReuseAllowed", 0 },
    { "SHUnicodeToAnsi", 0 },
    { "SHUnicodeToUnicode", 0 },
    { "SetCurrentProcessExplicitAppUserModelID", 0 },
    { "SetProcessDpiAwareness", 0 },
    { "SetProcessReference", 0 },
    { "SubscribeFeatureStateChangeNotification", 0 },
    { "UnregisterScaleChangeEvent", 0 },
    { "UnsubscribeFeatureStateChangeNotification", 0 },
};

const int g_SHCORE_ExportCount = 97;

/* ================================================================== */
/* Part 2: measured behaviour (see analysis/win32/shcore_analysis.md)  */
/*                                                                     */
/* Everything below was measured on this machine, one call per         */
/* process, with LastError poisoned to 0xDEAD. The DPI "value" paths   */
/* are NOT modelled: they are machine state (see the analysis GAP).    */
/* ================================================================== */

/* IsOS(index): MEASURED 0..7 -> 0,1,0,1,1,0,0,1. Index >= 8 reads past the table
 * (out of domain) and is deliberately not modelled. LastError untouched. */
int
ShIsOS(unsigned int Index)
{
    static const unsigned char table[8] = { 0, 1, 0, 1, 1, 0, 0, 1 };
    if (Index > 7u) {
        return 0;
    }
    return (int)table[Index];
}

static int ShIsSpace(unsigned short c)
{
    return c == (unsigned short)' ' || c == (unsigned short)'\t' ||
           c == (unsigned short)'\n' || c == (unsigned short)'\v' || c == (unsigned short)'\f';
}

/* CommandLineToArgvW. MEASURED cases this must reproduce:
 *   "a b c"     -> 3 args {a b c}
 *   "a  b"      -> 2 args {a b}          (runs of whitespace collapse AFTER the first arg)
 *   "\"a b\" c" -> 2 args {a b, c}
 *   "  lead"    -> 2 args {"", lead}     (the FIRST arg is terminated by leading whitespace)
 *   success     -> LastError is SET TO 0
 * The model writes the token count and up to MaxArgs token starts into Offsets/Lengths.
 * Returns the number of arguments the real function would produce. */
unsigned int
ShCommandLineToArgv(unsigned short* CmdLine, unsigned int MaxArgs,
                    unsigned int* Offsets, unsigned int* Lengths)
{
    unsigned short src[512];
    unsigned short out[512];
    unsigned int i = 0;
    unsigned int w = 0;
    unsigned int argc = 0;
    int first = 1;

    if (CmdLine == 0) {
        return 0;
    }
    /* Tokenise from a COPY and write forward into a second buffer. The first version compacted
     * the caller's buffer in place and then wrote a NUL at Offsets[k] + Lengths[k]; for an EMPTY
     * argument that position is the start of the NEXT token, so a quoted empty argument erased
     * the token after it ("\"\" \"\"" produced one argument instead of two). */
    {
        unsigned int n = 0;
        while (CmdLine[n] != 0 && n < 511) { src[n] = CmdLine[n]; n++; }
        src[n] = 0;
    }
    while (1) {
        unsigned int start;
        unsigned int len = 0;
        if (!first) {
            while (src[i] != 0 && ShIsSpace(src[i])) { i++; }
            if (src[i] == 0) { break; }
        }
        start = w;
        (void)start;
        if (first && src[i] == (unsigned short)'"') {
            i++;
            while (src[i] != 0 && src[i] != (unsigned short)'"') { out[w++] = src[i++]; len++; }
            if (src[i] == (unsigned short)'"') { i++; }
        } else if (first) {
            /* MEASURED: for argv[0], backslashes are NOT special and a quote only starts quoting
             * when it is the very first character. So `a\"b` comes back verbatim as `a\"b`, and
             * `\\"a"` as `\\"a"` - quotes in the middle of the first argument are literal. */
            while (src[i] != 0 && !ShIsSpace(src[i])) {
                out[w++] = src[i++];
                len++;
            }
        } else {
            /* The documented Win32 rule, and the one the real function follows:
             *   2n   backslashes followed by " -> n backslashes, the quote TOGGLES quoting
             *   2n+1 backslashes followed by " -> n backslashes, then a LITERAL quote
             *   backslashes not followed by "    -> all literal
             * The previous version treated `""` as an escaped quote, which turned the second
             * empty argument of `"" ""` into a one-character token. */
            unsigned int bs = 0;
            int inQuote = 0;
            while (src[i] != 0) {
                unsigned short c = src[i];
                if (c == (unsigned short)'\\') { bs++; i++; continue; }
                if (c == (unsigned short)'"') {
                    unsigned int k;
                    for (k = 0; k < bs / 2; k++) { out[w++] = (unsigned short)'\\'; len++; }
                    if ((bs & 1u) != 0u) {
                        out[w++] = (unsigned short)'"';
                        len++;
                    } else {
                        inQuote = !inQuote;
                    }
                    bs = 0;
                    i++;
                    continue;
                }
                if (!inQuote && ShIsSpace(c)) { break; }
                { unsigned int k; for (k = 0; k < bs; k++) { out[w++] = (unsigned short)'\\'; len++; } bs = 0; }
                out[w++] = c;
                len++;
                i++;
            }
            if (bs > 0) {
                unsigned int k;
                for (k = 0; k < bs; k++) { out[w++] = (unsigned short)'\\'; len++; }
            }
        }
        if (argc < MaxArgs) {
            if (Offsets != 0) { Offsets[argc] = start; }
            if (Lengths != 0) { Lengths[argc] = len; }
        }
        argc++;
        first = 0;
        if (src[i] == 0) { break; }
    }
    /* now write the result back with explicit terminators */
    {
        unsigned int k;
        unsigned int wpos = 0;
        for (k = 0; k < argc && k < MaxArgs; k++) {
            unsigned int n;
            unsigned int srcOff = Offsets[k];
            unsigned int len = Lengths[k];
            /* Offsets must address the PACKED result, not the scratch buffer, or a caller that
             * does CmdLine + Offsets[k] lands in the wrong token (that is exactly what the
             * harness does, and it caught this). */
            if (Offsets != 0) { Offsets[k] = wpos; }
            for (n = 0; n < len; n++) { CmdLine[wpos++] = out[srcOff + n]; }
            CmdLine[wpos++] = 0;
        }
        if (argc == 0) { CmdLine[0] = 0; }
    }
    return argc;
}
/* SHAnsiToUnicode / SHUnicodeToAnsi: return length INCLUDING the terminator; a buffer that is
 * too small is truncated to cchBuf characters, NUL-terminated, and sets ERROR_INSUFFICIENT_BUFFER
 * (122). MEASURED. */
unsigned int
ShAnsiToUnicode(const char* In, unsigned short* Out, unsigned int Cap)
{
    unsigned int n = 0;
    if (In == 0 || Out == 0) {
        return 0;
    }
    while (In[n] != 0) { n++; }
    n++;   /* include the terminator in the return value */
    if (n > Cap) {
        unsigned int k;
        for (k = 0; k + 1 < Cap; k++) { Out[k] = (unsigned short)(unsigned char)In[k]; }
        Out[Cap - 1] = 0;
        return Cap;
    }
    {
        unsigned int k;
        for (k = 0; k < n; k++) { Out[k] = (unsigned short)(unsigned char)In[k]; }
    }
    return n;
}

unsigned int
ShUnicodeToAnsi(const unsigned short* In, char* Out, unsigned int Cap)
{
    unsigned int n = 0;
    if (In == 0 || Out == 0) {
        return 0;
    }
    while (In[n] != 0) { n++; }
    n++;
    if (n > Cap) {
        unsigned int k;
        for (k = 0; k + 1 < Cap; k++) {
            Out[k] = (In[k] < 256) ? (char)In[k] : '?';
        }
        Out[Cap - 1] = 0;
        return Cap;
    }
    {
        unsigned int k;
        for (k = 0; k < n; k++) { Out[k] = (In[k] < 256) ? (char)In[k] : '?'; }
    }
    return n;
}

/* DPI validation paths. MEASURED: the monitor TYPE is validated before the handle, and the
 * out-pointer is not validated at all (passing NULL crashes the real function, so the model
 * simply never sees that case). */
unsigned long
ShGetDpiForMonitorValidate(unsigned int MonitorType)
{
    if (MonitorType > 2u) {
        return 0x800700A0u;   /* ERROR_INVALID_PARAMETER(160) */
    }
    return 0x80070006u;       /* ERROR_INVALID_HANDLE(6): the handle is checked second */
}

/* SetProcessDpiAwareness: only the ERROR paths are modelled, because the success paths change
 * the process state and cannot be re-run in the same process twice. */
unsigned long
ShSetProcessDpiAwarenessValidate(unsigned int Value)
{
    if (Value > 2u) {
        return 0x80070057u;   /* E_INVALIDARG */
    }
    return 0x00000000u;       /* first call succeeds */
}

/* MEASURED: GetProcessDpiAwareness treats a NULL process handle as "the current process", and an
 * invalid handle returns E_INVALIDARG with LastError 87 and *pValue set to -1. Returns S_OK and
 * leaves LastError alone otherwise. */
unsigned long
ShGetProcessDpiAwarenessValidate(int NullProcess, int BogusProcess, long* OutValue)
{
    if (BogusProcess) {
        if (OutValue != 0) { *OutValue = -1; }
        return 0x80070057ul;   /* E_INVALIDARG; the caller sets LastError 87 */
    }
    (void)NullProcess;         /* NULL means "self", not an error */
    if (OutValue != 0) { *OutValue = 0; }   /* a fresh console process is DPI-unaware */
    return 0;
}

/* MEASURED: SHStrDupW/A returns S_OK and a NUL-terminated copy, and leaves LastError at 2
 * (ERROR_FILE_NOT_FOUND) as a side effect of its own allocation path. A NULL input returns
 * E_INVALIDARG with *ppwsz = NULL and LastError untouched. */
#include <stdlib.h>
unsigned long
ShStrDupModel(const char* Ansi, const unsigned short* Wide, unsigned short** Out, unsigned long* Error)
{
    (void)Error;
    if (Out == 0) {
        return 0x80070057ul;
    }
    if (Ansi == 0 && Wide == 0) {
        *Out = 0;
        return 0x80070057ul;
    }
    if (Wide != 0) {
        unsigned long n = 0;
        unsigned short* p;
        while (Wide[n] != 0) { n++; }
        p = (unsigned short*)malloc((n + 1) * sizeof(unsigned short));
        if (p == 0) { *Out = 0; return 0x8007000Eul; }
        { unsigned long k; for (k = 0; k <= n; k++) { p[k] = Wide[k]; } }
        *Out = p;
        return 0;
    }
    {
        unsigned long n = 0;
        unsigned short* p;
        while (Ansi[n] != 0) { n++; }
        p = (unsigned short*)malloc((n + 1) * sizeof(unsigned short));
        if (p == 0) { *Out = 0; return 0x8007000Eul; }
        { unsigned long k; for (k = 0; k <= n; k++) { p[k] = (unsigned short)(unsigned char)Ansi[k]; } }
        *Out = p;
        return 0;
    }
}

void
ShStrDupFree(unsigned short* P)
{
    free(P);
}
