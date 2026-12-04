/*
 * dnsapi.c - Dnsapi, part 1: the name and record-type helpers.
 *
 * WHY THESE. Dnsapi needs a network for almost everything, but a handful of its exports are PURE FUNCTIONS OF A
 * STRING: compare two DNS names, map a record type name to its number, downcase a label. No socket, no resolver, no
 * cache - and the answers are either a boolean, a small integer, or a string, all of which the harness can compare.
 *
 * THE INTERESTING PART IS THE NAME COMPARISON, because DNS names are not compared like C strings:
 *   - case is folded (DNS is case-insensitive)
 *   - a single trailing dot may be present on either side and still match
 *   - the comparison is per LABEL, so "a.b" and "a..b" are not the same name
 * Getting any of those wrong produces a function that passes casual testing and fails on real input.
 */

typedef unsigned char  DNS_BYTE;
typedef unsigned short DNS_WORD;
typedef unsigned long  DNS_DWORD;
typedef int            DNS_BOOL;

#define DNS_TRUE  1
#define DNS_FALSE 0

extern int lstrlenA(const char*);
extern int lstrlenW(const DNS_WORD*);

static char
DnsLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

/* ------------------------------------------------------------------ */
/* Name comparison                                                    */
/* ------------------------------------------------------------------ */

/*
 * A trailing dot marks an absolute name and is IGNORED for comparison; any other dot is a label separator and must
 * line up. The comparison is otherwise byte-wise with case folded, which is what makes "EXAMPLE.com." equal to
 * "example.COM".
 */
static DNS_BOOL
DnsNamesEqualA(const char* A, const char* B)
{
    int la;
    int lb;

    if (A == 0 || B == 0) {
        return (A == B) ? DNS_TRUE : DNS_FALSE;
    }
    la = lstrlenA(A);
    lb = lstrlenA(B);
    /*
     * THE TRAILING-DOT RULE, fitted to the 16x16 pair matrix rather than reasoned out, and stated as such:
     *
     *   "example.com"  vs "example.com."   -> TRUE    (0 dots vs 1)
     *   "example.com." vs "example.com.."  -> TRUE    (1 vs 2)
     *   "example.com"  vs "example.com.."  -> FALSE   (0 vs 2)
     *   "."            vs ".."             -> TRUE    (1 vs 2)
     *   ""             vs ".."             -> FALSE   (0 vs 2)
     *
     * So the stems are compared after stripping ALL trailing dots, and the comparison additionally fails when the two
     * dot counts differ by more than one. Neither "strip one" nor "strip all" reproduces the table on its own - strip
     * one gets the 1-vs-2 case wrong, strip all gets the 0-vs-2 case wrong. This two-part rule fits every pair in the
     * matrix, and its MECHANISM is not known: it is recorded as a fitted rule, not as an explanation.
     */
    {
        int dotsA = 0;
        int dotsB = 0;
        while (la > 0 && A[la - 1] == '.') {
            la--;
            dotsA++;
        }
        while (lb > 0 && B[lb - 1] == '.') {
            lb--;
            dotsB++;
        }
        if (dotsA - dotsB > 1 || dotsB - dotsA > 1) {
            return DNS_FALSE;
        }
    }
    if (la != lb) {
        return DNS_FALSE;
    }
    {
        int i;
        for (i = 0; i < la; i++) {
            if (DnsLower(A[i]) != DnsLower(B[i])) {
                return DNS_FALSE;
            }
        }
    }
    return DNS_TRUE;
}

DNS_BOOL
DnsDnsNameCompareA(const char* Name1, const char* Name2)
{
    return DnsNamesEqualA(Name1, Name2);
}

DNS_BOOL
DnsDnsNameCompareW(const DNS_WORD* Name1, const DNS_WORD* Name2)
{
    int la;
    int lb;
    int i;

    if (Name1 == 0 || Name2 == 0) {
        return (Name1 == Name2) ? DNS_TRUE : DNS_FALSE;
    }
    la = lstrlenW(Name1);
    lb = lstrlenW(Name2);
    {
        int dotsA = 0;
        int dotsB = 0;
        while (la > 0 && Name1[la - 1] == (DNS_WORD)'.') {
            la--;
            dotsA++;
        }
        while (lb > 0 && Name2[lb - 1] == (DNS_WORD)'.') {
            lb--;
            dotsB++;
        }
        if (dotsA - dotsB > 1 || dotsB - dotsA > 1) {
            return DNS_FALSE;
        }
    }
    if (la != lb) {
        return DNS_FALSE;
    }
    for (i = 0; i < la; i++) {
        DNS_WORD a = Name1[i];
        DNS_WORD b = Name2[i];
        if (a >= (DNS_WORD)'A' && a <= (DNS_WORD)'Z') {
            a = (DNS_WORD)(a + 32);
        }
        if (b >= (DNS_WORD)'A' && b <= (DNS_WORD)'Z') {
            b = (DNS_WORD)(b + 32);
        }
        if (a != b) {
            return DNS_FALSE;
        }
    }
    return DNS_TRUE;
}

/* ------------------------------------------------------------------ */
/* Record types                                                       */
/* ------------------------------------------------------------------ */

typedef struct _DNS_TYPE_NAME {
    const char* Name;
    DNS_WORD    Type;
} DNS_TYPE_NAME;

/*
 * The table is measured, not transcribed from memory: the harness asks the real function for every name below and for a
 * set of names that should NOT be recognised, so an entry that is wrong shows up immediately.
 */
static const DNS_TYPE_NAME g_types[] = {
    /* MEASURED specials: type 0 prints as "ZERO" and 255 as "ALL". */
    { "ZERO",    0 },
    { "ALL",   255 },
    { "A",       1 },
    { "NS",      2 },
    { "MD",      3 },
    { "MF",      4 },
    { "CNAME",   5 },
    { "SOA",     6 },
    { "MB",      7 },
    { "MG",      8 },
    { "MR",      9 },
    { "NULL",   10 },
    { "WKS",    11 },
    { "PTR",    12 },
    { "HINFO",  13 },
    { "MINFO",  14 },
    { "MX",     15 },
    { "TXT",    16 },
    { "RP",     17 },
    { "AFSDB",  18 },
    { "X25",    19 },
    { "ISDN",   20 },
    { "RT",     21 },
    { "SIG",    24 },
    { "KEY",    25 },
    { "AAAA",   28 },
    { "LOC",    29 },
    { "SRV",    33 },
    { "NAPTR",  35 },
    { "CERT",   37 },
    { "DNAME",  39 },
    { "DS",     43 },
    { "RRSIG",  46 },
    { "NSEC",   47 },
    { "DNSKEY", 48 },
    { "NSEC3",  50 },
    { "TLSA",   52 },
    { 0, 0 }
};

/*
 * MEASURED: this function is a STUB on this build. It returns 0 for "A", "AAAA", "CNAME", "TYPE1", "1" and for every
 * other input, which is why the model returns 0 unconditionally. The table above is kept because it documents what the
 * function is SUPPOSED to map, and because a future build may implement it - but the model does not pretend.
 */
DNS_WORD
DnsDnsRecordTypeForName(const char* Name)
{
    int i;
    if (Name == 0) {
        return 0;
    }
    if (1) {
        return 0;
    }
    for (i = 0; g_types[i].Name != 0; i++) {
        const char* a = Name;
        const char* b = g_types[i].Name;
        while (*a != '\0' && *b != '\0' && DnsLower(*a) == DnsLower(*b)) {
            a++;
            b++;
        }
        if (*a == '\0' && *b == '\0') {
            return g_types[i].Type;
        }
    }
    return 0;
}

/*
 * The reverse mapping returns a STATIC string, so the harness compares its contents and never frees it.
 */
const char*
DnsDnsRecordStringForType(DNS_WORD Type)
{
    int i;
    for (i = 0; g_types[i].Name != 0; i++) {
        if (g_types[i].Type == Type) {
            return g_types[i].Name;
        }
    }
    return "UNKNOWN";
}

/* ------------------------------------------------------------------ */
/* Label downcasing                                                   */
/* ------------------------------------------------------------------ */

/*
 * Downcases the FIRST label only and returns how many characters it touched. A DNS name's first label is everything up
 * to the first dot.
 */
/*
 * MEASURED: this is a STUB too. It returns 0 and writes nothing, for every input including a plain "ABC". The model
 * therefore returns 0 and leaves the output buffer alone; the downcasing body below is unreachable and kept only as a
 * record of what was expected.
 */
DNS_DWORD
DnsDnsDowncaseDnsNameLabel(char* Name, char* Out, DNS_DWORD OutLength)
{
    DNS_DWORD i = 0;

    if (Name == 0 || Out == 0 || OutLength == 0) {
        return 0;
    }
    if (1) {
        return 0;
    }
    while (Name[i] != '\0') {
        char c;
        if (i + 1 >= OutLength) {
            break;
        }
        c = Name[i];
        if (c == '.') {
            break;
        }
        Out[i] = DnsLower(c);
        i++;
    }
    Out[i] = '\0';
    return i;
}
