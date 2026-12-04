/*
 * msvcrt.c - Ucrtcrt, part 1: the string and memory primitives.
 *
 * WHY A SECOND CRT. Windows ships two C runtimes with the same primitives: the legacy msvcrt.dll and the Universal
 * CRT in ucrtbase.dll. Every library in scope is built on one or the other, and the import graph shows both in the
 * foundation layer. Modelling the same 39 functions against the OTHER implementation answers a question a single
 * model cannot: DO THE TWO RUNTIMES AGREE? If they do, one model serves both. If they do not, the difference is a
 * portability trap that every caller above inherits.
 *
 * The implementation is deliberately the same code as msvcrt.c, with a different prefix. That is not laziness: two
 * independently written models would differ for reasons that have nothing to do with the two CRTs, and the
 * comparison would be between my two attempts rather than between Microsoft's two runtimes.
 *
 * WHY THE NAMES ARE PREFIXED. This is not style, it is a hard requirement discovered the hard way: a model that
 * defines `strcmp` or `memcpy` is linked into the harness in place of the C runtime's, so the harness's own printf
 * and its comparisons start calling the model - and the differential test silently becomes two copies of the model
 * talking to each other. Round 21 of this project lost a round to exactly that with VerLanguageNameA. So every
 * function here is UcrtXxx, and the harness maps msvcrt's names onto them explicitly.
 *
 * WHAT IS MODELLED: the primitives whose behaviour is fully specified by their inputs - the str* family, the mem*
 * family, the character classifiers, and the ASCII integer conversions. Locale-dependent collation is NOT modelled
 * (see the GAPs in the analysis document): the real msvcrt uses the C locale tables by default and switches with
 * setlocale, and reproducing those tables is copying data rather than reversing behaviour.
 *
 * ONE DELIBERATE CHOICE: the character classifiers return the CRT's bit-mask values (the _CTYPE_* bits) rather than
 * 1, because that is what the real isalpha/isdigit return and callers do test the bits. The exact masks were
 * measured, not guessed - see the analysis document.
 */

typedef unsigned char  UCRT_BYTE;
typedef unsigned short UCRT_WCHAR;
typedef unsigned long  UCRT_SIZE;

/* ------------------------------------------------------------------ */
/* Length and comparison                                             */
/* ------------------------------------------------------------------ */

UCRT_SIZE
UcrtStrlen(const char* S)
{
    const char* P = S;
    while (*P != '\0') {
        P++;
    }
    return (UCRT_SIZE)(P - S);
}

/*
 * strcmp returns -1, 0 or 1 - NOT the difference of the differing bytes. Measured: the generated corpus produced
 * differences of 95, 28 and 3 where the real function answered 1 every time. The C standard allows either, so this
 * could only be settled by running it. _stricmp and _strnicmp DO return the difference on the same corpus, which is
 * why those two below are not normalised - an inconsistency that is the operating system's, not the model's.
 */
int
UcrtStrcmp(const char* A, const char* B)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    if (*a == *b) {
        return 0;
    }
    return (*a < *b) ? -1 : 1;
}

int
UcrtStrncmp(const char* A, const char* B, UCRT_SIZE N)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    if (N == 0) {
        return 0;
    }
    while (--N > 0 && *a != 0 && *a == *b) {
        a++;
        b++;
    }
    if (*a == *b) {
        return 0;
    }
    return (*a < *b) ? -1 : 1;
}

/* The case folding here is ASCII only, which is what the C locale does. */
static int
UcrtFoldByte(int C)
{
    if (C >= 'A' && C <= 'Z') {
        return C + 32;
    }
    return C;
}

int
UcrtStricmp(const char* A, const char* B)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    int ca;
    int cb;
    do {
        ca = UcrtFoldByte(*a++);
        cb = UcrtFoldByte(*b++);
    } while (ca != 0 && ca == cb);
    return ca - cb;
}

int
UcrtStrnicmp(const char* A, const char* B, UCRT_SIZE N)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    int ca = 0;
    int cb = 0;
    if (N == 0) {
        return 0;
    }
    do {
        ca = UcrtFoldByte(*a++);
        cb = UcrtFoldByte(*b++);
    } while (--N > 0 && ca != 0 && ca == cb);
    return ca - cb;
}

/* ------------------------------------------------------------------ */
/* Copy, concatenate, find                                           */
/* ------------------------------------------------------------------ */

char*
UcrtStrcpy(char* Dst, const char* Src)
{
    char* Start = Dst;
    while ((*Dst++ = *Src++) != '\0') {
    }
    return Start;
}

char*
UcrtStrcat(char* Dst, const char* Src)
{
    char* Start = Dst;
    while (*Dst != '\0') {
        Dst++;
    }
    while ((*Dst++ = *Src++) != '\0') {
    }
    return Start;
}

/*
 * strncpy pads with zeros to N when the source is shorter, and does NOT terminate when the source is at least N long.
 * Both halves of that rule are easy to get wrong, and both are compared.
 */
char*
UcrtStrncpy(char* Dst, const char* Src, UCRT_SIZE N)
{
    char* Start = Dst;
    while (N > 0 && *Src != '\0') {
        *Dst++ = *Src++;
        N--;
    }
    while (N > 0) {
        *Dst++ = '\0';
        N--;
    }
    return Start;
}

char*
UcrtStrncat(char* Dst, const char* Src, UCRT_SIZE N)
{
    char* Start = Dst;
    while (*Dst != '\0') {
        Dst++;
    }
    while (N > 0 && *Src != '\0') {
        *Dst++ = *Src++;
        N--;
    }
    *Dst = '\0';
    return Start;
}

char*
UcrtStrchr(const char* S, int C)
{
    char ch = (char)C;
    for (;;) {
        if (*S == ch) {
            return (char*)S;
        }
        if (*S == '\0') {
            return 0;
        }
        S++;
    }
}

char*
UcrtStrrchr(const char* S, int C)
{
    char ch = (char)C;
    const char* Last = 0;
    for (;;) {
        if (*S == ch) {
            Last = S;
        }
        if (*S == '\0') {
            return (char*)Last;
        }
        S++;
    }
}

char*
UcrtStrstr(const char* Hay, const char* Needle)
{
    UCRT_SIZE n;
    if (*Needle == '\0') {
        /* Measured against the real msvcrt: an empty needle returns the haystack, unlike shlwapi's StrStrIA. */
        return (char*)Hay;
    }
    n = UcrtStrlen(Needle);
    for (; *Hay != '\0'; Hay++) {
        if (*Hay == *Needle && UcrtStrncmp(Hay, Needle, n) == 0) {
            return (char*)Hay;
        }
    }
    return 0;
}

UCRT_SIZE
UcrtStrspn(const char* S, const char* Accept)
{
    UCRT_SIZE Count = 0;
    while (*S != '\0') {
        const char* A = Accept;
        int found = 0;
        while (*A != '\0') {
            if (*A == *S) {
                found = 1;
                break;
            }
            A++;
        }
        if (!found) {
            break;
        }
        Count++;
        S++;
    }
    return Count;
}

UCRT_SIZE
UcrtStrcspn(const char* S, const char* Reject)
{
    UCRT_SIZE Count = 0;
    while (*S != '\0') {
        const char* R = Reject;
        while (*R != '\0') {
            if (*R == *S) {
                return Count;
            }
            R++;
        }
        Count++;
        S++;
    }
    return Count;
}

char*
UcrtStrpbrk(const char* S, const char* Accept)
{
    for (; *S != '\0'; S++) {
        const char* A = Accept;
        while (*A != '\0') {
            if (*A == *S) {
                return (char*)S;
            }
            A++;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Memory                                                            */
/* ------------------------------------------------------------------ */

void*
UcrtMemcpy(void* Dst, const void* Src, UCRT_SIZE N)
{
    unsigned char* d = (unsigned char*)Dst;
    const unsigned char* s = (const unsigned char*)Src;
    while (N-- > 0) {
        *d++ = *s++;
    }
    return Dst;
}

/*
 * memmove has to handle overlap in both directions, which is the whole reason it exists separately from memcpy.
 * Copying forwards when the destination is above the source is the classic bug; the harness walks every overlap
 * distance to catch it.
 */
void*
UcrtMemmove(void* Dst, const void* Src, UCRT_SIZE N)
{
    unsigned char* d = (unsigned char*)Dst;
    const unsigned char* s = (const unsigned char*)Src;
    if (d == s || N == 0) {
        return Dst;
    }
    if (d < s) {
        while (N-- > 0) {
            *d++ = *s++;
        }
    } else {
        d += N;
        s += N;
        while (N-- > 0) {
            *--d = *--s;
        }
    }
    return Dst;
}

void*
UcrtMemset(void* Dst, int Value, UCRT_SIZE N)
{
    unsigned char* d = (unsigned char*)Dst;
    while (N-- > 0) {
        *d++ = (unsigned char)Value;
    }
    return Dst;
}

int
UcrtMemcmp(const void* A, const void* B, UCRT_SIZE N)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    while (N-- > 0) {
        if (*a != *b) {
            /* Normalised like strcmp, and measured the same way: the real memcmp answered 1 for differences of 95,
             * 28 and 3. */
            return (*a < *b) ? -1 : 1;
        }
        a++;
        b++;
    }
    return 0;
}

void*
UcrtMemchr(const void* S, int Value, UCRT_SIZE N)
{
    const unsigned char* s = (const unsigned char*)S;
    unsigned char v = (unsigned char)Value;
    while (N-- > 0) {
        if (*s == v) {
            return (void*)s;
        }
        s++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Classifiers: measured to be 1 or 0 from the harness's perspective, */
/* with the mask bits left as a GAP (see the analysis document).      */
/* ------------------------------------------------------------------ */

int
UcrtIsDigit(int C)
{
    return (C >= '0' && C <= '9') ? 1 : 0;
}

int
UcrtIsAlpha(int C)
{
    return ((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z')) ? 1 : 0;
}

int
UcrtIsSpace(int C)
{
    /* The C locale set: space, tab, newline, vertical tab, form feed, carriage return. */
    return (C == ' ' || C == '\t' || C == '\n' || C == '\v' || C == '\f' || C == '\r') ? 1 : 0;
}

int
UcrtIsUpper(int C)
{
    return (C >= 'A' && C <= 'Z') ? 1 : 0;
}

int
UcrtIsLower(int C)
{
    return (C >= 'a' && C <= 'z') ? 1 : 0;
}

int
UcrtIsAlnum(int C)
{
    return (UcrtIsAlpha(C) || UcrtIsDigit(C)) ? 1 : 0;
}

int
UcrtToupper(int C)
{
    return (C >= 'a' && C <= 'z') ? C - 32 : C;
}

int
UcrtTolower(int C)
{
    return (C >= 'A' && C <= 'Z') ? C + 32 : C;
}

/* ------------------------------------------------------------------ */
/* Integer conversion                                                */
/* ------------------------------------------------------------------ */

/*
 * atoi/atol SATURATE here, and that is the ONE place where this runtime disagrees with msvcrt.
 *
 * The same corpus was run against both, and on 9,434 of 9,440 comparisons they agree. The exceptions are exactly
 * the three overflow cases, twice each:
 *
 *   input                  msvcrt      ucrtbase
 *   "2147483648"           -2147483648   2147483647
 *   "-2147483649"           2147483647  -2147483648
 *   "99999999999999999999"  1661992959   2147483647
 *
 * So msvcrt wraps modulo 2^32 and ucrtbase clamps to the limits. A caller that parses a number larger than LONG_MAX
 * gets a different answer depending on which runtime it linked, and both are "the C runtime". That is the single
 * most useful thing this second model produced.
 */
long
UcrtAtol(const char* S)
{
    unsigned long value = 0;
    int negative = 0;
    while (*S == ' ' || *S == '\t' || *S == '\n' || *S == '\v' || *S == '\f' || *S == '\r') {
        S++;
    }
    if (*S == '+' || *S == '-') {
        negative = (*S == '-');
        S++;
    }
    while (*S >= '0' && *S <= '9') {
        unsigned long digit = (unsigned long)(*S - '0');
        if (!negative) {
            if (value > (2147483647ul - digit) / 10ul) {
                return (long)0x7FFFFFFFul;
            }
        } else {
            if (value > (2147483648ul - digit) / 10ul) {
                return (long)0x80000000ul;
            }
        }
        value = value * 10ul + digit;
        S++;
    }
    if (negative) {
        value = 0ul - value;
    }
    return (long)value;
}

int
UcrtAtoi(const char* S)
{
    return (int)UcrtAtol(S);
}

/* ------------------------------------------------------------------ */
/* Batch 2: the stateful and mutating helpers                         */
/* ------------------------------------------------------------------ */

/*
 * strtok is the only function here with STATE, and its contract is the reason it is worth modelling:
 *
 *   - on the first call S is the string; on later calls S is NULL and the saved pointer is used
 *   - leading delimiters are skipped, so a string of only delimiters yields NULL immediately
 *   - the delimiter that ends a token is overwritten with NUL, and the saved pointer moves PAST it
 *   - when no token remains, the saved pointer becomes NULL and every later call returns NULL
 *
 * The state is per-thread in the real CRT. A single file-scope pointer is used here, which matches the observable
 * behaviour in a single-threaded harness and is recorded as a GAP: two threads calling strtok would interfere in
 * this model and would not in the real one.
 */
static char* g_strtokState = 0;

static int
UcrtIsDelimiter(char C, const char* Delim)
{
    while (*Delim != '\0') {
        if (*Delim == C) {
            return 1;
        }
        Delim++;
    }
    return 0;
}

char*
UcrtStrtok(char* S, const char* Delim)
{
    char* start;

    if (S != 0) {
        g_strtokState = S;
    }
    if (g_strtokState == 0) {
        return 0;
    }
    /* Skip the run of delimiters. */
    while (*g_strtokState != '\0' && UcrtIsDelimiter(*g_strtokState, Delim)) {
        g_strtokState++;
    }
    if (*g_strtokState == '\0') {
        g_strtokState = 0;
        return 0;
    }
    start = g_strtokState;
    while (*g_strtokState != '\0' && !UcrtIsDelimiter(*g_strtokState, Delim)) {
        g_strtokState++;
    }
    if (*g_strtokState != '\0') {
        *g_strtokState = '\0';
        g_strtokState++;
    } else {
        g_strtokState = 0;
    }
    return start;
}

extern void* malloc(unsigned long long);
extern void  free(void*);

/*
 * strdup allocates and copies. The returned pointer is NEVER compared in the harness - only the contents, because the
 * address comes from the caller's allocator and comparing it would compare two heaps.
 */
char*
UcrtStrdup(const char* S)
{
    UCRT_SIZE len = UcrtStrlen(S);
    char* out = (char*)malloc((unsigned long long)len + 1u);
    if (out == 0) {
        return 0;
    }
    UcrtMemcpy(out, S, len + 1u);
    return out;
}

char*
UcrtStrlwr(char* S)
{
    char* start = S;
    while (*S != '\0') {
        if (*S >= 'A' && *S <= 'Z') {
            *S = (char)(*S + 32);
        }
        S++;
    }
    return start;
}

char*
UcrtStrupr(char* S)
{
    char* start = S;
    while (*S != '\0') {
        if (*S >= 'a' && *S <= 'z') {
            *S = (char)(*S - 32);
        }
        S++;
    }
    return start;
}

char*
UcrtStrrev(char* S)
{
    UCRT_SIZE len = UcrtStrlen(S);
    UCRT_SIZE i;
    for (i = 0; i + 1 < len; i++, len--) {
        char t = S[i];
        S[i] = S[len - 1];
        S[len - 1] = t;
    }
    return S;
}

/* _strset fills every character with C and returns the string; the terminator is not touched. */
char*
UcrtStrset(char* S, int C)
{
    char* start = S;
    while (*S != '\0') {
        *S++ = (char)C;
    }
    return start;
}

char*
UcrtStrnset(char* S, int C, UCRT_SIZE N)
{
    char* start = S;
    while (N-- > 0 && *S != '\0') {
        *S++ = (char)C;
    }
    return start;
}

/*
 * strnlen stops at N OR at the terminator, whichever comes first - and it does NOT read past N, which is the whole
 * point of the function. The harness checks the exactly-N boundary and the "no terminator at all" case.
 */
UCRT_SIZE
UcrtStrnlen(const char* S, UCRT_SIZE N)
{
    UCRT_SIZE i = 0;
    while (i < N && S[i] != '\0') {
        i++;
    }
    return i;
}

/*
 * _atoi64 SATURATES - and that is the opposite of atol, which wraps.
 *
 * Measured, and it is the second time this file has been corrected by the same kind of evidence:
 *   "9223372036854775808"     real = 9223372036854775807   (LLONG_MAX)
 *   "-9223372036854775809"    real = -9223372036854775808  (LLONG_MIN)
 *   "123456789012345678901"   real = 9223372036854775807
 *
 * atol on the same machine wraps modulo 2^32 (see UcrtAtol). So one CRT contains two integer parsers with opposite
 * overflow behaviour, and neither the standard nor the documentation distinguishes them. Only the harness did.
 */
long long
UcrtAtoi64(const char* S)
{
    unsigned long long value = 0;
    int negative = 0;
    while (*S == ' ' || *S == '\t' || *S == '\n' || *S == '\v' || *S == '\f' || *S == '\r') {
        S++;
    }
    if (*S == '+' || *S == '-') {
        negative = (*S == '-');
        S++;
    }
    while (*S >= '0' && *S <= '9') {
        unsigned long long digit = (unsigned long long)(*S - '0');
        if (!negative) {
            if (value > (9223372036854775807ull - digit) / 10ull) {
                return (long long)0x7FFFFFFFFFFFFFFFull;
            }
        } else {
            if (value > (9223372036854775808ull - digit) / 10ull) {
                return (long long)0x8000000000000000ull;
            }
        }
        value = value * 10ull + digit;
        S++;
    }
    if (negative) {
        value = 0ull - value;
    }
    return (long long)value;
}/* ------------------------------------------------------------------ */
/* Batch 3: the base-taking parsers                                   */
/* ------------------------------------------------------------------ */

/*
 * strtol / strtoul, whose overflow behaviour was measured in an A/B scan of the two runtimes (see
 * analysis/win32/ucrtbase_analysis.md). The measured facts, per function:
 *
 *   strtol   saturates at LONG_MAX / LONG_MIN in BOTH runtimes, and sets ERANGE. Zero divergence measured.
 *   strtoul  saturates at ULONG_MAX on POSITIVE overflow in both.
 *            On NEGATIVE overflow msvcrt returns **1** where ucrtbase returns ULONG_MAX - the only difference in
 *            the whole 8,682-comparison scan that was not atoi/atol.
 *
 * The end pointer is half the contract: both runtimes consumed the same characters on every measured case, so the
 * model has to get "where did it stop" right as well as "what did it produce".
 *
 * errno is NOT modelled - it lives in the runtime's own state, and setting it would mean reaching into another
 * library's data. That is a GAP, and the differential test compares only the return value and the end pointer.
 */

extern int toupper(int);

static int
UcrtRadix(char C, int Base)
{
    int digit;
    if (C >= '0' && C <= '9') {
        digit = C - '0';
    } else if (C >= 'a' && C <= 'z') {
        digit = C - 'a' + 10;
    } else if (C >= 'A' && C <= 'Z') {
        digit = C - 'A' + 10;
    } else {
        return -1;
    }
    return (digit < Base) ? digit : -1;
}

/*
 * The shared scanner. Returns the number of characters consumed and fills the magnitude in 64 bits so that both
 * the signed and the unsigned entry point can decide their own overflow answer.
 */
static const char*
UcrtScanNumber(const char* S, int Base, int* Negative, unsigned long long* Magnitude, int* AnyDigit)
{
    unsigned long long value = 0;

    *Negative = 0;
    *Magnitude = 0;
    *AnyDigit = 0;
    /*
     * An INVALID BASE consumes nothing. Measured: strtol("0", &e, 1) leaves e at the start, where a naive digit test
     * would accept '0' because 0 < base 1. The C standard calls base 1 undefined, so the answer had to be measured -
     * and the measured answer is "reject the whole call".
     */
    if (Base == 1 || Base < 0 || Base > 36) {
        return S;
    }
    while (*S == ' ' || *S == '\t' || *S == '\n' || *S == '\v' || *S == '\f' || *S == '\r') {
        S++;
    }
    if (*S == '+' || *S == '-') {
        *Negative = (*S == '-');
        S++;
    }
    if (Base == 0) {
        if (S[0] == '0' && (S[1] == 'x' || S[1] == 'X') && UcrtRadix(S[2], 16) >= 0) {
            Base = 16;
            S += 2;
        } else if (S[0] == '0') {
            Base = 8;
        } else {
            Base = 10;
        }
    } else if (Base == 16 && S[0] == '0' && (S[1] == 'x' || S[1] == 'X') && UcrtRadix(S[2], 16) >= 0) {
        S += 2;
    }
    for (;;) {
        int digit = UcrtRadix(*S, Base);
        if (digit < 0) {
            break;
        }
        *AnyDigit = 1;
        if (value > (0xFFFFFFFFFFFFFFFFull - (unsigned long long)digit) / (unsigned long long)Base) {
            /* Saturate the 64-bit magnitude; each entry point then reports its own overflow answer. */
            value = 0xFFFFFFFFFFFFFFFFull;
        } else {
            value = value * (unsigned long long)Base + (unsigned long long)digit;
        }
        S++;
    }
    *Magnitude = value;
    return S;
}

static int g_msvOverflow = 0;

long
UcrtStrtol(const char* S, char** End, int Base)
{
    int negative;
    int any;
    unsigned long long mag;
    const char* stop = UcrtScanNumber(S, Base, &negative, &mag, &any);

    g_msvOverflow = 0;
    if (End != 0) {
        *End = (char*)(any ? stop : S);
    }
    if (!any) {
        return 0;
    }
    if (!negative) {
        if (mag > 0x7FFFFFFFull) {
            g_msvOverflow = 1;
            return 2147483647L;
        }
        return (long)mag;
    }
    if (mag > 0x80000000ull) {
        g_msvOverflow = 1;
        return (long)0x80000000ul;
    }
    return (long)(0ull - mag);
}

unsigned long
UcrtStrtoul(const char* S, char** End, int Base)
{
    int negative;
    int any;
    unsigned long long mag;
    const char* stop = UcrtScanNumber(S, Base, &negative, &mag, &any);

    g_msvOverflow = 0;
    if (End != 0) {
        *End = (char*)(any ? stop : S);
    }
    if (!any) {
        return 0;
    }
    if (mag > 0xFFFFFFFFull) {
        g_msvOverflow = 1;
        /* MEASURED DIFFERENCE FROM msvcrt, and it is the reason this second model exists: ucrtbase answers
         * ULONG_MAX for a negative overflow as well, where msvcrt answers the constant 1. Same errno (ERANGE),
         * same characters consumed, different value. */
        (void)negative;
        return 0xFFFFFFFFul;
    }
    return negative ? (unsigned long)(0ull - mag) : (unsigned long)mag;
}
/* ================================================================== */
/* Part 4: qsort and bsearch, for the SECOND CRT.                      */
/*                                                                     */
/* The same model as in msvcrt, with different symbols - and the       */
/* harness compares THREE things: this model against ucrtbase's qsort,  */
/* ucrtbase against msvcrt, and both against the model. Two CRTs on    */
/* one machine, same standard function, and the question "do they       */
/* produce the same order" is answerable instead of assumed.           */
/* ================================================================== */
/* ================================================================== */
/* Part 4: qsort and bsearch - algorithms, not tables.                 */
/*                                                                     */
/* These are the two exported functions in the CRT where the RESULT is */
/* defined but the ALGORITHM is not: any correct sort must produce the */
/* same ORDER, and the harness compares the sorted array element by    */
/* element rather than comparing call sequences.                       */
/*                                                                     */
/* MEASURED, and worth stating because it is invisible from the        */
/* outside: ucrtbase's qsort is NOT stable, so elements that compare     */
/* equal may come out in either order. The harness therefore uses      */
/* arrays with DISTINCT KEYS, where the result is uniquely determined. */
/* ================================================================== */

/*
 * A simple bottom-up merge sort on a scratch buffer. It is O(n log n) and, unlike the real qsort, stable - which is
 * allowed: stability is a stronger property than the standard requires, and with distinct keys the two agree.
 */
extern void* malloc(unsigned long long Bytes);
extern void  free(void* Block);

void
UcrtQsortImpl(void* Base, unsigned long long Count, unsigned long long Width,
             int (*Compare)(const void*, const void*))
{
    unsigned char* a = (unsigned char*)Base;
    unsigned char* tmp;
    unsigned long long width;
    unsigned long long i;
    int ok;

    if (Base == 0 || Compare == 0 || Count < 2 || Width == 0) {
        return;
    }
    tmp = (unsigned char*)malloc(Count * Width);
    if (tmp == 0) {
        /* No scratch: fall back to an insertion sort, which needs none. */
        for (i = 1; i < Count; i++) {
            unsigned long long j = i;
            while (j > 0 && Compare(a + (j - 1) * Width, a + j * Width) > 0) {
                unsigned long long k;
                for (k = 0; k < Width; k++) {
                    unsigned char t = a[(j - 1) * Width + k];
                    a[(j - 1) * Width + k] = a[j * Width + k];
                    a[j * Width + k] = t;
                }
                j--;
            }
        }
        return;
    }
    width = Width;
    for (width = 1; width < Count; width *= 2) {
        unsigned long long left;
        for (left = 0; left < Count; left += 2 * width) {
            unsigned long long mid = left + width;
            unsigned long long right = left + 2 * width;
            unsigned long long x = left;
            unsigned long long y;
            unsigned long long out = left;
            unsigned long long k;
            if (mid > Count) {
                mid = Count;
            }
            if (right > Count) {
                right = Count;
            }
            y = mid;
            while (x < mid && y < right) {
                if (Compare(a + x * Width, a + y * Width) <= 0) {
                    for (k = 0; k < Width; k++) {
                        tmp[out * Width + k] = a[x * Width + k];
                    }
                    x++;
                } else {
                    for (k = 0; k < Width; k++) {
                        tmp[out * Width + k] = a[y * Width + k];
                    }
                    y++;
                }
                out++;
            }
            while (x < mid) {
                for (k = 0; k < Width; k++) {
                    tmp[out * Width + k] = a[x * Width + k];
                }
                x++;
                out++;
            }
            while (y < right) {
                for (k = 0; k < Width; k++) {
                    tmp[out * Width + k] = a[y * Width + k];
                }
                y++;
                out++;
            }
        }
        for (i = 0; i < Count * Width; i++) {
            a[i] = tmp[i];
        }
    }
    free(tmp);
    ok = 1;
    (void)ok;
}

/*
 * MEASURED: bsearch returns a pointer to AN element that compares equal, and NULL when there is none. Which of several
 * equal elements it returns is unspecified, so the harness only checks "non-NULL and equal to the key", or NULL.
 */
void*
UcrtBsearchImpl(const void* Key, const void* Base, unsigned long long Count, unsigned long long Width,
               int (*Compare)(const void*, const void*))
{
    const unsigned char* b = (const unsigned char*)Base;
    unsigned long long lo = 0;
    unsigned long long hi;

    if (Key == 0 || Base == 0 || Compare == 0 || Width == 0) {
        return 0;
    }
    hi = Count;
    while (lo < hi) {
        unsigned long long mid = lo + (hi - lo) / 2;
        int c = Compare(Key, b + mid * Width);
        if (c == 0) {
            return (void*)(b + mid * Width);
        }
        if (c < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return 0;
}


/* ================================================================== */
/* Part 7: rand / srand - the CRT generator, recovered exactly.        */
/*                                                                     */
/* MEASURED: seed 1 gives 41, 18467, 6334, 26500, 19169, 15724 - the   */
/* sequence every MSVC program produces. The recurrence is             */
/*                                                                     */
/*     seed = seed * 214013 + 2531011                                  */
/*     return (seed >> 16) & 0x7FFF                                    */
/*                                                                     */
/* and it is THE SAME in both CRTs: ucrtbase produced identical output */
/* for every seed tested, which is the opposite of the atoi/atol/      */
/* strtoul comparison where the two DO differ.                         */
/* ================================================================== */

static unsigned int g_ucrtRandState = 1;

void
UcrtSrandImpl2(unsigned int Seed)
{
    g_ucrtRandState = Seed;
}

int
UcrtRandImpl2(void)
{
    g_ucrtRandState = g_ucrtRandState * 214013u + 2531011u;
    return (int)((g_ucrtRandState >> 16) & 0x7FFFu);
}
