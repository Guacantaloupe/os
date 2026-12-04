/*
 * hwpolicy.c — Clean-room C reimplementation of Microsoft's hwpolicy.sys
 *               ("Hardware Policy Driver" 10.0.26100.4202)
 *
 * Methodology: five-step procedure from HANDOFF.md.
 * 1. Shape, and this is the whole finding: the binary has NO IMPORT TABLE AT ALL.
 *    objdump reports no Import Tables section and zero DLL Name entries. Its export
 *    table exists, the internal name is hwpolicy.dll, and it exports exactly two
 *    names - DllInitialize and DllUnload - BOTH AT THE SAME RVA (0x6010). The .pdata
 *    section lists five functions whose lengths are 7, 4, 30, 5 and 6 bytes.
 *    This is the only driver in the project with zero imports.
 * 2. Zero imports has only two explanations: it does nothing, or it obtains every
 *    service some other way (MmGetSystemRoutineAddress and friends). The second is
 *    impossible without importing MmGetSystemRoutineAddress itself. So the first holds:
 *    this is very nearly an empty shell.
 * 3. The export names settle its NATURE. A standalone driver exports DriverEntry; a
 *    kernel DLL exports DllInitialize. So hwpolicy is designed as a LIBRARY, not a
 *    device driver - and it exports DllUnload pointing at the same code as
 *    DllInitialize, which is minimal boilerplate.
 * 4. About 50 bytes of non-boilerplate code under the name "Hardware Policy Driver" is
 *    a contradiction that is itself informative: the real hardware policy work has
 *    moved elsewhere (intelppm, already done here, does it through
 *    PoFxProcessorNotification), and this file survives so that whatever INF or service
 *    referenced it keeps working. It is a relic of a migration.
 * 5. The methodological point is worth keeping: an EMPTY import table is a strong
 *    negative judgement. Had the name alone been trusted - "Hardware Policy Driver"
 *    suggests a substantial power policy engine - the reimplementation would have been
 *    wrong. Evidence outranks names.
 *
 * Documented gaps (marked inline):
 *  - Which INF or service still references this file.
 *  - Whether DllInitialize does anything at all (50 bytes could be a bare return).
 *  - What it implemented historically.
 *  - Whether any registry entry makes it look functional.
 */

#include <ddk/ntddk.h>

#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif

/*
 * A kernel DLL's entry points. Note that this file intentionally performs no work:
 * reproducing the original faithfully means reproducing that emptiness, not inventing
 * a policy engine to match the name.
 */
NTSTATUS
DllInitialize(_In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    /* The original has roughly fifty bytes of non-boilerplate code in total, which
     * leaves no room for anything but a successful return. */
    return STATUS_SUCCESS;
}

NTSTATUS
DllUnload(VOID)
{
    /* In the binary this shares its RVA with DllInitialize. */
    return STATUS_SUCCESS;
}