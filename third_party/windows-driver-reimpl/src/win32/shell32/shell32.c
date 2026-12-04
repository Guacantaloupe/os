/*
 * shell32.c - Shell32, part 1: CommandLineToArgvW.
 *
 * WHY THIS ONE. Shell32 is mostly shell namespace, icons and drag-and-drop - none of it verifiable without a desktop. But
 * CommandLineToArgvW is a PURE PARSER: a wide string in, an array of pointers out. And it is the single most
 * misunderstood function in the Win32 surface, because its quoting rules are not the C runtime's and they are NOT
 * symmetric between argv[0] and the rest.
 *
 * THE RULES THAT MATTER, all measured:
 *   1. argv[0] gets its own rule. If the command line begins with a quote, argv[0] is everything up to the NEXT quote
 *      with NO backslash processing at all. Otherwise it ends at the first blank.
 *   2. For every later argument, a run of 2n backslashes followed by a quote produces n backslashes and TOGGLES quoting;
 *      a run of 2n+1 produces n backslashes and a LITERAL quote.
 *   3. A quoted empty string "" produces an empty argument, not a skipped one.
 *   4. Blanks are space and tab. Other whitespace is ordinary text.
 *
 * The allocation is LocalAlloc'd once for the array and once for the text block, exactly as the real one does, so the
 * harness can free both with LocalFree.
 */

typedef unsigned short SH_WCHAR;
typedef unsigned long  SH_DWORD;
typedef int            SH_BOOL;

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memcpy(void*, const void*, unsigned long long);
extern unsigned long GetModuleFileNameW(void* Module, unsigned short* Name, unsigned long Size);

#define SH_LPTR    0x0040u
#define SH_LMEM_FIXED 0x0000u

static int
ShIsBlank(SH_WCHAR c)
{
    return (c == (SH_WCHAR)' ' || c == (SH_WCHAR)'\t') ? 1 : 0;
}

static SH_DWORD
ShLength(const SH_WCHAR* Text)
{
    SH_DWORD n = 0;
    while (Text[n] != 0) {
        n++;
    }
    return n;
}

/*
 * The parser works in two passes: the first counts the arguments so the array can be sized exactly (the real function
 * allocates once), the second fills it in. Doing it in one pass would need a growing array and would produce a different
 * allocation pattern.
 */
static int
ShCountArgs(const SH_WCHAR* CommandLine)
{
    const SH_WCHAR* p = CommandLine;
    int count = 0;

    /*
     * MEASURED: an EMPTY command line still produces ONE argument - the empty string. Both "return 0" and "argc = 0"
     * were wrong, and the second one was only caught because the harness compares argc separately from the array.
     */
    if (*p == 0) {
        return 1;
    }
    /* argv[0] */
    if (*p == (SH_WCHAR)'"') {
        p++;
        while (*p != 0 && *p != (SH_WCHAR)'"') {
            p++;
        }
        if (*p == (SH_WCHAR)'"') {
            p++;
        }
    } else {
        while (*p != 0 && !ShIsBlank(*p)) {
            p++;
        }
    }
    count = 1;
    for (;;) {
        int inQuotes = 0;
        while (*p != 0 && ShIsBlank(*p)) {
            p++;
        }
        if (*p == 0) {
            break;
        }
        count++;
        for (;;) {
            if (*p == 0) {
                break;
            }
            if (*p == (SH_WCHAR)'\\') {
                int slashes = 0;
                while (*p == (SH_WCHAR)'\\') {
                    slashes++;
                    p++;
                }
                if (*p == (SH_WCHAR)'"') {
                    if ((slashes & 1) == 0) {
                        p++;
                        inQuotes = !inQuotes;
                    } else {
                        p++;
                    }
                }
                continue;
            }
            if (*p == (SH_WCHAR)'"') {
                if (inQuotes && p[1] == (SH_WCHAR)'"') {
                    p += 2;
                    continue;
                }
                inQuotes = !inQuotes;
                p++;
                continue;
            }
            if (!inQuotes && ShIsBlank(*p)) {
                break;
            }
            p++;
        }
    }
    return count;
}

/*
 * Returns NULL on failure. The array is argc + 1 pointers with a NULL terminator, followed by the character block - both
 * from separate LocalAlloc calls so that LocalFree works on each.
 */
SH_WCHAR**
ShCommandLineToArgvW(const SH_WCHAR* CommandLine, int* ArgCount)
{
    const SH_WCHAR* p = CommandLine;
    SH_WCHAR** argv;
    SH_WCHAR* text;
    SH_WCHAR* out;
    int argc;
    int index;

    if (ArgCount != 0) {
        *ArgCount = 0;
    }
    if (CommandLine == 0) {
        return 0;
    }
    /*
     * MEASURED, AND GENUINELY SURPRISING: an EMPTY command line does not give an empty argv[0]. The real function falls
     * back to the module path of the CALLING process, so CommandLineToArgvW(L"") yields argc = 1 and
     * argv[0] = "C:\...\shell32_difftest.exe".
     *
     * That is why the harness compares argc and the array as separate checks: a model that returned argc = 0 was
     * "correct about the count" in isolation, and only the paired comparison showed that the real one invents an
     * argument.
     */
    if (CommandLine[0] == 0) {
        SH_WCHAR modulePath[1024];
        unsigned long length = GetModuleFileNameW(0, modulePath, 1024);
        if (length == 0 || length >= 1024) {
            return 0;
        }
        argv = (SH_WCHAR**)LocalAlloc(SH_LPTR, 2ull * sizeof(SH_WCHAR*));
        if (argv == 0) {
            return 0;
        }
        text = (SH_WCHAR*)LocalAlloc(SH_LPTR, (unsigned long long)(length + 1) * sizeof(SH_WCHAR));
        if (text == 0) {
            LocalFree(argv);
            return 0;
        }
        memcpy(text, modulePath, (unsigned long long)length * sizeof(SH_WCHAR));
        text[length] = 0;
        argv[0] = text;
        argv[1] = 0;
        if (ArgCount != 0) {
            *ArgCount = 1;
        }
        return argv;
    }
    argc = ShCountArgs(CommandLine);
    if (argc == 0) {
        return 0;
    }
    argv = (SH_WCHAR**)LocalAlloc(SH_LPTR, (unsigned long long)(argc + 1) * sizeof(SH_WCHAR*));
    if (argv == 0) {
        return 0;
    }
    text = (SH_WCHAR*)LocalAlloc(SH_LPTR, (unsigned long long)(ShLength(CommandLine) + 1) * sizeof(SH_WCHAR));
    if (text == 0) {
        LocalFree(argv);
        return 0;
    }
    out = text;
    index = 0;

    /* argv[0], with its own rule. */
    argv[index++] = out;
    if (*p == (SH_WCHAR)'"') {
        p++;
        while (*p != 0 && *p != (SH_WCHAR)'"') {
            *out++ = *p++;
        }
        if (*p == (SH_WCHAR)'"') {
            p++;
        }
    } else {
        while (*p != 0 && !ShIsBlank(*p)) {
            *out++ = *p++;
        }
    }
    *out++ = 0;

    for (;;) {
        int inQuotes = 0;
        while (*p != 0 && ShIsBlank(*p)) {
            p++;
        }
        if (*p == 0) {
            break;
        }
        argv[index++] = out;
        for (;;) {
            if (*p == 0) {
                break;
            }
            if (*p == (SH_WCHAR)'\\') {
                int slashes = 0;
                int i;
                while (*p == (SH_WCHAR)'\\') {
                    slashes++;
                    p++;
                }
                if (*p == (SH_WCHAR)'"') {
                    for (i = 0; i < slashes / 2; i++) {
                        *out++ = (SH_WCHAR)'\\';
                    }
                    if ((slashes & 1) != 0) {
                        *out++ = (SH_WCHAR)'"';
                        p++;
                    } else {
                        p++;
                        inQuotes = !inQuotes;
                    }
                } else {
                    for (i = 0; i < slashes; i++) {
                        *out++ = (SH_WCHAR)'\\';
                    }
                }
                continue;
            }
            if (*p == (SH_WCHAR)'"') {
                /*
                 * MEASURED: inside a quoted argument, a DOUBLED quote is one literal quote. `a "b""c"` yields b"c, not
                 * bc - so the pair is consumed together and quoting state does not change.
                 */
                if (inQuotes && p[1] == (SH_WCHAR)'"') {
                    *out++ = (SH_WCHAR)'"';
                    p += 2;
                    continue;
                }
                inQuotes = !inQuotes;
                p++;
                continue;
            }
            if (!inQuotes && ShIsBlank(*p)) {
                break;
            }
            *out++ = *p++;
        }
        *out++ = 0;
    }
    argv[index] = 0;
    if (ArgCount != 0) {
        *ArgCount = index;
    }
    return argv;
}
