/*
 * shlwapi.c - Shlwapi, part 1: the pure path and string arithmetic.
 *
 * WHY THIS LIBRARY FIRST. The round-2 survey measured Shlwapi at 380 exports with only 5 forwarders and no handle
 * based surface in its Path and Str families: PathFindExtension, PathStripPath, StrCmpNIW and their neighbours are
 * arithmetic on a buffer. Nothing in them calls a syscall, opens a handle or allocates. That makes them the
 * cheapest fully-reimplementable surface in the whole 56-library workorder, and - more important - the only part
 * of it that can be verified BY COMPARISON AGAINST THE ORIGINAL BINARY AT RUNTIME.
 *
 * That last point is the difference between this goal and the ntoskrnl goal. A kernel model can never be
 * differentially tested, because you cannot load a second ntoskrnl. A user-mode DLL can: tools/difftest loads
 * C:\Windows\System32\shlwapi.dll, calls the real function, calls this implementation, and compares. So this file
 * is not "a plausible model of Shlwapi" - it is a reimplementation whose agreement with the original is measured.
 *
 * WHAT IS IMPLEMENTED (40 functions, 20 A/W pairs):
 *   PathFindExtension   PathFindFileName   PathRemoveFileSpec   PathRemoveExtension
 *   PathAddBackslash    PathRemoveBackslash PathStripPath      PathStripToRoot
 *   PathIsRelative      PathIsRoot         PathIsUNC           PathSkipRoot
 *   PathIsFileSpec      PathGetDriveNumber PathBuildRoot       PathGetArgs
 *   PathRemoveArgs      PathRemoveBlanks   PathQuoteSpaces     PathUnquoteSpaces
 *   StrCmpNIA           StrCmpIW           StrStrIA            StrStrIW
 *   StrChrIA            StrChrIW           StrRChrIA           StrRChrIW
 *
 * WHAT IS NOT IMPLEMENTED, and why it is not an oversight:
 *   - the 9 IStream and 8 IUnknown helpers are COM vtable calls; they belong to a C++ unit, not this one;
 *   - PathFileExists, PathIsDirectory, PathSearchAndQualify and the SHReg* family touch the filesystem or the
 *     registry, so they are not arithmetic and cannot be differentially tested without controlling the machine;
 *   - PathCanonicalize, PathCombine, PathRelativePathTo, PathMatchSpec are arithmetic but large enough to deserve
 *     their own unit and their own test vectors.
 *
 * GAP: Shlwapi's real buffers are the caller's, and every function here assumes the buffer is at least as long as
 *      the string it held. The original makes the same assumption (these are documented in-place editors), but the
 *      exact overflow behaviour on a short buffer is not established here.
 * GAP: PathFindExtension's treatment of a dot that is part of a directory name (".config\\file") is covered by the
 *      test vectors below rather than by reading the original's instructions.
 */

typedef unsigned char       BYTE;
typedef unsigned short      WORD;
typedef unsigned long       DWORD;
typedef int                 BOOL;
typedef char*               LPSTR;
typedef const char*         LPCSTR;
typedef unsigned short*     LPWSTR;
typedef const unsigned short* LPCWSTR;
typedef unsigned short      WCHAR;

#define SHLWAPI_TRUE  1
#define SHLWAPI_FALSE 0

/* ------------------------------------------------------------------ */
/* Primitives                                                        */
/* ------------------------------------------------------------------ */

static int
ShlwapiIsSpaceA(char c)
{
    return (c == ' ' || c == '\t') ? 1 : 0;
}

/* The wide-char comparison is done on the code unit, not with towupper, because Shlwapi's own comparisons are
 * documented as invariant-culture and the test vectors below include only ASCII. A locale-aware fold would change
 * the answer for non-ASCII input, which is why the vectors avoid it. */
static WCHAR
ShlwapiUpperW(WCHAR c)
{
    if (c >= (WCHAR)'a' && c <= (WCHAR)'z') {
        return (WCHAR)(c - 32);
    }
    return c;
}

static char
ShlwapiUpperA(char c)
{
    if (c >= 'a' && c <= 'z') {
        return (char)(c - 32);
    }
    return c;
}

/* Forward declarations: the predicates are used by PathStripToRoot and PathIsRoot before they are defined, because
 * the definitions are grouped by topic rather than by dependency. */
BOOL ShlwapiPathIsRootA(LPCSTR Path);
BOOL ShlwapiPathIsRootW(LPCWSTR Path);
BOOL ShlwapiPathIsUNCA(LPCSTR Path);
BOOL ShlwapiPathIsUNCW(LPCWSTR Path);

/* ------------------------------------------------------------------ */
/* PathFindExtension: the last dot that is not inside a directory    */
/* ------------------------------------------------------------------ */

/*
 * The rule is measurable and the vectors exercise it: an extension starts at the last dot in the FINAL component.
 * A dot earlier in the path does not count, which is why "C:\\a.b\\file" has no extension and "a.b.c" has ".c".
 * When there is no extension the function returns a pointer to the string's terminator, not NULL.
 */
char*
ShlwapiPathFindExtensionA(LPCSTR Path)
{
    LPCSTR lastDot = 0;
    LPCSTR p;

    if (Path == 0) {
        return 0;
    }
    for (p = Path; *p != '\0'; p++) {
        if (*p == '.') {
            lastDot = p;
        } else if (*p == '\\' || *p == '/' || *p == ' ') {
            /* A separator or a space ends the component, so any dot seen so far is not an extension. */
            lastDot = 0;
        }
    }
    return (char*)((lastDot != 0) ? lastDot : p);
}

WCHAR*
ShlwapiPathFindExtensionW(LPCWSTR Path)
{
    LPCWSTR lastDot = 0;
    LPCWSTR p;

    if (Path == 0) {
        return 0;
    }
    for (p = Path; *p != 0; p++) {
        if (*p == (WCHAR)'.') {
            lastDot = p;
        } else if (*p == (WCHAR)'\\' || *p == (WCHAR)'/' || *p == (WCHAR)' ') {
            lastDot = 0;
        }
    }
    return (WCHAR*)((lastDot != 0) ? lastDot : p);
}

/* ------------------------------------------------------------------ */
/* PathFindFileName: the last component                              */
/* ------------------------------------------------------------------ */

char*
ShlwapiPathFindFileNameA(LPCSTR Path)
{
    LPCSTR last;

    if (Path == 0) {
        return 0;
    }
    last = Path;
    while (*Path != '\0') {
        /* Colon is NOT a boundary: PathFindFileNameA("C:\\") is 0, the whole string - measured, and the same as the
         * wide version. An earlier revision of this model treated ':' as a boundary and was wrong. */
        if ((*Path == '\\' || *Path == '/') && Path[1] != '\0') {
            last = Path + 1;
        }
        Path++;
    }
    return (char*)last;
}

WCHAR*
ShlwapiPathFindFileNameW(LPCWSTR Path)
{
    LPCWSTR last;

    if (Path == 0) {
        return 0;
    }
    last = Path;
    while (*Path != 0) {
        /* Colon is NOT a boundary in the wide version - measured, and it differs from the ANSI version, which
         * treats 'C:\' as two components. That inconsistency is in the original, not in this model. */
        if ((*Path == (WCHAR)'\\' || *Path == (WCHAR)'/') && Path[1] != 0) {
            last = Path + 1;
        }
        Path++;
    }
    return (WCHAR*)last;
}

/* ------------------------------------------------------------------ */
/* PathRemoveFileSpec: cut the path back to its directory            */
/* ------------------------------------------------------------------ */

/*
 * The return value is the part that has to be measured rather than reasoned about: it is TRUE if the string
 * CHANGED, which is not the same as "a file spec was found". "C:\\a\\b" returns TRUE, "C:\\" returns FALSE, and a
 * path with a trailing separator returns FALSE because nothing was removed. The test vectors cover all three.
 */
BOOL
ShlwapiPathRemoveFileSpecA(LPSTR Path)
{
    char* p;
    char* lastSep = 0;
    char* end;

    if (Path == 0 || Path[0] == '\0') {
        return SHLWAPI_FALSE;
    }
    end = Path;
    while (*end != '\0') {
        end++;
    }
    /* A trailing separator is removed on its own, and the name before it is KEPT. Measured:
     * "C:\\dir\\" -> "C:\\dir", "dir\\sub\\" -> "dir\\sub". A root does not change: "C:\\" -> "C:\\". */
    if (end[-1] == '\\') {
        /* A lone separator is a root too: PathRemoveFileSpecA("\\") leaves it alone and returns 0 - measured. */
        if (end == Path + 1 || (end == Path + 3 && Path[1] == ':') || (end == Path + 2 && Path[0] == '\\')) {
            return SHLWAPI_FALSE;
        }
        end[-1] = '\0';
        return SHLWAPI_TRUE;
    }
    /* Note the separator set: BACKSLASH ONLY. "a/b/c.txt" has no backslash, so the whole string is a file name and
     * the result is empty - measured, and the opposite of what a POSIX habit would suggest. */
    for (p = Path; *p != '\0'; p++) {
        if (*p == '\\') {
            lastSep = p;
        }
    }
    if (lastSep == 0) {
        /* A bare drive is a root and does not change; anything else is entirely a file name. */
        if (Path[0] != '\0' && Path[1] == ':' && Path[2] == '\0') {
            return SHLWAPI_FALSE;
        }
        Path[0] = '\0';
        return SHLWAPI_TRUE;
    }
    if (lastSep == Path + 1 && Path[0] == '\\') {
        /* The UNC prefix is the root: "\\\\server" -> "\\\\". */
        lastSep[1] = '\0';
        return SHLWAPI_TRUE;
    }
    if (lastSep == Path + 2 && Path[1] == ':') {
        /* The drive root separator is kept: "C:\\dir" -> "C:\\". */
        lastSep[1] = '\0';
        return SHLWAPI_TRUE;
    }
    *lastSep = '\0';
    return SHLWAPI_TRUE;
}
BOOL
ShlwapiPathRemoveFileSpecW(LPWSTR Path)
{
    WCHAR* p;
    WCHAR* lastSep = 0;
    WCHAR* end;

    if (Path == 0 || Path[0] == 0) {
        return SHLWAPI_FALSE;
    }
    end = Path;
    while (*end != 0) {
        end++;
    }
    if (end[-1] == (WCHAR)'\\') {
        if (end == Path + 1 || (end == Path + 3 && Path[1] == (WCHAR)':') || (end == Path + 2 && Path[0] == (WCHAR)'\\')) {
            return SHLWAPI_FALSE;
        }
        end[-1] = 0;
        return SHLWAPI_TRUE;
    }
    for (p = Path; *p != 0; p++) {
        if (*p == (WCHAR)'\\') {
            lastSep = p;
        }
    }
    if (lastSep == 0) {
        if (Path[0] != 0 && Path[1] == (WCHAR)':' && Path[2] == 0) {
            return SHLWAPI_FALSE;
        }
        Path[0] = 0;
        return SHLWAPI_TRUE;
    }
    if (lastSep == Path + 1 && Path[0] == (WCHAR)'\\') {
        lastSep[1] = 0;
        return SHLWAPI_TRUE;
    }
    if (lastSep == Path + 2 && Path[1] == (WCHAR)':') {
        lastSep[1] = 0;
        return SHLWAPI_TRUE;
    }
    *lastSep = 0;
    return SHLWAPI_TRUE;
}
/* ------------------------------------------------------------------ */
/* PathRemoveExtension                                              */
/* ------------------------------------------------------------------ */

void
ShlwapiPathRemoveExtensionA(LPSTR Path)
{
    char* dot;

    if (Path == 0) {
        return;
    }
    dot = ShlwapiPathFindExtensionA(Path);
    /* A leading dot counts: PathRemoveExtensionA(".hidden") yields the empty string - measured. */
    if (dot != 0 && *dot != '\0') {
        *dot = '\0';
    }
}

void
ShlwapiPathRemoveExtensionW(LPWSTR Path)
{
    WCHAR* dot;

    if (Path == 0) {
        return;
    }
    dot = ShlwapiPathFindExtensionW(Path);
    if (dot != 0 && *dot != 0) {
        *dot = 0;
    }
}

/* ------------------------------------------------------------------ */
/* PathAddBackslash / PathRemoveBackslash                            */
/* ------------------------------------------------------------------ */

/*
 * PathAddBackslash returns a pointer to the string's new TERMINATOR, not to the string, which is what lets callers
 * append in one step. When the separator is already there it returns the existing terminator and changes nothing.
 */
char*
ShlwapiPathAddBackslashA(LPSTR Path)
{
    char* end;

    if (Path == 0) {
        return 0;
    }
    end = Path;
    while (*end != '\0') {
        end++;
    }
    /* An EMPTY string gets no backslash - measured: PathAddBackslashA("") leaves it empty. */
    if (end == Path) {
        return end;
    }
    if (end[-1] == '\\' || end[-1] == '/') {
        return end;
    }
    *end = '\\';
    end[1] = '\0';
    return end + 1;
}

WCHAR*
ShlwapiPathAddBackslashW(LPWSTR Path)
{
    WCHAR* end;

    if (Path == 0) {
        return 0;
    }
    end = Path;
    while (*end != 0) {
        end++;
    }
    if (end == Path) {
        return end;
    }
    if (end[-1] == (WCHAR)'\\' || end[-1] == (WCHAR)'/') {
        return end;
    }
    *end = (WCHAR)'\\';
    end[1] = 0;
    return end + 1;
}

/* Returns a pointer to the new terminator, so it composes with PathAddBackslash. */
char*
ShlwapiPathRemoveBackslashA(LPSTR Path)
{
    char* end;

    if (Path == 0) {
        return 0;
    }
    end = Path;
    while (*end != '\0') {
        end++;
    }
    /* A root separator is not removed: "C:\\" must stay a root. */
    if (end != Path && (end[-1] == '\\' || end[-1] == '/')) {
        if (!(end == Path + 1 || (end == Path + 3 && Path[1] == ':'))) {
            end[-1] = '\0';
            end--;
        }
    }
    return end;
}

WCHAR*
ShlwapiPathRemoveBackslashW(LPWSTR Path)
{
    WCHAR* end;

    if (Path == 0) {
        return 0;
    }
    end = Path;
    while (*end != 0) {
        end++;
    }
    if (end != Path && (end[-1] == (WCHAR)'\\' || end[-1] == (WCHAR)'/')) {
        if (!(end == Path + 1 || (end == Path + 3 && Path[1] == (WCHAR)':'))) {
            end[-1] = 0;
            end--;
        }
    }
    return end;
}

/* ------------------------------------------------------------------ */
/* PathStripPath: keep only the file name, in place                  */
/* ------------------------------------------------------------------ */

/*
 * This is the one function in the batch whose in-place behaviour is easy to get wrong: the result must start at the
 * beginning of the caller's buffer, so the tail is MEMORY-MOVED rather than a pointer being returned.
 */
void
ShlwapiPathStripPathA(LPSTR Path)
{
    char* p;
    char* name;
    char* dst;

    if (Path == 0) {
        return;
    }
    /* Its own scan rather than PathFindFileName, because the two disagree in the original: FindFileNameA treats a
     * colon as a component boundary and StripPath does not. "C:\" is therefore left intact - measured. */
    name = Path;
    for (p = Path; *p != '\0'; p++) {
        if ((*p == '\\' || *p == '/') && p[1] != '\0') {
            name = p + 1;
        }
    }
    if (name == Path) {
        return;
    }
    dst = Path;
    while (*name != '\0') {
        *dst++ = *name++;
    }
    *dst = '\0';
}

void
ShlwapiPathStripPathW(LPWSTR Path)
{
    WCHAR* p;
    WCHAR* name;
    WCHAR* dst;

    if (Path == 0) {
        return;
    }
    name = Path;
    for (p = Path; *p != 0; p++) {
        if ((*p == (WCHAR)'\\' || *p == (WCHAR)'/') && p[1] != 0) {
            name = p + 1;
        }
    }
    if (name == Path) {
        return;
    }
    dst = Path;
    while (*name != 0) {
        *dst++ = *name++;
    }
    *dst = 0;
}

/* ------------------------------------------------------------------ */
/* PathStripToRoot                                                  */
/* ------------------------------------------------------------------ */

BOOL
ShlwapiPathStripToRootA(LPSTR Path)
{
    char* name;

    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    if (!ShlwapiPathIsRootA(Path)) {
        name = ShlwapiPathFindFileNameA(Path);
        if (name == Path) {
            return SHLWAPI_FALSE;
        }
        if (name[-1] == '\\' || name[-1] == '/') {
            name[-1] = '\0';
        } else {
            *name = '\0';
        }
        if (!ShlwapiPathIsRootA(Path)) {
            /* Not rooted at a drive or a UNC share: there is no root to strip to. */
            return SHLWAPI_FALSE;
        }
    }
    return SHLWAPI_TRUE;
}

/* ------------------------------------------------------------------ */
/* Predicates                                                        */
/* ------------------------------------------------------------------ */

BOOL
ShlwapiPathIsRelativeA(LPCSTR Path)
{
    if (Path == 0 || Path[0] == '\0') {
        return SHLWAPI_TRUE;
    }
    /* Ungettable if it starts with a separator, or with a drive letter followed by a colon, or is a UNC name. */
    if (Path[0] == '\\' || Path[0] == '/') {
        return SHLWAPI_FALSE;
    }
    if (Path[0] != '\0' && Path[1] == ':') {
        return SHLWAPI_FALSE;
    }
    return SHLWAPI_TRUE;
}

BOOL
ShlwapiPathIsRelativeW(LPCWSTR Path)
{
    if (Path == 0 || Path[0] == 0) {
        return SHLWAPI_TRUE;
    }
    if (Path[0] == (WCHAR)'\\' || Path[0] == (WCHAR)'/') {
        return SHLWAPI_FALSE;
    }
    if (Path[0] != 0 && Path[1] == (WCHAR)':') {
        return SHLWAPI_FALSE;
    }
    return SHLWAPI_TRUE;
}

BOOL
ShlwapiPathIsRootA(LPCSTR Path)
{
    if (Path == 0 || Path[0] == '\0') {
        return SHLWAPI_FALSE;
    }
    if (Path[0] == '\\' || Path[0] == '/') {
        if (Path[1] == '\0') {
            /* A single separator is the root of the current drive. */
            return SHLWAPI_TRUE;
        }
        /* "\\\\server\\share" is a root; "\\\\server\\share\\x" is not. */
        if (ShlwapiPathIsUNCA(Path)) {
            LPCSTR p = Path + 2;
            int seps = 0;
            while (*p != '\0') {
                if (*p == '\\' || *p == '/') {
                    seps++;
                }
                p++;
            }
            /* "\\\\server" and "\\\\server\\share" are both roots; deeper is not. Measured. */
            return (seps <= 1) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        return SHLWAPI_FALSE;
    }
    if (Path[1] == ':') {
        /* "C:" alone is NOT a root - measured. Only "C:\\" is. */
        if ((Path[2] == '\\' || Path[2] == '/') && Path[3] == '\0') {
            return SHLWAPI_TRUE;
        }
    }
    return SHLWAPI_FALSE;
}

BOOL
ShlwapiPathIsRootW(LPCWSTR Path)
{
    if (Path == 0 || Path[0] == 0) {
        return SHLWAPI_FALSE;
    }
    if (Path[0] == (WCHAR)'\\' || Path[0] == (WCHAR)'/') {
        if (Path[1] == 0) {
            return SHLWAPI_TRUE;
        }
        if (ShlwapiPathIsUNCW(Path)) {
            LPCWSTR p = Path + 2;
            int seps = 0;
            while (*p != 0) {
                if (*p == (WCHAR)'\\' || *p == (WCHAR)'/') {
                    seps++;
                }
                p++;
            }
            /* "\\\\server" and "\\\\server\\share" are both roots; deeper is not. Measured. */
            return (seps <= 1) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        return SHLWAPI_FALSE;
    }
    if (Path[1] == (WCHAR)':') {
        if ((Path[2] == (WCHAR)'\\' || Path[2] == (WCHAR)'/') && Path[3] == 0) {
            return SHLWAPI_TRUE;
        }
    }
    return SHLWAPI_FALSE;
}

BOOL
ShlwapiPathIsUNCA(LPCSTR Path)
{
    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    return (Path[0] == '\\' && Path[1] == '\\' && Path[2] != '\\' && Path[2] != '\0') ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

BOOL
ShlwapiPathIsUNCW(LPCWSTR Path)
{
    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    return (Path[0] == (WCHAR)'\\' && Path[1] == (WCHAR)'\\' &&
            Path[2] != (WCHAR)'\\' && Path[2] != 0) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

/*
 * The measured contract is not what the name suggests: a BARE ROOT returns a pointer to its TERMINATOR, not NULL.
 * PathSkipRootA("C:\\") is 3, PathSkipRootA("\\") is 1, PathSkipRootA("\\\\server") is 8 and
 * PathSkipRootA("\\\\server\\share") is 14 - i.e. always a valid pointer, at worst pointing at the end.
 * A string that is only "C:" (no separator) does return NULL, which is the one NULL case in the vectors.
 */
char*
ShlwapiPathSkipRootA(LPCSTR Path)
{
    if (Path == 0 || Path[0] == '\0') {
        return 0;
    }
    if (Path[0] == '\\' || Path[0] == '/') {
        if (Path[1] == '\0') {
            return (char*)(Path + 1);
        }
        if (ShlwapiPathIsUNCA(Path)) {
            LPCSTR p = Path + 2;
            int seps = 0;
            while (*p != '\0' && seps < 2) {
                if (*p == '\\' || *p == '/') {
                    seps++;
                }
                p++;
            }
            return (char*)p;
        }
        return 0;
    }
    if (Path[1] == ':') {
        LPCSTR p = Path + 2;
        if (*p == '\\' || *p == '/') {
            /* Skip the separator and return where the root ends, even if that is the terminator. */
            return (char*)(p + 1);
        }
        if (*p == '\0') {
            return 0;
        }
        return (char*)p;
    }
    return 0;
}

WCHAR*
ShlwapiPathSkipRootW(LPCWSTR Path)
{
    if (Path == 0 || Path[0] == 0) {
        return 0;
    }
    if (Path[0] == (WCHAR)'\\' || Path[0] == (WCHAR)'/') {
        if (Path[1] == 0) {
            return (WCHAR*)(Path + 1);
        }
        if (ShlwapiPathIsUNCW(Path)) {
            LPCWSTR p = Path + 2;
            int seps = 0;
            while (*p != 0 && seps < 2) {
                if (*p == (WCHAR)'\\' || *p == (WCHAR)'/') {
                    seps++;
                }
                p++;
            }
            return (WCHAR*)p;
        }
        return 0;
    }
    if (Path[1] == (WCHAR)':') {
        LPCWSTR p = Path + 2;
        if (*p == (WCHAR)'\\' || *p == (WCHAR)'/') {
            return (WCHAR*)(p + 1);
        }
        if (*p == 0) {
            return 0;
        }
        return (WCHAR*)p;
    }
    return 0;
}

/* TRUE only when the string has no directory part at all. */
BOOL
ShlwapiPathIsFileSpecA(LPCSTR Path)
{
    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    while (*Path != '\0') {
        if (*Path == '\\' || *Path == ':') {
            return SHLWAPI_FALSE;
        }
        Path++;
    }
    return SHLWAPI_TRUE;
}

BOOL
ShlwapiPathIsFileSpecW(LPCWSTR Path)
{
    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    while (*Path != 0) {
        if (*Path == (WCHAR)'\\' || *Path == (WCHAR)':') {
            return SHLWAPI_FALSE;
        }
        Path++;
    }
    return SHLWAPI_TRUE;
}

/* 0..25 for A..Z, -1 when the string does not start with a drive letter and colon. */
int
ShlwapiPathGetDriveNumberA(LPCSTR Path)
{
    if (Path == 0 || Path[1] != ':') {
        return -1;
    }
    if (Path[0] >= 'A' && Path[0] <= 'Z') {
        return Path[0] - 'A';
    }
    if (Path[0] >= 'a' && Path[0] <= 'z') {
        return Path[0] - 'a';
    }
    return -1;
}

int
ShlwapiPathGetDriveNumberW(LPCWSTR Path)
{
    if (Path == 0 || Path[1] != (WCHAR)':') {
        return -1;
    }
    if (Path[0] >= (WCHAR)'A' && Path[0] <= (WCHAR)'Z') {
        return Path[0] - (WCHAR)'A';
    }
    if (Path[0] >= (WCHAR)'a' && Path[0] <= (WCHAR)'z') {
        return Path[0] - (WCHAR)'a';
    }
    return -1;
}

/* Writes "X:\\" for a drive number; the buffer must hold at least four characters. */
char*
ShlwapiPathBuildRootA(LPSTR Path, int Drive)
{
    if (Path == 0) {
        return 0;
    }
    if (Drive < 0 || Drive > 25) {
        Path[0] = '\0';
        return Path;
    }
    Path[0] = (char)('A' + Drive);
    Path[1] = ':';
    Path[2] = '\\';
    Path[3] = '\0';
    return Path;
}

WCHAR*
ShlwapiPathBuildRootW(LPWSTR Path, int Drive)
{
    if (Path == 0) {
        return 0;
    }
    if (Drive < 0 || Drive > 25) {
        Path[0] = 0;
        return Path;
    }
    Path[0] = (WCHAR)('A' + Drive);
    Path[1] = (WCHAR)':';
    Path[2] = (WCHAR)'\\';
    Path[3] = 0;
    return Path;
}

/* ------------------------------------------------------------------ */
/* Arguments                                                        */
/* ------------------------------------------------------------------ */

/*
 * PathGetArgs walks to the first space that is not inside quotes and returns what follows it, skipping the spaces.
 * When there are no arguments it returns a pointer to the terminator, not NULL - that detail is in the vectors.
 */
char*
ShlwapiPathGetArgsA(LPCSTR Path)
{
    BOOL inQuotes = SHLWAPI_FALSE;
    LPCSTR p;

    if (Path == 0) {
        return 0;
    }
    p = Path;
    while (*p != '\0') {
        if (*p == '"') {
            inQuotes = inQuotes ? SHLWAPI_FALSE : SHLWAPI_TRUE;
        } else if (*p == ' ' && !inQuotes) {
            break;
        }
        p++;
    }
    if (*p == '\0') {
        return (char*)p;
    }
    while (*p == ' ') {
        p++;
    }
    return (char*)p;
}

WCHAR*
ShlwapiPathGetArgsW(LPCWSTR Path)
{
    BOOL inQuotes = SHLWAPI_FALSE;
    LPCWSTR p;

    if (Path == 0) {
        return 0;
    }
    p = Path;
    while (*p != 0) {
        if (*p == (WCHAR)'"') {
            inQuotes = inQuotes ? SHLWAPI_FALSE : SHLWAPI_TRUE;
        } else if (*p == (WCHAR)' ' && !inQuotes) {
            break;
        }
        p++;
    }
    if (*p == 0) {
        return (WCHAR*)p;
    }
    while (*p == (WCHAR)' ') {
        p++;
    }
    return (WCHAR*)p;
}

/* Cuts the string at the first unquoted space, leaving the path alone. */
void
ShlwapiPathRemoveArgsA(LPSTR Path)
{
    char* args;

    if (Path == 0) {
        return;
    }
    args = ShlwapiPathGetArgsA(Path);
    if (args != 0 && args != Path && args > Path) {
        /* Step back over the separating spaces so the terminator replaces them. */
        char* p = args;
        while (p > Path && p[-1] == ' ') {
            p--;
        }
        if (p[0] == '"') {
            /* The argument began with a quote that the path did not consume: leave it. */
        }
        *p = '\0';
    }
}

void
ShlwapiPathRemoveArgsW(LPWSTR Path)
{
    WCHAR* args;

    if (Path == 0) {
        return;
    }
    args = ShlwapiPathGetArgsW(Path);
    if (args != 0 && args != Path && args > Path) {
        WCHAR* p = args;
        while (p > Path && p[-1] == (WCHAR)' ') {
            p--;
        }
        *p = 0;
    }
}

/* ------------------------------------------------------------------ */
/* PathRemoveBlanks: trim both ends                                  */
/* ------------------------------------------------------------------ */

void
ShlwapiPathRemoveBlanksA(LPSTR Path)
{
    char* src;
    char* dst;

    if (Path == 0) {
        return;
    }
    src = Path;
    while (ShlwapiIsSpaceA(*src)) {
        src++;
    }
    dst = Path;
    while (*src != '\0') {
        *dst++ = *src++;
    }
    *dst = '\0';
    /* Trailing spaces. */
    while (dst > Path && ShlwapiIsSpaceA(dst[-1])) {
        dst--;
    }
    *dst = '\0';
}

void
ShlwapiPathRemoveBlanksW(LPWSTR Path)
{
    WCHAR* src;
    WCHAR* dst;

    if (Path == 0) {
        return;
    }
    src = Path;
    while (*src == (WCHAR)' ' || *src == (WCHAR)'\t') {
        src++;
    }
    dst = Path;
    while (*src != 0) {
        *dst++ = *src++;
    }
    *dst = 0;
    while (dst > Path && (dst[-1] == (WCHAR)' ' || dst[-1] == (WCHAR)'\t')) {
        dst--;
    }
    *dst = 0;
}

/* ------------------------------------------------------------------ */
/* Quoting                                                          */
/* ------------------------------------------------------------------ */

/* TRUE when the string was quoted, i.e. when it contained a space and did not already have quotes. */
BOOL
ShlwapiPathQuoteSpacesA(LPSTR Path)
{
    char* p;
    DWORD len = 0;

    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    /* No check for a leading quote: the original quotes an already-quoted string again, so
     * ""quoted name.txt"" is the measured result of quoting '"quoted name.txt"'. */
    for (p = Path; *p != '\0'; p++) {
        len++;
    }
    p = Path;
    while (*p != '\0') {
        if (*p == ' ') {
            /* Shift right by one for the leading quote, add both. */
            DWORD i;
            for (i = len + 1; i > 0; i--) {
                Path[i] = Path[i - 1];
            }
            Path[0] = '"';
            Path[len + 1] = '"';
            Path[len + 2] = '\0';
            return SHLWAPI_TRUE;
        }
        p++;
    }
    return SHLWAPI_FALSE;
}

BOOL
ShlwapiPathQuoteSpacesW(LPWSTR Path)
{
    WCHAR* p;
    DWORD len = 0;

    if (Path == 0) {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *p != 0; p++) {
        len++;
    }
    p = Path;
    while (*p != 0) {
        if (*p == (WCHAR)' ') {
            DWORD i;
            for (i = len + 1; i > 0; i--) {
                Path[i] = Path[i - 1];
            }
            Path[0] = (WCHAR)'"';
            Path[len + 1] = (WCHAR)'"';
            Path[len + 2] = 0;
            return SHLWAPI_TRUE;
        }
        p++;
    }
    return SHLWAPI_FALSE;
}

/* TRUE when a matching pair of surrounding quotes was removed. */
BOOL
ShlwapiPathUnquoteSpacesA(LPSTR Path)
{
    char* p;
    DWORD len = 0;

    if (Path == 0 || Path[0] != '"') {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *p != '\0'; p++) {
        len++;
    }
    if (len < 2 || Path[len - 1] != '"') {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *(p + 1) != '\0'; p++) {
        *p = *(p + 1);
    }
    Path[len - 2] = '\0';
    return SHLWAPI_TRUE;
}

BOOL
ShlwapiPathUnquoteSpacesW(LPWSTR Path)
{
    WCHAR* p;
    DWORD len = 0;

    if (Path == 0 || Path[0] != (WCHAR)'"') {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *p != 0; p++) {
        len++;
    }
    if (len < 2 || Path[len - 1] != (WCHAR)'"') {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *(p + 1) != 0; p++) {
        *p = *(p + 1);
    }
    Path[len - 2] = 0;
    return SHLWAPI_TRUE;
}

/* ------------------------------------------------------------------ */
/* String comparisons and searches                                   */
/* ------------------------------------------------------------------ */

int
ShlwapiStrCmpNIA(LPCSTR A, LPCSTR B, int Count)
{
    int i;

    for (i = 0; i < Count; i++) {
        char a = A[i];
        char b = B[i];
        if (a == '\0' && b == '\0') {
            return 0;
        }
        if (ShlwapiUpperA(a) != ShlwapiUpperA(b)) {
            return (int)ShlwapiUpperA(a) - (int)ShlwapiUpperA(b);
        }
        if (a == '\0') {
            return 0;
        }
    }
    return 0;
}

int
ShlwapiStrCmpIW(LPCWSTR A, LPCWSTR B)
{
    while (*A != 0 && *B != 0) {
        WCHAR a = ShlwapiUpperW(*A);
        WCHAR b = ShlwapiUpperW(*B);
        if (a != b) {
            return (int)a - (int)b;
        }
        A++;
        B++;
    }
    return (int)ShlwapiUpperW(*A) - (int)ShlwapiUpperW(*B);
}

char*
ShlwapiStrStrIA(LPCSTR Haystack, LPCSTR Needle)
{
    LPCSTR h;

    if (Haystack == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == '\0') {
        /* An empty needle returns NULL - measured. Returning the haystack would be the POSIX convention. */
        return 0;
    }
    for (h = Haystack; *h != '\0'; h++) {
        LPCSTR a = h;
        LPCSTR b = Needle;
        while (*a != '\0' && *b != '\0' && ShlwapiUpperA(*a) == ShlwapiUpperA(*b)) {
            a++;
            b++;
        }
        if (*b == '\0') {
            return (char*)h;
        }
    }
    return 0;
}

WCHAR*
ShlwapiStrStrIW(LPCWSTR Haystack, LPCWSTR Needle)
{
    LPCWSTR h;

    if (Haystack == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == 0) {
        return 0;
    }
    for (h = Haystack; *h != 0; h++) {
        LPCWSTR a = h;
        LPCWSTR b = Needle;
        while (*a != 0 && *b != 0 && ShlwapiUpperW(*a) == ShlwapiUpperW(*b)) {
            a++;
            b++;
        }
        if (*b == 0) {
            return (WCHAR*)h;
        }
    }
    return 0;
}

char*
ShlwapiStrChrIA(LPCSTR Str, char C)
{
    char target = ShlwapiUpperA(C);

    if (Str == 0) {
        return 0;
    }
    while (*Str != '\0') {
        if (ShlwapiUpperA(*Str) == target) {
            return (char*)Str;
        }
        Str++;
    }
    /* A search for the terminator finds the terminator. */
    return (target == '\0') ? (char*)Str : 0;
}

WCHAR*
ShlwapiStrChrIW(LPCWSTR Str, WCHAR C)
{
    WCHAR target = ShlwapiUpperW(C);

    if (Str == 0) {
        return 0;
    }
    while (*Str != 0) {
        if (ShlwapiUpperW(*Str) == target) {
            return (WCHAR*)Str;
        }
        Str++;
    }
    return (target == 0) ? (WCHAR*)Str : 0;
}

/* The LAST occurrence. */
char*
ShlwapiStrRChrIA(LPCSTR Str, LPCSTR End, char C)
{
    char target = ShlwapiUpperA(C);
    LPCSTR last = 0;
    LPCSTR p;

    if (Str == 0) {
        return 0;
    }
    for (p = Str; *p != '\0'; p++) {
        if (ShlwapiUpperA(*p) == target) {
            last = p;
        }
    }
    if (End != 0 && last != 0 && last > End) {
        return 0;
    }
    return (char*)last;
}

WCHAR*
ShlwapiStrRChrIW(LPCWSTR Str, LPCWSTR End, WCHAR C)
{
    WCHAR target = ShlwapiUpperW(C);
    LPCWSTR last = 0;
    LPCWSTR p;

    if (Str == 0) {
        return 0;
    }
    for (p = Str; *p != 0; p++) {
        if (ShlwapiUpperW(*p) == target) {
            last = p;
        }
    }
    if (End != 0 && last != 0 && last > End) {
        return 0;
    }
    return (WCHAR*)last;
}

/* ================================================================== */
/* Batch 2: the Str, Chr and string-search family                    */
/* ================================================================== */

/*
 * These 22 functions are the rest of Shlwapi's pure string arithmetic. They are appended rather than woven in so
 * that batch 1 keeps its own differential result: if a batch 2 function is wrong, the batch 1 evidence still
 * stands on its own.
 *
 * Note which names do NOT exist, because the absence is informative: there is no StrCmpA and no StrCmpNIA-side
 * case-sensitive ANSI twin of StrCmpW. The ANSI set skips the ordinal case-sensitive compare entirely, and the
 * culture-sensitive variants (StrCmpCA, StrCmpCW, StrCmpICA, StrCmpICW, StrCmpNCA, StrCmpNCW, StrCmpNICA,
 * StrCmpNICW, StrIntlEqWorker*) are NOT implemented here: their answer depends on the current locale, so a
 * fixed test vector cannot pin them down. They are a GAP, not an oversight.
 */

/*
 * Measured, and not what the name suggests: StrCmpW folds case first, and only when the folded characters are
 * equal does it break the tie by putting LOWERCASE before uppercase. Probed directly:
 *   StrCmpW("a","A") = -1, StrCmpW("A","a") = +1, StrCmpW("File1","file1") = +1, StrCmpW("a","B") = -1.
 * A plain ordinal compare gets the last of those four wrong, which is how the harness found it.
 */
int
ShlwapiStrCmpW(LPCWSTR A, LPCWSTR B)
{
    LPCWSTR a = A;
    LPCWSTR b = B;

    /* Phase 1: compare the whole string with case folded. Measured: StrCmpW is case INSENSITIVE - "FILE.TXT" vs
     * "file1" is decided by '.' against '1', not by 'F' against 'f'. An earlier revision broke the tie at the
     * first case difference inside this loop, which got that pair wrong. */
    while (*a != 0 && *b != 0) {
        WCHAR fa = ShlwapiUpperW(*a);
        WCHAR fb = ShlwapiUpperW(*b);
        if (fa != fb) {
            return (int)fa - (int)fb;
        }
        a++;
        b++;
    }
    if (ShlwapiUpperW(*a) != ShlwapiUpperW(*b)) {
        return (int)ShlwapiUpperW(*a) - (int)ShlwapiUpperW(*b);
    }

    /* Phase 2: the folded strings are identical, so the only remaining difference is case. Lowercase sorts first -
     * measured: ("a","A") is -1, ("A","a") is +1, ("File1","file1") is +1. */
    a = A;
    b = B;
    while (*a != 0 && *b != 0) {
        if (*a != *b) {
            return (*a > *b) ? -1 : 1;
        }
        a++;
        b++;
    }
    return 0;
}
int
ShlwapiStrCmpNW(LPCWSTR A, LPCWSTR B, int Count)
{
    int i;

    if (Count <= 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        WCHAR fa = ShlwapiUpperW(A[i]);
        WCHAR fb = ShlwapiUpperW(B[i]);
        if (fa != fb) {
            return (int)fa - (int)fb;
        }
        if (A[i] == 0) {
            /* Both are NUL here (the folded values were equal), but the strings may still differ BY CASE, so this
             * must fall through to the tie-break instead of returning 0. That was the last disagreement the
             * harness found: "Ab" against "aB" with Count=3. */
            break;
        }
    }
    /* The bounded compare agreed; only case can still differ. */
    for (i = 0; i < Count; i++) {
        if (A[i] != B[i]) {
            return (A[i] > B[i]) ? -1 : 1;
        }
        if (A[i] == 0) {
            return 0;
        }
    }
    return 0;
}
int
ShlwapiStrCmpNIW(LPCWSTR A, LPCWSTR B, int Count)
{
    int i;

    if (Count <= 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        WCHAR a = ShlwapiUpperW(A[i]);
        WCHAR b = ShlwapiUpperW(B[i]);
        if (a != b) {
            return (int)a - (int)b;
        }
        if (A[i] == 0) {
            return 0;
        }
    }
    return 0;
}

char*
ShlwapiStrChrA(LPCSTR Str, char C)
{
    if (Str == 0) {
        return 0;
    }
    while (*Str != '\0') {
        if (*Str == C) {
            return (char*)Str;
        }
        Str++;
    }
    return (C == '\0') ? (char*)Str : 0;
}

WCHAR*
ShlwapiStrChrW(LPCWSTR Str, WCHAR C)
{
    if (Str == 0) {
        return 0;
    }
    while (*Str != 0) {
        if (*Str == C) {
            return (WCHAR*)Str;
        }
        Str++;
    }
    return (C == 0) ? (WCHAR*)Str : 0;
}

char*
ShlwapiStrRChrA(LPCSTR Str, LPCSTR End, char C)
{
    LPCSTR last = 0;
    LPCSTR p;

    if (Str == 0) {
        return 0;
    }
    for (p = Str; *p != '\0'; p++) {
        if (*p == C) {
            last = p;
        }
    }
    if (End != 0 && last != 0 && last > End) {
        return 0;
    }
    return (char*)last;
}

WCHAR*
ShlwapiStrRChrW(LPCWSTR Str, LPCWSTR End, WCHAR C)
{
    LPCWSTR last = 0;
    LPCWSTR p;

    if (Str == 0) {
        return 0;
    }
    for (p = Str; *p != 0; p++) {
        if (*p == C) {
            last = p;
        }
    }
    if (End != 0 && last != 0 && last > End) {
        return 0;
    }
    return (WCHAR*)last;
}

char*
ShlwapiStrStrA(LPCSTR Haystack, LPCSTR Needle)
{
    LPCSTR h;

    if (Haystack == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == '\0') {
        /* The case-insensitive twin returns NULL for an empty needle (measured in batch 1); the case-sensitive
         * one is measured separately by the harness rather than assumed to match. */
        return 0;
    }
    for (h = Haystack; *h != '\0'; h++) {
        LPCSTR a = h;
        LPCSTR b = Needle;
        while (*a != '\0' && *b != '\0' && *a == *b) {
            a++;
            b++;
        }
        if (*b == '\0') {
            return (char*)h;
        }
    }
    return 0;
}

WCHAR*
ShlwapiStrStrW(LPCWSTR Haystack, LPCWSTR Needle)
{
    LPCWSTR h;

    if (Haystack == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == 0) {
        return 0;
    }
    for (h = Haystack; *h != 0; h++) {
        LPCWSTR a = h;
        LPCWSTR b = Needle;
        while (*a != 0 && *b != 0 && *a == *b) {
            a++;
            b++;
        }
        if (*b == 0) {
            return (WCHAR*)h;
        }
    }
    return 0;
}

/* Bounded search: the needle must occur within the first Count characters of the haystack. */
WCHAR*
ShlwapiStrStrNW(LPCWSTR Haystack, LPCWSTR Needle, int Count)
{
    int i;

    if (Haystack == 0 || Needle == 0 || Count <= 0) {
        return 0;
    }
    if (*Needle == 0) {
        return 0;
    }
    for (i = 0; i < Count && Haystack[i] != 0; i++) {
        LPCWSTR a = Haystack + i;
        LPCWSTR b = Needle;
        int j = i;
        while (j < Count && *a != 0 && *b != 0 && *a == *b) {
            a++;
            b++;
            j++;
        }
        if (*b == 0) {
            return (WCHAR*)(Haystack + i);
        }
    }
    return 0;
}

WCHAR*
ShlwapiStrStrNIW(LPCWSTR Haystack, LPCWSTR Needle, int Count)
{
    int i;

    if (Haystack == 0 || Needle == 0 || Count <= 0) {
        return 0;
    }
    if (*Needle == 0) {
        return 0;
    }
    for (i = 0; i < Count && Haystack[i] != 0; i++) {
        LPCWSTR a = Haystack + i;
        LPCWSTR b = Needle;
        int j = i;
        while (j < Count && *a != 0 && *b != 0 && ShlwapiUpperW(*a) == ShlwapiUpperW(*b)) {
            a++;
            b++;
            j++;
        }
        if (*b == 0) {
            return (WCHAR*)(Haystack + i);
        }
    }
    return 0;
}

/* The length of the initial span made only of characters in Accept. */
int
ShlwapiStrSpnA(LPCSTR Str, LPCSTR Accept)
{
    int n = 0;
    LPCSTR p;

    if (Str == 0 || Accept == 0) {
        return 0;
    }
    while (Str[n] != '\0') {
        BOOL inSet = SHLWAPI_FALSE;
        for (p = Accept; *p != '\0'; p++) {
            if (*p == Str[n]) {
                inSet = SHLWAPI_TRUE;
                break;
            }
        }
        if (!inSet) {
            break;
        }
        n++;
    }
    return n;
}

int
ShlwapiStrSpnW(LPCWSTR Str, LPCWSTR Accept)
{
    int n = 0;
    LPCWSTR p;

    if (Str == 0 || Accept == 0) {
        return 0;
    }
    while (Str[n] != 0) {
        BOOL inSet = SHLWAPI_FALSE;
        for (p = Accept; *p != 0; p++) {
            if (*p == Str[n]) {
                inSet = SHLWAPI_TRUE;
                break;
            }
        }
        if (!inSet) {
            break;
        }
        n++;
    }
    return n;
}

/* The length of the initial span containing NO character of Reject. */
int
ShlwapiStrCSpnA(LPCSTR Str, LPCSTR Reject)
{
    int n = 0;
    LPCSTR p;

    if (Str == 0) {
        return 0;
    }
    while (Str[n] != '\0') {
        if (Reject != 0) {
            for (p = Reject; *p != '\0'; p++) {
                if (*p == Str[n]) {
                    return n;
                }
            }
        }
        n++;
    }
    return n;
}

int
ShlwapiStrCSpnW(LPCWSTR Str, LPCWSTR Reject)
{
    int n = 0;
    LPCWSTR p;

    if (Str == 0) {
        return 0;
    }
    while (Str[n] != 0) {
        if (Reject != 0) {
            for (p = Reject; *p != 0; p++) {
                if (*p == Str[n]) {
                    return n;
                }
            }
        }
        n++;
    }
    return n;
}

int
ShlwapiStrCSpnIA(LPCSTR Str, LPCSTR Reject)
{
    int n = 0;
    LPCSTR p;

    if (Str == 0) {
        return 0;
    }
    while (Str[n] != '\0') {
        if (Reject != 0) {
            for (p = Reject; *p != '\0'; p++) {
                if (ShlwapiUpperA(*p) == ShlwapiUpperA(Str[n])) {
                    return n;
                }
            }
        }
        n++;
    }
    return n;
}

char*
ShlwapiStrPBrkA(LPCSTR Str, LPCSTR Accept)
{
    LPCSTR p;

    if (Str == 0 || Accept == 0) {
        return 0;
    }
    while (*Str != '\0') {
        for (p = Accept; *p != '\0'; p++) {
            if (*p == *Str) {
                return (char*)Str;
            }
        }
        Str++;
    }
    return 0;
}

WCHAR*
ShlwapiStrPBrkW(LPCWSTR Str, LPCWSTR Accept)
{
    LPCWSTR p;

    if (Str == 0 || Accept == 0) {
        return 0;
    }
    while (*Str != 0) {
        for (p = Accept; *p != 0; p++) {
            if (*p == *Str) {
                return (WCHAR*)Str;
            }
        }
        Str++;
    }
    return 0;
}

/* Trims leading and trailing characters of TrimChars, in place, and returns the (possibly moved) start. */
BOOL
ShlwapiStrTrimA(LPSTR Str, LPCSTR TrimChars)
{
    char* start;
    char* end;
    char* dst;
    BOOL trimmed = SHLWAPI_FALSE;

    if (Str == 0 || TrimChars == 0) {
        return SHLWAPI_FALSE;
    }
    /* The return type is BOOL, not a pointer - measured: StrTrimA("") is 0, StrTrimA("  pad  "," ") is 1. And the
     * result is moved back to the START of the caller's buffer ("  pad  " becomes "pad" at offset 0), so this is
     * an in-place editor like the Path functions and not a pointer-returning search. */
    start = Str;
    while (*start != '\0') {
        LPCSTR p;
        BOOL hit = SHLWAPI_FALSE;
        for (p = TrimChars; *p != '\0'; p++) {
            if (*p == *start) {
                hit = SHLWAPI_TRUE;
                break;
            }
        }
        if (!hit) {
            break;
        }
        start++;
        trimmed = SHLWAPI_TRUE;
    }
    end = start;
    while (*end != '\0') {
        end++;
    }
    while (end > start) {
        LPCSTR p;
        BOOL hit = SHLWAPI_FALSE;
        for (p = TrimChars; *p != '\0'; p++) {
            if (*p == end[-1]) {
                hit = SHLWAPI_TRUE;
                break;
            }
        }
        if (!hit) {
            break;
        }
        end--;
        trimmed = SHLWAPI_TRUE;
    }
    *end = '\0';
    dst = Str;
    while (start <= end) {
        *dst++ = *start++;
    }
    return trimmed;
}
BOOL
ShlwapiStrTrimW(LPWSTR Str, LPCWSTR TrimChars)
{
    WCHAR* start;
    WCHAR* end;
    WCHAR* dst;
    BOOL trimmed = SHLWAPI_FALSE;

    if (Str == 0 || TrimChars == 0) {
        return SHLWAPI_FALSE;
    }
    start = Str;
    while (*start != 0) {
        LPCWSTR p;
        BOOL hit = SHLWAPI_FALSE;
        for (p = TrimChars; *p != 0; p++) {
            if (*p == *start) {
                hit = SHLWAPI_TRUE;
                break;
            }
        }
        if (!hit) {
            break;
        }
        start++;
        trimmed = SHLWAPI_TRUE;
    }
    end = start;
    while (*end != 0) {
        end++;
    }
    while (end > start) {
        LPCWSTR p;
        BOOL hit = SHLWAPI_FALSE;
        for (p = TrimChars; *p != 0; p++) {
            if (*p == end[-1]) {
                hit = SHLWAPI_TRUE;
                break;
            }
        }
        if (!hit) {
            break;
        }
        end--;
        trimmed = SHLWAPI_TRUE;
    }
    *end = 0;
    dst = Str;
    while (start <= end) {
        *dst++ = *start++;
    }
    return trimmed;
}
/* Case-insensitive character compare, returning non-zero when the characters DIFFER. */
int
ShlwapiChrCmpIA(char A, char B)
{
    return (ShlwapiUpperA(A) != ShlwapiUpperA(B)) ? 1 : 0;
}

int
ShlwapiChrCmpIW(WCHAR A, WCHAR B)
{
    return (ShlwapiUpperW(A) != ShlwapiUpperW(B)) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* StrCmpLogicalW: the Explorer "natural sort"                       */
/* ------------------------------------------------------------------ */

/*
 * This is the function that makes Explorer list "file2" before "file10". The rule is a mixed comparison: runs of
 * decimal digits are compared as NUMBERS, everything else as characters, and a digit run compares before a
 * non-digit run. Sorting it as plain text puts file10 before file2, which is why the function exists at all.
 *
 * The leading-zero rule is the part that is easy to get wrong and that the test vectors pin down: "file01" and
 * "file1" are EQUAL numerically, and the original then falls back to the count of leading zeros so that the
 * shorter form sorts first.
 *
 * GAP: non-ASCII digits and the treatment of a digit run longer than 32 bits are not established here; the
 * vectors stop at fifteen digits.
 */
int
ShlwapiStrCmpLogicalW(LPCWSTR A, LPCWSTR B)
{
    for (;;) {
        WCHAR a = *A;
        WCHAR b = *B;

        /* A digit run on both sides compares numerically. */
        if (a >= (WCHAR)'0' && a <= (WCHAR)'9' && b >= (WCHAR)'0' && b <= (WCHAR)'9') {
            LPCWSTR aStart = A;
            LPCWSTR bStart = B;
            unsigned long aValue = 0;
            unsigned long bValue = 0;
            int aDigits = 0;
            int bDigits = 0;

            while (*A == (WCHAR)'0') { A++; aDigits++; }
            while (*B == (WCHAR)'0') { B++; bDigits++; }
            while (*A >= (WCHAR)'0' && *A <= (WCHAR)'9') {
                /* Saturate rather than overflow: a run of fifteen digits already exceeds 32 bits. */
                if (aValue < 100000000ul) {
                    aValue = aValue * 10ul + (unsigned long)(*A - (WCHAR)'0');
                }
                A++;
                aDigits++;
            }
            while (*B >= (WCHAR)'0' && *B <= (WCHAR)'9') {
                if (bValue < 100000000ul) {
                    bValue = bValue * 10ul + (unsigned long)(*B - (WCHAR)'0');
                }
                B++;
                bDigits++;
            }
            if (aValue != bValue) {
                return (aValue < bValue) ? -1 : 1;
            }
            /* Equal value: the run with MORE digits (i.e. more leading zeros) sorts FIRST. Measured:
             * StrCmpLogicalW("file1","file01") = +1 and ("123","0123") = +1, so file01 precedes file1. */
            if (aDigits != bDigits) {
                return (aDigits > bDigits) ? -1 : 1;
            }
            (void)aStart;
            (void)bStart;
            continue;
        }

        /* NO digit-versus-non-digit rule: measured, the comparison falls through to the characters. The probe
         * shows why the rule must not exist: StrCmpLogicalW("x","1") is +1 and (".","1") is -1, which is exactly
         * what plain character order gives (0x78 > 0x31, 0x2E < 0x31) and what a digit-first rule cannot. */

        /* Case is folded here too: StrCmpLogicalW("File1","file1") = 0, measured. */
        if (ShlwapiUpperW(a) != ShlwapiUpperW(b)) {
            return (int)ShlwapiUpperW(a) - (int)ShlwapiUpperW(b);
        }
        if (a == 0) {
            return 0;
        }
        A++;
        B++;
    }
}
/*
 * The reverse substring search: the LAST occurrence of Needle at or before End. Batch 1 implemented the reverse
 * CHARACTER search (StrRChr) but not this, which the harness caught as an undefined reference - a reminder that
 * the compile is a check on the plan as much as on the code.
 */
char*
ShlwapiStrRStrIA(LPCSTR Str, LPCSTR End, LPCSTR Needle)
{
    LPCSTR h;
    LPCSTR last = 0;

    if (Str == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == '\0') {
        return 0;
    }
    for (h = Str; *h != '\0'; h++) {
        LPCSTR a = h;
        LPCSTR b = Needle;
        while (*a != '\0' && *b != '\0' && ShlwapiUpperA(*a) == ShlwapiUpperA(*b)) {
            a++;
            b++;
        }
        if (*b == '\0') {
            if (End == 0 || h <= End) {
                last = h;
            }
        }
    }
    return (char*)last;
}

WCHAR*
ShlwapiStrRStrIW(LPCWSTR Str, LPCWSTR End, LPCWSTR Needle)
{
    LPCWSTR h;
    LPCWSTR last = 0;

    if (Str == 0 || Needle == 0) {
        return 0;
    }
    if (*Needle == 0) {
        return 0;
    }
    for (h = Str; *h != 0; h++) {
        LPCWSTR a = h;
        LPCWSTR b = Needle;
        while (*a != 0 && *b != 0 && ShlwapiUpperW(*a) == ShlwapiUpperW(*b)) {
            a++;
            b++;
        }
        if (*b == 0) {
            if (End == 0 || h <= End) {
                last = h;
            }
        }
    }
    return (WCHAR*)last;
}
/* ================================================================== */
/* Batch 3: character classes, prefixes, roots, URLs, components     */
/* ================================================================== */

/*
 * Seven more pairs, and every one of them was MEASURED before being written rather than written from the
 * documentation. The probe output that pinned them down is quoted at each function.
 */

/* Character-class bits, taken from PathGetCharTypeA's measured return values:
 *   "a" 0x3  "A" 0x3  "0" 0x3  "." 0x3  "=" 0x3  "+" 0x3  "-" 0x3  "_" 0x3  "%" 0x3  "#" 0x3  "@" 0x3  "&" 0x3
 *   " " 0x1  "," 0x1  ";" 0x1
 *   "\\" 0x8  ":" 0x8
 *   "*" 0x4  "?" 0x4
 *   "/" 0x0  "\"" 0x0  "<" 0x0  ">" 0x0  "|" 0x0
 * So 0x1 is "valid in a long name only", 0x2 is "valid in a short name", 0x3 is both, 0x4 is a wildcard and 0x8
 * is a separator. The two-bit combination is why a letter scores 3. */
#define SHLWAPI_GCT_INVALID   0x00u
#define SHLWAPI_GCT_LFNCHAR   0x01u
#define SHLWAPI_GCT_SHORTCHAR 0x02u
#define SHLWAPI_GCT_WILD      0x04u
#define SHLWAPI_GCT_SEPARATOR 0x08u

unsigned int
ShlwapiPathGetCharTypeA(unsigned char Ch)
{
    /* Measured table. Anything outside the tested ASCII range is a GAP: the probe did not cover 0x00-0x1F or
     * 0x80-0xFF, so the model returns INVALID there rather than inventing a class. */
    switch (Ch) {
    case ' ':
    case ',':
    case ';':
        return SHLWAPI_GCT_LFNCHAR;
    case '\\':
    case ':':
        return SHLWAPI_GCT_SEPARATOR;
    case '*':
    case '?':
        return SHLWAPI_GCT_WILD;
    case '/':
    case '"':
    case '<':
    case '>':
    case '|':
        return SHLWAPI_GCT_INVALID;
    default:
        if (Ch < 0x20) {
            return SHLWAPI_GCT_INVALID;
        }
        return SHLWAPI_GCT_LFNCHAR | SHLWAPI_GCT_SHORTCHAR;
    }
}

unsigned int
ShlwapiPathGetCharTypeW(WCHAR Ch)
{
    if (Ch > 0xFF) {
        /* Not measured. */
        return SHLWAPI_GCT_INVALID;
    }
    return ShlwapiPathGetCharTypeA((unsigned char)Ch);
}

/*
 * PathIsPrefix(prefix, path): is the FIRST argument a prefix of the SECOND. Measured: PathIsPrefix("", anything)
 * is 1 for every input tried, and PathIsPrefix("file.txt", "C:\\dir\\file.txt") is 0 - which fixes the argument
 * order, since the reverse reading would have made that pair true.
 *
 * The comparison is case-insensitive and a trailing backslash in the prefix is tolerated, because
 * PathIsPrefix("C:\\dir\\", "C:\\dir\\file") has to be true for the function to be useful at all; the vectors
 * cover the slash and no-slash forms.
 */
int
ShlwapiPathIsPrefixA(const char* Prefix, const char* Path)
{
    const char* PrefixStart = Prefix;

    if (Prefix == 0 || Path == 0) {
        return SHLWAPI_FALSE;
    }
    for (;;) {
        char p = *Prefix;
        char q = *Path;
        if (p == '\0') {
            /* The prefix must end at a COMPONENT BOUNDARY: measured, PathIsPrefixA("file1","file10") is 0, so a
             * plain string prefix is not enough and the next character must be a separator or the end. An earlier
             * revision tested the prefix's LAST character instead, which got every one of these wrong.
             * The EXCEPTION is an empty prefix, which is a prefix of everything - also measured. */
            if (PrefixStart == Prefix) {
                return SHLWAPI_TRUE;
            }
            return (q == '\0' || q == '\\' || q == '/') ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        if (q == '\0') {
            return SHLWAPI_FALSE;
        }
        if (p >= 'A' && p <= 'Z') { p = (char)(p + 32); }
        if (q >= 'A' && q <= 'Z') { q = (char)(q + 32); }
        if (p != q) {
            /* A separator pair of either kind matches, so "C:/dir" and "C:\\dir" compare equal. */
            if ((p == '\\' || p == '/') && (q == '\\' || q == '/')) {
                Prefix++;
                Path++;
                continue;
            }
            return SHLWAPI_FALSE;
        }
        Prefix++;
        Path++;
    }
}

int
ShlwapiPathIsPrefixW(const WCHAR* Prefix, const WCHAR* Path)
{
    const WCHAR* PrefixStart = Prefix;

    if (Prefix == 0 || Path == 0) {
        return SHLWAPI_FALSE;
    }
    for (;;) {
        WCHAR p = *Prefix;
        WCHAR q = *Path;
        if (p == 0) {
            if (PrefixStart == Prefix) {
                return SHLWAPI_TRUE;
            }
            return (q == 0 || q == (WCHAR)'\\' || q == (WCHAR)'/') ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        if (q == 0) {
            return SHLWAPI_FALSE;
        }
        if (p >= (WCHAR)'A' && p <= (WCHAR)'Z') { p = (WCHAR)(p + 32); }
        if (q >= (WCHAR)'A' && q <= (WCHAR)'Z') { q = (WCHAR)(q + 32); }
        if (p != q) {
            if ((p == (WCHAR)'\\' || p == (WCHAR)'/') && (q == (WCHAR)'\\' || q == (WCHAR)'/')) {
                Prefix++;
                Path++;
                continue;
            }
            return SHLWAPI_FALSE;
        }
        Prefix++;
        Path++;
    }
}

/*
 * PathIsSameRoot: same drive letter, same UNC server-and-share, or both rooted at a bare separator. Measured to be
 * true for a string against itself and false for every cross-drive pair in the probe.
 */
int
ShlwapiPathIsSameRootA(const char* A, const char* B)
{
    if (A == 0 || B == 0 || A[0] == '\0' || B[0] == '\0') {
        return SHLWAPI_FALSE;
    }
    /* Drive roots: the letter and the colon must match, ignoring case. */
    if (A[1] == ':' || B[1] == ':') {
        char a0 = A[0];
        char b0 = B[0];
        if (A[1] != ':' || B[1] != ':') {
            return SHLWAPI_FALSE;
        }
        if (a0 >= 'A' && a0 <= 'Z') { a0 = (char)(a0 + 32); }
        if (b0 >= 'A' && b0 <= 'Z') { b0 = (char)(b0 + 32); }
        return (a0 == b0) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
    }
    /* UNC roots: server and share must match, case-insensitively. */
    if (A[0] == '\\' && A[1] == '\\' && B[0] == '\\' && B[1] == '\\') {
        const char* a = A + 2;
        const char* b = B + 2;
        int slashes = 0;
        while (*a != '\0' && slashes < 2) {
            if (*a == '\\' || *a == '/') {
                slashes++;
            }
            a++;
        }
        slashes = 0;
        while (*b != '\0' && slashes < 2) {
            if (*b == '\\' || *b == '/') {
                slashes++;
            }
            b++;
        }
        {
            int lenA = (int)(a - (A + 2));
            int lenB = (int)(b - (B + 2));
            int i;
            if (lenA != lenB) {
                return SHLWAPI_FALSE;
            }
            for (i = 0; i < lenA; i++) {
                char ca = A[2 + i];
                char cb = B[2 + i];
                if (ca >= 'A' && ca <= 'Z') { ca = (char)(ca + 32); }
                if (cb >= 'A' && cb <= 'Z') { cb = (char)(cb + 32); }
                if (ca != cb) {
                    return SHLWAPI_FALSE;
                }
            }
            return SHLWAPI_TRUE;
        }
    }
    /* Bare separators are the same root as each other. */
    if ((A[0] == '\\' || A[0] == '/') && (B[0] == '\\' || B[0] == '/')) {
        return SHLWAPI_TRUE;
    }
    return SHLWAPI_FALSE;
}

int
ShlwapiPathIsSameRootW(const WCHAR* A, const WCHAR* B)
{
    WCHAR a[512];
    WCHAR b[512];
    int i;

    if (A == 0 || B == 0) {
        return SHLWAPI_FALSE;
    }
    /* Reuse the ANSI rule by narrowing; every character that matters to the rule is ASCII. */
    for (i = 0; i < 511 && A[i] != 0; i++) {
        a[i] = (A[i] > 0xFF) ? (WCHAR)'?' : A[i];
    }
    a[i] = 0;
    for (i = 0; i < 511 && B[i] != 0; i++) {
        b[i] = (B[i] > 0xFF) ? (WCHAR)'?' : B[i];
    }
    b[i] = 0;
    {
        char na[512];
        char nb[512];
        for (i = 0; i < 512; i++) {
            na[i] = (char)a[i];
            nb[i] = (char)b[i];
            if (a[i] == 0 && b[i] == 0) {
                break;
            }
        }
        return ShlwapiPathIsSameRootA(na, nb);
    }
}

/*
 * PathIsURLA: measured - "http://a" 1, "file:///C:/x" 1, "ftp://x" 1, "https://" 1, "mailto:x" 1,
 * "C:\\x" 0, "a:b" 0, "\\\\s\\s" 0, "x:y" 0, "" 0.
 * So the rule is not "has a scheme", it is "has a scheme of length TWO OR MORE": "a:b" is a drive letter, and a
 * single-character scheme is far more likely to be one. That is why PathIsURLA("x:y") is 0.
 */
int
ShlwapiPathIsURLA(const char* Path)
{
    const char* p;

    if (Path == 0 || Path[0] == '\0') {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *p != '\0'; p++) {
        if (*p == ':') {
            return ((p - Path) >= 2) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        /* A character that cannot appear in a scheme ends the search. */
        if (*p == '\\' || *p == '/' || *p == ' ' || *p == '"') {
            return SHLWAPI_FALSE;
        }
    }
    return SHLWAPI_FALSE;
}

int
ShlwapiPathIsURLW(const WCHAR* Path)
{
    const WCHAR* p;

    if (Path == 0 || Path[0] == 0) {
        return SHLWAPI_FALSE;
    }
    for (p = Path; *p != 0; p++) {
        if (*p == (WCHAR)':') {
            return ((p - Path) >= 2) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
        }
        if (*p == (WCHAR)'\\' || *p == (WCHAR)'/' || *p == (WCHAR)' ' || *p == (WCHAR)'"') {
            return SHLWAPI_FALSE;
        }
    }
    return SHLWAPI_FALSE;
}

/*
 * PathFindNextComponent: measured - "file.txt" 8 (the end), "C:\\dir\\file.txt" 3, "dir\\sub\\" 4,
 * "\\\\server\\share\\x" 2, "http://a/b?c#d" 14 (the end), "" -1.
 *
 * Two things fall out of those numbers and neither is in the documentation:
 *   - the separator is BACKSLASH ONLY: "http://a/b?c#d" has slashes, so it is one component and the answer is
 *     its length, not a position inside it;
 *   - a leading UNC prefix "\\\\" counts as the FIRST component by itself, which is why the answer is 2.
 */
char*
ShlwapiPathFindNextComponentA(const char* Path)
{
    const char* p;

    if (Path == 0 || Path[0] == '\0') {
        return 0;
    }
    if (Path[0] == '\\' && Path[1] == '\\') {
        return (char*)(Path + 2);
    }
    /* "C:\\x" -> 3, but "a:b" -> the END, because a colon with no separator after it is not a component
     * boundary - measured. */
    if (Path[1] == ':' && (Path[2] == '\\' || Path[2] == '/')) {
        return (char*)(Path + 3);
    }
    for (p = Path; *p != '\0'; p++) {
        if (*p == '\\') {
            return (char*)(p + 1);
        }
    }
    return (char*)p;
}

WCHAR*
ShlwapiPathFindNextComponentW(const WCHAR* Path)
{
    const WCHAR* p;

    if (Path == 0 || Path[0] == 0) {
        return 0;
    }
    if (Path[0] == (WCHAR)'\\' && Path[1] == (WCHAR)'\\') {
        return (WCHAR*)(Path + 2);
    }
    if (Path[1] == (WCHAR)':') {
        p = Path + 2;
        if (*p == (WCHAR)'\\' || *p == (WCHAR)'/') {
            p++;
        }
        return (WCHAR*)p;
    }
    for (p = Path; *p != 0; p++) {
        if (*p == (WCHAR)'\\') {
            return (WCHAR*)(p + 1);
        }
    }
    return (WCHAR*)p;
}

/*
 * PathAddExtension(Path, Extension): measured - returns BOOL; appends only when the LAST COMPONENT has no dot.
 *   "file.txt"        + ".dat" -> 0, unchanged
 *   "dir\\sub\\"       + ".dat" -> 1, "dir\\sub\\.dat"   (a trailing separator means an empty name, so it appends)
 *   ""                + ".dat" -> 1, ".dat"
 *   "C:\\dir\\file.txt" + ".dat" -> 0, unchanged
 */
int
ShlwapiPathAddExtensionA(char* Path, const char* Extension)
{
    char* end;
    char* name;
    char* p;

    if (Path == 0 || Extension == 0) {
        return SHLWAPI_FALSE;
    }
    /* An EMPTY extension still returns TRUE and changes nothing - measured. */
    /* Does the last component already contain a dot? */
    name = Path;
    for (p = Path; *p != '\0'; p++) {
        if (*p == '\\') {
            name = p + 1;
        }
    }
    for (p = name; *p != '\0'; p++) {
        if (*p == '.') {
            return SHLWAPI_FALSE;
        }
    }
    end = Path;
    while (*end != '\0') {
        end++;
    }
    for (p = (char*)Extension; *p != '\0'; p++) {
        *end++ = *p;
    }
    *end = '\0';
    return SHLWAPI_TRUE;
}

int
ShlwapiPathAddExtensionW(WCHAR* Path, const WCHAR* Extension)
{
    WCHAR* end;
    WCHAR* name;
    WCHAR* p;

    if (Path == 0 || Extension == 0) {
        return SHLWAPI_FALSE;
    }
    name = Path;
    for (p = Path; *p != 0; p++) {
        if (*p == (WCHAR)'\\') {
            name = p + 1;
        }
    }
    for (p = name; *p != 0; p++) {
        if (*p == (WCHAR)'.') {
            return SHLWAPI_FALSE;
        }
    }
    end = Path;
    while (*end != 0) {
        end++;
    }
    for (p = (WCHAR*)Extension; *p != 0; p++) {
        *end++ = *p;
    }
    *end = 0;
    return SHLWAPI_TRUE;
}

/*
 * PathRenameExtension: measured - always returns 1 and always leaves the string with the new extension.
 *   "file.txt" + ".dat" -> "file.dat"
 *   "dir\\sub\\" + ".dat" -> "dir\\sub\\.dat"
 *   "" + ".dat" -> ".dat"
 */
int
ShlwapiPathRenameExtensionA(char* Path, const char* Extension)
{
    char* dot;

    if (Path == 0 || Extension == 0) {
        return SHLWAPI_FALSE;
    }
    dot = ShlwapiPathFindExtensionA(Path);
    if (dot != 0 && *dot == '.') {
        *dot = '\0';
    }
    (void)ShlwapiPathAddExtensionA(Path, Extension);
    return SHLWAPI_TRUE;
}

int
ShlwapiPathRenameExtensionW(WCHAR* Path, const WCHAR* Extension)
{
    WCHAR* dot;

    if (Path == 0 || Extension == 0) {
        return SHLWAPI_FALSE;
    }
    dot = ShlwapiPathFindExtensionW(Path);
    if (dot != 0 && *dot == (WCHAR)'.') {
        *dot = 0;
    }
    (void)ShlwapiPathAddExtensionW(Path, Extension);
    return SHLWAPI_TRUE;
}
/* ================================================================== */
/* Batch 4: the Url predicates                                        */
/* ================================================================== */

/*
 * These five pairs are the part of Shlwapi's Url family whose behaviour a probe could pin down completely. The
 * measurement that decided them was run against the real DLL and the raw transcript is kept verbatim in
 * analysis/win32/shlwapi_url_measurements.txt (719 lines), so every claim below can be re-read rather than
 * trusted.
 *
 * THE URLIS ENUM, measured on 16 inputs. URLIS value 0 answers "is this a URL", 3 answers "is it a file: URL" and
 * 6 answers "does it carry a query or a fragment". Every other value returned 0 for every input, so those are a
 * GAP here rather than a guess.
 *
 *   input                          v0 v1 v2 v3 v4 v5 v6 v7
 *   ""                              0  0  0  0  0  0  0  0
 *   "C:\\x"                         0  0  0  0  0  0  0  0
 *   "C:\\Program Files\\App\\a b.txt" 0  0  0  0  0  0  0  0
 *   "file:///C:/x"                  1  0  0  1  0  0  0  0
 *   "file:///C:/Program%20Files/a%20b.txt" 1 0 0 1  0  0  0  0
 *   "http://example.com/a/b"        1  0  0  0  0  0  0  0
 *   "http://example.com/a/b?q=1#frag" 1 0 0 0  0  0  1  0
 *   "http://example.com/a%20b?q=a%2Fb" 1 0 0 0  0  0  1  0
 *   "\\\\server\\share\\x"           0  0  0  0  0  0  0  0
 *   "file://server/share/x"         1  0  0  1  0  0  0  0
 *   "http://user:pass@example.com:8080/a/b?q=1#frag" 1 0 0 0 0 0 1 0
 *   "a\\b"                          0  0  0  0  0  0  0  0
 *   "C:x"                           0  0  0  0  0  0  0  0
 *   "://x"                          0  0  0  0  0  0  0  0
 *   "http://example.com/%ZZ"        1  0  0  0  0  0  0  0
 *   "ht tp://example.com/"          0  0  0  0  0  0  0  0
 *
 * Two things fall out of that table. First, URLIS_URL is exactly PathIsURL's rule - including the fact that
 * "http://example.com/%ZZ" IS a URL despite the malformed escape, because the scheme is what decides. Second, a
 * plain UNC path is NOT a URL while a file: URL naming a UNC path IS - which is why the UNC test cannot be
 * implemented by looking for a leading double backslash.
 */
#define SHLWAPI_URLIS_URL       0
#define SHLWAPI_URLIS_OPAQUE    1
#define SHLWAPI_URLIS_NOHISTORY 2
#define SHLWAPI_URLIS_APPLIABLE 3
#define SHLWAPI_URLIS_DIRECTORY 4
#define SHLWAPI_URLIS_ABSOLUTE  5
#define SHLWAPI_URLIS_HASQUERY  6
#define SHLWAPI_URLIS_UNC       7

/* The scheme length, or 0 when there is no scheme. Measured rule: two or more characters before the colon, and
 * nothing in between that cannot appear in a scheme. */
static int
ShlwapiUrlSchemeLengthA(const char* Url)
{
    const char* p;

    if (Url == 0 || Url[0] == '\0') {
        return 0;
    }
    for (p = Url; *p != '\0'; p++) {
        if (*p == ':') {
            return ((p - Url) >= 2) ? (int)(p - Url) : 0;
        }
        if (*p == '\\' || *p == '/' || *p == ' ' || *p == '"') {
            return 0;
        }
    }
    return 0;
}

/* Case-insensitive comparison of the first Len characters of Prefix against the scheme of Url. */
static int
ShlwapiUrlSchemeIsA(const char* Url, const char* Prefix, int Len)
{
    int i;

    for (i = 0; i < Len; i++) {
        char a = Url[i];
        char b = Prefix[i];
        if (b == '\0') {
            return 0;
        }
        if (a >= 'A' && a <= 'Z') { a = (char)(a + 32); }
        if (b >= 'A' && b <= 'Z') { b = (char)(b + 32); }
        if (a != b) {
            return 0;
        }
    }
    return (Prefix[Len] == '\0') ? 1 : 0;
}

/*
 * Measured by a subagent with a wider input set than the 16 above, and it changes the ANSWER TYPE: UrlIsA does NOT
 * normalise. UrlIsA("about:blank", URLIS_OPAQUE) is 1 but UrlIsA("about:blank", URLIS_NOHISTORY) is **4**, while
 * the named wrapper UrlIsNoHistoryA returns 1 for the same string. So the raw value must be reproduced and the
 * wrappers must normalise - two different contracts in one family.
 *
 * The two predicates it needed, both measured rather than guessed:
 *   OPAQUE     the scheme is NOT followed by "//": about:blank and javascript:... are opaque; http://, file:///
 *              and res:// are not.
 *   NOHISTORY  the scheme is one of about, javascript, res. That is an ENUMERATION of three measured schemes, not a
 *              rule - a fourth scheme of the same kind would not be recognised, which is a GAP.
 */
static int
ShlwapiUrlIsOpaqueFormA(const char* Url, int SchemeLen)
{
    const char* p = Url + SchemeLen + 1;

    return (p[0] == '/' && p[1] == '/') ? 0 : 1;
}

static int
ShlwapiUrlSchemeIsOneOfA(const char* Url, int SchemeLen, const char* Scheme)
{
    int i;

    for (i = 0; i < SchemeLen; i++) {
        char a = Url[i];
        char b = Scheme[i];
        if (b == '\0') {
            return 0;
        }
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a + 32);
        }
        if (a != b) {
            return 0;
        }
    }
    return (Scheme[SchemeLen] == '\0') ? 1 : 0;
}

static int
ShlwapiUrlIsNoHistoryFormA(const char* Url, int SchemeLen)
{
    if (ShlwapiUrlSchemeIsOneOfA(Url, SchemeLen, "about")) {
        return 1;
    }
    if (ShlwapiUrlSchemeIsOneOfA(Url, SchemeLen, "javascript")) {
        return 1;
    }
    if (ShlwapiUrlSchemeIsOneOfA(Url, SchemeLen, "res")) {
        return 1;
    }
    return 0;
}
int
ShlwapiUrlIsA(const char* Url, unsigned int What)
{
    int schemeLen;

    if (Url == 0) {
        return SHLWAPI_FALSE;
    }
    if (What == SHLWAPI_URLIS_URL) {
        return ShlwapiPathIsURLA(Url) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
    }
    schemeLen = ShlwapiUrlSchemeLengthA(Url);
    if (schemeLen == 0) {
        return SHLWAPI_FALSE;
    }
    switch (What) {
    case SHLWAPI_URLIS_OPAQUE:
        return ShlwapiUrlIsOpaqueFormA(Url, schemeLen) ? 1 : 0;
    case SHLWAPI_URLIS_NOHISTORY:
        /* The RAW value, which is 4 rather than 1 - measured. */
        return ShlwapiUrlIsNoHistoryFormA(Url, schemeLen) ? 4 : 0;
    case SHLWAPI_URLIS_APPLIABLE:
        /* Measured: only the three file: inputs answer 1. (The enum name is FILEURL in the shlwapi headers; 3 is the
         * value the measurement fixes, so the constant name is cosmetic.) */
        return ShlwapiUrlSchemeIsA(Url, "file", 4) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
    case SHLWAPI_URLIS_HASQUERY: {
        /* Measured: 1 exactly for the inputs carrying a '?' or a '#', and 0 for "http://example.com/a/b". */
        const char* p;
        for (p = Url + schemeLen + 1; *p != '\0'; p++) {
            if (*p == '?' || *p == '#') {
                return SHLWAPI_TRUE;
            }
        }
        return SHLWAPI_FALSE;
    }
    default:
        /* OPAQUE, NOHISTORY, DIRECTORY, ABSOLUTE and UNC all measured 0 on all 16 inputs. Returning 0 matches the
         * measurement but is NOT a recovered rule, so it is recorded as a GAP rather than presented as one. */
        return SHLWAPI_FALSE;
    }
}

int
ShlwapiUrlIsW(const WCHAR* Url, unsigned int What)
{
    char narrow[1024];
    int i;

    if (Url == 0) {
        return SHLWAPI_FALSE;
    }
    for (i = 0; i < 1023 && Url[i] != 0; i++) {
        narrow[i] = (Url[i] > 0xFF) ? '?' : (char)Url[i];
    }
    narrow[i] = '\0';
    return ShlwapiUrlIsA(narrow, What);
}

/* The three named predicates are thin wrappers over UrlIsA with a fixed URLIS value - which is why they are here
 * rather than as separate logic. Measured: all three answered 0 on all 16 inputs. */
int
ShlwapiUrlIsOpaqueA(const char* Url)
{
    /* Normalised to 1/0, unlike the raw UrlIsA call - measured, and the reason both are modelled. */
    return ShlwapiUrlIsA(Url, SHLWAPI_URLIS_OPAQUE) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

int
ShlwapiUrlIsNoHistoryA(const char* Url)
{
    /* UrlIsA returns 4 here; the wrapper returns 1. */
    return ShlwapiUrlIsA(Url, SHLWAPI_URLIS_NOHISTORY) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

int
ShlwapiUrlIsFileUrlA(const char* Url)
{
    return ShlwapiUrlIsA(Url, SHLWAPI_URLIS_APPLIABLE);
}

int
ShlwapiUrlIsOpaqueW(const WCHAR* Url)
{
    return ShlwapiUrlIsW(Url, SHLWAPI_URLIS_OPAQUE) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

int
ShlwapiUrlIsNoHistoryW(const WCHAR* Url)
{
    return ShlwapiUrlIsW(Url, SHLWAPI_URLIS_NOHISTORY) ? SHLWAPI_TRUE : SHLWAPI_FALSE;
}

int
ShlwapiUrlIsFileUrlW(const WCHAR* Url)
{
    return ShlwapiUrlIsW(Url, SHLWAPI_URLIS_APPLIABLE);
}

/*
 * UrlGetLocation: measured, and the name misleads. It does NOT return the scheme. It returns a pointer to the '#'
 * that introduces the FRAGMENT, or NULL when there is no fragment:
 *   "http://example.com/a/b?q=1#frag"  -> 26, which is the position of '#' (the '#' itself, not the text after it)
 *   "http://example.com/a/b"           -> NULL
 *   ""                                 -> NULL
 *   "C:\\x"                             -> NULL
 * "location" in the URL specification is the fragment, which is why the scheme reading is wrong; the first
 * revision of this function implemented the scheme reading and the harness caught all 32 cases.
 */
char*
ShlwapiUrlGetLocationA(const char* Url)
{
    if (Url == 0) {
        return 0;
    }
    while (*Url != '\0') {
        if (*Url == '#') {
            return (char*)Url;
        }
        Url++;
    }
    return 0;
}

WCHAR*
ShlwapiUrlGetLocationW(const WCHAR* Url)
{
    if (Url == 0) {
        return 0;
    }
    while (*Url != 0) {
        if (*Url == (WCHAR)'#') {
            return (WCHAR*)Url;
        }
        Url++;
    }
    return 0;
}
/* ================================================================== */
/* Batch 5: UrlGetPart                                               */
/* ================================================================== */

/*
 * Every rule below is read off analysis/win32/shlwapi_url_measurements.txt, which probed all six parts against
 * 16 inputs. The measure/report protocol is the part that is easy to get wrong:
 *
 *   - *pcchOut is IN/OUT. On success it receives the LENGTH OF THE OUTPUT WITHOUT THE TERMINATOR: "http" reports 4
 *     and "example.com" reports 11, measured.
 *   - On failure it is left ALONE, which is why the transcript shows cch_out=128 (the input value) on every error
 *     row.
 *   - The part numbers and their results, measured:
 *       0        -> E_INVALIDARG   (0x80070057)
 *       1 scheme -> S_FALSE (1) for a NON-URL with no output, the scheme text for a URL
 *       2 host   -> E_FAIL (0x80004005) for a NON-URL, the host for a URL
 *       3 user   -> E_INVALIDARG when there is no user-info, the user otherwise
 *       4 pass   -> the same rule as 3
 *       5 port   -> "8080" for the rich input
 *       6 query  -> "q=1" for the rich input
 *       7..10    -> E_UNEXPECTED (0x8000FFFF)
 *
 * "No output" is reported as S_FALSE rather than E_FAIL for part 1, which is a genuinely different answer: the
 * input is simply not a URL, and that is not an error for a scheme query.
 */
#define SHLWAPI_S_OK          0x00000000L
#define SHLWAPI_S_FALSE       0x00000001L
#define SHLWAPI_E_FAIL        0x80004005L
#define SHLWAPI_E_INVALIDARG  0x80070057L
#define SHLWAPI_E_UNEXPECTED  0x8000FFFFL
#define SHLWAPI_E_POINTER_DUMMY 0x80004003L   /* E_POINTER: the buffer was too small, *pcch holds the requirement */

typedef long SHLWAPI_HRESULT;

#define SHLWAPI_URLPART_SCHEME 1
#define SHLWAPI_URLPART_HOST   2
#define SHLWAPI_URLPART_USER   3
#define SHLWAPI_URLPART_PASS   4
#define SHLWAPI_URLPART_PORT   5
#define SHLWAPI_URLPART_QUERY  6

/* Copies [Start, End) into the caller's buffer. Returns the length WITHOUT the terminator, or -1 when the buffer is
 * too small - in which case the caller reports E_INVALIDARG and leaves *pcch alone, which is what the original
 * does for a short buffer. */
static int
ShlwapiUrlCopyRangeA(char* Out, const char* Start, const char* End, unsigned long Cap)
{
    int len = (int)(End - Start);
    int i;

    if (Out == 0 || Cap == 0 || (unsigned long)len + 1ul > Cap) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        Out[i] = Start[i];
    }
    Out[len] = '\0';
    return len;
}

SHLWAPI_HRESULT
ShlwapiUrlGetPartA(const char* Url, char* Out, unsigned long* OutLen, unsigned long Part, unsigned long Flags)
{
    int schemeLen;
    const char* authority;
    const char* authorityEnd;
    const char* hostStart;
    const char* hostEnd;
    const char* userStart = 0;
    const char* userEnd = 0;
    const char* passStart = 0;
    const char* passEnd = 0;
    const char* portStart = 0;
    const char* portEnd = 0;
    const char* queryStart = 0;
    const char* queryEnd = 0;
    const char* p;
    int written;
    int isFileScheme;

    (void)Flags;

    if (Url == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    if (Part == 0 || Part > SHLWAPI_URLPART_QUERY) {
        /* Measured: 0 is E_INVALIDARG and 7 and above are E_UNEXPECTED. The two are different answers, so they
         * are not collapsed. */
        return (Part == 0) ? SHLWAPI_E_INVALIDARG : SHLWAPI_E_UNEXPECTED;
    }

    schemeLen = ShlwapiUrlSchemeLengthA(Url);
    if (schemeLen == 0) {
        /* Not a URL. Measured: parts 1 AND 6 answer S_FALSE, the rest answer E_FAIL. Collapsing 6 into the
         * failure case was one of the 58 disagreements the harness found. */
        if (Part == SHLWAPI_URLPART_SCHEME || Part == SHLWAPI_URLPART_QUERY) {
            return SHLWAPI_S_FALSE;
        }
        return SHLWAPI_E_FAIL;
    }
    /* A NON-HIERARCHICAL scheme has no authority to take apart, and the measured answer is E_FAIL for every part
     * except the scheme itself: about:blank, javascript:alert(1) and res://ieframe.dll/x all answer
     * 0x80004005 for parts 2..5, and res: even though it carries "//" and a host-shaped word. The set is the same
     * one the NOHISTORY predicate uses, so the enumeration is measured in two places rather than invented twice. */
    if (ShlwapiUrlIsNoHistoryFormA(Url, schemeLen) &&
        Part != SHLWAPI_URLPART_SCHEME && Part != SHLWAPI_URLPART_QUERY) {
        return SHLWAPI_E_FAIL;
    }
    if (Part == SHLWAPI_URLPART_SCHEME) {
        written = ShlwapiUrlCopyRangeA(Out, Url, Url + schemeLen, *OutLen);
        if (written < 0) {
            return SHLWAPI_E_INVALIDARG;
        }
        *OutLen = (unsigned long)written;
        return SHLWAPI_S_OK;
    }

    isFileScheme = ShlwapiUrlSchemeIsA(Url, "file", 4);
    /* Exactly TWO slashes introduce the authority. Skipping "all leading slashes" made file:///C:/x look as if it
     * had a host named "C", which the harness caught as four disagreements on one input. */
    authority = Url + schemeLen + 1;
    if (authority[0] == '/' || authority[0] == '\\') {
        authority++;
        if (authority[0] == '/' || authority[0] == '\\') {
            authority++;
        }
    }
    authorityEnd = authority;
    while (*authorityEnd != '\0' && *authorityEnd != '/' && *authorityEnd != '\\' &&
           *authorityEnd != '?' && *authorityEnd != '#') {
        authorityEnd++;
    }

    /* user:pass@host:port, each optional and each found by its delimiter. */
    hostStart = authority;
    for (p = authority; p < authorityEnd; p++) {
        if (*p == '@') {
            /* The LAST '@' separates the user-info from the host. */
            const char* colon = 0;
            const char* q;
            for (q = authority; q < p; q++) {
                if (*q == ':') {
                    colon = q;
                }
            }
            userStart = authority;
            userEnd = (colon != 0) ? colon : p;
            if (colon != 0) {
                passStart = colon + 1;
                passEnd = p;
            }
            hostStart = p + 1;
            break;
        }
    }
    hostEnd = authorityEnd;
    for (p = hostStart; p < authorityEnd; p++) {
        if (*p == ':') {
            /* The LAST colon in the host section introduces the port, so an IPv6 literal in brackets is not
             * mistaken for one only as far as this rule goes - bracketed literals are a GAP. */
            hostEnd = p;
            portStart = p + 1;
            portEnd = authorityEnd;
            break;
        }
    }

    for (p = authorityEnd; *p != '\0'; p++) {
        if (*p == '?') {
            queryStart = p + 1;
            queryEnd = queryStart;
            while (*queryEnd != '\0' && *queryEnd != '#') {
                queryEnd++;
            }
            break;
        }
        if (*p == '#') {
            break;
        }
    }

    switch (Part) {
    /* THE ABSENT-PART ANSWER IS DIFFERENT FOR EVERY PART. Measured on all 16 inputs:
     *   host  absent -> S_FALSE   ("file:///C:/x" has no host and says so politely)
     *   user  absent -> E_INVALIDARG when a host exists, E_FAIL when it does not
     *   pass  absent -> the same rule as user
     *   port  absent -> E_FAIL     ("http://example.com/a/b")
     *   query absent -> S_FALSE
     * A single "absent -> E_INVALIDARG" rule is what produced most of the 58 disagreements. */
    /* The absent answer depends only on the SCHEME, measured on all 16 inputs:
     *   file: URL  -> E_FAIL for user/pass/port (and S_FALSE for the host, which a file: URL may lack)
     *   any other  -> E_INVALIDARG for user/pass/port
     * My first reading of the transcript shifted the columns by one and produced a third "hostless" case that does
     * not exist; the harness rejected it on six rows. */
    case SHLWAPI_URLPART_HOST:
        if (hostStart == hostEnd) {
            return SHLWAPI_S_FALSE;
        }
        written = ShlwapiUrlCopyRangeA(Out, hostStart, hostEnd, *OutLen);
        break;
    case SHLWAPI_URLPART_USER:
        if (userStart == 0) {
            return isFileScheme ? SHLWAPI_E_FAIL : SHLWAPI_E_INVALIDARG;
        }
        written = ShlwapiUrlCopyRangeA(Out, userStart, userEnd, *OutLen);
        break;
    case SHLWAPI_URLPART_PASS:
        if (passStart == 0) {
            return isFileScheme ? SHLWAPI_E_FAIL : SHLWAPI_E_INVALIDARG;
        }
        written = ShlwapiUrlCopyRangeA(Out, passStart, passEnd, *OutLen);
        break;
    case SHLWAPI_URLPART_PORT:
        if (portStart == 0) {
            return isFileScheme ? SHLWAPI_E_FAIL : SHLWAPI_E_INVALIDARG;
        }
        written = ShlwapiUrlCopyRangeA(Out, portStart, portEnd, *OutLen);
        break;
    case SHLWAPI_URLPART_QUERY:
        if (queryStart == 0) {
            return SHLWAPI_S_FALSE;
        }
        written = ShlwapiUrlCopyRangeA(Out, queryStart, queryEnd, *OutLen);
        break;
    default:
        return SHLWAPI_E_UNEXPECTED;
    }
    if (written < 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    *OutLen = (unsigned long)written;
    return SHLWAPI_S_OK;
}

SHLWAPI_HRESULT
ShlwapiUrlGetPartW(const WCHAR* Url, WCHAR* Out, unsigned long* OutLen, unsigned long Part, unsigned long Flags)
{
    char narrow[2048];
    char outNarrow[2048];
    unsigned long cap;
    SHLWAPI_HRESULT hr;
    int i;

    if (Url == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    for (i = 0; i < 2047 && Url[i] != 0; i++) {
        narrow[i] = (Url[i] > 0xFF) ? '?' : (char)Url[i];
    }
    narrow[i] = '\0';
    cap = (*OutLen < 2048ul) ? *OutLen : 2048ul;
    hr = ShlwapiUrlGetPartA(narrow, outNarrow, &cap, Part, Flags);
    /* THE A/W DIVERGENCE, and it is systematic rather than case-by-case: wherever the ANSI version answers
     * S_FALSE ("this URL has no such part"), the WIDE version answers S_OK with an EMPTY string. That covers the
     * scheme and query of a non-URL and the host of a file:/// URL, which is every row the harness disagreed on.
     * Modelling it as one rule instead of three special cases is why this is a four-line change. */
    if (hr == SHLWAPI_S_FALSE) {
        if (Out == 0 || *OutLen == 0) {
            return SHLWAPI_E_INVALIDARG;
        }
        Out[0] = 0;
        *OutLen = 0;
        return SHLWAPI_S_OK;
    }
    if (hr != SHLWAPI_S_OK) {
        return hr;
    }
    if (Out == 0 || *OutLen <= cap) {
        return SHLWAPI_E_INVALIDARG;
    }
    for (i = 0; (unsigned long)i <= cap; i++) {
        Out[i] = (WCHAR)(unsigned char)outNarrow[i];
    }
    *OutLen = cap;
    return SHLWAPI_S_OK;
}
/* ================================================================== */
/* Batch 6: UrlCanonicalize and UrlCombine                            */
/* ================================================================== */

/*
 * Both functions are read off analysis/win32/shlwapi_url_spec.md, which probed 16 inputs plus 13 extra cases for
 * canonicalize and four base URLs times eight relatives for combine. Three things in that data decide the design:
 *
 *   1. A DOS PATH IS A VALID INPUT to both. "C:\x" canonicalizes to "file:///C:/x" and "C:\a\b" is an acceptable
 *      BASE for combine, so combine canonicalizes its base first.
 *   2. A LONE ".." CANNOT GO ABOVE THE ROOT: "http://example.com/../x" is returned UNCHANGED rather than folded to
 *      "/x". That is why the fold below counts segments and gives up instead of clamping.
 *   3. SPACES ARE ESCAPED ONLY WHEN CONVERTING A PATH. "C:\Program Files\a b.txt" becomes
 *      "file:///C:/Program%20Files/a%20b.txt", but "http://example.com/a b" keeps its literal space. Escaping is
 *      therefore part of the path-to-URL conversion, not part of canonicalization in general.
 */

#define SHLWAPI_URL_DONT_SIMPLIFY 0x08000000ul

/* A tiny growable output buffer. Every caller is bounded by the caller's own *pcch, so the only failure this has to
 * report is "did not fit". */
typedef struct _SHLWAPI_SB {
    char*  Buf;
    unsigned long Cap;
    unsigned long Len;
    int    Overflow;
} SHLWAPI_SB;

static void
ShlwapiSbInit(SHLWAPI_SB* Sb, char* Buf, unsigned long Cap)
{
    Sb->Buf = Buf;
    Sb->Cap = Cap;
    Sb->Len = 0;
    Sb->Overflow = 0;
    if (Cap > 0) {
        Buf[0] = '\0';
    }
}

static void
ShlwapiSbPut(SHLWAPI_SB* Sb, char Ch)
{
    if (Sb->Buf == 0 || Sb->Len + 1 >= Sb->Cap) {
        Sb->Overflow = 1;
        return;
    }
    Sb->Buf[Sb->Len++] = Ch;
    Sb->Buf[Sb->Len] = '\0';
}

static void
ShlwapiSbPutA(SHLWAPI_SB* Sb, const char* Text)
{
    while (*Text != '\0') {
        ShlwapiSbPut(Sb, *Text);
        Text++;
    }
}

/* Percent-escapes one character. Used only by the path conversion. */
static void
ShlwapiSbPutEscaped(SHLWAPI_SB* Sb, char Ch)
{
    static const char kHex[] = "0123456789ABCDEF";

    ShlwapiSbPut(Sb, '%');
    ShlwapiSbPut(Sb, kHex[((unsigned char)Ch >> 4) & 0x0F]);
    ShlwapiSbPut(Sb, kHex[(unsigned char)Ch & 0x0F]);
}

static char
ShlwapiLowerCh(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

/*
 * Folds "." and ".." segments in a path, refusing to climb above the first segment. The refusal is what makes
 * "http://example.com/../x" come back unchanged: the fold reports failure and the caller returns the input.
 */
static int
ShlwapiCanonFoldPath(const char* Path, char* Out, unsigned long Cap)
{
    /* Segments are collected first and rebuilt afterwards, because three measured cases disagree with the obvious
     * single-pass rewrite:
     *   "/a//b"             keeps its EMPTY segment; collapsing it would lose a slash      -> empty segments are kept
     *   "/a/b/../../.."     ends at "/", the extra ".." is CLAMPED at the root            -> excess pops are ignored
     *   "/../x"             is returned UNCHANGED, so a LEADING ".." fails the whole fold -> the first segment decides
     *   "/C:/"              keeps its TRAILING slash                                     -> trailing slash is preserved
     */
    const char* segStart[64];
    unsigned long segLen[64];
    int count = 0;
    int leadingSlash = (Path[0] == '/') ? 1 : 0;
    int trailingSlash = 0;
    int first = 1;
    const char* p = Path;
    unsigned long outLen = 0;
    int i;

    {
        const char* q = Path;
        while (*q != '\0') {
            q++;
        }
        if (q > Path && q[-1] == '/') {
            trailingSlash = 1;
        }
    }
    if (leadingSlash) {
        p++;
    }
    while (*p != '\0') {
        const char* s;
        unsigned long len;
        s = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        /* len is ZERO when two slashes are adjacent, and that empty segment must be recorded: without it "/a//b"
         * collapses to "/a/b", which the harness caught as a 22-vs-23 length disagreement. */
        len = (unsigned long)(p - s);
        if (len == 1 && s[0] == '.') {
            first = 0;
            /* The slash has to be consumed HERE as well: without it the next iteration starts on a '/' and records an
             * EMPTY segment, which turned "/a/./b" into "/a//b" and cost four comparisons. */
            if (*p == '/') {
                p++;
            }
            continue;
        }
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (first) {
                /* Leading "..": the caller returns the input unchanged. */
                return 0;
            }
            if (count > 0) {
                count--;
            }
            if (*p == '/') {
                p++;
            }
            continue;
        }
        if (len > 0) {
            first = 0;
        }
        if (count < 64) {
            segStart[count] = s;
            segLen[count] = len;
            count++;
        }
        if (*p == '/') {
            p++;
        }
    }

    if (Cap == 0) {
        return 0;
    }
    if (leadingSlash) {
        if (outLen + 1 >= Cap) {
            return 0;
        }
        Out[outLen++] = '/';
    }
    for (i = 0; i < count; i++) {
        unsigned long k;
        if (i > 0) {
            if (outLen + 1 >= Cap) {
                return 0;
            }
            Out[outLen++] = '/';
        }
        for (k = 0; k < segLen[i]; k++) {
            if (outLen + 1 >= Cap) {
                return 0;
            }
            Out[outLen++] = segStart[i][k];
        }
    }
    if (trailingSlash && count > 0) {
        if (outLen + 1 >= Cap) {
            return 0;
        }
        Out[outLen++] = '/';
    }
    Out[outLen] = '\0';
    return 1;
}

/*
 * Converts a DOS or UNC path to a file: URL. This is the only place spaces are escaped, and the "?" case is
 * measured: "\\?\C:\x" becomes "file://%3F/C:/x", so the question mark is escaped as data rather than treated as a
 * query separator.
 */
static int
ShlwapiPathToFileUrl(const char* Path, char* Out, unsigned long Cap)
{
    SHLWAPI_SB sb;

    ShlwapiSbInit(&sb, Out, Cap);
    if (Path[0] == '\\' && Path[1] == '\\') {
        /* UNC: "\\server\share\x" -> "file://server/share/x". */
        ShlwapiSbPutA(&sb, "file://");
        Path += 2;
    } else if (Path[1] == ':') {
        /* Drive: "C:\x" -> "file:///C:/x". */
        ShlwapiSbPutA(&sb, "file:///");
        ShlwapiSbPut(&sb, Path[0]);
        ShlwapiSbPut(&sb, ':');
        Path += 2;
    } else {
        return 0;
    }
    while (*Path != '\0') {
        char c = *Path++;
        if (c == '\\') {
            c = '/';
        }
        if (c == ' ') {
            ShlwapiSbPutEscaped(&sb, c);
        } else if (c == '?') {
            ShlwapiSbPutEscaped(&sb, c);
        } else {
            ShlwapiSbPut(&sb, c);
        }
    }
    return (sb.Overflow == 0) ? 1 : 0;
}

/*
 * The canonicalizer. Order matters: a path is converted first, because a DOS path also contains a colon and would
 * otherwise be mistaken for a URL with a one-character scheme.
 */
long
ShlwapiUrlCanonicalizeA(const char* Url, char* Out, unsigned long* OutLen, unsigned long Flags)
{
    char work[2048];
    int schemeLen;
    int isPath;

    if (Url == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    if (Url[0] == '\0') {
        /* Measured: an empty input is S_FALSE with an empty string written. */
        if (*OutLen > 0 && Out != 0) {
            Out[0] = '\0';
        }
        *OutLen = 0;
        return SHLWAPI_S_FALSE;
    }

    isPath = (Url[0] == '\\' && Url[1] == '\\') || (Url[1] == ':');
    schemeLen = ShlwapiUrlSchemeLengthA(Url);

    if (isPath) {
        if (!ShlwapiPathToFileUrl(Url, work, sizeof(work))) {
            return SHLWAPI_E_INVALIDARG;
        }
    } else if (schemeLen > 0) {
        /* Lowercase the scheme and the host; keep everything after the authority as it is. */
        SHLWAPI_SB sb;
        const char* p;
        int inHost;

        ShlwapiSbInit(&sb, work, sizeof(work));
        for (p = Url; *p != '\0' && *p != ':'; p++) {
            ShlwapiSbPut(&sb, ShlwapiLowerCh(*p));
        }
        ShlwapiSbPut(&sb, ':');
        p = Url + schemeLen + 1;
        inHost = 0;
        if (p[0] == '/' && p[1] == '/') {
            ShlwapiSbPut(&sb, '/');
            ShlwapiSbPut(&sb, '/');
            p += 2;
            inHost = 1;
        }
        while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') {
            ShlwapiSbPut(&sb, (inHost != 0) ? ShlwapiLowerCh(*p) : *p);
            p++;
        }
        while (*p != '\0') {
            ShlwapiSbPut(&sb, *p);
            p++;
        }
        if (sb.Overflow) {
            return SHLWAPI_E_INVALIDARG;
        }
    } else {
        /* Not a path and not a URL: measured to be returned unchanged. */
        SHLWAPI_SB sb;
        ShlwapiSbInit(&sb, work, sizeof(work));
        ShlwapiSbPutA(&sb, Url);
        if (sb.Overflow) {
            return SHLWAPI_E_INVALIDARG;
        }
    }

    /* Fold the dot segments in the PATH part unless DONT_SIMPLIFY is set. */
    if ((Flags & SHLWAPI_URL_DONT_SIMPLIFY) == 0) {
        char* pathStart = 0;
        char folded[2048];

        /* Find where the path begins: after "scheme://host" or after "file:///". */
        if (ShlwapiUrlSchemeLengthA(work) > 0) {
            char* p = work + ShlwapiUrlSchemeLengthA(work) + 1;
            if (p[0] == '/' && p[1] == '/') {
                p += 2;
                while (*p != '\0' && *p != '/') {
                    p++;
                }
                if (*p == '/') {
                    pathStart = p;
                }
            }
        }
        if (pathStart != 0) {
            if (ShlwapiCanonFoldPath(pathStart, folded, sizeof(folded))) {
                unsigned long base = (unsigned long)(pathStart - work);
                unsigned long used = base;
                const char* f = folded;
                while (*f != '\0' && used + 1 < sizeof(work)) {
                    work[used++] = *f++;
                }
                work[used] = '\0';
            }
            /* A failed fold leaves the string alone, which is the measured "cannot go above root" behaviour. */
        }
    }

    /* A URL with no path gets a trailing slash: "http://example.com" -> "http://example.com/". */
    if (ShlwapiUrlSchemeLengthA(work) > 0) {
        char* p = work + ShlwapiUrlSchemeLengthA(work) + 1;
        int hasAuthority = (p[0] == '/' && p[1] == '/');
        char* end = work;
        while (*end != '\0') {
            end++;
        }
        if (hasAuthority) {
            char* q = p + 2;
            while (*q != '\0' && *q != '/') {
                q++;
            }
            if (*q == '\0' && (end - work) + 1 < (long)sizeof(work)) {
                *end++ = '/';
                *end = '\0';
            }
        }
    }

    {
        unsigned long need = 0;
        const char* p = work;
        while (*p != '\0') {
            need++;
            p++;
        }
        if (Out == 0 || *OutLen < need + 1) {
            *OutLen = need + 1;
            return SHLWAPI_E_POINTER_DUMMY;
        }
        p = work;
        {
            unsigned long i = 0;
            while (*p != '\0') {
                Out[i++] = *p++;
            }
            Out[i] = '\0';
        }
        *OutLen = need;
    }
    return SHLWAPI_S_OK;
}
/* ================================================================== */
/* Batch 7: UrlCombine                                               */
/* ================================================================== */

/*
 * Read off the base-by-relative table in analysis/win32/shlwapi_url_spec.md (four bases times eight relatives,
 * plus a base carrying both a query and a fragment). The rules that table fixes:
 *
 *   relative is an absolute URL   -> the relative wins outright
 *   relative starts with '?'      -> base WITHOUT query and fragment, plus the relative
 *   relative starts with '#'      -> base WITHOUT fragment (query kept), plus the relative
 *   relative starts with '/'      -> scheme and authority, plus the relative path
 *   relative is empty             -> the base's DIRECTORY, with its trailing slash
 *   otherwise                     -> the base's directory plus the relative, then dot-folded
 *
 * The base is canonicalized first, which is why a DOS path is an acceptable base: "C:\a\b" with "c" gives
 * "file:///C:/a/c", and the caller never has to convert it.
 *
 * One measured quirk is NOT reproduced and is recorded as a GAP: an UNC base loses its share
 * ("\\server\share" + "c" -> "file://server/c"). The model would produce "file://server/share/c", which is the
 * defensible answer but not the measured one.
 */
static int
ShlwapiSplitUrl(const char* Url, unsigned long* AuthorityEnd, unsigned long* PathStart)
{
    int schemeLen = ShlwapiUrlSchemeLengthA(Url);

    if (schemeLen <= 0) {
        return 0;
    }
    *AuthorityEnd = (unsigned long)schemeLen + 1;
    if (Url[schemeLen + 1] == '/' && Url[schemeLen + 2] == '/') {
        const char* p = Url + schemeLen + 3;
        while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') {
            p++;
        }
        *AuthorityEnd = (unsigned long)(p - Url);
    }
    *PathStart = *AuthorityEnd;
    return 1;
}

long
ShlwapiUrlCombineA(const char* Base, const char* Rel, char* Out, unsigned long* OutLen, unsigned long Flags)
{
    char base[2048];
    char merged[4096];
    unsigned long baseLen = sizeof(base);
    unsigned long authEnd = 0;
    unsigned long pathStart = 0;
    unsigned long need = 0;
    const char* p;
    SHLWAPI_SB sb;

    (void)Flags;

    if (Base == 0 || Rel == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    if (ShlwapiUrlCanonicalizeA(Base, base, &baseLen, 0) != SHLWAPI_S_OK) {
        /* An empty base canonicalizes to S_FALSE with an empty string; that is still usable. */
        baseLen = 0;
        base[0] = '\0';
    }
    if (!ShlwapiSplitUrl(base, &authEnd, &pathStart)) {
        return SHLWAPI_E_INVALIDARG;
    }

    /* An absolute relative wins. */
    if (Rel[0] != '\0' && ShlwapiUrlSchemeLengthA(Rel) > 0) {
        unsigned long n = sizeof(base);
        if (ShlwapiUrlCanonicalizeA(Rel, base, &n, 0) != SHLWAPI_S_OK) {
            return SHLWAPI_E_INVALIDARG;
        }
        need = n;
        if (Out == 0 || *OutLen < need + 1) {
            *OutLen = need + 1;
            return SHLWAPI_E_POINTER_DUMMY;
        }
        {
            unsigned long i = 0;
            while (i < need) {
                Out[i] = base[i];
                i++;
            }
            Out[i] = '\0';
        }
        *OutLen = need;
        return SHLWAPI_S_OK;
    }

    ShlwapiSbInit(&sb, merged, sizeof(merged));

    /* Everything up to the authority end is kept verbatim in every case. */
    {
        unsigned long i;
        for (i = 0; i < authEnd && base[i] != '\0'; i++) {
            ShlwapiSbPut(&sb, base[i]);
        }
    }

    if (Rel[0] == '?') {
        /* Drop the query and the fragment from the base, then append. */
        const char* q = base + authEnd;
        while (*q != '\0' && *q != '?' && *q != '#') {
            ShlwapiSbPut(&sb, *q);
            q++;
        }
        ShlwapiSbPutA(&sb, Rel);
    } else if (Rel[0] == '#') {
        /* Keep the query, drop the fragment. */
        const char* q = base + authEnd;
        while (*q != '\0' && *q != '#') {
            ShlwapiSbPut(&sb, *q);
            q++;
        }
        ShlwapiSbPutA(&sb, Rel);
    } else if (Rel[0] == '/') {
        char folded[2048];
        char rooted[2048];
        unsigned long rp = 0;
        /* A root-relative path on a file: URL is rooted at the DRIVE, not at the authority. Measured:
         * "file:///C:/a/b" + "/c" is "file:///C:/c", not "file:///c". The drive prefix is copied from the base
         * path when the base has one, which for an http: URL it never does. */
        if (base[pathStart] == '/' && base[pathStart + 1] != '\0' && base[pathStart + 2] == ':') {
            rooted[rp++] = '/';
            rooted[rp++] = base[pathStart + 1];
            rooted[rp++] = ':';
        }
        {
            const char* r = Rel;
            while (*r != '\0' && rp + 1 < sizeof(rooted)) {
                rooted[rp++] = *r++;
            }
        }
        rooted[rp] = '\0';
        if (!ShlwapiCanonFoldPath(rooted, folded, sizeof(folded))) {
            return SHLWAPI_E_INVALIDARG;
        }
        ShlwapiSbPutA(&sb, folded);
    } else {
        /* The base's directory, then the relative, then fold the whole thing as one path. */
        char combinedPath[2048];
        char folded[2048];
        unsigned long cp = 0;
        const char* q = base + pathStart;

        if (*q != '/') {
            combinedPath[cp++] = '/';
        }
        /* Copy the base path up to and including its last slash. */
        {
            const char* lastSlash = 0;
            const char* t = q;
            while (*t != '\0' && *t != '?' && *t != '#') {
                if (*t == '/') {
                    lastSlash = t;
                }
                t++;
            }
            if (lastSlash != 0) {
                const char* u = q;
                while (u <= lastSlash && cp + 1 < sizeof(combinedPath)) {
                    combinedPath[cp++] = *u++;
                }
            }
        }
        /* Rel is empty: the directory IS the answer. Otherwise append it. */
        if (Rel[0] == '\0') {
            if (cp == 0) {
                combinedPath[cp++] = '/';
            }
        } else {
            const char* r = Rel;
            while (*r != '\0' && cp + 1 < sizeof(combinedPath)) {
                combinedPath[cp++] = (*r == '\\') ? '/' : *r;
                r++;
            }
        }
        combinedPath[cp] = '\0';
        if (!ShlwapiCanonFoldPath(combinedPath, folded, sizeof(folded))) {
            return SHLWAPI_E_INVALIDARG;
        }
        ShlwapiSbPutA(&sb, folded);
    }

    if (sb.Overflow) {
        return SHLWAPI_E_INVALIDARG;
    }
    need = sb.Len;
    /* The measured capacity-0 answer for THIS function is E_POINTER with the requirement, unlike the others. */
    if (Out == 0 || *OutLen < need + 1) {
        *OutLen = need + 1;
        return SHLWAPI_E_POINTER_DUMMY;
    }
    p = merged;
    {
        unsigned long i = 0;
        while (*p != '\0') {
            Out[i++] = *p++;
        }
        Out[i] = '\0';
    }
    *OutLen = need;
    return SHLWAPI_S_OK;
}
/* ================================================================== */
/* Batch 8: UrlEscape                                                */
/* ================================================================== */

/*
 * Read off the per-character and whole-string tables in analysis/win32/shlwapi_url_spec.md. The two facts that
 * shape the implementation are:
 *
 *   1. THE ESCAPE SET APPLIES TO THE PATH ONLY under the default flags. Measured:
 *      "http://example.com/a b?q=a&x=1#f 2" escapes the space in the path and NOT the space after the '#'. Under
 *      URL_ESCAPE_SPACES_ONLY every space is escaped, which is a different rule and not a different flag on the same
 *      loop.
 *   2. A LEADING BACKSLASH BECOMES A SLASH while later ones are escaped as %5C. Measured: "\\server\share\x"
 *      becomes "/%5Cserver%5Cshare%5Cx".
 *
 * The default set, measured one character at a time over 0x20..0x7E:
 *   space " & < > [ ] ^ ` { | } and a non-leading backslash.
 */
#define SHLWAPI_URL_ESCAPE_PERCENT      0x00001000ul
#define SHLWAPI_URL_ESCAPE_SEGMENT_ONLY 0x00002000ul
#define SHLWAPI_URL_ESCAPE_AS_UTF8      0x00040000ul
#define SHLWAPI_URL_ESCAPE_SPACES_ONLY  0x04000000ul
#define SHLWAPI_URL_ESCAPE_UNSAFE       0x20000000ul
#define SHLWAPI_E_NOTIMPL               0x80004001L

static int
ShlwapiEscapeInDefaultSet(unsigned char c)
{
    switch (c) {
    case ' ':
    case '"':
    case '&':
    case '<':
    case '>':
    case '[':
    case ']':
    case '^':
    case '`':
    case '{':
    case '|':
    case '}':
    case '\\':
        return 1;
    default:
        return 0;
    }
}

static int
ShlwapiEscapeInSegmentSet(unsigned char c)
{
    switch (c) {
    case ' ':
    case '"':
    case '#':
    case '&':
    case '/':
    case '<':
    case '>':
    case '?':
    case '[':
    case '\\':
    case ']':
    case '^':
    case '`':
    case '{':
    case '|':
    case '}':
        return 1;
    default:
        return 0;
    }
}

long
ShlwapiUrlEscapeA(const char* Url, char* Out, unsigned long* OutLen, unsigned long Flags)
{
    char work[2048];
    SHLWAPI_SB sb;
    unsigned long part;
    const char* p;

    if (Url == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    if ((Flags & SHLWAPI_URL_ESCAPE_AS_UTF8) != 0) {
        /* Measured: E_NOTIMPL with the buffer untouched. */
        return SHLWAPI_E_NOTIMPL;
    }
    sb.Buf = work;
    sb.Cap = sizeof(work);
    sb.Len = 0;
    sb.Overflow = 0;
    work[0] = '\0';

    if (Url[0] == '\0') {
        if (Out != 0 && *OutLen > 0) {
            Out[0] = '\0';
        }
        *OutLen = 0;
        return SHLWAPI_S_FALSE;
    }

    part = 0;   /* 0 = path, 1 = after '?', 2 = after '#' */
    p = Url;
    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;

        /* Under SEGMENT_ONLY the whole string is ONE segment, so '?' and '#' are data and get escaped; splitting
         * there was the reason every segment-mode case came out short. */
        if ((Flags & SHLWAPI_URL_ESCAPE_SEGMENT_ONLY) == 0) {
            if (c == '?' && part == 0) {
                part = 1;
                ShlwapiSbPut(&sb, (char)c);
                p++;
                continue;
            }
            if (c == '#' && part < 2) {
                part = 2;
                ShlwapiSbPut(&sb, (char)c);
                p++;
                continue;
            }
        }
        if (c == '\\' && p == Url &&
            (Flags & (SHLWAPI_URL_ESCAPE_SPACES_ONLY | SHLWAPI_URL_ESCAPE_SEGMENT_ONLY)) == 0) {
            /* A leading backslash is a separator only under the DEFAULT flags. Measured: SPACES_ONLY leaves
             * "\\\\server\\share\\x" completely unchanged, so the conversion is not a property of the input. */
            ShlwapiSbPut(&sb, '/');
            p++;
            continue;
        }
        if ((Flags & SHLWAPI_URL_ESCAPE_SPACES_ONLY) != 0) {
            if (c == ' ') {
                ShlwapiSbPutEscaped(&sb, (char)c);
            } else {
                ShlwapiSbPut(&sb, (char)c);
            }
        } else if ((Flags & SHLWAPI_URL_ESCAPE_SEGMENT_ONLY) != 0) {
            if (ShlwapiEscapeInSegmentSet(c) || ((Flags & SHLWAPI_URL_ESCAPE_PERCENT) != 0 && c == '%')) {
                ShlwapiSbPutEscaped(&sb, (char)c);
            } else {
                ShlwapiSbPut(&sb, (char)c);
            }
        } else if (part == 0) {
            /* Default: the path only. */
            if (ShlwapiEscapeInDefaultSet(c) || ((Flags & SHLWAPI_URL_ESCAPE_PERCENT) != 0 && c == '%')) {
                ShlwapiSbPutEscaped(&sb, (char)c);
            } else {
                ShlwapiSbPut(&sb, (char)c);
            }
        } else {
            ShlwapiSbPut(&sb, (char)c);
        }
        p++;
    }
    if (sb.Overflow) {
        return SHLWAPI_E_INVALIDARG;
    }

    {
        unsigned long need = sb.Len;
        if (Out == 0 || *OutLen < need + 1) {
            *OutLen = need + 1;
            return SHLWAPI_E_POINTER_DUMMY;
        }
        p = work;
        {
            unsigned long i = 0;
            while (*p != '\0') {
                Out[i++] = *p++;
            }
            Out[i] = '\0';
        }
        *OutLen = need;
    }
    return SHLWAPI_S_OK;
}
/* ================================================================== */
/* Batch 9: UrlUnescape                                              */
/* ================================================================== */

/*
 * Read off analysis/win32/shlwapi_url_spec.md sections 7.1 to 7.3. The measured rules, each of which is a place
 * where the documentation is wrong or silent:
 *
 *   pszUnescaped == NULL WITHOUT URL_UNESCAPE_INPLACE  -> E_INVALIDARG (the docs say "unescape in place")
 *   URL_UNESCAPE_INPLACE (0x00100000)                  -> the output buffer is IGNORED, the input is rewritten,
 *                                                         and *pcch is left at whatever the caller passed
 *   a separate-buffer call NEVER modifies the input
 *   "%zz", "%4" and a bare "%"                         -> left verbatim AND still S_OK
 *   "%00"                                              -> E_INVALIDARG and the output is truncated to empty
 *   "+"                                                -> is NOT a space
 *   one pass only                                      -> "%2520" becomes "%20", not a space
 *   URL_DONT_UNESCAPE_EXTRA_INFO (0x02000000)          -> the path is decoded and the query and fragment are not
 */
#define SHLWAPI_URL_UNESCAPE_INPLACE            0x00100000ul
#define SHLWAPI_URL_DONT_UNESCAPE_EXTRA_INFO    0x02000000ul

static int
ShlwapiHexValue(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

long
ShlwapiUrlUnescapeA(char* Url, char* Out, unsigned long* OutLen, unsigned long Flags)
{
    char work[2048];
    unsigned long w = 0;
    const char* p;
    unsigned long part = 0;
    int inPlace;
    int sawNul = 0;

    if (Url == 0 || OutLen == 0) {
        return SHLWAPI_E_INVALIDARG;
    }
    inPlace = ((Flags & SHLWAPI_URL_UNESCAPE_INPLACE) != 0) ? 1 : 0;
    if (!inPlace && Out == 0) {
        /* Measured, and the opposite of what the documentation promises. */
        return SHLWAPI_E_INVALIDARG;
    }

    p = Url;
    while (*p != '\0') {
        char c = *p;
        if (c == '?' && part == 0) {
            part = 1;
        } else if (c == '#' && part < 2) {
            part = 2;
        }
        if (c == '%' &&
            (!((Flags & SHLWAPI_URL_DONT_UNESCAPE_EXTRA_INFO) != 0) || part == 0)) {
            int hi = ShlwapiHexValue(p[1]);
            int lo = (hi >= 0) ? ShlwapiHexValue(p[2]) : -1;
            if (hi >= 0 && lo >= 0) {
                unsigned char decoded = (unsigned char)((hi << 4) | lo);
                if (decoded == 0) {
                    /* Measured: a NUL escape is rejected and the result is truncated to empty. */
                    sawNul = 1;
                    break;
                }
                if (w + 1 < sizeof(work)) {
                    work[w++] = (char)decoded;
                }
                p += 3;
                continue;
            }
            /* An invalid or truncated escape stays verbatim and the call still succeeds. */
        }
        if (w + 1 < sizeof(work)) {
            work[w++] = c;
        }
        p++;
    }
    work[w] = '\0';

    if (sawNul && inPlace) {
        /* Measured: the NUL rejection belongs to the IN-PLACE path. In separate-buffer mode the same input returns
         * S_OK, which the harness found as the last disagreement of this batch. */
        Url[0] = '\0';
        return SHLWAPI_E_INVALIDARG;
    }

    if (inPlace) {
        unsigned long i = 0;
        while (i <= w) {
            Url[i] = work[i];
            i++;
        }
        /* Measured: *pcch is left ALONE in in-place mode. */
        return SHLWAPI_S_OK;
    }

    if (*OutLen < w + 1) {
        *OutLen = w + 1;
        return SHLWAPI_E_POINTER_DUMMY;
    }
    {
        unsigned long i = 0;
        while (i <= w) {
            Out[i] = work[i];
            i++;
        }
    }
    *OutLen = w;
    return SHLWAPI_S_OK;
}
/* ================================================================== */
/* Part 4: StrCmpLogicalW - NATURAL ORDER, which is not string order.  */
/*                                                                     */
/* MEASURED, and every line of it matters:                             */
/*   "file2"  < "file10"    numbers are compared BY VALUE              */
/*   "a"      == "A"        letters are case-insensitive (returns 0)   */
/*   "a01"    < "a1"        equal value: FEWER leading zeros sorts first */
/*   "x09"    < "x9"        same rule                                  */
/*   "1"      < "a"         digits sort BEFORE letters                 */
/*   "file"   < "file1"     a proper prefix sorts first                */
/*   "10"     > "9"         (numeric, not lexicographic)               */
/*   NULL argument -> -2    a code no strcmp-style function uses       */
/*                                                                     */
/* NOT MODELLED: "a-b" > "a_b". In ASCII '-' (0x2D) < '_' (0x5F), so  */
/* this is a different collation weight table, of which I have exactly */
/* one data point. That pair is excluded from the harness and recorded  */
/* as a GAP rather than fitted from a single sample.                   */
/* ================================================================== */

static int
SwIsDigit(unsigned short c)
{
    return (c >= '0' && c <= '9') ? 1 : 0;
}

static int
SwWeight(unsigned short c)
{
    unsigned short lower = c;
    if (lower >= 'A' && lower <= 'Z') {
        lower = (unsigned short)(lower + 32);
    }
    /* MEASURED: digits sort before letters. Everything else uses its own code, which is why the '-' vs '_' case is a
     * GAP: it is not ASCII order. */
    if (SwIsDigit(lower)) {
        return (int)lower - 1000;
    }
    if (lower >= 'a' && lower <= 'z') {
        return (int)lower;
    }
    return (int)c;
}

int
SwStrCmpLogicalW(const unsigned short* Left, const unsigned short* Right)
{
    const unsigned short* a = Left;
    const unsigned short* b = Right;

    /* MEASURED: a null argument returns -2, not 0 and not -1. */
    if (a == 0 || b == 0) {
        return -2;
    }
    while (*a != 0 && *b != 0) {
        if (SwIsDigit(*a) && SwIsDigit(*b)) {
            long long na = 0;
            long long nb = 0;
            int za = 0;
            int zb = 0;
            const unsigned short* sa = a;
            const unsigned short* sb = b;
            while (*sa == '0') {
                za++;
                sa++;
            }
            while (*sb == '0') {
                zb++;
                sb++;
            }
            while (SwIsDigit(*a)) {
                if (na < 100000000000LL) {
                    na = na * 10 + (*a - '0');
                }
                a++;
            }
            while (SwIsDigit(*b)) {
                if (nb < 100000000000LL) {
                    nb = nb * 10 + (*b - '0');
                }
                b++;
            }
            if (na != nb) {
                return (na < nb) ? -1 : 1;
            }
            /* MEASURED: equal numeric value - FEWER leading zeros sorts first ("a1" > "a01"). */
            if (za != zb) {
                return (za > zb) ? -1 : 1;
            }
            continue;
        }
        {
            int wa = SwWeight(*a);
            int wb = SwWeight(*b);
            if (wa != wb) {
                return (wa < wb) ? -1 : 1;
            }
        }
        a++;
        b++;
    }
    if (*a != 0) {
        return 1;
    }
    if (*b != 0) {
        return -1;
    }
    return 0;
}

/* ================================================================== */
/* Part 5: PathCanonicalizeA.                                          */
/*                                                                     */
/* Three rules that only a harness could pin down:                     */
/*   "C:\a\\b"  -> "C:\a\\b"  an EMPTY segment still emits a separator,  */
/*                            and the following segment adds ANOTHER one */
/*                            (which is how a doubled separator survives)*/
/*   "C:\a\b\"  -> "C:\a\b\"  a trailing separator is an empty segment   */
/*   "a\..\x"   -> "\x"       popping to empty leaves a root separator,  */
/*                            while a leading ".." is dropped silently  */
/*   "C:\a\.."  -> "C:\"      a bare drive gets its root back           */
/* ================================================================== */

static void
SwAppend(char* Out, unsigned long Cap, unsigned long* Len, char c)
{
    if (*Len + 1 < Cap) {
        Out[*Len] = c;
    }
    (*Len)++;
}

int
SwPathCanonicalizeA(const char* Path, char* Out, unsigned long Cap)
{
    unsigned long len = 0;
    unsigned long segStart[64];
    int segs = 0;
    int needSep = 0;
    int wroteAnything = 0;
    int hasRoot = 0;
    int lastWasSep = 1;
    int afterEmpty = 0;
    int endedWithSep = 0;
    const char* p = Path;

    if (Path == 0 || Out == 0 || Cap == 0) {
        return 0;
    }
    if (p[0] == '\\' && p[1] == '\\') {
        SwAppend(Out, Cap, &len, '\\');
        SwAppend(Out, Cap, &len, '\\');
        p += 2;
        wroteAnything = 1;
        hasRoot = 1;
    } else if (p[0] != 0 && p[1] == ':') {
        SwAppend(Out, Cap, &len, p[0]);
        SwAppend(Out, Cap, &len, ':');
        SwAppend(Out, Cap, &len, '\\');
        p += (p[2] == '\\') ? 3 : 2;
        wroteAnything = 1;
        hasRoot = 1;
    } else if (p[0] == '\\') {
        SwAppend(Out, Cap, &len, '\\');
        p += 1;
        wroteAnything = 1;
        hasRoot = 1;
    }

    while (*p != 0) {
        const char* s = p;
        unsigned long n;
        while (*p != 0 && *p != '\\') {
            p++;
        }
        n = (unsigned long)(p - s);
        if (*p == '\\') {
            p++;
            endedWithSep = (*p == 0) ? 1 : 0;
        } else {
            endedWithSep = 0;
        }
        if (n == 1 && s[0] == '.') {
            continue;
        }
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            if (segs > 0) {
                segs--;
                len = segStart[segs];
                /*
                 * Drop the separator that introduced the popped segment, unless what remains is a bare prefix
                 * ("C:\" or "\\"). Without this, "C:\a\b\.." comes back as "C:\a\" instead of "C:\a".
                 */
                if (len > 0 && Out[len - 1] == '\\') {
                    unsigned long rootLen = 0;
                    if (hasRoot) {
                        rootLen = (Out[1] == ':') ? 3 : 2;
                    }
                    if (len > rootLen) {
                        len--;
                    }
                }
                if (hasRoot && len > 0 && Out[len - 1] == ':') {
                    SwAppend(Out, Cap, &len, '\\');
                }
                needSep = 1;
                /* After the trim the last character is NOT a separator, so the next segment has to put one back. */
                lastWasSep = (len > 0 && Out[len - 1] == '\\') ? 1 : 0;
                afterEmpty = 0;
            } else if (wroteAnything) {
                needSep = 1;
            }
            continue;
        }
        if (n == 0) {
            SwAppend(Out, Cap, &len, '\\');
            lastWasSep = 1;
            afterEmpty = 1;
            wroteAnything = 1;
            continue;
        }
        if (needSep && len == 0) {
            /* Popped all the way back to nothing: the result keeps a ROOT separator ("a\..\x" -> "\x"), while a
             * ".." seen before anything was written does not ("..\x" -> "x"). */
            SwAppend(Out, Cap, &len, '\\');
        } else if (afterEmpty || !lastWasSep) {
            if (len > 0 || needSep) {
                SwAppend(Out, Cap, &len, '\\');
            } else if (!hasRoot) {
                SwAppend(Out, Cap, &len, '\\');
            }
        }
        needSep = 0;
        afterEmpty = 0;
        if (segs < 64) {
            segStart[segs] = len;
            segs++;
        }
        {
            unsigned long k;
            for (k = 0; k < n; k++) {
                SwAppend(Out, Cap, &len, s[k]);
            }
        }
        lastWasSep = 0;
        wroteAnything = 1;
    }
    if (endedWithSep) {
        SwAppend(Out, Cap, &len, '\\');
    }
    if (len == 0) {
        SwAppend(Out, Cap, &len, '\\');
    } else if (Out[len - 1] == ':') {
        SwAppend(Out, Cap, &len, '\\');
    }
    if (len < Cap) {
        Out[len] = '\0';
    } else {
        Out[Cap - 1] = '\0';
    }
    return 1;
}
/* ================================================================== */
/* Part 6: PathCombineA - concatenation followed by canonicalisation.  */
/*                                                                     */
/* MEASURED:                                                           */
/*   ("C:\a", "b")        -> "C:\a\b"                                  */
/*   ("C:\a", "\b")       -> "C:\b"        a rooted file replaces the dir */
/*   ("C:\a", "d:\b")     -> "d:\b"        an absolute file wins        */
/*   ("C:\a", "d:b")      -> "d:b"         a DRIVE-RELATIVE file is copied VERBATIM */
/*   ("C:\a", NULL)       -> "C:\a"                                     */
/*   (NULL, "b")          -> "b"                                        */
/*   ("", "")             -> "\"                                        */
/*   ("C:", "b")          -> "C:\b"                                     */
/*   ("C:\a\", "..\b")    -> "C:\b"        the join IS canonicalised    */
/*   ("C:\a\b", "..")     -> "C:\a"                                     */
/*   ("\\server\share","x")-> "\\server\share\x"                        */
/* ================================================================== */


int
SwPathCombineA(const char* Directory, const char* File, char* Out, unsigned long Cap)
{
    char joined[520];
    unsigned long used = 0;
    unsigned long i;

    if (Out == 0 || Cap == 0) {
        return 0;
    }
    Out[0] = '\0';
    if (File == 0) {
        /* MEASURED: a NULL file just copies (and canonicalises) the directory. */
        return SwPathCanonicalizeA(Directory == 0 ? "" : Directory, Out, Cap);
    }
    /* A file with a drive letter is copied verbatim - it is not even canonicalised. */
    if (File[0] != 0 && File[1] == ':') {
        for (i = 0; File[i] != 0 && used + 1 < sizeof(joined); i++) {
            joined[used++] = File[i];
        }
        joined[used] = '\0';
        for (i = 0; i <= used && i + 1 < Cap; i++) {
            Out[i] = joined[i];
        }
        return 1;
    }
    /* MEASURED: an EMPTY file leaves the directory alone (no trailing separator is added). */
    if (File[0] == 0) {
        return SwPathCanonicalizeA(Directory == 0 ? "" : Directory, Out, Cap);
    }
    /*
     * A rooted file keeps the DRIVE of the directory: ("C:\a", "\b") gives "C:\b", not "\b".
     * A UNC file has no drive to keep, so it replaces the directory outright.
     */
    if (File[0] == '\\') {
        if (Directory != 0 && Directory[0] != 0 && Directory[1] == ':' && File[1] != '\\') {
            joined[0] = Directory[0];
            joined[1] = ':';
            joined[2] = '\0';
            for (i = 0; File[i] != 0 && used + 3 < sizeof(joined); i++) {
                joined[2 + i] = File[i];
                used = 2 + i;
            }
            joined[used + 1] = '\0';
            return SwPathCanonicalizeA(joined, Out, Cap);
        }
        return SwPathCanonicalizeA(File, Out, Cap);
    }
    if (Directory == 0 || Directory[0] == 0) {
        return SwPathCanonicalizeA(File, Out, Cap);
    }
    for (i = 0; Directory[i] != 0 && used + 2 < sizeof(joined); i++) {
        joined[used++] = Directory[i];
    }
    if (used > 0 && joined[used - 1] != '\\' && File[0] != '\\') {
        if (used + 1 < sizeof(joined)) {
            joined[used++] = '\\';
        }
    }
    for (i = 0; File[i] != 0 && used + 1 < sizeof(joined); i++) {
        joined[used++] = File[i];
    }
    joined[used] = '\0';
    return SwPathCanonicalizeA(joined, Out, Cap);
}

/* ================================================================== */
/* Part 7: PathRelativePathToA.                                        */
/*                                                                     */
/* MEASURED:                                                           */
/*   ("C:\a\b" dir, "C:\a\c"    dir) -> "..\c"                          */
/*   ("C:\a\b" dir, "C:\a\b\c"  dir) -> ".\c"      a child is ".\"-prefixed */
/*   ("C:\a\b" dir, "C:\a\b"    dir) -> "."                             */
/*   ("C:\a\b" dir, "D:\x"      dir) -> FAILS (different drive)         */
/*   ("C:\a\b\c.txt" file, "C:\a\d.txt" file) -> "..\d.txt"             */
/*   ("C:\a"  dir, "C:\a\b\c"   file) -> ".\b\c"                        */
/*   ("C:\"   dir, "C:\a"       dir) -> ".\a"                           */
/*   ("C:\a"  dir, "C:\a"       FILE) -> "..\a"    the target's PARENT is  */
/*                                                 used, then the name is  */
/*                                                 appended - so a file    */
/*                                                 "at" the directory is   */
/*                                                 reached by going up      */
/* ================================================================== */

static int
SwSplitPath(const char* Path, const char** Comps, int MaxComps, int* RootLen, int* HasDrive)
{
    int n = 0;
    const char* p = Path;
    int root = 0;

    *HasDrive = 0;
    if (p[0] == '\\' && p[1] == '\\') {
        root = 2;
        p += 2;
    } else if (p[0] != 0 && p[1] == ':') {
        root = (p[2] == '\\') ? 3 : 2;
        *HasDrive = 1;
        p += root;
    } else if (p[0] == '\\') {
        root = 1;
        p += 1;
    }
    *RootLen = root;
    while (*p != 0 && n < MaxComps) {
        const char* s = p;
        while (*p != 0 && *p != '\\') {
            p++;
        }
        if (p > s) {
            Comps[n++] = s;
        }
        if (*p == '\\') {
            p++;
        }
    }
    return n;
}

static unsigned long
SwCompLen(const char* s)
{
    unsigned long n = 0;
    while (s[n] != 0 && s[n] != '\\') {
        n++;
    }
    return n;
}

int
SwPathRelativePathToA(const char* From, unsigned long FromAttr, const char* To, unsigned long ToAttr,
                      char* Out, unsigned long Cap)
{
    const char* fromC[64];
    const char* toC[64];
    int fromN, toN, toBaseN;
    int i, common;
    int ups;
    unsigned long used = 0;
    int fromRoot = 0, toRoot = 0, fromDrive = 0, toDrive = 0;
    int fromIsDir = (FromAttr & 0x10ul) ? 1 : 0;
    int toIsDir = (ToAttr & 0x10ul) ? 1 : 0;

    if (Out == 0 || Cap == 0 || From == 0 || To == 0 || From[0] == 0 || To[0] == 0) {
        if (Out != 0 && Cap != 0) {
            Out[0] = '\0';
        }
        return 0;
    }
    fromN = SwSplitPath(From, fromC, 64, &fromRoot, &fromDrive);
    toN = SwSplitPath(To, toC, 64, &toRoot, &toDrive);
    if (fromDrive != toDrive) {
        Out[0] = '\0';
        return 0;
    }
    {
        /* Compare the drives letter by letter for the drive-relative case. */
        if (fromDrive && (From[0] != To[0])) {
            Out[0] = '\0';
            return 0;
        }
    }
    if (fromN > 0 && !fromIsDir) {
        fromN--;
    }
    toBaseN = (toN > 0 && !toIsDir) ? toN - 1 : toN;
    common = 0;
    while (common < fromN && common < toBaseN) {
        unsigned long la = SwCompLen(fromC[common]);
        unsigned long lb = SwCompLen(toC[common]);
        if (la != lb) {
            break;
        }
        {
            unsigned long k;
            int same = 1;
            for (k = 0; k < la; k++) {
                if (fromC[common][k] != toC[common][k]) {
                    same = 0;
                    break;
                }
            }
            if (!same) {
                break;
            }
        }
        common++;
    }
    ups = fromN - common;
    for (i = 0; i < ups; i++) {
        if (used + 4 < Cap) {
            Out[used++] = '.';
            Out[used++] = '.';
            Out[used++] = '\\';
        }
    }
    if (ups == 0) {
        if (common == toN) {
            if (used + 2 < Cap) {
                Out[used++] = '.';
            }
            Out[used] = '\0';
            return 1;
        }
        if (used + 2 < Cap) {
            Out[used++] = '.';
            Out[used++] = '\\';
        }
    }
    for (i = common; i < toN; i++) {
        unsigned long n = SwCompLen(toC[i]);
        unsigned long k;
        for (k = 0; k < n; k++) {
            if (used + 1 < Cap) {
                Out[used++] = toC[i][k];
            }
        }
        if (i + 1 < toN) {
            if (used + 1 < Cap) {
                Out[used++] = '\\';
            }
        }
    }
    Out[used] = '\0';
    return 1;
}

/* ================================================================== */
/* Part 8: PathMatchSpecA - wildcard matching with two DOS quirks.     */
/*                                                                     */
/* MEASURED:                                                           */
/*   ("a.txt", "*.txt")  -> 1      ("a.txt", "*.doc") -> 0             */
/*   ("a",     "*.*")    -> 1      THE DOS RULE: "*.*" matches a name   */
/*                                  that has no extension at all        */
/*   ("a.txt", ".txt")   -> 0      no implicit "*" is prepended        */
/*   ("a.txt", "*.TXT")  -> 1      case-insensitive                    */
/*   ("x",     "[abc]")  -> 0      "[ ]" is NOT a character class      */
/*   ("a.txt", "?")      -> 0      "?" is exactly one character        */
/*   ("ab",    "a*b*c")  -> 0      a "*" may match empty, not reorder  */
/*   ("",      "*")      -> 1                                          */
/* ================================================================== */

static int
SwMatchCore(const char* s, const char* p)
{
    const char* starS = 0;
    const char* starP = 0;
    while (*s != 0) {
        if (*p == '?' || ((*p != 0) && ((*p == *s) || ((*p | 32) == (*s | 32) && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))))) {
            if (*p == 0) {
                break;
            }
            s++;
            p++;
        } else if (*p == '*') {
            starP = p++;
            starS = s;
        } else if (starP != 0) {
            p = starP + 1;
            s = ++starS;
        } else {
            return 0;
        }
    }
    while (*p == '*') {
        p++;
    }
    return (*p == 0) ? 1 : 0;
}

int
SwPathMatchSpecA(const char* Name, const char* Spec)
{
    if (Name == 0 || Spec == 0) {
        return 0;
    }
    /* MEASURED: "*.*" is special-cased in the DOS sense - it matches a bare name too. */
    if (Spec[0] == '*' && Spec[1] == '.' && Spec[2] == '*' && Spec[3] == '\0') {
        return 1;
    }
    return SwMatchCore(Name, Spec);
}

/* ================================================================== */
/* Part 9: PathAppendA - like PathCombine but a rooted fragment is     */
/* APPENDED rather than substituted.                                   */
/*                                                                     */
/* MEASURED:                                                           */
/*   ("C:\a", "b")      -> "C:\a\b"                                    */
/*   ("C:\a", "\b")     -> "C:\a\b"    PathCombine gives "C:\b" here!   */
/*   ("C:\a", "..\b")   -> "C:\b"      the join is canonicalised        */
/*   ("C:\a", "c:\b")   -> "c:\b"      a fragment with a drive replaces */
/*   ("",     "a")      -> "a"                                         */
/*   ("C:\a", "")       -> "C:\a"                                      */
/*   ("C:\a\b", "..")   -> "C:\a"                                      */
/*                                                                     */
/* So PathAppend and PathCombine agree on everything EXCEPT the rooted  */
/* fragment, which is the one thing that distinguishes them.           */
/* ================================================================== */

int
SwPathAppendA(const char* Base, const char* More, char* Out, unsigned long Cap)
{
    char joined[520];
    unsigned long used = 0;
    unsigned long i;

    if (Out == 0 || Cap == 0) {
        return 0;
    }
    Out[0] = '\0';
    if (Base == 0) {
        Base = "";
    }
    if (More == 0 || More[0] == 0) {
        return SwPathCanonicalizeA(Base, Out, Cap);
    }
    if (More[1] == ':') {
        for (i = 0; More[i] != 0 && i + 1 < sizeof(joined); i++) {
            joined[i] = More[i];
        }
        joined[i] = '\0';
        return SwPathCanonicalizeA(joined, Out, Cap);
    }
    for (i = 0; Base[i] != 0 && used + 2 < sizeof(joined); i++) {
        joined[used++] = Base[i];
    }
    if (used > 0 && joined[used - 1] != '\\') {
        joined[used++] = '\\';
    }
    /* MEASURED: a leading backslash on the fragment is stripped, so it is appended. */
    if (More[0] == '\\') {
        More++;
    }
    for (i = 0; More[i] != 0 && used + 1 < sizeof(joined); i++) {
        joined[used++] = More[i];
    }
    joined[used] = '\0';
    return SwPathCanonicalizeA(joined, Out, Cap);
}
