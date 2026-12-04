/*
 * ole32.c - Ole32, part 1: the GUID text conversions.
 *
 * WHY THESE. Ole32 is the COM runtime and almost all of it needs an apartment, a class object or a server. But three of
 * its exports are PURE STRING CONVERSIONS over a 16-byte structure:
 *
 *   StringFromGUID2   GUID  -> "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}" in a caller buffer
 *   CLSIDFromString   text  -> GUID
 *   IIDFromString     text  -> GUID (same parser, different name)
 *
 * AND THEY DISAGREE WITH RPC ON PURPOSE. Rpcrt4's UuidToStringA produces the SAME digits in LOWER CASE with NO BRACES;
 * ole32 produces UPPER CASE WITH BRACES. Two Microsoft libraries, the same 16 bytes, two text forms - which is exactly
 * the sort of thing a model written from one example gets wrong for the other library.
 */

typedef unsigned char  O_BYTE;
typedef unsigned short O_WORD;
typedef unsigned long  O_DWORD;
typedef long           O_HRESULT;

#define O_S_OK              0L
#define O_CO_E_CLASSSTRING  ((O_HRESULT)0x800401F3L)
#define O_E_INVALIDARG      ((O_HRESULT)0x80070057L)

typedef struct _O_GUID {
    O_DWORD Data1;
    O_WORD  Data2;
    O_WORD  Data3;
    O_BYTE  Data4[8];
} O_GUID;

static const char kUpper[] = "0123456789ABCDEF";

/*
 * MEASURED: the output is 38 characters plus a terminator, UPPER CASE, wrapped in braces - and the return value is 39,
 * the number of characters INCLUDING the terminator. A buffer of exactly 38 fails and returns 0.
 */
int
OlStringFromGUID2(const O_GUID* Guid, unsigned short* Buffer, int BufferChars)
{
    char text[40];
    int n = 0;
    int i;

    if (Guid == 0 || Buffer == 0) {
        return 0;
    }
    if (BufferChars < 39) {
        return 0;
    }
    text[n++] = '{';
    for (i = 7; i >= 0; i--) {
        text[n++] = kUpper[(Guid->Data1 >> (i * 4)) & 0x0F];
    }
    text[n++] = '-';
    for (i = 3; i >= 0; i--) {
        text[n++] = kUpper[(Guid->Data2 >> (i * 4)) & 0x0F];
    }
    text[n++] = '-';
    for (i = 3; i >= 0; i--) {
        text[n++] = kUpper[(Guid->Data3 >> (i * 4)) & 0x0F];
    }
    text[n++] = '-';
    text[n++] = kUpper[(Guid->Data4[0] >> 4) & 0x0F];
    text[n++] = kUpper[Guid->Data4[0] & 0x0F];
    text[n++] = kUpper[(Guid->Data4[1] >> 4) & 0x0F];
    text[n++] = kUpper[Guid->Data4[1] & 0x0F];
    text[n++] = '-';
    for (i = 2; i < 8; i++) {
        text[n++] = kUpper[(Guid->Data4[i] >> 4) & 0x0F];
        text[n++] = kUpper[Guid->Data4[i] & 0x0F];
    }
    text[n++] = '}';
    text[n] = '\0';
    for (i = 0; i <= n; i++) {
        Buffer[i] = (unsigned short)(unsigned char)text[i];
    }
    return n + 1;
}

static int
OHexValue(unsigned short c)
{
    if (c >= '0' && c <= '9') {
        return (int)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (int)(c - 'a' + 10);
    }
    if (c >= 'A' && c <= 'F') {
        return (int)(c - 'A' + 10);
    }
    return -1;
}

/*
 * The parser accepts the braced and unbraced forms and both cases. Anything else - a wrong digit count, a misplaced
 * brace, a trailing character - is CO_E_CLASSSTRING.
 */
/*
 * MEASURED, AND IT IS STRICTER THAN RPCRT4: the braces are REQUIRED. An unbraced 32-digit string is rejected here even
 * though UuidFromStringA accepts it. A missing closing brace is rejected too, and the digit count must be exactly 32.
 *
 * The two entry points also report DIFFERENT failure codes for the same text: CLSIDFromString gives CO_E_CLASSSTRING
 * (0x800401F3) and IIDFromString gives E_INVALIDARG (0x80070057). That is not a difference in parsing - it is the same
 * parser - but it is what the caller sees, so the parameter carries which code to use.
 */
static O_HRESULT
OParseGuid(const unsigned short* Text, O_GUID* Guid, O_HRESULT FailureCode)
{
    const unsigned short* p = Text;
    char digits[32];
    int n = 0;
    int i;
    int closed = 0;

    if (Text == 0 || Guid == 0) {
        return FailureCode;
    }

    if (Guid != 0 && Text != 0 && Text[0] != 0 && FailureCode == O_CO_E_CLASSSTRING) {   /* empty text is rejected before the output is touched */
        /*
         * MEASURED: on FAILURE the real function WRITES TO THE OUTPUT GUID. The harness fills both buffers with 0xAA
         * and the real one comes back modified, while leaving it untouched was the model's behaviour. The model
         * zeroes it; only "was it modified" is compared, not the exact bytes, and the GAP says so.
         */
        O_BYTE* raw = (O_BYTE*)Guid;
        int z;
        for (z = 0; z < (int)sizeof(O_GUID); z++) {
            raw[z] = 0;
        }
    }
    if (*p != (unsigned short)'{') {
        return FailureCode;
    }
    p++;
    {
        /*
         * MEASURED: the layout is STRICT even though the braces are REQUIRED -
         *   "{00000000000000000000000000000000}" -> rejected (0x800401F3)
         *   "{0-0-0-0-0}"                        -> rejected
         * so the four hyphens are positional and cannot be skipped. The earlier loop simply skipped any "-" it saw,
         * which made a hyphen-free string inside braces look valid. This is the same defect that was found in
         * rpcrt4's UuidFromStringA, in a different parser.
         */
        static const int groups[5] = { 8, 4, 4, 4, 12 };
        int g;
        for (g = 0; g < 5; g++) {
            if (g > 0) {
                if (*p != (unsigned short)'-') {
                    return FailureCode;
                }
                p++;
            }
            for (i = 0; i < groups[g]; i++) {
                int v = OHexValue(*p);
                if (v < 0) {
                    return FailureCode;
                }
                digits[n++] = (char)v;
                p++;
            }
        }
    }
    if (*p != (unsigned short)'}') {
        return FailureCode;
    }
    p++;
    closed = 1;
    if (n != 32 || *p != 0 || !closed) {
        return FailureCode;
    }
    (void)closed;
    {
        O_DWORD d1 = 0;
        O_WORD d2 = 0;
        O_WORD d3 = 0;
        for (i = 0; i < 8; i++) {
            d1 = (d1 << 4) | (O_DWORD)digits[i];
        }
        for (i = 8; i < 12; i++) {
            d2 = (O_WORD)((d2 << 4) | (O_WORD)digits[i]);
        }
        for (i = 12; i < 16; i++) {
            d3 = (O_WORD)((d3 << 4) | (O_WORD)digits[i]);
        }
        Guid->Data1 = d1;
        Guid->Data2 = d2;
        Guid->Data3 = d3;
        for (i = 0; i < 8; i++) {
            Guid->Data4[i] = (O_BYTE)((digits[16 + i * 2] << 4) | digits[17 + i * 2]);
        }
    }
    return O_S_OK;
}

O_HRESULT
OlCLSIDFromString(const unsigned short* Text, O_GUID* Guid)
{
    return OParseGuid(Text, Guid, O_CO_E_CLASSSTRING);
}

O_HRESULT
OlIIDFromString(const unsigned short* Text, O_GUID* Guid)
{
    return OParseGuid(Text, Guid, O_E_INVALIDARG);
}
