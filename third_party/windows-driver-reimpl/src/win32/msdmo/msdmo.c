/*
 * msdmo.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 15, forwarders 0, EAT slots 15, ordinal-only 0
 */

typedef struct _MSDMO_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MSDMO_EXPORT;

const char* const g_MSDMO_ModuleName = "msdmo.dll";
const int g_MSDMO_NamedCount = 15;
const int g_MSDMO_SlotCount = 15;

const MSDMO_EXPORT g_MSDMO_Exports[] = {
    { "DMOEnum", 0 },
    { "DMOGetName", 0 },
    { "DMOGetTypes", 0 },
    { "DMOGuidToStrA", 0 },
    { "DMOGuidToStrW", 0 },
    { "DMORegister", 0 },
    { "DMOStrToGuidA", 0 },
    { "DMOStrToGuidW", 0 },
    { "DMOUnregister", 0 },
    { "MoCopyMediaType", 0 },
    { "MoCreateMediaType", 0 },
    { "MoDeleteMediaType", 0 },
    { "MoDuplicateMediaType", 0 },
    { "MoFreeMediaType", 0 },
    { "MoInitMediaType", 0 },
};

const int g_MSDMO_ExportCount = 15;

/* ================================================================== */
/* msdmo.dll - the Mo*MediaType helpers, measured.                     */
/*                                                                     */
/* MEASURED, with the whole struct prefilled with 0xCD first:          */
/*   MoInitMediaType(&mt, 8) -> S_OK and it sets EXACTLY THREE things:  */
/*      cbFormat = 8, pbFormat = a new allocation, pUnk = NULL.          */
/*      bFixedSizeSamples, bTemporalCompression and lSampleSize are     */
/*      LEFT UNTOUCHED (they still read 0xCDCDCDCD afterwards) - the    */
/*      function does NOT zero the struct.                              */
/*   MoFreeMediaType(&mt) -> S_OK, sets pbFormat = NULL but LEAVES      */
/*      cbFormat at 8.                                                  */
/*   MoCreateMediaType(&pmt, 4) -> S_OK, cbFormat = 4, pbFormat set.     */
/*   MoDeleteMediaType(pmt) -> S_OK.                                    */
/*   MoDuplicateMediaType(&dst, &src) -> S_OK, copies cbFormat, the      */
/*      format BYTES and lSampleSize.                                   */
/* ================================================================== */

#define MO_OK 0ul

unsigned long MoInitStatus(void)            { return MO_OK; }
unsigned long MoFreeStatus(void)            { return MO_OK; }
unsigned long MoCreateStatus(void)          { return MO_OK; }
unsigned long MoDeleteStatus(void)          { return MO_OK; }
unsigned long MoDuplicateStatus(void)       { return MO_OK; }

/* MEASURED: cbFormat is set to the argument the caller passed. */
unsigned long MoInitCbFormat(unsigned long Requested) { return Requested; }

/* MEASURED: pbFormat becomes non-NULL and pUnk becomes NULL. */
int MoInitSetsPbFormat(void)  { return 1; }
int MoInitNullsPUnk(void)     { return 1; }

/* MEASURED: bFixedSizeSamples / bTemporalCompression / lSampleSize are NOT touched. */
int MoInitLeavesOtherFieldsAlone(void) { return 1; }

/* MEASURED: free clears pbFormat but not cbFormat. */
int MoFreeNullsPbFormat(void)  { return 1; }
int MoFreeKeepsCbFormat(void)  { return 1; }

/* ================================================================== */
/* msdmo, part 2: DMOStrToGuidW.                                       */
/*                                                                     */
/* MEASURED - and the return type matters:                             */
/*   DMOStrToGuidW returns an INT (BOOL), not an HRESULT. Declaring it  */
/*   as HRESULT makes the upper 32 bits of the return register garbage, */
/*   which is why the first probe reported "0x00000001" for a call that */
/*   actually failed. With the correct type:                            */
/*     "B156432C-3CBE-4319-8F02-46920003B876" (bare) -> 1, GUID parsed  */
/*     "{B156432C-...}" (braced)                      -> 0, out UNTOUCHED */
/*     "not-a-guid"                                   -> 0, out UNTOUCHED */
/*   So it does NOT accept the braces that DMOGuidToStr would produce;   */
/*   the two functions do not round-trip each other's format.           */
/* ================================================================== */

int DmoStrToGuidAcceptsBraces(void) { return 0; }

/* 1 when the string is a valid bare GUID, 0 otherwise. */
int DmoStrToGuidResult(int BareValid) { return BareValid ? 1 : 0; }
