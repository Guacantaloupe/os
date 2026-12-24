/*
 * Minimal unmodified-PE console probe for the pinned Wine/WoW64 runtime.
 *
 * Expected marker (stdout and stderr):
 *   wine wow64 console test PASS
 *
 * Exit code 0 on success. Built for both x86-64 and i386. Only kernel32
 * imports are used; there is no CRT, .NET or other dependency.
 */
#include "wine_wow64_api.h"

static const char marker[] = "wine wow64 console test PASS\n";

void __cdecl wine_console_entry(void)
{
    DWORD written = 0;
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE error = GetStdHandle(STD_ERROR_HANDLE);

    if (output != INVALID_HANDLE_VALUE)
        WriteFile(output, marker, (DWORD)(sizeof(marker) - 1), &written, NULL);
    written = 0;
    if (error != INVALID_HANDLE_VALUE)
        WriteFile(error, marker, (DWORD)(sizeof(marker) - 1), &written, NULL);

    ExitProcess(0);
}
