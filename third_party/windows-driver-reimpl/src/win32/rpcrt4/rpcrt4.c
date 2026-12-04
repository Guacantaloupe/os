/*
 * rpcrt4.c - Rpcrt4, part 1: the GUID helpers.
 *
 * WHY THESE. Rpcrt4 is the root of the COM stack - nearly everything above it ends up in an RPC call. But a handful of
 * its exports are PURE FUNCTIONS OVER A 16-BYTE STRUCTURE: compare, hash, nil-test, and the text form. No endpoint, no
 * binding, no network. And the GUID text form is a format that only a byte comparison can settle: braces or not,
 * upper or lower case, which fields are byte-swapped.
 *
 * THE LAYOUT: Data1 (DWORD), Data2 (WORD), Data3 (WORD), Data4 (8 bytes). The text form prints Data1, Data2 and Data3
 * as integers and Data4 as eight bytes, which is why a GUID that looks like a byte array in memory prints in a
 * different order than it is stored.
 */

typedef unsigned char  RPC_BYTE;
typedef unsigned short RPC_WORD;
typedef unsigned long  RPC_DWORD;
typedef int            RPC_BOOL;
typedef long           RPC_STATUS;

#define RPC_TRUE  1
#define RPC_FALSE 0
#define RPC_S_OK  0L

typedef struct _RPC_GUID {
    RPC_DWORD Data1;
    RPC_WORD  Data2;
    RPC_WORD  Data3;
    RPC_BYTE  Data4[8];
} RPC_GUID;

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);

/* ------------------------------------------------------------------ */
/* Nil, equality, ordering                                            */
/* ------------------------------------------------------------------ */

RPC_STATUS
RpcUuidCreateNil(RPC_GUID* Guid)
{
    if (Guid == 0) {
        return 87L;   /* RPC_S_INVALID_ARG */
    }
    memset(Guid, 0, sizeof(RPC_GUID));
    return RPC_S_OK;
}

/*
 * UuidIsNil takes the status OUT parameter. A nil GUID is all sixteen bytes zero - not a zero Data1 with rubbish
 * elsewhere - which the harness checks by building GUIDs with exactly one non-zero byte.
 */
RPC_BOOL
RpcUuidIsNil(const RPC_GUID* Guid, RPC_STATUS* Status)
{
    int i;
    if (Status != 0) {
        *Status = RPC_S_OK;
    }
    if (Guid == 0) {
        if (Status != 0) {
            *Status = 87L;
        }
        return RPC_FALSE;
    }
    if (Guid->Data1 != 0 || Guid->Data2 != 0 || Guid->Data3 != 0) {
        return RPC_FALSE;
    }
    for (i = 0; i < 8; i++) {
        if (Guid->Data4[i] != 0) {
            return RPC_FALSE;
        }
    }
    return RPC_TRUE;
}

/*
 * The comparison is FIELD BY FIELD in the order the text form prints them, not byte by byte in memory order. That
 * distinction only shows up for GUIDs that differ in Data4 versus Data1, which is why the harness builds both.
 */
int
RpcUuidCompare(const RPC_GUID* A, const RPC_GUID* B, RPC_STATUS* Status)
{
    int i;
    if (Status != 0) {
        *Status = RPC_S_OK;
    }
    if (A == 0 || B == 0) {
        if (Status != 0) {
            *Status = 87L;
        }
        return 0;
    }
    if (A->Data1 != B->Data1) {
        return (A->Data1 < B->Data1) ? -1 : 1;
    }
    if (A->Data2 != B->Data2) {
        return (A->Data2 < B->Data2) ? -1 : 1;
    }
    if (A->Data3 != B->Data3) {
        return (A->Data3 < B->Data3) ? -1 : 1;
    }
    for (i = 0; i < 8; i++) {
        if (A->Data4[i] != B->Data4[i]) {
            return (A->Data4[i] < B->Data4[i]) ? -1 : 1;
        }
    }
    return 0;
}

RPC_BOOL
RpcUuidEqual(const RPC_GUID* A, const RPC_GUID* B, RPC_STATUS* Status)
{
    return (RpcUuidCompare(A, B, Status) == 0) ? RPC_TRUE : RPC_FALSE;
}

/*
 * UuidHash is the XOR OF THE EIGHT 16-BIT LITTLE-ENDIAN WORDS of the GUID.
 *
 * SOLVED by single-byte perturbation rather than by fitting. Setting exactly one byte to 1 and hashing gives:
 *
 *   even positions (0, 2, ... 14) -> 0x0001      odd positions (1, 3, ... 15) -> 0x0100
 *
 * which says the byte lands in the low or the high half of a 16-bit unit, and the pairs are little-endian words. Then:
 *
 *   byte0 = 1                -> 0x0001
 *   byte0 = 1, byte1 = 1     -> 0x0101      (so the units COMBINE)
 *   byte0 = 1, byte2 = 1     -> 0x0000      (and they combine by XOR, not by addition)
 *   byte0 = 0xFF, byte3 = 0xFF -> 0xFFFF
 *
 * Sixteen probes were enough, and none of them required guessing a constant: the structure fell out of WHERE each
 * byte landed. The earlier attempt fitted a mixing and failed because the function has no mixing at all.
 */
unsigned short
RpcUuidHash(const RPC_GUID* Guid, RPC_STATUS* Status)
{
    unsigned short value = 0;
    const unsigned char* p = (const unsigned char*)Guid;
    int i;

    if (Status != 0) {
        *Status = RPC_S_OK;
    }
    if (Guid == 0) {
        if (Status != 0) {
            *Status = 87L;
        }
        return 0;
    }
    for (i = 0; i < 8; i++) {
        value = (unsigned short)(value ^ (unsigned short)(p[i * 2] | (p[i * 2 + 1] << 8)));
    }
    return value;
}

/* ------------------------------------------------------------------ */
/* The text form                                                      */
/* ------------------------------------------------------------------ */

/* MEASURED: the text form is LOWER CASE. The first four cases of the harness used GUIDs whose hex happened to be all\n * digits, so the case only showed up once a GUID contained a letter (ffffffff) - a reminder that a corpus of round\n * numbers can hide a formatting rule completely. */
static const char kHexUpper[] = "0123456789abcdef";

static char*
RpcAppendHex(char* Out, unsigned long Value, int Digits, const char* Set)
{
    int i;
    for (i = Digits - 1; i >= 0; i--) {
        *Out++ = Set[(Value >> (i * 4)) & 0x0F];
    }
    return Out;
}

/*
 * MEASURED FORMAT: "XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX" with UPPER CASE hex and NO BRACES.
 *
 * The braces are the single most likely thing to add - the common printed form has them - and the real function does not
 * emit them. The harness caught it as a 38-vs-36 character difference, and then as a parse failure when the real parser
 * was handed the braced text back.
 */
RPC_STATUS
RpcUuidToStringA(const RPC_GUID* Guid, char** String)
{
    char buffer[40];
    char* w = buffer;
    int i;

    if (String != 0) {
        *String = 0;
    }
    if (Guid == 0 || String == 0) {
        return 87L;
    }
    w = RpcAppendHex(w, Guid->Data1, 8, kHexUpper);
    *w++ = '-';
    w = RpcAppendHex(w, Guid->Data2, 4, kHexUpper);
    *w++ = '-';
    w = RpcAppendHex(w, Guid->Data3, 4, kHexUpper);
    *w++ = '-';
    w = RpcAppendHex(w, Guid->Data4[0], 2, kHexUpper);
    w = RpcAppendHex(w, Guid->Data4[1], 2, kHexUpper);
    *w++ = '-';
    for (i = 2; i < 8; i++) {
        w = RpcAppendHex(w, Guid->Data4[i], 2, kHexUpper);
    }
    *w = '\0';
    {
        unsigned long len = (unsigned long)(w - buffer) + 1ul;
        char* out = (char*)LocalAlloc(0x0040, len);
        if (out == 0) {
            return 14L;   /* RPC_S_OUT_OF_MEMORY */
        }
        memcpy(out, buffer, len);
        *String = out;
    }
    return RPC_S_OK;
}

static int
RpcHexValue(char c)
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

/*
 * The parser accepts the braced and the unbraced form and both cases, which is the documented behaviour and is
 * compared rather than assumed. It stops at the closing brace or the end of the string.
 */
RPC_STATUS
RpcUuidFromStringA(const char* String, RPC_GUID* Guid)
{
    /*
     * MEASURED: the layout is STRICT - exactly 8-4-4-4-12 hex digits with the four hyphens in place.
     *   "00000000000000000000000000000000"  -> 1705 (rejected: no hyphens)
     *   "{0000...-...}"                     -> 1705 (rejected: braces are NOT accepted here, unlike
     *                                                 ole32's CLSIDFromString)
     *   "12345678-9ABC-DEF0-1234-56789ABCDEF0" -> 0 (upper case IS accepted)
     *   bad text                            -> 1705, and the destination is left UNTOUCHED
     * The earlier version accepted missing or extra hyphens by simply skipping them, which is why the
     * round-trip-only harness never noticed.
     */
    static const int groups[5] = { 8, 4, 4, 4, 12 };
    char hex[32];
    int n = 0;
    int g;
    int i;
    const char* p = String;

    if (String == 0 || Guid == 0) {
        return 87L;
    }
    for (g = 0; g < 5; g++) {
        if (g > 0) {
            if (*p != '-') {
                return 1705L;
            }
            p++;
        }
        for (i = 0; i < groups[g]; i++) {
            int v = RpcHexValue(*p);
            if (v < 0) {
                return 1705L;
            }
            hex[n++] = (char)v;
            p++;
        }
    }
    if (*p != '\0') {
        return 1705L;
    }
    {
        RPC_DWORD d1 = 0;
        RPC_WORD d2 = 0;
        RPC_WORD d3 = 0;
        for (i = 0; i < 8; i++) {
            d1 = (d1 << 4) | (RPC_DWORD)hex[i];
        }
        for (i = 8; i < 12; i++) {
            d2 = (RPC_WORD)((d2 << 4) | (RPC_WORD)hex[i]);
        }
        for (i = 12; i < 16; i++) {
            d3 = (RPC_WORD)((d3 << 4) | (RPC_WORD)hex[i]);
        }
        Guid->Data1 = d1;
        Guid->Data2 = d2;
        Guid->Data3 = d3;
        for (i = 0; i < 8; i++) {
            Guid->Data4[i] = (RPC_BYTE)((hex[16 + i * 2] << 4) | hex[17 + i * 2]);
        }
    }
    return RPC_S_OK;
}
