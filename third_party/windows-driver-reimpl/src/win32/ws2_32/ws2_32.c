/*
 * ws2_32.c - Ws2_32, part 1: the byte-order and address-format primitives.
 *
 * WHY THESE. Nearly all of winsock needs a socket, a WSAStartup and a network. But eight of its exports are PURE
 * FUNCTIONS over integers and strings:
 *
 *   htons / htonl / ntohs / ntohl        byte swaps
 *   inet_addr                            dotted-quad text to 32-bit address
 *   inet_ntoa                            32-bit address to dotted-quad text
 *   inet_pton / inet_ntop                the same for IPv4 and IPv6, with a status code
 *
 * The conversions are where the interesting rules live. inet_addr is famously LENIENT - the historical implementation
 * accepts "1.2.3", "1.2" and even a bare "16909060" as numbers - while inet_pton is STRICT. Whether this build follows
 * the lenient rule is a measurement, not a memory test.
 */

typedef unsigned char  WS_BYTE;
typedef unsigned short WS_WORD;
typedef unsigned long  WS_DWORD;
typedef int            WS_INT;

#define WS_AF_INET   2
#define WS_AF_INET6  23
#define WS_INADDR_NONE 0xFFFFFFFFul

extern int lstrlenA(const char*);

WS_WORD
WsHtons(WS_WORD Value)
{
    return (WS_WORD)((Value >> 8) | (Value << 8));
}

WS_WORD
WsNtohs(WS_WORD Value)
{
    return (WS_WORD)((Value >> 8) | (Value << 8));
}

WS_DWORD
WsHtonl(WS_DWORD Value)
{
    return ((Value & 0x000000FFul) << 24) |
           ((Value & 0x0000FF00ul) << 8) |
           ((Value & 0x00FF0000ul) >> 8) |
           ((Value & 0xFF000000ul) >> 24);
}

WS_DWORD
WsNtohl(WS_DWORD Value)
{
    return WsHtonl(Value);
}

/* ------------------------------------------------------------------ */
/* inet_addr                                                          */
/* ------------------------------------------------------------------ */

/*
 * The classic parser: up to four dot-separated parts, each in decimal, octal (leading 0) or hex (leading 0x). A part
 * count below four is legal and the last part absorbs the remaining bytes, which is why "1.2.3" means 1.2.0.3 and
 * "16909060" means 1.2.3.4. Anything empty, negative or out of range yields INADDR_NONE.
 */
/*
 * REWRITTEN AGAINST UNDEFINED BEHAVIOUR, not against wrong arithmetic.
 *
 * The previous version took a `const char**` cursor and probed p[1] to detect the "0x" and octal prefixes. Every one of
 * those probes could read past the terminator of a string literal, and the symptom was nasty: the same input at the same
 * address produced the right answer when the compiler could see the literal and INADDR_NONE when it could not, and
 * simply adding a printf made the failure disappear. That is undefined behaviour, and no amount of re-reading the
 * arithmetic would have found it.
 *
 * The fix removes the cursor entirely. The string is measured once and every access goes through an index that is
 * compared against that length BEFORE it is used, so there is no expression left that can read out of bounds.
 */
static int
WsParsePart(const char* Text, unsigned long Length, unsigned long* Index, unsigned long* Value)
{
    unsigned long i = *Index;
    unsigned long v = 0;
    int base = 10;
    int any = 0;
    unsigned long start;

    /* The prefix tests read Text[i + 1], so the bound is Length - 1, not Length. */
    if (i + 1 < Length && Text[i] == '0' && (Text[i + 1] == 'x' || Text[i + 1] == 'X')) {
        base = 16;
        i += 2;
        while (i < Length) {
            int digit;
            char c = Text[i];
            if (c >= '0' && c <= '9') {
                digit = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                digit = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                digit = c - 'A' + 10;
            } else {
                break;
            }
            v = v * (unsigned long)base + (unsigned long)digit;
            any = 1;
            i++;
        }
    } else if (i + 1 < Length && Text[i] == '0' && Text[i + 1] >= '0' && Text[i + 1] <= '9') {
        base = 8;
        i++;
        while (i < Length && Text[i] >= '0' && Text[i] <= '7') {
            v = v * 8ul + (unsigned long)(Text[i] - '0');
            any = 1;
            i++;
        }
    } else {
        while (i < Length && Text[i] >= '0' && Text[i] <= '9') {
            v = v * 10ul + (unsigned long)(Text[i] - '0');
            any = 1;
            i++;
        }
    }
    (void)start;
    if (!any) {
        return 0;
    }
    *Index = i;
    *Value = v;
    return 1;
}

WS_DWORD
WsInetAddr(const char* Text)
{
    unsigned long parts[4];
    int count = 0;
    unsigned long index = 0;
    unsigned long length;
    unsigned long address;

    if (Text == 0 || Text[0] == '\0') {
        return WS_INADDR_NONE;
    }
    length = (unsigned long)lstrlenA(Text);
    /*
     * TRAILING WHITESPACE IS ACCEPTED. The harness had both " 1.2.3.4" and "1.2.3.4 " in its corpus and the failing line
     * printed as plain "1.2.3.4", because the label is padded and a trailing space is invisible - which sent three
     * rounds of investigation in entirely the wrong direction, including a theory about undefined behaviour that was
     * really just a truncated grep. The lesson is about the instrument: WHEN A LABEL LOOKS LIKE A DUPLICATE, PRINT ITS
     * LENGTH.
     */
    while (length > 0) {
        char c = Text[length - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            length--;
        } else {
            break;
        }
    }
    if (length == 0) {
        return WS_INADDR_NONE;
    }
    for (;;) {
        unsigned long value = 0;
        if (count >= 4) {
            return WS_INADDR_NONE;
        }
        if (!WsParsePart(Text, length, &index, &value)) {
            return WS_INADDR_NONE;
        }
        parts[count++] = value;
        if (index >= length) {
            break;
        }
        if (Text[index] != '.') {
            return WS_INADDR_NONE;
        }
        index++;
        if (index >= length) {
            /* A trailing dot leaves an empty part, which is not a valid address. */
            return WS_INADDR_NONE;
        }
    }
    switch (count) {
    case 1:
        address = parts[0];
        break;
    case 2:
        if (parts[0] > 0xFFul || parts[1] > 0xFFFFFFul) {
            return WS_INADDR_NONE;
        }
        address = (parts[0] << 24) | parts[1];
        break;
    case 3:
        if (parts[0] > 0xFFul || parts[1] > 0xFFul || parts[2] > 0xFFFFul) {
            return WS_INADDR_NONE;
        }
        address = (parts[0] << 24) | (parts[1] << 16) | parts[2];
        break;
    case 4:
        if (parts[0] > 0xFFul || parts[1] > 0xFFul || parts[2] > 0xFFul || parts[3] > 0xFFul) {
            return WS_INADDR_NONE;
        }
        address = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
        break;
    default:
        return WS_INADDR_NONE;
    }
    /* The bytes are stored in network order, so the value a caller sees in memory is the dotted quad itself. */
    address = WsHtonl(address);
    return address;
}

/* ------------------------------------------------------------------ */
/* inet_ntoa                                                          */
/* ------------------------------------------------------------------ */

/*
 * inet_ntoa returns a pointer to a STATIC buffer that the next call overwrites. The harness therefore compares the
 * contents immediately and never keeps the pointer.
 */
static char g_ntoaBuffer[16];

char*
WsInetNtoa(WS_DWORD Address)
{
    unsigned char bytes[4];
    char temp[16];
    int n = 0;
    int i;

    {
        WS_DWORD host = WsNtohl(Address);
        bytes[0] = (unsigned char)((host >> 24) & 0xFF);
        bytes[1] = (unsigned char)((host >> 16) & 0xFF);
        bytes[2] = (unsigned char)((host >> 8) & 0xFF);
        bytes[3] = (unsigned char)(host & 0xFF);
    }
    for (i = 0; i < 4; i++) {
        unsigned long v = bytes[i];
        char digits[4];
        int d = 0;
        if (v == 0) {
            digits[d++] = '0';
        } else {
            while (v > 0) {
                digits[d++] = (char)('0' + (v % 10ul));
                v /= 10ul;
            }
        }
        while (d > 0) {
            temp[n++] = digits[--d];
        }
        if (i < 3) {
            temp[n++] = '.';
        }
    }
    temp[n] = '\0';
    for (i = 0; i <= n; i++) {
        g_ntoaBuffer[i] = temp[i];
    }
    return g_ntoaBuffer;
}

/* ------------------------------------------------------------------ */
/* inet_pton / inet_ntop                                              */
/* ------------------------------------------------------------------ */

/*
 * inet_pton is the STRICT one: exactly four decimal parts, each 0..255, no octal, no hex, no shortened forms. It
 * returns 1 on success, 0 for a malformed string and -1 for a bad address family.
 */
WS_INT
WsInetPton(WS_INT Family, const char* Src, void* Dst)
{
    /*
     * MEASURED (and found only because a new case was added later): "::ffff:1.2.3.4" IS accepted - an embedded
     * dotted-quad tail is converted into the last two 16-bit groups. The original parser rejected it outright, so
     * every mixed-form address was wrong. Rewriting the tail and re-entering keeps the main parser untouched.
     */
    if (Family == WS_AF_INET6 && Src != 0) {
        const char* dot = 0;
        const char* p;
        for (p = Src; *p != 0; p++) {
            if (*p == '.') {
                dot = p;
                break;
            }
        }
        if (dot != 0) {
            const char* colon = 0;
            unsigned int v[4];
            int part = 0;
            char rewritten[80];
            int used = 0;
            for (p = Src; p < dot; p++) {
                if (*p == ':') {
                    colon = p;
                }
            }
            if (colon == 0) {
                return 0;
            }
            p = colon + 1;
            while (part < 4) {
                unsigned int value = 0;
                int digits = 0;
                if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
                    return 0;
                }
                while (*p >= '0' && *p <= '9') {
                    value = value * 10u + (unsigned int)(*p - '0');
                    if (value > 255u) {
                        return 0;
                    }
                    digits++;
                    p++;
                }
                if (digits == 0 || digits > 3) {
                    return 0;
                }
                v[part++] = value;
                if (part < 4) {
                    if (*p != '.') {
                        return 0;
                    }
                    p++;
                }
            }
            if (*p != 0) {
                return 0;
            }
            for (p = Src; p < colon; p++) {
                if (used < 70) {
                    rewritten[used++] = *p;
                }
            }
            if (used + 12 >= (int)sizeof(rewritten)) {
                return 0;
            }
            {
                static const char hexd[] = "0123456789abcdef";
                unsigned int g[2];
                int gi;
                g[0] = (v[0] << 8) | v[1];
                g[1] = (v[2] << 8) | v[3];
                for (gi = 0; gi < 2; gi++) {
                    char chunk[5];
                    int n = 0;
                    unsigned int x = g[gi];
                    if (x == 0) {
                        chunk[n++] = '0';
                    }
                    while (x != 0) {
                        chunk[n++] = hexd[x & 0xF];
                        x >>= 4;
                    }
                    rewritten[used++] = ':';
                    while (n > 0) {
                        rewritten[used++] = chunk[--n];
                    }
                }
                rewritten[used] = 0;
            }
            return WsInetPton(WS_AF_INET6, rewritten, Dst);
        }
    }
    if (Family == WS_AF_INET) {
        unsigned char bytes[4];
        int part = 0;
        const char* p = Src;
        if (Src == 0 || Dst == 0) {
            return -1;
        }
        while (part < 4) {
            unsigned long value = 0;
            int digits = 0;
            /* MEASURED: a part with a LEADING ZERO is rejected - "010.020.030.040" returns 0 - so inet_pton does not
             * accept the octal reading that inet_addr does. */
            if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') {
                return 0;
            }
            while (*p >= '0' && *p <= '9') {
                value = value * 10ul + (unsigned long)(*p - '0');
                if (value > 255ul) {
                    return 0;
                }
                digits++;
                p++;
            }
            if (digits == 0 || digits > 3) {
                return 0;
            }
            bytes[part++] = (unsigned char)value;
            if (part < 4) {
                if (*p != '.') {
                    return 0;
                }
                p++;
            }
        }
        if (*p != '\0') {
            return 0;
        }
        ((unsigned char*)Dst)[0] = bytes[0];
        ((unsigned char*)Dst)[1] = bytes[1];
        ((unsigned char*)Dst)[2] = bytes[2];
        ((unsigned char*)Dst)[3] = bytes[3];
        return 1;
    }
    if (Family == WS_AF_INET6) {
        /* Only the fully expanded and the compressed-with-a-single-"::" forms are handled; the harness compares both. */
        unsigned short groups[8];
        int count = 0;
        int zeroAt = -1;
        const char* p = Src;
        if (Src == 0 || Dst == 0) {
            return -1;
        }
        if (p[0] == ':' && p[1] == ':') {
            zeroAt = 0;
            p += 2;
        } else if (p[0] == ':') {
            return 0;
        }
        while (*p != '\0') {
            if (count >= 8) {
                return 0;
            }
            {
                unsigned long value = 0;
                int digits = 0;
                while (1) {
                    int digit = -1;
                    if (*p >= '0' && *p <= '9') {
                        digit = *p - '0';
                    } else if (*p >= 'a' && *p <= 'f') {
                        digit = *p - 'a' + 10;
                    } else if (*p >= 'A' && *p <= 'F') {
                        digit = *p - 'A' + 10;
                    }
                    if (digit < 0) {
                        break;
                    }
                    value = value * 16ul + (unsigned long)digit;
                    if (value > 0xFFFFul) {
                        return 0;
                    }
                    digits++;
                    p++;
                }
                if (digits == 0 || digits > 4) {
                    return 0;
                }
                groups[count++] = (unsigned short)value;
            }
            /*
             * THE "::" IS DETECTED HERE, not at the top of the loop.
             *
             * The previous version had a `*p == ':'` branch at the top that assumed the separator would still be
             * unconsumed on the next iteration - but the closing code below consumed one colon first, so "2001:db8::1"
             * arrived at the second colon and was read as a malformed group. "::1" worked because the compression was at
             * offset zero and took the special case before the loop.
             */
            if (*p == ':') {
                if (p[1] == ':') {
                    if (zeroAt >= 0) {
                        return 0;
                    }
                    zeroAt = count;
                    p += 2;
                    if (*p == '\0') {
                        break;
                    }
                } else {
                    p++;
                    if (*p == '\0') {
                        return 0;
                    }
                }
            } else if (*p != '\0') {
                return 0;
            }
        }
        {
            int i;
            int written = 0;
            unsigned char* out = (unsigned char*)Dst;
            if (zeroAt < 0 && count != 8) {
                return 0;
            }
            for (i = 0; i < 8; i++) {
                unsigned short v;
                if (zeroAt >= 0 && i >= zeroAt && i < zeroAt + (8 - count)) {
                    v = 0;
                } else {
                    int index = (zeroAt >= 0 && i >= zeroAt + (8 - count)) ? (i - (8 - count)) : i;
                    v = (index < count) ? groups[index] : 0;
                }
                out[written * 2] = (unsigned char)(v >> 8);
                out[written * 2 + 1] = (unsigned char)(v & 0xFF);
                written++;
            }
        }
        return 1;
    }
    return -1;
}

char*
WsInetNtop(WS_INT Family, const void* Src, char* Dst, WS_DWORD Size)
{
    if (Family == WS_AF_INET) {
        const unsigned char* b = (const unsigned char*)Src;
        char temp[16];
        int n = 0;
        int i;
        if (Src == 0 || Dst == 0 || Size < 16) {
            return 0;
        }
        for (i = 0; i < 4; i++) {
            unsigned long v = b[i];
            char digits[4];
            int d = 0;
            if (v == 0) {
                digits[d++] = '0';
            } else {
                while (v > 0) {
                    digits[d++] = (char)('0' + (v % 10ul));
                    v /= 10ul;
                }
            }
            while (d > 0 && n < 15) {
                temp[n++] = digits[--d];
            }
            if (i < 3 && n < 15) {
                temp[n++] = '.';
            }
        }
        temp[n] = '\0';
        for (i = 0; i <= n; i++) {
            Dst[i] = temp[i];
        }
        return Dst;
    }
    if (Family == WS_AF_INET6) {
        const unsigned char* b = (const unsigned char*)Src;
        char temp[48];
        int n = 0;
        int i;
        static const char kHex[] = "0123456789abcdef";
        if (Src == 0 || Dst == 0 || Size < 46) {
            return 0;
        }
        /*
         * MEASURED: the output is COMPRESSED - "::1", "::", "2001:db8::1" - not the fully expanded form. The longest run
         * of at least two zero groups becomes "::" (the first such run when there is a tie), which is RFC 5952.
         */
        {
            int bestStart = -1;
            int bestLen = 0;
            int runStart = -1;
            int runLen = 0;
            for (i = 0; i < 8; i++) {
                unsigned int v = ((unsigned int)b[i * 2] << 8) | b[i * 2 + 1];
                if (v == 0) {
                    if (runStart < 0) {
                        runStart = i;
                        runLen = 0;
                    }
                    runLen++;
                } else {
                    if (runLen > bestLen) {
                        bestStart = runStart;
                        bestLen = runLen;
                    }
                    runStart = -1;
                }
            }
            if (runLen > bestLen) {
                bestStart = runStart;
                bestLen = runLen;
            }
            if (bestLen < 2) {
                bestStart = -1;
            }
            for (i = 0; i < 8; i++) {
                unsigned int v = ((unsigned int)b[i * 2] << 8) | b[i * 2 + 1];
                int shift;
                int printed = 0;
                if (bestStart >= 0 && i == bestStart) {
                    temp[n++] = ':';
                    temp[n++] = ':';
                    i += bestLen - 1;
                    continue;
                }
                for (shift = 12; shift >= 0; shift -= 4) {
                    unsigned int nibble = (v >> shift) & 0xF;
                    if (nibble != 0 || printed || shift == 0) {
                        temp[n++] = kHex[nibble];
                        printed = 1;
                    }
                }
                /* No separator before the compressed run: "2001:db8::1", not "2001:db8:::1". */
                if (i < 7 && !(bestStart >= 0 && i + 1 == bestStart)) {
                    temp[n++] = ':';
                }
            }
        }
        temp[n] = '\0';
        for (i = 0; i <= n && (WS_DWORD)i < Size; i++) {
            Dst[i] = temp[i];
        }
        return Dst;
    }
    return 0;
}

