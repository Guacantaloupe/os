/*
 * oleaut32.c - Oleaut32, part 1: the BSTR wire format.
 *
 * WHY THE BSTR LAYER. A BSTR is not a string pointer with a length stored elsewhere: it is a pointer four bytes PAST
 * a length prefix, and the four bytes immediately before the pointer hold the length IN BYTES, not in characters.
 * Everything else in OLE automation is built on that one fact, and a model that gets the prefix wrong corrupts memory
 * for every caller above it. It is also pure: the layout is fully determined by the input, so the harness can compare
 * the bytes before the pointer, the bytes after it, and the number both functions report.
 *
 * THE LAYOUT, all of which the byte comparison enforces:
 *
 *     [ byte length : 4 ][ characters ...... ][ NUL : 2 ]        <- the BSTR points at "characters"
 *
 *   SysStringByteLen  returns the prefix verbatim
 *   SysStringLen      returns prefix / 2, which is why a byte length that is not even is a corruption
 *   SysAllocStringLen(str, len)  allocates 4 + (len+1)*2 and sets the prefix to len*2
 *   SysAllocString(str)          is SysAllocStringLen(str, lstrlenW(str))
 *
 * WHAT IS NOT MODELLED: SysAllocStringByteLen (it creates a BSTR whose length is not a whole number of characters,
 * which is a rarity documented as a GAP) and everything in VARIANT that needs type coercion. VariantInit and
 * VariantClear for the empty and BSTR cases are included because they are the entry points every caller uses before
 * anything else.
 */

typedef unsigned short OLE_WCHAR;
typedef unsigned long  OLE_ULONG;
typedef unsigned int   OLE_UINT;
typedef int            OLE_BOOL;
typedef void*          OLE_BSTR;
typedef void*          OLE_VARIANTARG;

#define OLE_TRUE  1
#define OLE_FALSE 0

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* LocalReAlloc(void* Block, unsigned long long Bytes, unsigned int Flags);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);
extern int   lstrlenW(const OLE_WCHAR*);
extern int   WideCharToMultiByte(unsigned int, unsigned int, const OLE_WCHAR*, int, char*, int, const char*, int*);
extern int   MultiByteToWideChar(unsigned int, unsigned int, const char*, int, OLE_WCHAR*, int);

#define OLE_VT_EMPTY 0
#define OLE_VT_NULL  1
#define OLE_VT_I2    2
#define OLE_VT_I4    3
#define OLE_VT_BSTR  8
#define OLE_VT_DISPATCH 9
#define OLE_VT_VARIANT 12

/* The BSTR header. The length is in BYTES and sits immediately before the character pointer. */
typedef struct _OLE_BSTR_HEADER {
    unsigned long ByteLength;
} OLE_BSTR_HEADER;

#define OLE_BSTR_HEADER_SIZE 4ul

OLE_ULONG
OleSysStringByteLen(OLE_BSTR Str)
{
    const OLE_BSTR_HEADER* h;
    if (Str == 0) {
        return 0;
    }
    h = (const OLE_BSTR_HEADER*)((const unsigned char*)Str - OLE_BSTR_HEADER_SIZE);
    return h->ByteLength;
}

OLE_UINT
OleSysStringLen(OLE_BSTR Str)
{
    /* Character count is the byte count halved. A model that stored the character count in the header would agree
     * with this function and disagree with SysStringByteLen, so both are compared. */
    return (OLE_UINT)(OleSysStringByteLen(Str) / 2ul);
}

OLE_BSTR
OleSysAllocStringLen(const OLE_WCHAR* Source, OLE_UINT CharCount)
{
    unsigned long long bytes = OLE_BSTR_HEADER_SIZE + ((unsigned long long)CharCount + 1ull) * 2ull;
    unsigned char* block = (unsigned char*)LocalAlloc(0x0040, bytes);
    OLE_BSTR_HEADER* h;
    OLE_WCHAR* text;

    if (block == 0) {
        return 0;
    }
    h = (OLE_BSTR_HEADER*)block;
    h->ByteLength = (unsigned long)CharCount * 2ul;
    text = (OLE_WCHAR*)(block + OLE_BSTR_HEADER_SIZE);
    if (Source != 0) {
        memcpy(text, Source, (unsigned long long)CharCount * 2ull);
    } else {
        memset(text, 0, (unsigned long long)CharCount * 2ull);
    }
    text[CharCount] = 0;
    return (OLE_BSTR)text;
}

OLE_BSTR
OleSysAllocString(const OLE_WCHAR* Source)
{
    if (Source == 0) {
        return 0;
    }
    return OleSysAllocStringLen(Source, (OLE_UINT)lstrlenW(Source));
}

void
OleSysFreeString(OLE_BSTR Str)
{
    if (Str != 0) {
        LocalFree((unsigned char*)Str - OLE_BSTR_HEADER_SIZE);
    }
}

/*
 * SysReAllocStringLen takes a POINTER to the BSTR so that it can replace it, and returns TRUE with the new string in
 * place. The old block must be freed, which is the part that a naive implementation forgets.
 */
OLE_BOOL
OleSysReAllocStringLen(OLE_BSTR* Target, const OLE_WCHAR* Source, OLE_UINT CharCount)
{
    OLE_BSTR fresh;
    if (Target == 0) {
        return OLE_FALSE;
    }
    fresh = OleSysAllocStringLen(Source, CharCount);
    if (fresh == 0) {
        return OLE_FALSE;
    }
    if (*Target != 0) {
        OleSysFreeString(*Target);
    }
    *Target = fresh;
    return OLE_TRUE;
}

/* ------------------------------------------------------------------ */
/* The two VARIANT entry points every caller uses first                */
/* ------------------------------------------------------------------ */

/*
 * VariantInit writes VT_EMPTY over the type field and zeros the rest. Measured, and it is the whole contract: the
 * harness compares all 16 bytes of a VARIANT before and after.
 */
void
OleVariantInit(OLE_VARIANTARG* Variant)
{
    if (Variant != 0) {
        memset(Variant, 0, 24);
    }
}

typedef struct _OLE_VARIANT_HEAD {
    unsigned short vt;
    unsigned short r1;
    unsigned short r2;
    unsigned short r3;
    unsigned long long value;
    unsigned long long pad;
} OLE_VARIANT_HEAD;

/*
 * VariantClear frees a BSTR payload and then leaves the variant VT_EMPTY. For every other type it leaves the payload
 * alone, which is what the harness checks with an integer variant.
 */
long
OleVariantClear(OLE_VARIANTARG* Variant)
{
    OLE_VARIANT_HEAD* v = (OLE_VARIANT_HEAD*)Variant;
    if (Variant == 0) {
        return 0x80070057L;   /* E_INVALIDARG */
    }
    if (v->vt == OLE_VT_BSTR) {
        OleSysFreeString((OLE_BSTR)v->value);
    }
    /*
     * MEASURED: VariantClear sets the TYPE to VT_EMPTY and leaves the PAYLOAD ALONE. The first version zeroed the
     * whole 24 bytes - which is what VariantInit does - and the harness caught it at offset 8: after clearing an
     * integer variant holding 0x12345678 the real function still has 0x78 there, and after clearing a BSTR variant
     * the old pointer bytes are still present (dangling, but not zeroed).
     *
     * That is a real difference in contract: VariantInit promises a clean variant, VariantClear only promises that
     * the type is empty and the owned payload has been released.
     */
    v->vt = OLE_VT_EMPTY;
    return 0;
}
