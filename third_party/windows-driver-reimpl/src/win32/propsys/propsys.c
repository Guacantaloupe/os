/*
 * propsys.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 224, forwarders 0, EAT slots 445, ordinal-only 221
 */

typedef struct _PROPSYS_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} PROPSYS_EXPORT;

const char* const g_PROPSYS_ModuleName = "propsys.dll";
const int g_PROPSYS_NamedCount = 224;
const int g_PROPSYS_SlotCount = 445;

const PROPSYS_EXPORT g_PROPSYS_Exports[] = {
    { "ClearPropVariantArray", 0 },
    { "ClearVariantArray", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "GetProxyDllInfo", 0 },
    { "InitPropVariantFromBooleanVector", 0 },
    { "InitPropVariantFromBuffer", 0 },
    { "InitPropVariantFromCLSID", 0 },
    { "InitPropVariantFromDoubleVector", 0 },
    { "InitPropVariantFromFileTime", 0 },
    { "InitPropVariantFromFileTimeVector", 0 },
    { "InitPropVariantFromGUIDAsString", 0 },
    { "InitPropVariantFromInt16Vector", 0 },
    { "InitPropVariantFromInt32Vector", 0 },
    { "InitPropVariantFromInt64Vector", 0 },
    { "InitPropVariantFromPropVariantVectorElem", 0 },
    { "InitPropVariantFromResource", 0 },
    { "InitPropVariantFromStrRet", 0 },
    { "InitPropVariantFromStringAsVector", 0 },
    { "InitPropVariantFromStringVector", 0 },
    { "InitPropVariantFromUInt16Vector", 0 },
    { "InitPropVariantFromUInt32Vector", 0 },
    { "InitPropVariantFromUInt64Vector", 0 },
    { "InitPropVariantVectorFromPropVariant", 0 },
    { "InitVariantFromBooleanArray", 0 },
    { "InitVariantFromBuffer", 0 },
    { "InitVariantFromDoubleArray", 0 },
    { "InitVariantFromFileTime", 0 },
    { "InitVariantFromFileTimeArray", 0 },
    { "InitVariantFromGUIDAsString", 0 },
    { "InitVariantFromInt16Array", 0 },
    { "InitVariantFromInt32Array", 0 },
    { "InitVariantFromInt64Array", 0 },
    { "InitVariantFromResource", 0 },
    { "InitVariantFromStrRet", 0 },
    { "InitVariantFromStringArray", 0 },
    { "InitVariantFromUInt16Array", 0 },
    { "InitVariantFromUInt32Array", 0 },
    { "InitVariantFromUInt64Array", 0 },
    { "InitVariantFromVariantArrayElem", 0 },
    { "PSCoerceToCanonicalValue", 0 },
    { "PSCreateAdapterFromPropertyStore", 0 },
    { "PSCreateDelayedMultiplexPropertyStore", 0 },
    { "PSCreateMemoryPropertyStore", 0 },
    { "PSCreateMultiplexPropertyStore", 0 },
    { "PSCreatePropertyChangeArray", 0 },
    { "PSCreatePropertyStoreFromObject", 0 },
    { "PSCreatePropertyStoreFromPropertySetStorage", 0 },
    { "PSCreateSimplePropertyChange", 0 },
    { "PSEnumeratePropertyDescriptions", 0 },
    { "PSFormatForDisplay", 0 },
    { "PSFormatForDisplayAlloc", 0 },
    { "PSFormatPropertyValue", 0 },
    { "PSGetImageReferenceForValue", 0 },
    { "PSGetItemPropertyHandler", 0 },
    { "PSGetItemPropertyHandlerWithCreateObject", 0 },
    { "PSGetNameFromPropertyKey", 0 },
    { "PSGetNamedPropertyFromPropertyStorage", 0 },
    { "PSGetPropertyDescription", 0 },
    { "PSGetPropertyDescriptionByName", 0 },
    { "PSGetPropertyDescriptionListFromString", 0 },
    { "PSGetPropertyFromPropertyStorage", 0 },
    { "PSGetPropertyKeyFromName", 0 },
    { "PSGetPropertySystem", 0 },
    { "PSGetPropertyValue", 0 },
    { "PSLookupPropertyHandlerCLSID", 0 },
    { "PSPropertyBag_Delete", 0 },
    { "PSPropertyBag_ReadBOOL", 0 },
    { "PSPropertyBag_ReadBSTR", 0 },
    { "PSPropertyBag_ReadDWORD", 0 },
    { "PSPropertyBag_ReadGUID", 0 },
    { "PSPropertyBag_ReadInt", 0 },
    { "PSPropertyBag_ReadLONG", 0 },
    { "PSPropertyBag_ReadPOINTL", 0 },
    { "PSPropertyBag_ReadPOINTS", 0 },
    { "PSPropertyBag_ReadPropertyKey", 0 },
    { "PSPropertyBag_ReadRECTL", 0 },
    { "PSPropertyBag_ReadSHORT", 0 },
    { "PSPropertyBag_ReadStr", 0 },
    { "PSPropertyBag_ReadStrAlloc", 0 },
    { "PSPropertyBag_ReadStream", 0 },
    { "PSPropertyBag_ReadType", 0 },
    { "PSPropertyBag_ReadULONGLONG", 0 },
    { "PSPropertyBag_ReadUnknown", 0 },
    { "PSPropertyBag_WriteBOOL", 0 },
    { "PSPropertyBag_WriteBSTR", 0 },
    { "PSPropertyBag_WriteDWORD", 0 },
    { "PSPropertyBag_WriteGUID", 0 },
    { "PSPropertyBag_WriteInt", 0 },
    { "PSPropertyBag_WriteLONG", 0 },
    { "PSPropertyBag_WritePOINTL", 0 },
    { "PSPropertyBag_WritePOINTS", 0 },
    { "PSPropertyBag_WritePropertyKey", 0 },
    { "PSPropertyBag_WriteRECTL", 0 },
    { "PSPropertyBag_WriteSHORT", 0 },
    { "PSPropertyBag_WriteStr", 0 },
    { "PSPropertyBag_WriteStream", 0 },
    { "PSPropertyBag_WriteULONGLONG", 0 },
    { "PSPropertyBag_WriteUnknown", 0 },
    { "PSPropertyKeyFromString", 0 },
    { "PSRefreshPropertySchema", 0 },
    { "PSRegisterPropertySchema", 0 },
    { "PSSetPropertyValue", 0 },
    { "PSStringFromPropertyKey", 0 },
    { "PSUnregisterPropertySchema", 0 },
    { "PropVariantChangeType", 0 },
    { "PropVariantCompareEx", 0 },
    { "PropVariantGetBooleanElem", 0 },
    { "PropVariantGetDoubleElem", 0 },
    { "PropVariantGetElementCount", 0 },
    { "PropVariantGetFileTimeElem", 0 },
    { "PropVariantGetInt16Elem", 0 },
    { "PropVariantGetInt32Elem", 0 },
    { "PropVariantGetInt64Elem", 0 },
    { "PropVariantGetStringElem", 0 },
    { "PropVariantGetUInt16Elem", 0 },
    { "PropVariantGetUInt32Elem", 0 },
    { "PropVariantGetUInt64Elem", 0 },
    { "PropVariantToBSTR", 0 },
    { "PropVariantToBoolean", 0 },
    { "PropVariantToBooleanVector", 0 },
    { "PropVariantToBooleanVectorAlloc", 0 },
    { "PropVariantToBooleanWithDefault", 0 },
    { "PropVariantToBuffer", 0 },
    { "PropVariantToDouble", 0 },
    { "PropVariantToDoubleVector", 0 },
    { "PropVariantToDoubleVectorAlloc", 0 },
    { "PropVariantToDoubleWithDefault", 0 },
    { "PropVariantToFileTime", 0 },
    { "PropVariantToFileTimeVector", 0 },
    { "PropVariantToFileTimeVectorAlloc", 0 },
    { "PropVariantToGUID", 0 },
    { "PropVariantToInt16", 0 },
    { "PropVariantToInt16Vector", 0 },
    { "PropVariantToInt16VectorAlloc", 0 },
    { "PropVariantToInt16WithDefault", 0 },
    { "PropVariantToInt32", 0 },
    { "PropVariantToInt32Vector", 0 },
    { "PropVariantToInt32VectorAlloc", 0 },
    { "PropVariantToInt32WithDefault", 0 },
    { "PropVariantToInt64", 0 },
    { "PropVariantToInt64Vector", 0 },
    { "PropVariantToInt64VectorAlloc", 0 },
    { "PropVariantToInt64WithDefault", 0 },
    { "PropVariantToStrRet", 0 },
    { "PropVariantToString", 0 },
    { "PropVariantToStringAlloc", 0 },
    { "PropVariantToStringVector", 0 },
    { "PropVariantToStringVectorAlloc", 0 },
    { "PropVariantToStringWithDefault", 0 },
    { "PropVariantToUInt16", 0 },
    { "PropVariantToUInt16Vector", 0 },
    { "PropVariantToUInt16VectorAlloc", 0 },
    { "PropVariantToUInt16WithDefault", 0 },
    { "PropVariantToUInt32", 0 },
    { "PropVariantToUInt32Vector", 0 },
    { "PropVariantToUInt32VectorAlloc", 0 },
    { "PropVariantToUInt32WithDefault", 0 },
    { "PropVariantToUInt64", 0 },
    { "PropVariantToUInt64Vector", 0 },
    { "PropVariantToUInt64VectorAlloc", 0 },
    { "PropVariantToUInt64WithDefault", 0 },
    { "PropVariantToVariant", 0 },
    { "PropVariantToWinRTPropertyValue", 0 },
    { "SHGetPropertyStoreForWindow", 0 },
    { "StgDeserializePropVariant", 0 },
    { "StgSerializePropVariant", 0 },
    { "VariantCompare", 0 },
    { "VariantGetBooleanElem", 0 },
    { "VariantGetDoubleElem", 0 },
    { "VariantGetElementCount", 0 },
    { "VariantGetInt16Elem", 0 },
    { "VariantGetInt32Elem", 0 },
    { "VariantGetInt64Elem", 0 },
    { "VariantGetStringElem", 0 },
    { "VariantGetUInt16Elem", 0 },
    { "VariantGetUInt32Elem", 0 },
    { "VariantGetUInt64Elem", 0 },
    { "VariantToBoolean", 0 },
    { "VariantToBooleanArray", 0 },
    { "VariantToBooleanArrayAlloc", 0 },
    { "VariantToBooleanWithDefault", 0 },
    { "VariantToBuffer", 0 },
    { "VariantToDosDateTime", 0 },
    { "VariantToDouble", 0 },
    { "VariantToDoubleArray", 0 },
    { "VariantToDoubleArrayAlloc", 0 },
    { "VariantToDoubleWithDefault", 0 },
    { "VariantToFileTime", 0 },
    { "VariantToGUID", 0 },
    { "VariantToInt16", 0 },
    { "VariantToInt16Array", 0 },
    { "VariantToInt16ArrayAlloc", 0 },
    { "VariantToInt16WithDefault", 0 },
    { "VariantToInt32", 0 },
    { "VariantToInt32Array", 0 },
    { "VariantToInt32ArrayAlloc", 0 },
    { "VariantToInt32WithDefault", 0 },
    { "VariantToInt64", 0 },
    { "VariantToInt64Array", 0 },
    { "VariantToInt64ArrayAlloc", 0 },
    { "VariantToInt64WithDefault", 0 },
    { "VariantToPropVariant", 0 },
    { "VariantToStrRet", 0 },
    { "VariantToString", 0 },
    { "VariantToStringAlloc", 0 },
    { "VariantToStringArray", 0 },
    { "VariantToStringArrayAlloc", 0 },
    { "VariantToStringWithDefault", 0 },
    { "VariantToUInt16", 0 },
    { "VariantToUInt16Array", 0 },
    { "VariantToUInt16ArrayAlloc", 0 },
    { "VariantToUInt16WithDefault", 0 },
    { "VariantToUInt32", 0 },
    { "VariantToUInt32Array", 0 },
    { "VariantToUInt32ArrayAlloc", 0 },
    { "VariantToUInt32WithDefault", 0 },
    { "VariantToUInt64", 0 },
    { "VariantToUInt64Array", 0 },
    { "VariantToUInt64ArrayAlloc", 0 },
    { "VariantToUInt64WithDefault", 0 },
    { "WinRTPropertyValueToPropVariant", 0 },
};

const int g_PROPSYS_ExportCount = 224;

/* ================================================================== */
/* Part 2: PROPVARIANT element counting and access (measured).         */
/*                                                                     */
/* MEASURED: PropVariantGetElementCount returns 0 for VT_EMPTY and     */
/* VT_NULL, 1 for every scalar type, and cElems for a vector, and it   */
/* leaves LastError alone. PropVariantGetInt32Elem returns E_INVALIDARG */
/* (0x80070057) when the index is out of range, and accepts index 0 on */
/* a SCALAR.                                                            */
/* ================================================================== */

#define PS_VT_EMPTY 0u
#define PS_VT_NULL  1u
#define PS_VT_VECTOR 0x1000u
#define PS_VT_TYPEMASK 0xFFFu

unsigned long
PsElementCount(unsigned int Vt, unsigned long CElems)
{
    unsigned int base = Vt & PS_VT_TYPEMASK;
    if ((Vt & PS_VT_VECTOR) != 0u) {
        return CElems;
    }
    if (base == PS_VT_EMPTY || base == PS_VT_NULL) {
        return 0;
    }
    return 1;
}

/* Returns S_OK (0) and writes *Out, or 0x80070057 when Out is NULL or the index is out of range. */
unsigned long
PsGetInt32Elem(unsigned int Vt, const long* Elems, unsigned long CElems, unsigned long Index, long* Out)
{
    if (Out == 0) {
        return 0x80070057ul;
    }
    if (Index >= PsElementCount(Vt, CElems)) {
        return 0x80070057ul;
    }
    if ((Vt & PS_VT_VECTOR) != 0u) {
        *Out = (Elems == 0) ? 0 : Elems[Index];
    } else {
        *Out = (Elems == 0) ? 0 : Elems[0];
    }
    return 0;
}

/* MEASURED: InitPropVariantFromInt32Vector always produces vt = 0x1003 (VT_VECTOR|VT_I4) and
 * cElems = the requested count. A NULL source vector is NOT an error - the elements come back as
 * zeros. An empty vector still sets vt = 0x1003 with cElems = 0. LastError is left alone. */
unsigned long
PsInitInt32Vector(const long* Values, unsigned long Count, unsigned short* OutVt,
                  unsigned long* OutCount, long* OutValues, unsigned long OutCap)
{
    unsigned long i;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x1003u;
    *OutCount = Count;
    for (i = 0; i < Count && i < OutCap; i++) {
        OutValues[i] = (Values == 0) ? 0 : Values[i];
    }
    return 0;
}

/* ================================================================== */
/* Part 4: PropVariantChangeType, the measured part of the matrix.      */
/*                                                                     */
/* MEASURED (PVCHF_DEFAULT):                                           */
/*   I4 42 -> UI4  = 42          I4 -1 -> UI4 = 0x80070216 (overflow)  */
/*   I4 42 -> BSTR = "42"        I4 42 -> R8  = 42.0                    */
/*   I4 42 -> BOOL = -1 (TRUE)   BSTR "42" -> I4 = 42                   */
/*   BSTR "abc" -> I4 = 0x80028CA0 (DISP_E_TYPEMISMATCH)                */
/*   R8 3.7 -> I4 = 4  (ROUNDS to nearest, it does not truncate)        */
/*   BOOL true -> I4 = -1        BOOL true -> BSTR = "-1"               */
/* ================================================================== */

#define PS_VT_I4    3u
#define PS_VT_R8    5u
#define PS_VT_BOOL  11u
#define PS_VT_UI4   19u
#define PS_VT_BSTR  8u

typedef struct {
    unsigned int Vt;
    long I4;                 /* VT_I4 value, or the BOOL value (-1 / 0) */
    double R8;
    const char* Str;         /* ANSI view of a BSTR payload */
} PS_SRC;

static void PsFormatLong(long v, char* out, unsigned long cap)
{
    char tmp[24];
    int n = 0;
    unsigned long long u;
    int neg = (v < 0);
    u = neg ? (unsigned long long)(-(long long)v) : (unsigned long long)v;
    do { tmp[n++] = (char)('0' + (int)(u % 10ull)); u /= 10ull; } while (u != 0 && n < 20);
    {
        unsigned long i = 0;
        if (neg && i + 1 < cap) { out[i++] = '-'; }
        while (n > 0 && i + 1 < cap) { out[i++] = tmp[--n]; }
        out[i] = 0;
    }
}

static int PsParseLong(const char* s, long* out)
{
    long v = 0;
    int neg = 0;
    int any = 0;
    if (s == 0) { return 0; }
    while (*s == ' ' || *s == '\t') { s++; }
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; any = 1; }
    while (*s == ' ' || *s == '\t') { s++; }
    if (!any || *s != 0) { return 0; }
    *out = neg ? -v : v;
    return 1;
}

/* Returns 0 on success, or the measured HRESULT for the failure paths. */
unsigned long
PsChangeType(const PS_SRC* Src, unsigned int DstVt, long* OutI4, double* OutR8,
             int* OutBool, char* OutStr, unsigned long OutStrCap)
{
    long asLong = 0;
    if (Src == 0) {
        return 0x80070057ul;
    }
    /* normalise the source to a long when it has one */
    if (Src->Vt == PS_VT_I4) {
        asLong = Src->I4;
    } else if (Src->Vt == PS_VT_BOOL) {
        asLong = Src->I4;                /* MEASURED: BOOL -> I4 gives -1 / 0 */
    } else if (Src->Vt == PS_VT_R8) {
        /* MEASURED: 3.7 -> 4, so it ROUNDS rather than truncating */
        asLong = (long)(Src->R8 >= 0 ? Src->R8 + 0.5 : Src->R8 - 0.5);
    } else if (Src->Vt == PS_VT_BSTR) {
        if (!PsParseLong(Src->Str, &asLong)) {
            return 0x80028CA0ul;         /* DISP_E_TYPEMISMATCH */
        }
    } else {
        return 0x80028CA0ul;
    }

    switch (DstVt) {
    case PS_VT_I4:
        if (OutI4 != 0) { *OutI4 = asLong; }
        return 0;
    case PS_VT_UI4:
        if (asLong < 0) {
            return 0x80070216ul;         /* MEASURED: negative -> UI4 overflows */
        }
        if (OutI4 != 0) { *OutI4 = asLong; }
        return 0;
    case PS_VT_R8:
        if (OutR8 != 0) { *OutR8 = (double)asLong; }
        return 0;
    case PS_VT_BOOL:
        if (OutBool != 0) { *OutBool = (asLong != 0) ? -1 : 0; }
        return 0;
    case PS_VT_BSTR:
        if (OutStr != 0) { PsFormatLong(asLong, OutStr, OutStrCap); }
        return 0;
    default:
        return 0x80028CA0ul;
    }
}

/* ================================================================== */
/* Part 5: PropVariantCompareEx, the measured part.                    */
/*                                                                     */
/* MEASURED (PVCU_DEFAULT):                                            */
/*   I4 42 vs 42 = 0 ; 42 vs 43 = -1 ; 43 vs 42 = 1                    */
/*   BSTR "abc" vs "abd" = -1 (with PVCF_DEFAULT and with PVCF_USESTRCMP)*/
/*   EMPTY vs I4 (default) = -1   (an empty value sorts FIRST)          */
/*   EMPTY vs I4 (PVCF_TREATEMPTYASGREATERTHAN=1) = +1                  */
/*   I4 vs EMPTY (same flag) = -1                                       */
/* ================================================================== */

#define PS_VT_EMPTY2 0u
#define PS_VT_NULL2  1u
#define PS_PVCF_TREATEMPTYASGREATERTHAN 1u

static int PsStrCmp(const char* a, const char* b)
{
    if (a == 0) { a = ""; }
    if (b == 0) { b = ""; }
    while (*a != 0 && *a == *b) { a++; b++; }
    if ((unsigned char)*a < (unsigned char)*b) { return -1; }
    if ((unsigned char)*a > (unsigned char)*b) { return 1; }
    return 0;
}

/* Returns -1, 0 or 1, or 0x7FFFFFFF when the pair is not in the measured set. */
int
PsCompare(unsigned int VtA, long I4A, const char* StrA,
           unsigned int VtB, long I4B, const char* StrB, unsigned long Flags)
{
    int aEmpty = (VtA == PS_VT_EMPTY2 || VtA == PS_VT_NULL2);
    int bEmpty = (VtB == PS_VT_EMPTY2 || VtB == PS_VT_NULL2);

    if (aEmpty && bEmpty) {
        return 0;
    }
    if (aEmpty) {
        return ((Flags & PS_PVCF_TREATEMPTYASGREATERTHAN) != 0u) ? 1 : -1;
    }
    if (bEmpty) {
        return ((Flags & PS_PVCF_TREATEMPTYASGREATERTHAN) != 0u) ? -1 : 1;
    }
    if (VtA == 3u && VtB == 3u) {
        if (I4A < I4B) { return -1; }
        if (I4A > I4B) { return 1; }
        return 0;
    }
    if (VtA == 8u && VtB == 8u) {
        return PsStrCmp(StrA, StrB);
    }
    return 0x7FFFFFFF;
}

/* MEASURED: InitPropVariantFromStringVector always produces vt = 0x101F (VT_VECTOR|VT_LPWSTR)
 * and cElems = the requested count. A NULL source vector is accepted, and the ELEMENTS come back
 * as NULL POINTERS - not empty strings ("(null),(null),(null)" with cElems = 3). LastError is left
 * alone. This is the string counterpart of the Int32 rule, but the filler differs: zeros there,
 * null pointers here. */
unsigned long
PsInitStringVector(const char* const* Values, unsigned long Count, unsigned short* OutVt,
                   unsigned long* OutCount, char* OutJoined, unsigned long OutCap)
{
    unsigned long i;
    unsigned long w = 0;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x101Fu;
    *OutCount = Count;
    for (i = 0; i < Count; i++) {
        const char* s = (Values == 0) ? 0 : Values[i];
        if (i > 0 && w + 1 < OutCap) { OutJoined[w++] = '|'; }
        if (s == 0) {
            const char* mark = "<null>";
            while (*mark != 0 && w + 1 < OutCap) { OutJoined[w++] = *mark++; }
        } else {
            while (*s != 0 && w + 1 < OutCap) { OutJoined[w++] = *s++; }
        }
    }
    if (OutJoined != 0 && OutCap > 0) { OutJoined[w] = 0; }
    return 0;
}

/* ================================================================== */
/* Part 7: the InitPropVariantFrom* family has THREE different NULL     */
/* policies, which is the reason each one has to be measured:           */
/*                                                                     */
/*   FromInt32Vector(NULL, 3)  -> S_OK, elements [0,0,0]                */
/*   FromStringVector(NULL, 3) -> S_OK, elements [NULL,NULL,NULL]       */
/*   FromBuffer(NULL, 5)       -> ACCESS VIOLATION (0xC0000005)         */
/*   FromCLSID(NULL)           -> ACCESS VIOLATION                      */
/*                                                                     */
/* MEASURED for the two modelled here:                                  */
/*   FromBuffer(data, 5)        -> S_OK, vt = 0x1011 (VT_VECTOR|VT_UI1) */
/*   FromBuffer(data, 0)        -> S_OK, vt = 0x1011, cElems = 0        */
/*   FromBuffer(NULL, 0)        -> S_OK, vt = 0x1011, cElems = 0        */
/*   FromCLSID(&guid)           -> S_OK, vt = 0x0048 (VT_CLSID), a copy  */
/*                                                                     */
/* The crash cases cannot appear in a differential test - the real call */
/* kills the process before anything can be compared - so they are      */
/* recorded here and the model returns E_INVALIDARG instead of         */
/* pretending to crash.                                                 */
/* ================================================================== */

unsigned long
PsInitBuffer(const unsigned char* Data, unsigned long Len, unsigned short* OutVt,
             unsigned long* OutCount, unsigned char* OutBytes, unsigned long OutCap)
{
    unsigned long i;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    if (Data == 0 && Len > 0) {
        return 0x80070057ul;    /* the REAL function raises an access violation here */
    }
    *OutVt = 0x1011u;           /* VT_VECTOR | VT_UI1 */
    *OutCount = Len;
    for (i = 0; i < Len && i < OutCap; i++) {
        OutBytes[i] = Data[i];
    }
    return 0;
}

unsigned long
PsInitClsid(const unsigned char* Guid, unsigned short* OutVt, unsigned char* OutGuid)
{
    unsigned long i;
    if (OutVt == 0 || Guid == 0) {
        return 0x80070057ul;    /* the REAL function raises an access violation on a NULL CLSID */
    }
    *OutVt = 0x0048u;           /* VT_CLSID */
    for (i = 0; i < 16; i++) {
        OutGuid[i] = Guid[i];
    }
    return 0;
}

/* MEASURED, and the pattern is now clear across the whole family:
 *   SCALAR initialisers (FromBuffer, FromCLSID, FromFileTime) RAISE AN ACCESS VIOLATION on NULL;
 *   VECTOR initialisers all accept NULL, but the filler depends on the element type:
 *       FromInt32Vector   -> zeros
 *       FromUInt32Vector  -> zeros
 *       FromFileTimeVector-> zero FILETIMEs
 *       FromBooleanVector -> zero BOOLs
 *       FromStringVector  -> NULL POINTERS (not empty strings)
 * The vt values measured here: FileTime 0x0040, FileTimeVector 0x1040, BooleanVector 0x100B,
 * UInt32Vector 0x1013. LastError is left alone in every case. */
unsigned long
PsInitFileTime(unsigned long Lo, unsigned long Hi, unsigned short* OutVt,
               unsigned long* OutLo, unsigned long* OutHi)
{
    if (OutVt == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x0040u;   /* VT_FILETIME */
    if (OutLo != 0) { *OutLo = Lo; }
    if (OutHi != 0) { *OutHi = Hi; }
    return 0;
}

unsigned long
PsInitFileTimeVector(const unsigned long* Pairs, unsigned long Count, unsigned short* OutVt,
                     unsigned long* OutCount, unsigned long* OutPairs, unsigned long OutCap)
{
    unsigned long i;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x1040u;
    *OutCount = Count;
    for (i = 0; i < Count && i * 2 + 1 < OutCap; i++) {
        OutPairs[i * 2] = (Pairs == 0) ? 0 : Pairs[i * 2];
        OutPairs[i * 2 + 1] = (Pairs == 0) ? 0 : Pairs[i * 2 + 1];
    }
    return 0;
}

unsigned long
PsInitUInt32Vector(const unsigned long* Values, unsigned long Count, unsigned short* OutVt,
                   unsigned long* OutCount, unsigned long* OutValues, unsigned long OutCap)
{
    unsigned long i;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x1013u;
    *OutCount = Count;
    for (i = 0; i < Count && i < OutCap; i++) {
        OutValues[i] = (Values == 0) ? 0 : Values[i];
    }
    return 0;
}

unsigned long
PsInitBooleanVector(const long* Values, unsigned long Count, unsigned short* OutVt,
                    unsigned long* OutCount, long* OutValues, unsigned long OutCap)
{
    unsigned long i;
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = 0x100Bu;
    *OutCount = Count;
    for (i = 0; i < Count && i < OutCap; i++) {
        OutValues[i] = (Values == 0) ? 0 : Values[i];
    }
    return 0;
}

/* MEASURED and PREDICTED: the "vector initialisers accept a NULL source and zero-fill" rule,
 * guessed from FromUInt32Vector/FromFileTimeVector, held for all four of these:
 *   DoubleVector vt=0x1005   Int16Vector vt=0x1002
 *   Int64Vector  vt=0x1014   UInt64Vector vt=0x1015
 * with [1.5,-2.25] -> [1.5,-2.25], {11,-12} -> {11,-12}, {111,-112}, {211,212}, and NULL -> zeros
 * in every case, cElems always equal to the requested count.
 *
 * MEASURED too: PropVariantToStringAlloc(VT_I4 42) returns S_OK, the string "42", and sets
 * LastError to 0 (unlike most of this library, which leaves it alone). */
unsigned long
PsInitVectorMeta(unsigned short Vt, unsigned long Count, unsigned short* OutVt, unsigned long* OutCount)
{
    if (OutVt == 0 || OutCount == 0) {
        return 0x80070057ul;
    }
    *OutVt = Vt;
    *OutCount = Count;
    return 0;
}

int
PsBytesAreZero(const void* P, unsigned long N)
{
    const unsigned char* p = (const unsigned char*)P;
    unsigned long i;
    if (p == 0) {
        return 1;
    }
    for (i = 0; i < N; i++) {
        if (p[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/* MEASURED: PropVariantToStringAlloc on VT_I4 formats the decimal value and sets LastError to 0. */
unsigned long
PsToStringAlloc(long Value, char* Out, unsigned long OutCap)
{
    char tmp[24];
    int n = 0;
    unsigned long long u;
    int neg = (Value < 0);
    unsigned long i2 = 0;
    if (Out == 0 || OutCap == 0) {
        return 0x80070057ul;
    }
    u = neg ? (unsigned long long)(-(long long)Value) : (unsigned long long)Value;
    do { tmp[n++] = (char)('0' + (int)(u % 10ull)); u /= 10ull; } while (u != 0 && n < 20);
    if (neg && i2 + 1 < OutCap) { Out[i2++] = '-'; }
    while (n > 0 && i2 + 1 < OutCap) { Out[i2++] = tmp[--n]; }
    Out[i2] = 0;
    return 0;
}

/* MEASURED: PropVariantToStringAlloc across types.
 *   VT_I4   -7        -> "-7"            and LastError is set to 0
 *   VT_UI4  4294967295-> "4294967295"    and LastError is set to 0
 *   VT_BOOL true      -> "-1"            and LastError is set to 0
 *   VT_BOOL false     -> "0"             and LastError is set to 0
 *   VT_R8   3.5       -> "3.5"           and LastError is set to 0
 *   VT_R8   0.1       -> "0.1"           and LastError is set to 0
 *   VT_EMPTY          -> ""              LastError NOT touched
 *   VT_BSTR "xy"      -> "xy"            LastError NOT touched
 *   VT_LPWSTR "zw"    -> "zw"            LastError NOT touched
 * So the numeric paths go through a formatting routine that clobbers LastError, while the
 * pass-through paths do not. That distinction is only visible if LastError is poisoned first. */
#include <stdio.h>

#define PS_TSA_I4   0
#define PS_TSA_UI4  1
#define PS_TSA_BOOL 2
#define PS_TSA_R8   3
#define PS_TSA_EMPTY 4
#define PS_TSA_STR  5

unsigned long
PsToStringAlloc2(int Kind, long I4, unsigned long U4, double R8, const char* Str,
                 char* Out, unsigned long OutCap, int* TouchesLastError)
{
    if (Out == 0 || OutCap == 0) {
        return 0x80070057ul;
    }
    Out[0] = 0;
    if (TouchesLastError != 0) { *TouchesLastError = 0; }
    switch (Kind) {
    case PS_TSA_I4:
        PsFormatLong(I4, Out, OutCap);
        if (TouchesLastError != 0) { *TouchesLastError = 1; }
        return 0;
    case PS_TSA_UI4:
        {
            char tmp[24];
            int n = 0;
            unsigned long v = U4;
            do { tmp[n++] = (char)('0' + (int)(v % 10u)); v /= 10u; } while (v != 0 && n < 20);
            { unsigned long i = 0; while (n > 0 && i + 1 < OutCap) { Out[i++] = tmp[--n]; } Out[i] = 0; }
        }
        if (TouchesLastError != 0) { *TouchesLastError = 1; }
        return 0;
    case PS_TSA_BOOL:
        PsFormatLong((I4 != 0) ? -1 : 0, Out, OutCap);
        if (TouchesLastError != 0) { *TouchesLastError = 1; }
        return 0;
    case PS_TSA_R8:
        snprintf(Out, (size_t)OutCap, "%g", R8);
        if (TouchesLastError != 0) { *TouchesLastError = 1; }
        return 0;
    case PS_TSA_EMPTY:
        return 0;
    case PS_TSA_STR:
        if (Str != 0) {
            unsigned long i = 0;
            while (Str[i] != 0 && i + 1 < OutCap) { Out[i] = Str[i]; i++; }
            Out[i] = 0;
        }
        return 0;
    default:
        return 0x80028CA0ul;
    }
}

/* ================================================================== */
/* Part 11: PropVariantToInt32 / PropVariantToUInt32.                   */
/*                                                                     */
/* MEASURED:                                                           */
/*   ToI32 I4 42    -> 42          ToI32 UI4 4294967295 -> 0x80070216   */
/*   ToI32 R8 3.7   -> 4 (rounds)  ToI32 BOOL true      -> -1           */
/*   ToI32 EMPTY    -> 0, S_OK     ToI32 BSTR "42"      -> 42           */
/*   ToI32 BSTR "abc" -> 0x80028CA0                                     */
/*   ToU32 I4 -1    -> 0x80070216  ToU32 UI4 max        -> 4294967295   */
/*   ToU32 I4 42    -> 42                                               */
/*                                                                     */
/* Two details that matter:                                           */
/*   - LastError is NOT touched on either success or failure (unlike    */
/*     PropVariantToStringAlloc, which clobbers it on the numeric path);*/
/*   - on FAILURE the out parameter is still written, and it is 0.      */
/* ================================================================== */

unsigned long
PsToInt32(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, long* Out)
{
    long v = 0;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) {          /* VT_EMPTY / VT_NULL -> 0, and NOT an error */
        return 0;
    }
    if (Vt == 3u) { v = I4; }
    else if (Vt == 19u) {                /* VT_UI4 -> overflow above LONG_MAX */
        if (U4 > 0x7FFFFFFFul) {
            return 0x80070216ul;
        }
        v = (long)U4;
    }
    else if (Vt == 5u) { v = (long)(R8 >= 0 ? R8 + 0.5 : R8 - 0.5); }   /* rounds */
    else if (Vt == 11u) { v = (I4 != 0) ? -1 : 0; }
    else if (Vt == 8u) {
        if (!PsParseLong(Str, &v)) {
            return 0x80028CA0ul;
        }
    }
    else {
        return 0x80028CA0ul;
    }
    *Out = v;
    return 0;
}

unsigned long
PsToUInt32(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, unsigned long* Out)
{
    (void)R8;
    (void)Str;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) {
        return 0;
    }
    if (Vt == 3u) {
        if (I4 < 0) {
            return 0x80070216ul;         /* MEASURED: a negative I4 overflows */
        }
        *Out = (unsigned long)I4;
        return 0;
    }
    if (Vt == 19u) {
        *Out = U4;
        return 0;
    }
    return 0x80028CA0ul;
}

/* ================================================================== */
#include <stdlib.h>   /* strtod */

/* Part 12: PropVariantToBoolean / PropVariantToDouble.                 */
/*                                                                     */
/* MEASURED:                                                           */
/*   ToBool I4 42 -> 1 (TRUE is 1 HERE, not -1 as in VT_BOOL!)          */
/*   ToBool I4 0 / EMPTY -> 0, S_OK                                    */
/*   ToBool R8 0.5 -> 1        ToBool BSTR "true" -> 1                  */
/*   ToBool BSTR "abc" -> 0x80020005 (DISP_E_TYPEMISMATCH) AND LastError */
/*                        becomes 0 - the only case so far that does    */
/*   ToDbl  I4 42 -> 42.0      UI4 max -> 4294967295.0                  */
/*   ToDbl  R8 3.7 -> 3.7      EMPTY -> 0, S_OK                         */
/*   ToDbl  BSTR "1.5" -> 1.5  BSTR "abc" -> 0x80028CA0                 */
/*                                                                     */
/* So ToBoolean does NOT reuse ToInt32's failure code, and its TRUE is  */
/* the BOOL 1 rather than the VARIANT_BOOL -1. Both would be wrong if   */
/* generalised from the previous round.                                 */
/* ================================================================== */

static int PsStrEqNoCase(const char* a, const char* b)
{
    while (*a != 0 && *b != 0) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') { ca = (char)(ca - 'A' + 'a'); }
        if (cb >= 'A' && cb <= 'Z') { cb = (char)(cb - 'A' + 'a'); }
        if (ca != cb) { return 0; }
        a++; b++;
    }
    return *a == *b;
}

/* Returns 0 on success or the measured HRESULT. *LastErrorZeroed is set when the real call
 * leaves LastError at 0 rather than leaving it untouched. */
unsigned long
PsToBoolean(unsigned int Vt, long I4, double R8, const char* Str, long* Out, int* LastErrorZeroed)
{
    if (Out == 0) {
        return 0x80070057ul;
    }
    if (LastErrorZeroed != 0) { *LastErrorZeroed = 0; }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) { return 0; }          /* EMPTY / NULL -> FALSE, not an error */
    if (Vt == 3u || Vt == 11u) { *Out = (I4 != 0) ? 1 : 0; return 0; }   /* TRUE is 1 here */
    if (Vt == 5u) { *Out = (R8 != 0.0) ? 1 : 0; return 0; }
    if (Vt == 8u) {
        if (PsStrEqNoCase(Str, "true")) { *Out = 1; return 0; }
        if (PsStrEqNoCase(Str, "false")) { *Out = 0; return 0; }
        if (LastErrorZeroed != 0) { *LastErrorZeroed = 1; }
        return 0x80020005ul;
    }
    return 0x80020005ul;
}

unsigned long
PsToDouble(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, double* Out)
{
    char* end = 0;
    double parsed;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0.0;
    if (Vt == 0u || Vt == 1u) { return 0; }
    if (Vt == 3u) { *Out = (double)I4; return 0; }
    if (Vt == 19u) { *Out = (double)U4; return 0; }
    if (Vt == 5u) { *Out = R8; return 0; }
    if (Vt == 8u) {
        if (Str == 0) { return 0x80028CA0ul; }
        parsed = strtod(Str, &end);
        if (end == Str || (end != 0 && *end != 0)) {
            return 0x80028CA0ul;
        }
        *Out = parsed;
        return 0;
    }
    return 0x80028CA0ul;
}

/* ================================================================== */
/* Part 13: PropVariantToInt64 / ToUInt64 and the element getters.      */
/*                                                                     */
/* MEASURED:                                                           */
/*   ToI64 I4 -7 -> -7   UI4 4294967295 -> 4294967295 (NO overflow,      */
/*   unlike ToInt32!)    R8 3.7 -> 4     EMPTY -> 0     BSTR "42" -> 42 */
/*   ToU64 I4 -1 -> 0x80070216   UI4 max -> 4294967295                  */
/*   GetStringElem(vector,1) -> "bb"; (vector,2) -> 0x80070057, out NULL */
/*   GetDoubleElem(vector,0) -> 1.5; (vector,2) -> 0x80070057, out 0     */
/*   GetDoubleElem(scalar,0) -> 7.5   (a scalar behaves as one element)  */
/* ================================================================== */

unsigned long
PsToInt64(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, long long* Out)
{
    long long v = 0;
    long tmp = 0;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) { return 0; }
    if (Vt == 3u) { v = (long long)I4; }
    else if (Vt == 19u) { v = (long long)U4; }      /* MEASURED: no overflow for a 64-bit target */
    else if (Vt == 5u) { v = (long long)(R8 >= 0 ? R8 + 0.5 : R8 - 0.5); }
    else if (Vt == 11u) { v = (I4 != 0) ? -1 : 0; }
    else if (Vt == 8u) {
        if (!PsParseLong(Str, &tmp)) {
            return 0x80028CA0ul;
        }
        v = (long long)tmp;
    }
    else {
        return 0x80028CA0ul;
    }
    *Out = v;
    return 0;
}

unsigned long
PsToUInt64(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, unsigned long long* Out)
{
    (void)R8;
    (void)Str;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) { return 0; }
    if (Vt == 3u) {
        if (I4 < 0) {
            return 0x80070216ul;
        }
        *Out = (unsigned long long)I4;
        return 0;
    }
    if (Vt == 19u) {
        *Out = (unsigned long long)U4;
        return 0;
    }
    return 0x80028CA0ul;
}

/* Returns 0 and copies into Out, or 0x80070057 when the index is out of range (Out then "" ). */
unsigned long
PsGetStringElem(unsigned int Vt, unsigned long CElems, unsigned long Index,
                const char* const* Elems, char* Out, unsigned long OutCap)
{
    if (Out == 0 || OutCap == 0) {
        return 0x80070057ul;
    }
    Out[0] = 0;
    if (Index >= PsElementCount(Vt, CElems)) {
        return 0x80070057ul;
    }
    if (Elems != 0) {
        const char* s = Elems[Index];
        unsigned long i = 0;
        if (s != 0) {
            while (s[i] != 0 && i + 1 < OutCap) { Out[i] = s[i]; i++; }
        }
        Out[i] = 0;
    }
    return 0;
}

unsigned long
PsGetDoubleElem(unsigned int Vt, unsigned long CElems, double ScalarValue,
                const double* Elems, unsigned long Index, double* Out)
{
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0.0;
    if (Index >= PsElementCount(Vt, CElems)) {
        return 0x80070057ul;
    }
    if ((Vt & 0x1000u) != 0u) {
        *Out = (Elems == 0) ? 0.0 : Elems[Index];
    } else {
        *Out = ScalarValue;
    }
    return 0;
}

/* ================================================================== */
/* Part 14: PropVariantToInt16 / ToUInt16 and the remaining getters.    */
/*                                                                     */
/* MEASURED (LastError untouched everywhere):                           */
/*   ToI16 32767 ok, -32768 ok, EMPTY -> 0                             */
/*   ToI16 32768 -> 0x80070216, out 0     (positive overflow)          */
/*   ToI16 -32769 -> 0x80070216, out 0    (negative overflow)          */
/*   ToU16 65535 ok ; 65536 -> 0x80070216 ; -1 -> 0x80070216           */
/*   GetInt16Elem[1] -> -12 ; [2] -> 0x80070057, out 0                 */
/*   GetInt64Elem[1] -> -112 ; [2] -> 0x80070057, out 0                */
/*                                                                     */
/* So the 16-bit conversions DO overflow, unlike the 64-bit ones, and   */
/* the boundary is inclusive at both ends (32767 and -32768 are fine).  */
/* ================================================================== */

unsigned long
PsToInt16(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, long* Out)
{
    long v = 0;
    long parsed = 0;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) { return 0; }
    if (Vt == 3u) { v = I4; }
    else if (Vt == 19u) {
        if (U4 > 0x7FFFul) { return 0x80070216ul; }
        v = (long)U4;
    }
    else if (Vt == 5u) { v = (long)(R8 >= 0 ? R8 + 0.5 : R8 - 0.5); }
    else if (Vt == 11u) { v = (I4 != 0) ? -1 : 0; }
    else if (Vt == 8u) {
        if (!PsParseLong(Str, &parsed)) { return 0x80028CA0ul; }
        v = parsed;
    }
    else { return 0x80028CA0ul; }
    if (v < -32768 || v > 32767) {
        return 0x80070216ul;         /* MEASURED: both ends overflow */
    }
    *Out = v;
    return 0;
}

unsigned long
PsToUInt16(unsigned int Vt, long I4, unsigned long U4, double R8, const char* Str, unsigned long* Out)
{
    long v = 0;
    long parsed = 0;
    if (Out == 0) {
        return 0x80070057ul;
    }
    *Out = 0;
    if (Vt == 0u || Vt == 1u) { return 0; }
    if (Vt == 3u) { v = I4; }
    else if (Vt == 19u) { v = (long)U4; }
    else if (Vt == 5u) { v = (long)(R8 >= 0 ? R8 + 0.5 : R8 - 0.5); }
    else if (Vt == 11u) { v = (I4 != 0) ? -1 : 0; }
    else if (Vt == 8u) {
        if (!PsParseLong(Str, &parsed)) { return 0x80028CA0ul; }
        v = parsed;
    }
    else { return 0x80028CA0ul; }
    if (v < 0 || v > 65535) {
        return 0x80070216ul;
    }
    *Out = (unsigned long)v;
    return 0;
}

/* Shared range decision for every PropVariantGet*Elem: a scalar behaves as one element, a
 * vector uses cElems, and EMPTY/NULL have none. */
int
PsElemInRange(unsigned int Vt, unsigned long CElems, unsigned long Index)
{
    return Index < PsElementCount(Vt, CElems);
}

/* MEASURED: PropVariantGetBooleanElem differs from the other getters in ONE way - on an
 * out-of-range index it returns 0x80070057 but leaves the output UNTOUCHED (it stayed 12345),
 * while GetInt16Elem/GetInt64Elem/GetFileTimeElem wrote 0.
 *
 * MEASURED: PropVariantToStringWithDefault only passes STRINGS through. A VT_I4 gives the
 * DEFAULT, not "42"; VT_EMPTY gives the default; VT_BSTR gives its own text. */
unsigned long
PsGetBoolElem(unsigned int Vt, unsigned long CElems, unsigned long Index, int* Out, int ValueIfInRange)
{
    if (Out == 0) {
        return 0x80070057ul;
    }
    if (Index >= PsElementCount(Vt, CElems)) {
        return 0x80070057ul;         /* Out is NOT written */
    }
    *Out = ValueIfInRange;
    return 0;
}

const char*
PsToStringWithDefault(unsigned int Vt, const char* Str, const char* Default)
{
    if ((Vt == 8u || Vt == 31u) && Str != 0) {
        return Str;
    }
    return Default;
}

/* ================================================================== */
/* Part 17: PropVariantToStringAlloc for FILETIME, CLSID and 64-bit.    */
/*                                                                     */
/* MEASURED:                                                           */
/*   VT_FILETIME -> "2024/01/02:03:04:05.000"  (SLASHES in the date and */
/*      a COLON before the time - not ISO 8601) and LastError becomes 0 */
/*   VT_CLSID    -> "{B232B5FB-448B-4B54-9BE6-83C62B10C71E}" UPPERCASE, */
/*      and LastError is NOT touched                                   */
/*   VT_UI8 / VT_I8 / VT_I2 -> plain decimal, LastError becomes 0       */
/* ================================================================== */

unsigned long PsFormatClsid(const unsigned char* Guid, char* Out, unsigned long OutCap);

/* Days since 1970-01-01 -> civil date (Howard Hinnant's algorithm). */
static void PsCivilFromDays(long long z, int* y, int* m, int* d)
{
    long long era, doe, yoe, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    *y = (int)(yoe + era * 400);
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp + (mp < 10 ? 3 : -9));
    if (*m <= 2) { (*y)++; }
}

static void PsZ2(char* out, unsigned long v)
{
    out[0] = (char)('0' + (int)((v / 10) % 10));
    out[1] = (char)('0' + (int)(v % 10));
}

/* YYYY/MM/DD:HH:MM:SS.mmm  - MEASURED format, checked against the real function. */
unsigned long
PsFormatFileTime(unsigned long long Ft, char* Out, unsigned long OutCap)
{
    unsigned long long ticks = Ft;
    unsigned long long days = ticks / 864000000000ull;
    unsigned long long rem = ticks % 864000000000ull;
    unsigned long long ms = rem % 10000000ull;
    unsigned long secs = (unsigned long)(rem / 10000000ull);
    int y = 0, m = 0, d = 0;
    unsigned long w = 0;
    if (Out == 0 || OutCap < 25) { return 0x80070057ul; }
    PsCivilFromDays((long long)days - 134774, &y, &m, &d);
    Out[w++] = (char)('0' + (y / 1000) % 10);
    Out[w++] = (char)('0' + (y / 100) % 10);
    Out[w++] = (char)('0' + (y / 10) % 10);
    Out[w++] = (char)('0' + y % 10);
    Out[w++] = '/';
    PsZ2(Out + w, (unsigned long)m); w += 2;
    Out[w++] = '/';
    PsZ2(Out + w, (unsigned long)d); w += 2;
    Out[w++] = ':';
    PsZ2(Out + w, (secs / 3600u) % 24u); w += 2;
    Out[w++] = ':';
    PsZ2(Out + w, (secs / 60u) % 60u); w += 2;
    Out[w++] = ':';
    PsZ2(Out + w, secs % 60u); w += 2;
    Out[w++] = '.';
    Out[w++] = (char)('0' + (int)((ms / 100) % 10));
    Out[w++] = (char)('0' + (int)((ms / 10) % 10));
    Out[w++] = (char)('0' + (int)(ms % 10));
    Out[w] = 0;
    return 0;
}

static const char PsHexUpper[] = "0123456789ABCDEF";

/* {XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX} - MEASURED as UPPERCASE with braces. */
unsigned long
PsFormatClsid(const unsigned char* Guid, char* Out, unsigned long OutCap)
{
    unsigned long w = 0;
    int i;
    if (Out == 0 || Guid == 0 || OutCap < 39) { return 0x80070057ul; }
    Out[w++] = '{';
    /* The first three GUID fields are little-endian in memory, so they must be assembled and then
     * printed; formatting the raw bytes in order produces a byte-swapped GUID (the harness caught
     * exactly that). */
    {
        unsigned long d1 = (unsigned long)Guid[0] | ((unsigned long)Guid[1] << 8)
                         | ((unsigned long)Guid[2] << 16) | ((unsigned long)Guid[3] << 24);
        unsigned int d2 = (unsigned int)Guid[4] | ((unsigned int)Guid[5] << 8);
        unsigned int d3 = (unsigned int)Guid[6] | ((unsigned int)Guid[7] << 8);
        int shift;
        for (shift = 28; shift >= 0; shift -= 4) { Out[w++] = PsHexUpper[(d1 >> shift) & 0xF]; }
        Out[w++] = '-';
        for (shift = 12; shift >= 0; shift -= 4) { Out[w++] = PsHexUpper[(d2 >> shift) & 0xF]; }
        Out[w++] = '-';
        for (shift = 12; shift >= 0; shift -= 4) { Out[w++] = PsHexUpper[(d3 >> shift) & 0xF]; }
        Out[w++] = '-';
        for (i = 8; i < 10; i++) {
            Out[w++] = PsHexUpper[(Guid[i] >> 4) & 0xF];
            Out[w++] = PsHexUpper[Guid[i] & 0xF];
        }
        Out[w++] = '-';
        for (i = 10; i < 16; i++) {
            Out[w++] = PsHexUpper[(Guid[i] >> 4) & 0xF];
            Out[w++] = PsHexUpper[Guid[i] & 0xF];
        }
    }
    Out[w++] = '}';
    Out[w] = 0;
    return 0;
}

/* Plain decimal for the 64-bit and 16-bit integer forms. */
unsigned long
PsFormatInt64(long long Value, char* Out, unsigned long OutCap)
{
    char tmp[24];
    int n = 0;
    unsigned long long u;
    int neg = (Value < 0);
    unsigned long i = 0;
    if (Out == 0 || OutCap == 0) { return 0x80070057ul; }
    u = neg ? (unsigned long long)(-Value) : (unsigned long long)Value;
    do { tmp[n++] = (char)('0' + (int)(u % 10ull)); u /= 10ull; } while (u != 0 && n < 20);
    if (neg) { Out[i++] = '-'; }
    while (n > 0 && i + 1 < OutCap) { Out[i++] = tmp[--n]; }
    Out[i] = 0;
    return 0;
}

/* ================================================================== */
/* Part 18: PropVariantToStrRet.                                       */
/*                                                                     */
/* MEASURED (uType is always 0 = STRRET_WSTR and the call always       */
/* returns S_OK):                                                      */
/*   BSTR "xy"  -> "xy"   LastError NOT touched                        */
/*   LPWSTR "zw"-> "zw"   LastError NOT touched                        */
/*   VT_I4 42   -> "42"   LastError SET TO 0                           */
/*   VT_EMPTY   -> ""     LastError SET TO 0                           */
/*                                                                     */
/* NOTE the contrast with PropVariantToStringWithDefault, which does    */
/* NOT convert an VT_I4 (it returns the default). Two functions with    */
/* almost the same name behave differently on the same input.          */
/* ================================================================== */

unsigned long
PsToStrRet(unsigned int Vt, long I4, const char* Str, char* Out, unsigned long OutCap,
           int* LastErrorZeroed)
{
    unsigned long i = 0;
    if (Out == 0 || OutCap == 0) {
        return 0x80070057ul;
    }
    Out[0] = 0;
    if (LastErrorZeroed != 0) { *LastErrorZeroed = 0; }
    if (Vt == 8u || Vt == 31u) {                 /* BSTR / LPWSTR pass through */
        if (Str != 0) {
            while (Str[i] != 0 && i + 1 < OutCap) { Out[i] = Str[i]; i++; }
        }
        Out[i] = 0;
        return 0;
    }
    if (Vt == 0u || Vt == 1u) {                  /* EMPTY / NULL -> empty string */
        if (LastErrorZeroed != 0) { *LastErrorZeroed = 1; }
        return 0;
    }
    if (Vt == 3u) {                              /* VT_I4 IS converted here */
        PsFormatLong(I4, Out, OutCap);
        if (LastErrorZeroed != 0) { *LastErrorZeroed = 1; }
        return 0;
    }
    return 0x80028CA0ul;
}

/* ================================================================== */
/* Part 19: InitPropVariantFromGUIDAsString / FromStringAsVector.      */
/*                                                                     */
/* MEASURED:                                                           */
/*   FromGUIDAsString(&guid) -> S_OK, vt = 0x001F (VT_LPWSTR) and the    */
/*      text is "{B156432C-3CBE-4319-8F02-46920003B876}" - UPPERCASE     */
/*      with braces, i.e. exactly the same form PsFormatClsid produces.  */
/*      LastError is NOT touched.                                        */
/*   FromStringAsVector(L"abc") -> S_OK, vt = 0x101F, cElems = 1 (ONE     */
/*      element holding the whole string - NOT one element per           */
/*      character), [0] = "abc". LastError is NOT touched.               */
/*   FromStringAsVector(L"")    -> S_OK, vt = 0x101F, cElems = 0.         */
/* ================================================================== */

unsigned long
PsGUIDAsString(const unsigned char* Guid, unsigned short* OutVt, char* Out, unsigned long OutCap)
{
    unsigned long hr = PsFormatClsid(Guid, Out, OutCap);
    if (hr != 0) {
        return hr;
    }
    if (OutVt != 0) { *OutVt = 0x001Fu; }   /* VT_LPWSTR, not VT_CLSID */
    return 0;
}

/* The vector holds ONE element for a non-empty string, and none for an empty one. */
unsigned long
PsStringAsVectorCount(const char* Str)
{
    if (Str == 0 || Str[0] == 0) {
        return 0ul;
    }
    return 1ul;
}

/* ================================================================== */
/* Part 20: the vector element round trip.                             */
/*                                                                     */
/* MEASURED:                                                           */
/*   FromPropVariantVectorElem(vector I4 {7,8,9}, 1) -> S_OK, vt=0x0003, 8 */
/*   ... (vector, 3)                                 -> 0x80070057, vt=0  */
/*   ... (scalar I4 42, 0)                           -> S_OK, vt=0x0003, 42 */
/*   ... (scalar I4 42, 1)                           -> 0x80070057, vt=0  */
/*   VectorFromPropVariant(scalar I4 42) -> S_OK, vt=0x1003, cElems=1, [42] */
/*   VectorFromPropVariant(vector)       -> 0x80004005 (E_FAIL)          */
/*   LastError is untouched everywhere.                                  */
/*                                                                     */
/* So the element accessor follows the same one-element-scalar rule as   */
/* PropVariantGetInt32Elem, and the wrapper REFUSES a vector input.      */
/* ================================================================== */

unsigned long
PsVectorElemStatus(unsigned int Vt, unsigned long CElems, unsigned long Index, long* OutValue)
{
    if (OutValue != 0) { *OutValue = 0; }
    if (Index >= PsElementCount(Vt, CElems)) {
        return 0x80070057ul;      /* and the destination stays VT_EMPTY */
    }
    return 0ul;
}

/* 1 when the input is a SCALAR that can be wrapped, 0 when it is already a vector or empty. */
int
PsVectorFromAccepts(unsigned int Vt, unsigned long CElems)
{
    (void)CElems;
    if ((Vt & 0x1000u) != 0u) {
        return 0;                 /* MEASURED: a vector is E_FAIL, not E_INVALIDARG */
    }
    if ((Vt & 0xFFFu) == 0u || (Vt & 0xFFFu) == 1u) {
        return 0;                 /* EMPTY / NULL have nothing to wrap */
    }
    return 1;
}

unsigned long
PsVectorFromStatus(unsigned int Vt, unsigned long CElems)
{
    return PsVectorFromAccepts(Vt, CElems) ? 0ul : 0x80004005ul;   /* E_FAIL */
}
