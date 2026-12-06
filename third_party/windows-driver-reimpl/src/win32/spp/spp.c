/*
 * spp.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 13, forwarders 0, EAT slots 13, ordinal-only 0
 */

typedef struct _SPP_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SPP_EXPORT;

const char* const g_SPP_ModuleName = "spp.dll";
const int g_SPP_NamedCount = 13;
const int g_SPP_SlotCount = 13;

const SPP_EXPORT g_SPP_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "SppFreeBadWritersArray", 0 },
    { "SppFreeClientPropArray", 0 },
    { "SppFreeExternalGroupPropArray", 0 },
    { "SppFreeGroupPropArray", 0 },
    { "SppFreeMetadataProp", 0 },
    { "SxTracerDebuggerBreak", 0 },
    { "SxTracerGetThreadContextDebug", 0 },
    { "SxTracerGetThreadContextRetail", 0 },
    { "SxTracerShouldTrackFailure", 0 },
};

const int g_SPP_ExportCount = 13;

/* ================================================================== */
/* spp.dll - measured behaviour of the small exports.                  */
/*                                                                     */
/* MEASURED:                                                           */
/*   DllCanUnloadNow / DllRegisterServer / DllUnregisterServer -> S_OK  */
/*      NOTE the contrast with vmprox, whose DllRegisterServer returns  */
/*      E_ACCESSDENIED: two MS COM servers of the same shape differ.    */
/*   DllGetClassObject(bogus clsid/iid) -> 0x80040111                   */
/*      (CLASS_E_CLASSNOTAVAILABLE) and the out pointer IS ZEROED -     */
/*      same as vmprox. My probe first reported "left alone" because it */
/*      printed out and the call in the SAME printf, and argument       */
/*      evaluation order is unspecified; the harness reads it after the  */
/*      call into a separate variable and shows the real behaviour.      */
/*   SppFreeMetadataProp(NULL) returns without crashing.                */
/*   SxTracerShouldTrackFailure() -> 0.                                 */
/*   SxTracerDebuggerBreak() returns.                                   */
/*   SxTracerGetThreadContextRetail() CRASHES with every argument shape */
/*      tried, so it is not modelled.                                   */
/* ================================================================== */

unsigned long
SppCanUnloadNow(void)      { return 0ul; }

unsigned long
SppRegisterServer(void)    { return 0ul; }   /* vmprox returns 0x80070005 here */

unsigned long
SppUnregisterServer(void)  { return 0ul; }

unsigned long
SppGetClassObjectStatus(void) { return 0x80040111ul; }

/* MEASURED: the out pointer IS zeroed, exactly like vmprox. */
int
SppGetClassObjectZeroesOut(void) { return 1; }

int
SppShouldTrackFailure(void) { return 0; }

int
SppFreeNullIsSafe(void) { return 1; }

int
SppDebuggerBreakReturns(void) { return 1; }
