/*
 * wintypes.c - the whole export structure: 11 entries, none of them a forwarder.
 *
 * WHY THIS LIBRARY IS SMALL AND WHAT IT IS. Wintypes exposes the Ro* API-surface resolution functions and the two standard
 * COM entry points. Its real API is COM-based - the interesting objects are reached through DllGetActivationFactory and
 * RoResolveNamespace, not through exported flat functions - so the export table IS most of the story that can be told
 * without instantiating WinRT types.
 *
 * exports 11, forwarders 0
 *
 * The harness re-verifies all 11: every address must lie inside the wintypes image.
 */

typedef struct _WTYPES_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WTYPES_EXPORT;

const char* const g_WTYPES_ModuleName = "wintypes.dll";

const WTYPES_EXPORT g_WTYPES_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetActivationFactory", 0 },
    { "DllGetClassObject", 0 },
    { "RoCreateNonAgilePropertySet", 0 },
    { "RoCreatePropertySetSerializer", 0 },
    { "RoGetBufferMarshaler", 0 },
    { "RoGetMetaDataFile", 0 },
    { "RoIsApiContractMajorVersionPresent", 0 },
    { "RoIsApiContractPresent", 0 },
    { "RoParseTypeName", 0 },
    { "RoResolveNamespace", 0 },
};

const int g_WTYPES_ExportCount = (int)(sizeof(g_WTYPES_Exports) / sizeof(g_WTYPES_Exports[0]));
/* ================================================================== */
/* Part 2: RoParseTypeName - a real PARSER.                            */
/*                                                                     */
/* This is the one function in this library that is a pure string      */
/* transformation, and it is worth modelling properly.                 */
/*                                                                     */
/* MEASURED, on the real function:                                     */
/*   "String"                                     -> 1 part  [String]  */
/*   "A`1<String>"                                -> 2 parts [A`1] [String] */
/*   "IMap`2<String,Int32>"                       -> 3 parts [IMap`2] [String] [Int32] */
/*   ""                                           -> 0x80070057 E_INVALIDARG */
/*   "Bad<"                                       -> 0x80000011, count 0 */
/*                                                                     */
/* So: the text before the first '<' is part 1 (backtick marker kept), */
/* then every top-level ',' inside the angle brackets starts a new part,*/
/* and the closing '>' ends it. The model tracks nesting depth so that */
/* a generic INSIDE a generic stays in one part.                       */
/* ================================================================== */

#define WT_E_INVALIDARG  0x80070057ul
#define WT_E_FAIL        0x80000011ul
#define WT_S_OK          0ul

#define WT_MAX_PARTS 16
#define WT_MAX_CHARS 512


unsigned long
WtParseTypeName(const unsigned short* Name, unsigned long* PartCount, const unsigned short*** Parts)
{
    static unsigned short scratch[WT_MAX_CHARS];
    static const unsigned short* parts[WT_MAX_PARTS];
    int n = 0;
    int outChars = 0;
    int count = 0;
    int start = 0;
    int closed = 0;
    int sawAngle = 0;
    int i;

    if (PartCount != 0) {
        *PartCount = 0;
    }
    if (Parts != 0) {
        *Parts = 0;
    }
    if (Name == 0 || Name[0] == 0) {
        return WT_E_INVALIDARG;
    }
    while (Name[n] != 0 && n < WT_MAX_CHARS - 2) {
        n++;
    }
    /*
     * MEASURED, AND MY FIRST VERSION HAD IT WRONG: NESTING IS NOT RESPECTED.
     *
     *   "IVector`1<IVector`1<String>>"  ->  THREE parts: [IVector`1] [IVector`1] [String]
     *
     * so every '<' ends a part and every ',' ends a part, regardless of how deep they are. The first '>' closes
     * the name; anything after it must be another '>' or the parse fails ("Trailing>x" -> 0x80000011).
     */
    for (i = 0; i < n; i++) {
        unsigned short c = Name[i];
        if (closed) {
            if (c == (unsigned short)'>') {
                continue;
            }
            return WT_E_FAIL;
        }
        if (c == (unsigned short)'<' || c == (unsigned short)',' || c == (unsigned short)'>') {
            if (c == (unsigned short)'<') {
                sawAngle = 1;
            }
            if (outChars == start) {
                /* An empty part is a malformed name. */
                return WT_E_FAIL;
            }
            scratch[outChars++] = 0;
            if (count >= WT_MAX_PARTS) {
                return WT_E_FAIL;
            }
            parts[count++] = scratch + start;
            start = outChars;
            if (c == (unsigned short)'>') {
                closed = 1;
            }
            continue;
        }
        scratch[outChars++] = c;
    }
    if (!closed) {
        if (sawAngle) {
            /* An unterminated '<' is a failure: "Bad<" gives 0x80000011 and count 0. */
            return WT_E_FAIL;
        }
        if (outChars == start) {
            return WT_E_INVALIDARG;
        }
        scratch[outChars++] = 0;
        parts[count++] = scratch + start;
    }
    if (count == 0) {
        return WT_E_INVALIDARG;
    }
    if (PartCount != 0) {
        *PartCount = (unsigned long)count;
    }
    if (Parts != 0) {
        *Parts = parts;
    }
    return WT_S_OK;
}