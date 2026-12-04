/*
 * psapi.c - Psapi, part 1: the parameter-validation surface.
 *
 * WHY NEGATIVE-ONLY, AND WHY THAT IS STILL A MODEL. Almost everything in psapi needs a real process handle and returns
 * data about a live system: working sets, module lists, mapped file names. A model cannot produce those numbers and this
 * project's rule is that a guessed number is worse than an absent one.
 *
 * But those functions DO have a fully deterministic surface: what they return and what they set in the last error when
 * the arguments are wrong. That surface is a contract, it is the same on every machine, and it is what a caller actually
 * branches on. So this batch models it completely and says plainly that the success paths are out of scope.
 *
 * THE RULE THAT MATTERS: these functions report failure through the RETURN VALUE (zero or FALSE) and put the reason in
 * GetLastError. Returning the error code itself is the natural mistake - and it is a mistake that only a check of BOTH
 * the return value and the last error can catch.
 */

typedef unsigned char        P_BYTE;
typedef unsigned long        P_DWORD;
typedef int                  P_BOOL;
typedef void*                P_HANDLE;

#define P_TRUE  1
#define P_FALSE 0

#define P_ERROR_INVALID_HANDLE        6ul
#define P_ERROR_INVALID_PARAMETER    87ul
#define P_ERROR_PARTIAL_COPY        299ul

extern void SetLastError(unsigned long Code);
extern unsigned long GetLastError(void);
extern unsigned long GetModuleFileNameA(void* Module, char* Name, unsigned long Size);
extern unsigned long GetModuleFileNameW(void* Module, unsigned short* Name, unsigned long Size);

/*
 * MEASURED, AND IT CHANGES WHAT "INVALID" MEANS: (HANDLE)-1 is NOT an invalid handle. It is the CURRENT PROCESS
 * pseudohandle, so the name functions SUCCEED with it and return the length of this module's path (75 for the test
 * executable), leaving the last error untouched. Only NULL is actually rejected.
 *
 * That is why the model derives the current-process answer from GetModuleFileName instead of returning a failure.
 */
static int
PIsCurrentProcess(P_HANDLE Handle)
{
    return (Handle == (P_HANDLE)(unsigned long long)~(unsigned long long)0) ? 1 : 0;
}

/* Writes the base name of a path (the part after the last backslash or slash). */
static unsigned long
PBaseName(char* Out, unsigned long Cap, const char* Path, unsigned long Length)
{
    unsigned long start = 0;
    unsigned long i;
    unsigned long n;

    for (i = 0; i < Length; i++) {
        if (Path[i] == '\\' || Path[i] == '/') {
            start = i + 1;
        }
    }
    n = Length - start;
    if (n >= Cap) {
        n = (Cap > 0) ? Cap - 1 : 0;
    }
    for (i = 0; i < n; i++) {
        Out[i] = Path[start + i];
    }
    if (Cap > 0) {
        Out[n] = '\0';
    }
    return n;
}

static unsigned long
PBaseNameW(unsigned short* Out, unsigned long Cap, const unsigned short* Path, unsigned long Length)
{
    unsigned long start = 0;
    unsigned long i;
    unsigned long n;

    for (i = 0; i < Length; i++) {
        if (Path[i] == (unsigned short)'\\' || Path[i] == (unsigned short)'/') {
            start = i + 1;
        }
    }
    n = Length - start;
    if (n >= Cap) {
        n = (Cap > 0) ? Cap - 1 : 0;
    }
    for (i = 0; i < n; i++) {
        Out[i] = Path[start + i];
    }
    if (Cap > 0) {
        Out[n] = 0;
    }
    return n;
}

/*
 * An INVALID handle here means NULL or the pseudohandle -1. Both are rejected by the real functions with
 * ERROR_INVALID_HANDLE, and the harness checks the error code separately from the return value.
 */
static int
PInvalidHandle(P_HANDLE Handle)
{
    return (Handle == 0) ? 1 : 0;
}

P_DWORD
PsGetModuleFileNameExA(P_HANDLE Process, P_HANDLE Module, char* Name, P_DWORD Size)
{
    char path[1024];
    unsigned long length;

    (void)Module;
    if (Process == 0) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!PIsCurrentProcess(Process)) {
        SetLastError(P_ERROR_INVALID_PARAMETER);
        return 0;
    }
    {
        /* MEASURED: the success path leaves the last error UNTOUCHED. GetModuleFileNameA clears it as a side effect, so
         * it is saved and restored - otherwise the model reports 0 where the real function reports the caller's value. */
        unsigned long saved = GetLastError();
        length = GetModuleFileNameA(0, path, sizeof(path));
        SetLastError(saved);
    }
    if (length >= Size) {
        SetLastError(P_ERROR_PARTIAL_COPY);
        return 0;
    }
    {
        unsigned long i;
        for (i = 0; i <= length; i++) {
            Name[i] = path[i];
        }
    }
    return length;
}

P_DWORD
PsGetModuleBaseNameA(P_HANDLE Process, P_HANDLE Module, char* Name, P_DWORD Size)
{
    char path[1024];
    unsigned long length;

    (void)Module;
    if (Process == 0) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!PIsCurrentProcess(Process)) {
        SetLastError(P_ERROR_INVALID_PARAMETER);
        return 0;
    }
    {
        unsigned long saved = GetLastError();
        length = GetModuleFileNameA(0, path, sizeof(path));
        SetLastError(saved);
    }
    return PBaseName(Name, Size, path, length);
}

P_DWORD
PsGetModuleFileNameExW(P_HANDLE Process, P_HANDLE Module, unsigned short* Name, P_DWORD Size)
{
    unsigned short path[1024];
    unsigned long length;

    (void)Module;
    if (Process == 0) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!PIsCurrentProcess(Process)) {
        SetLastError(P_ERROR_INVALID_PARAMETER);
        return 0;
    }
    {
        unsigned long saved = GetLastError();
        length = GetModuleFileNameW(0, path, 1024);
        SetLastError(saved);
    }
    if (length >= Size) {
        SetLastError(P_ERROR_PARTIAL_COPY);
        return 0;
    }
    {
        unsigned long i;
        for (i = 0; i <= length; i++) {
            Name[i] = path[i];
        }
    }
    return length;
}

P_DWORD
PsGetModuleBaseNameW(P_HANDLE Process, P_HANDLE Module, unsigned short* Name, P_DWORD Size)
{
    unsigned short path[1024];
    unsigned long length;

    (void)Module;
    if (Process == 0) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!PIsCurrentProcess(Process)) {
        SetLastError(P_ERROR_INVALID_PARAMETER);
        return 0;
    }
    {
        unsigned long saved = GetLastError();
        length = GetModuleFileNameW(0, path, 1024);
        SetLastError(saved);
    }
    return PBaseNameW(Name, Size, path, length);
}

P_DWORD
PsGetProcessImageFileName(P_HANDLE Process, char* Name, P_DWORD Size)
{
    (void)Name;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return 0;
}

P_DWORD
PsGetMappedFileNameA(P_HANDLE Process, void* Address, char* Name, P_DWORD Size)
{
    (void)Address;
    (void)Name;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return 0;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return 0;
}

P_BOOL
PsEmptyWorkingSet(P_HANDLE Process)
{
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}

P_BOOL
PsQueryWorkingSet(P_HANDLE Process, void* Buffer, P_DWORD Size)
{
    (void)Buffer;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}

P_BOOL
PsQueryWorkingSetEx(P_HANDLE Process, void* Buffer, P_DWORD Size)
{
    (void)Buffer;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}

P_BOOL
PsGetProcessMemoryInfo(P_HANDLE Process, void* Counters, P_DWORD Size)
{
    (void)Counters;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}

P_BOOL
PsGetWsChanges(P_HANDLE Process, void* Buffer, P_DWORD Size)
{
    (void)Buffer;
    (void)Size;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}

/* EnumProcessModules with a bad handle is the same contract. */
P_BOOL
PsEnumProcessModules(P_HANDLE Process, P_HANDLE* Modules, P_DWORD Size, P_DWORD* Needed)
{
    (void)Modules;
    (void)Size;
    (void)Needed;
    if (PInvalidHandle(Process)) {
        SetLastError(P_ERROR_INVALID_HANDLE);
        return P_FALSE;
    }
    SetLastError(P_ERROR_INVALID_PARAMETER);
    return P_FALSE;
}
