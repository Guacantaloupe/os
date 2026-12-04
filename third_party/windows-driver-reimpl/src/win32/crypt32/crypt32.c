/*
 * crypt32.c - Crypt32, part 1: the string encoders that need no key.
 *
 * WHY THESE TWO. Crypt32 is 295 exports and almost all of them are certificate and message handling that needs a
 * store, a key or a network. But two of them are PURE ENCODERS: CryptBinaryToString converts a byte buffer to base64
 * or hex, and CryptStringToBinary converts it back. No keys, no store, no state - and the output is a string that the
 * harness can compare character for character.
 *
 * They also carry the two-call convention that Windows uses everywhere: call with a null output to learn the required
 * length, then call again with a buffer. Getting the LENGTH wrong by one is the classic bug, and it is invisible
 * unless the harness checks the size query separately from the conversion.
 *
 * WHAT IS MODELLED: CRYPT_STRING_BASE64, CRYPT_STRING_BASE64HEADERS, CRYPT_STRING_HEX and CRYPT_STRING_HEXRAW for
 * encoding; those plus CRYPT_STRING_ANY for decoding. The remaining flag values (BASE64REQUEST, HEXADDRESS, HEXASCII,
 * BASE64URI, BASE64WITHCRC) are recorded as GAPs rather than guessed.
 */

typedef unsigned char  CRY_BYTE;
typedef unsigned long  CRY_DWORD;
typedef int            CRY_BOOL;

#define CRY_TRUE  1
#define CRY_FALSE 0

#define CRY_STRING_BASE64        0x00000001ul
#define CRY_STRING_BINARY        0x00000002ul
#define CRY_STRING_BASE64REQUEST 0x00000003ul
#define CRY_STRING_HEX           0x00000004ul
#define CRY_STRING_HEXRAW        0x0000000Cul
#define CRY_STRING_BASE64URI     0x0000000Dul
#define CRY_STRING_BASE64HEADERS 0x00000008ul
#define CRY_STRING_ANY           0x00000007ul
#define CRY_STRING_HEXANY        0x0000000Bul
#define CRY_STRING_STRICT        0x20000000ul

extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);
extern int   lstrlenA(const char*);

static const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char kHexLower[] = "0123456789abcdef";

/* ------------------------------------------------------------------ */
/* Encoding                                                          */
/* ------------------------------------------------------------------ */

/*
 * The base64 length is 4 * ceil(n / 3), and the header form wraps at CRYPT_STRING_BASE64HEADERS: a BEGIN line, the
 * body, and an END line, with the body cut at 64 characters. Those 64 are measured, not chosen - the harness compares
 * the exact text.
 */


static CRY_DWORD
CryEncodeBase64(const CRY_BYTE* Data, CRY_DWORD ByteCount, char* Out, CRY_BOOL Headers)
{
    CRY_DWORD i;
    CRY_DWORD written = 0;
    CRY_DWORD column = 0;

    static const char begin[] = "-----BEGIN CERTIFICATE-----\r\n";
    static const char end[] = "-----END CERTIFICATE-----\r\n";

    if (Headers) {
        for (i = 0; begin[i] != '\0'; i++) {
            Out[written++] = begin[i];
        }
    }
    for (i = 0; i + 2 < ByteCount; i += 3) {
        CRY_DWORD v = ((CRY_DWORD)Data[i] << 16) | ((CRY_DWORD)Data[i + 1] << 8) | Data[i + 2];
        Out[written++] = kBase64[(v >> 18) & 0x3F];
        Out[written++] = kBase64[(v >> 12) & 0x3F];
        Out[written++] = kBase64[(v >> 6) & 0x3F];
        Out[written++] = kBase64[v & 0x3F];
        column += 4;
        if (Headers && column >= 64 && i + 3 < ByteCount) {
            Out[written++] = '\r';
            Out[written++] = '\n';
            column = 0;
        }
    }
    if (i < ByteCount) {
        CRY_DWORD rem = ByteCount - i;
        CRY_DWORD v = (CRY_DWORD)Data[i] << 16;
        if (rem == 2) {
            v |= (CRY_DWORD)Data[i + 1] << 8;
        }
        Out[written++] = kBase64[(v >> 18) & 0x3F];
        Out[written++] = kBase64[(v >> 12) & 0x3F];
        Out[written++] = (rem == 2) ? kBase64[(v >> 6) & 0x3F] : '=';
        Out[written++] = '=';
    }
    /*
     * BOTH forms end with CRLF. In the header form the CRLF belongs to the END line; in the plain form it is simply
     * appended. Measured: base64 of one byte is "AA==\r\n", six characters, and the size query answers seven.
     */
    if (written > 0 && Out[written - 1] != '\n') {
        Out[written++] = '\r';
        Out[written++] = '\n';
    }
    if (Headers) {
        for (i = 0; end[i] != '\0'; i++) {
            Out[written++] = end[i];
        }
    }
    Out[written] = '\0';
    return written;
}

/*
 * CRYPT_STRING_HEX writes "xx xx xx ..." with a space between bytes and NO trailing space; CRYPT_STRING_HEXRAW writes
 * the bytes with no separator at all.
 */
static CRY_DWORD
CryEncodeHex(const CRY_BYTE* Data, CRY_DWORD ByteCount, char* Out, CRY_BOOL Raw)
{
    CRY_DWORD i;
    CRY_DWORD written = 0;
    for (i = 0; i < ByteCount; i++) {
        if (!Raw && i > 0) {
            /*
             * MEASURED, and it is neither of the two obvious layouts. Twenty bytes come out as
             *     "00 01 ab cd ef 41 42 43  44 45 46 47 48 49 4a 4b\r\n4c 4d 4e 4f\r\n"
             * so the separator is a single space, EXCEPT that the eighth column gets TWO spaces and the sixteenth
             * gets a CRLF instead of a space. There is also always a trailing CRLF.
             */
            if ((i % 16) == 0) {
                Out[written++] = '\r';
                Out[written++] = '\n';
            } else if ((i % 8) == 0) {
                Out[written++] = ' ';
                Out[written++] = ' ';
            } else {
                Out[written++] = ' ';
            }
        }
        Out[written++] = kHexLower[(Data[i] >> 4) & 0x0F];
        Out[written++] = kHexLower[Data[i] & 0x0F];
    }
    /* MEASURED: the hex forms end with CRLF too, exactly like base64. "00" plus CRLF is four characters and the size
     * query answers five. */
    Out[written++] = '\r';
    Out[written++] = '\n';
    Out[written] = '\0';
    return written;
}

/*
 * The two-call convention. When Out is NULL, *CharCount receives the required length INCLUDING the terminator, and the
 * function returns TRUE with nothing written. That "including" is the part that has to be measured: a model that
 * reports the length without the terminator passes every conversion test and fails the size query.
 */
CRY_BOOL
CryCryptBinaryToStringA(const CRY_BYTE* Binary, CRY_DWORD ByteCount, CRY_DWORD Flags,
                        char* Out, CRY_DWORD* CharCount)
{
    CRY_DWORD need;

    if (Binary == 0 || CharCount == 0) {
        return CRY_FALSE;
    }
    /* MEASURED: an EMPTY buffer is refused, not encoded to an empty string. The size query returns FALSE too. */
    if (ByteCount == 0) {
        return CRY_FALSE;
    }
    /*
     * The size query is answered by ENCODING into a scratch buffer and measuring, rather than by a formula. Three
     * attempts at a formula were each off by one somewhere - the base64 CRLF, then the eighth-column double space, then
     * the sixteenth-column CRLF - and a formula that matches the encoder only where they happen to agree is exactly the
     * kind of thing this project has learned not to trust. The scratch buffer bounds the supported input; see the GAP.
     */
    {
        static char scratch[8192];
        CRY_DWORD produced;

        switch (Flags & 0xFFFFFF0Ful) {
        case CRY_STRING_BASE64:
            produced = CryEncodeBase64(Binary, ByteCount, scratch, CRY_FALSE);
            break;
        case CRY_STRING_HEX:
        case 0x00000008ul:          /* MEASURED: flag 8 produces the same text as flag 4 on this build */
            produced = CryEncodeHex(Binary, ByteCount, scratch, CRY_FALSE);
            break;
        case CRY_STRING_HEXRAW:
            produced = CryEncodeHex(Binary, ByteCount, scratch, CRY_TRUE);
            break;
        default:
            return CRY_FALSE;
        }
        need = produced + 1ul;
        if (Out == 0) {
            *CharCount = need;
            return CRY_TRUE;
        }
        if (*CharCount < need) {
            /* MEASURED: a too-small buffer returns FALSE and leaves *CharCount at whatever the caller passed. */
            return CRY_FALSE;
        }
        memcpy(Out, scratch, produced + 1ul);
        *CharCount = produced;
    }
    return CRY_TRUE;
}

/* ------------------------------------------------------------------ */
/* Decoding                                                          */
/* ------------------------------------------------------------------ */

static int
CryBase64Value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

static int
CryHexValue(char c)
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
 * Decoding walks the input, skipping whitespace and the header lines, and stops at the first character that cannot be
 * part of the encoding. The SKIP and the detected-type outputs are part of the contract and are compared too.
 */
CRY_BOOL
CryCryptStringToBinaryA(const char* String, CRY_DWORD StringChars, CRY_DWORD Flags,
                        CRY_BYTE* Binary, CRY_DWORD* BinarySize, CRY_DWORD* Skip, CRY_DWORD* FlagsOut)
{
    CRY_DWORD i = 0;
    CRY_DWORD out = 0;
    CRY_DWORD need;
    int detected = 0;

    if (String == 0 || BinarySize == 0) {
        return CRY_FALSE;
    }
    if (StringChars == 0) {
        StringChars = (CRY_DWORD)lstrlenA(String);
    }
    if ((Flags & CRY_STRING_ANY) == CRY_STRING_ANY && (Flags & CRY_STRING_STRICT) == 0) {
        detected = 1;
        /* Detect: a header or a base64 alphabet means base64, otherwise hex. */
        CRY_DWORD k = 0;
        while (k < StringChars && (String[k] == ' ' || String[k] == '\t' || String[k] == '\r' || String[k] == '\n')) {
            k++;
        }
        if (k < StringChars && String[k] == '-') {
            /* MEASURED: the detected type reported for a PEM block is 0, and the body is still decoded as base64. */
            Flags = 0;
        } else if (k < StringChars && CryBase64Value(String[k]) >= 0) {
            Flags = CRY_STRING_BASE64;
        } else {
            Flags = CRY_STRING_HEX;
        }
    }
    /*
     * MEASURED EQUIVALENCE: on this build flag 8 produces and consumes the same text as flag 4 (hex). The first
     * version read flag 8 as CRYPT_STRING_BASE64HEADERS, skipped to the first newline, and returned zero bytes for
     * every such string. The header path is therefore unreachable here and the flag is normalised to hex.
     */
    if (Flags == CRY_STRING_BASE64HEADERS) {
        Flags = CRY_STRING_HEX;
    }
    if (FlagsOut != 0) {
        *FlagsOut = Flags;
    }
    /*
     * Skip the header block only when the flag VALUE is the header form. Testing the BIT was wrong: CRY_STRING_HEXRAW
     * is 0xC, which has the 0x8 bit set, so a hex-raw string was being treated as a header block and skipped entirely -
     * every hex-raw decode returned zero bytes.
     */
    if (Flags == 0) {
        /* A PEM block: skip the BEGIN line and decode the rest as base64. */
        while (i < StringChars && String[i] != '\n') {
            i++;
        }
        if (i < StringChars) {
            i++;
        }
    } else {
        while (i < StringChars && (String[i] == ' ' || String[i] == '\t' || String[i] == '\r' || String[i] == '\n')) {
            i++;
        }
    }
    if (Skip != 0) {
        /* MEASURED: when the type was AUTO-DETECTED the reported skip is 0, even for a PEM block whose body starts 29
         * bytes in. The skip is only the caller-visible offset for an explicitly requested form. */
        *Skip = detected ? 0ul : i;
    }
    if ((Flags & CRY_STRING_HEX) != 0 || (Flags & CRY_STRING_HEXRAW) != 0) {
        /* Hex: pairs of digits, separated by anything that is not a digit. */
        int high = -1;
        for (; i < StringChars; i++) {
            int v = CryHexValue(String[i]);
            if (v < 0) {
                if (String[i] == ' ' || String[i] == '\t' || String[i] == '\r' || String[i] == '\n') {
                    continue;
                }
                break;
            }
            if (high < 0) {
                high = v;
            } else {
                if (Binary != 0 && out < *BinarySize) {
                    Binary[out] = (CRY_BYTE)((high << 4) | v);
                }
                out++;
                high = -1;
            }
        }
    } else {
        CRY_DWORD acc = 0;
        int bits = 0;
        for (; i < StringChars; i++) {
            int v;
            if (String[i] == ' ' || String[i] == '\t' || String[i] == '\r' || String[i] == '\n') {
                continue;
            }
            if (String[i] == '=') {
                break;
            }
            v = CryBase64Value(String[i]);
            if (v < 0) {
                break;
            }
            acc = (acc << 6) | (CRY_DWORD)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                if (Binary != 0 && out < *BinarySize) {
                    Binary[out] = (CRY_BYTE)((acc >> bits) & 0xFF);
                }
                out++;
            }
        }
    }
    need = out;
    /*
     * MEASURED: a NULL output buffer is a SIZE QUERY and returns TRUE with the required size, unlike every other
     * failure path in this function. The first version returned FALSE and every decode size query disagreed.
     */
    if (Binary == 0) {
        *BinarySize = need;
        return CRY_TRUE;
    }
    if (*BinarySize < need) {
        *BinarySize = need;
        return CRY_FALSE;
    }
    *BinarySize = need;
    return CRY_TRUE;
}

/* ================================================================== */
/* Part 3: the BASE64 DECODER, which is far more permissive than the   */
/* standard.                                                           */
/*                                                                     */
/* MEASURED:                                                           */
/*   "TWFu"      -> OK, 3 bytes "Man"                                  */
/*   "TQ"        -> OK, 1 byte      MISSING PADDING IS ACCEPTED        */
/*   "TQ="       -> FAIL (13)       A SINGLE '=' IS REJECTED           */
/*   "TQ==="     -> OK, 1 byte      EXTRA '=' AFTER A VALID END IS FINE */
/*   "T"         -> OK, 1 byte 0x4C a ONE-character group decodes      */
/*   "TW"        -> OK, 1 byte 0x4D                                    */
/*   "AA==AA=="  -> OK, 1 byte      STOPS at the first padding group   */
/*   "T W F u"   -> OK, 3 bytes     whitespace is skipped              */
/*   "TW*u"      -> FAIL            a bad character kills it           */
/*   ""          -> OK, 0 bytes                                        */
/*                                                                     */
/* On failure the byte count is left UNCHANGED (the caller's 64 stays  */
/* 64) and the buffer is NOT written.                                  */
/* ================================================================== */

static int
CrB64Value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

static int
CrIsSpace(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n') ? 1 : 0;
}

/*
 * MEASURED padding rules, which are NOT the RFC's:
 *   3 sextets + 1 '='  -> OK, 2 bytes      ("TWE=")
 *   2 sextets + 2 '='  -> OK, 1 byte       ("TQ==")
 *   2 sextets + 1 '='  -> FAIL             ("TQ=")
 *   more '=' than needed -> the group is already complete, extra '=' are ignored ("TQ===" is OK)
 * The rule that covers all four: a group is complete when (sextets + padding) reaches 4, and only a
 * sextet count of 2 or 3 is acceptable at that point.
 */
int
CrBase64Decode(const char* Text, unsigned long TextLength, unsigned char* Out, unsigned long OutCapacity,
               unsigned long* Written)
{
    unsigned long i = 0;
    unsigned long used = 0;
    int sextet[4];
    int n = 0;
    int pad = 0;

    while (i < TextLength) {
        char c = Text[i];
        if (CrIsSpace(c)) {
            i++;
            continue;
        }
        if (c == '=') {
            pad++;
            i++;
            if (n + pad == 4) {
                int produced = (n == 3) ? 2 : (n == 2) ? 1 : -1;
                if (produced < 0) {
                    return 0;
                }
                if (used + (unsigned long)produced > OutCapacity) {
                    return 0;
                }
                while (n < 4) {
                    sextet[n++] = 0;
                }
                Out[used++] = (unsigned char)((sextet[0] << 2) | (sextet[1] >> 4));
                if (produced >= 2) {
                    Out[used++] = (unsigned char)(((sextet[1] & 0x0F) << 4) | (sextet[2] >> 2));
                }
                *Written = used;
                return 1;
            }
            if (n + pad > 4) {
                return 0;
            }
            continue;
        }
        if (pad != 0) {
            /* After padding has started, a non-padding character before the group completes is an error. */
            return 0;
        }
        {
            int v = CrB64Value(c);
            if (v < 0) {
                return 0;
            }
            sextet[n++] = v;
            i++;
        }
        if (n == 4) {
            if (used + 3 > OutCapacity) {
                return 0;
            }
            Out[used++] = (unsigned char)((sextet[0] << 2) | (sextet[1] >> 4));
            Out[used++] = (unsigned char)(((sextet[1] & 0x0F) << 4) | (sextet[2] >> 2));
            Out[used++] = (unsigned char)(((sextet[2] & 0x03) << 6) | sextet[3]);
            n = 0;
        }
    }
    /* A truncated final group still yields bytes: 1 character -> 1, 2 -> 1, 3 -> 2. */
    if (pad != 0) {
        /* Padding that never completed a group is an error ("TQ="). */
        return 0;
    }
    if (n > 0) {
        int produced = (n >= 3) ? 2 : 1;
        if (used + (unsigned long)produced > OutCapacity) {
            return 0;
        }
        while (n < 4) {
            sextet[n++] = 0;
        }
        Out[used++] = (unsigned char)((sextet[0] << 2) | (sextet[1] >> 4));
        if (produced >= 2) {
            Out[used++] = (unsigned char)(((sextet[1] & 0x0F) << 4) | (sextet[2] >> 2));
        }
    }
    *Written = used;
    return 1;
}
/* ================================================================== */
/* Part 4: the HEX decoder (CRYPT_STRING_HEX and HEXRAW behave the     */
/* same on every input measured).                                      */
/*                                                                     */
/* MEASURED:                                                           */
/*   "4d616e"   -> OK, 3 bytes                                          */
/*   "4d 61 6e" -> OK      SPACES are separators                        */
/*   "4d-61"    -> OK      and so is '-'                                 */
/*   "4D616E"   -> OK      upper case is fine                           */
/*   "4d6"      -> FAIL    an ODD number of digits is an error          */
/*   "4d61 6"   -> FAIL    (same rule, even with a separator)           */
/*   "0x4d"     -> FAIL    a "0x" prefix is NOT accepted                */
/*   "xy"       -> FAIL                                                 */
/*   ""         -> OK, 0 bytes                                          */
/* On failure the byte count is left untouched (64 stays 64).          */
/* ================================================================== */

int
CrHexDecode(const char* Text, unsigned long TextLength, unsigned char* Out, unsigned long OutCapacity,
            unsigned long* Written)
{
    unsigned long i = 0;
    unsigned long used = 0;
    int high = -1;

    while (i < TextLength) {
        char c = Text[i];
        int v;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '-') {
            i++;
            continue;
        }
        if (c >= '0' && c <= '9') {
            v = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v = c - 'A' + 10;
        } else {
            return 0;
        }
        if (high < 0) {
            high = v;
        } else {
            if (used + 1 > OutCapacity) {
                return 0;
            }
            Out[used++] = (unsigned char)((high << 4) | v);
            high = -1;
        }
        i++;
    }
    if (high >= 0) {
        /* MEASURED: a leftover half-byte is an error, not a padded value. */
        return 0;
    }
    *Written = used;
    return 1;
}
