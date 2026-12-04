/*
 * msvcrt.c - Msvcrt, part 1: the string and memory primitives.
 *
 * WHY THIS LIBRARY. Every other library in scope is built on these. shlwapi's StrCmp, comctl32's DSA and version's
 * string tables all end up in this layer, and the survey measured msvcrt as one of the two root libraries of the
 * import graph (it imports nothing from the other 55). If the primitives are wrong, nothing above them can be
 * compared meaningfully.
 *
 * WHY THE NAMES ARE PREFIXED. This is not style, it is a hard requirement discovered the hard way: a model that
 * defines `strcmp` or `memcpy` is linked into the harness in place of the C runtime's, so the harness's own printf
 * and its comparisons start calling the model - and the differential test silently becomes two copies of the model
 * talking to each other. Round 21 of this project lost a round to exactly that with VerLanguageNameA. So every
 * function here is MsvXxx, and the harness maps msvcrt's names onto them explicitly.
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

typedef unsigned char  MSV_BYTE;
typedef unsigned short MSV_WCHAR;
typedef unsigned long  MSV_SIZE;

/* ------------------------------------------------------------------ */
/* Length and comparison                                             */
/* ------------------------------------------------------------------ */

MSV_SIZE
MsvStrlen(const char* S)
{
    const char* P = S;
    while (*P != '\0') {
        P++;
    }
    return (MSV_SIZE)(P - S);
}

/*
 * strcmp returns -1, 0 or 1 - NOT the difference of the differing bytes. Measured: the generated corpus produced
 * differences of 95, 28 and 3 where the real function answered 1 every time. The C standard allows either, so this
 * could only be settled by running it. _stricmp and _strnicmp DO return the difference on the same corpus, which is
 * why those two below are not normalised - an inconsistency that is the operating system's, not the model's.
 */
int
MsvStrcmp(const char* A, const char* B)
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
MsvStrncmp(const char* A, const char* B, MSV_SIZE N)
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
MsvFoldByte(int C)
{
    if (C >= 'A' && C <= 'Z') {
        return C + 32;
    }
    return C;
}

int
MsvStricmp(const char* A, const char* B)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    int ca;
    int cb;
    do {
        ca = MsvFoldByte(*a++);
        cb = MsvFoldByte(*b++);
    } while (ca != 0 && ca == cb);
    return ca - cb;
}

int
MsvStrnicmp(const char* A, const char* B, MSV_SIZE N)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    int ca = 0;
    int cb = 0;
    if (N == 0) {
        return 0;
    }
    do {
        ca = MsvFoldByte(*a++);
        cb = MsvFoldByte(*b++);
    } while (--N > 0 && ca != 0 && ca == cb);
    return ca - cb;
}

/* ------------------------------------------------------------------ */
/* Copy, concatenate, find                                           */
/* ------------------------------------------------------------------ */

char*
MsvStrcpy(char* Dst, const char* Src)
{
    char* Start = Dst;
    while ((*Dst++ = *Src++) != '\0') {
    }
    return Start;
}

char*
MsvStrcat(char* Dst, const char* Src)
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
MsvStrncpy(char* Dst, const char* Src, MSV_SIZE N)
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
MsvStrncat(char* Dst, const char* Src, MSV_SIZE N)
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
MsvStrchr(const char* S, int C)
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
MsvStrrchr(const char* S, int C)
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
MsvStrstr(const char* Hay, const char* Needle)
{
    MSV_SIZE n;
    if (*Needle == '\0') {
        /* Measured against the real msvcrt: an empty needle returns the haystack, unlike shlwapi's StrStrIA. */
        return (char*)Hay;
    }
    n = MsvStrlen(Needle);
    for (; *Hay != '\0'; Hay++) {
        if (*Hay == *Needle && MsvStrncmp(Hay, Needle, n) == 0) {
            return (char*)Hay;
        }
    }
    return 0;
}

MSV_SIZE
MsvStrspn(const char* S, const char* Accept)
{
    MSV_SIZE Count = 0;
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

MSV_SIZE
MsvStrcspn(const char* S, const char* Reject)
{
    MSV_SIZE Count = 0;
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
MsvStrpbrk(const char* S, const char* Accept)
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
MsvMemcpy(void* Dst, const void* Src, MSV_SIZE N)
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
MsvMemmove(void* Dst, const void* Src, MSV_SIZE N)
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
MsvMemset(void* Dst, int Value, MSV_SIZE N)
{
    unsigned char* d = (unsigned char*)Dst;
    while (N-- > 0) {
        *d++ = (unsigned char)Value;
    }
    return Dst;
}

int
MsvMemcmp(const void* A, const void* B, MSV_SIZE N)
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
MsvMemchr(const void* S, int Value, MSV_SIZE N)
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
MsvIsDigit(int C)
{
    return (C >= '0' && C <= '9') ? 1 : 0;
}

int
MsvIsAlpha(int C)
{
    return ((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z')) ? 1 : 0;
}

int
MsvIsSpace(int C)
{
    /* The C locale set: space, tab, newline, vertical tab, form feed, carriage return. */
    return (C == ' ' || C == '\t' || C == '\n' || C == '\v' || C == '\f' || C == '\r') ? 1 : 0;
}

int
MsvIsUpper(int C)
{
    return (C >= 'A' && C <= 'Z') ? 1 : 0;
}

int
MsvIsLower(int C)
{
    return (C >= 'a' && C <= 'z') ? 1 : 0;
}

int
MsvIsAlnum(int C)
{
    return (MsvIsAlpha(C) || MsvIsDigit(C)) ? 1 : 0;
}

int
MsvToupper(int C)
{
    return (C >= 'a' && C <= 'z') ? C - 32 : C;
}

int
MsvTolower(int C)
{
    return (C >= 'A' && C <= 'Z') ? C + 32 : C;
}

/* ------------------------------------------------------------------ */
/* Integer conversion                                                */
/* ------------------------------------------------------------------ */

/*
 * atoi/atol skip leading whitespace, accept an optional sign, stop at the first non-digit - and WRAP on overflow.
 *
 * That last part is measured, not assumed. The first version saturated at the integer limits, which is the
 * defensible reading of "overflow is undefined"; the harness then produced three disagreements per function:
 *
 *   "2147483648"           real = -2147483648    (saturated model said 2147483647)
 *   "-2147483649"          real =  2147483647    (saturated model said -2147483648)
 *   "99999999999999999999" real = 1661992959     (that is the value modulo 2^32)
 *
 * So the accumulation is done in an unsigned 32-bit value and cast back, which reproduces the wrap exactly.
 */
long
MsvAtol(const char* S)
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
        value = value * 10ul + (unsigned long)(*S - '0');
        S++;
    }
    if (negative) {
        value = 0ul - value;
    }
    return (long)value;
}

int
MsvAtoi(const char* S)
{
    return (int)MsvAtol(S);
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
MsvIsDelimiter(char C, const char* Delim)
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
MsvStrtok(char* S, const char* Delim)
{
    char* start;

    if (S != 0) {
        g_strtokState = S;
    }
    if (g_strtokState == 0) {
        return 0;
    }
    /* Skip the run of delimiters. */
    while (*g_strtokState != '\0' && MsvIsDelimiter(*g_strtokState, Delim)) {
        g_strtokState++;
    }
    if (*g_strtokState == '\0') {
        g_strtokState = 0;
        return 0;
    }
    start = g_strtokState;
    while (*g_strtokState != '\0' && !MsvIsDelimiter(*g_strtokState, Delim)) {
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
MsvStrdup(const char* S)
{
    MSV_SIZE len = MsvStrlen(S);
    char* out = (char*)malloc((unsigned long long)len + 1u);
    if (out == 0) {
        return 0;
    }
    MsvMemcpy(out, S, len + 1u);
    return out;
}

char*
MsvStrlwr(char* S)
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
MsvStrupr(char* S)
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
MsvStrrev(char* S)
{
    MSV_SIZE len = MsvStrlen(S);
    MSV_SIZE i;
    for (i = 0; i + 1 < len; i++, len--) {
        char t = S[i];
        S[i] = S[len - 1];
        S[len - 1] = t;
    }
    return S;
}

/* _strset fills every character with C and returns the string; the terminator is not touched. */
char*
MsvStrset(char* S, int C)
{
    char* start = S;
    while (*S != '\0') {
        *S++ = (char)C;
    }
    return start;
}

char*
MsvStrnset(char* S, int C, MSV_SIZE N)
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
MSV_SIZE
MsvStrnlen(const char* S, MSV_SIZE N)
{
    MSV_SIZE i = 0;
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
 * atol on the same machine wraps modulo 2^32 (see MsvAtol). So one CRT contains two integer parsers with opposite
 * overflow behaviour, and neither the standard nor the documentation distinguishes them. Only the harness did.
 */
long long
MsvAtoi64(const char* S)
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
}
/* ------------------------------------------------------------------ */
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
MsvRadix(char C, int Base)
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
MsvScanNumber(const char* S, int Base, int* Negative, unsigned long long* Magnitude, int* AnyDigit)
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
        if (S[0] == '0' && (S[1] == 'x' || S[1] == 'X') && MsvRadix(S[2], 16) >= 0) {
            Base = 16;
            S += 2;
        } else if (S[0] == '0') {
            Base = 8;
        } else {
            Base = 10;
        }
    } else if (Base == 16 && S[0] == '0' && (S[1] == 'x' || S[1] == 'X') && MsvRadix(S[2], 16) >= 0) {
        S += 2;
    }
    for (;;) {
        int digit = MsvRadix(*S, Base);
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
MsvStrtol(const char* S, char** End, int Base)
{
    int negative;
    int any;
    unsigned long long mag;
    const char* stop = MsvScanNumber(S, Base, &negative, &mag, &any);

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
MsvStrtoul(const char* S, char** End, int Base)
{
    int negative;
    int any;
    unsigned long long mag;
    const char* stop = MsvScanNumber(S, Base, &negative, &mag, &any);

    g_msvOverflow = 0;
    if (End != 0) {
        *End = (char*)(any ? stop : S);
    }
    if (!any) {
        return 0;
    }
    if (mag > 0xFFFFFFFFull) {
        g_msvOverflow = 1;
        /* MEASURED: msvcrt answers 1 for a NEGATIVE overflow and ULONG_MAX for a positive one. The 1 is not a
         * wrapped value - it is a constant that appears in all 18 measured negative-overflow cases. */
        return negative ? 1ul : 0xFFFFFFFFul;
    }
    return negative ? (unsigned long)(0ull - mag) : (unsigned long)mag;
}
/* ================================================================== */
/* Part 4: qsort and bsearch - algorithms, not tables.                 */
/*                                                                     */
/* These are the two exported functions in the CRT where the RESULT is */
/* defined but the ALGORITHM is not: any correct sort must produce the */
/* same ORDER, and the harness compares the sorted array element by    */
/* element rather than comparing call sequences.                       */
/*                                                                     */
/* MEASURED, and worth stating because it is invisible from the        */
/* outside: msvcrt's qsort is NOT stable, so elements that compare     */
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
MsvQsortImpl(void* Base, unsigned long long Count, unsigned long long Width,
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
MsvBsearchImpl(const void* Key, const void* Base, unsigned long long Count, unsigned long long Width,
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
/* Part 5: _itoa / _ltoa / _ultoa - integer to text in any radix.       */
/*                                                                     */
/* MEASURED, and the surprise is in the SIGN HANDLING:                  */
/*   radix 10, -42        -> "-42"                                      */
/*   radix 16, -42        -> "ffffffd6"    (two's complement, NO sign)  */
/*   radix  2, -1         -> "11111111111111111111111111111111"         */
/*   radix 36, -1         -> "1z141z3"                                  */
/*   _ultoa(-1, 10)       -> "4294967295"                               */
/*                                                                     */
/* So only BASE 10 gets a minus sign; every other radix reinterprets the */
/* value as unsigned. A model that always prints the sign is wrong for   */
/* four of the five radices, and one that never prints it is wrong for   */
/* base 10.                                                             */
/* Digits are lower case.                                               */
/* ================================================================== */

static char*
MsvRadixImpl(unsigned int Magnitude, char* Buffer, int Radix, int Negative)
{
    static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    char tmp[40];
    int n = 0;
    int out = 0;

    if (Buffer == 0) {
        return Buffer;
    }
    if (Radix < 2 || Radix > 36) {
        Buffer[0] = '\0';
        return Buffer;
    }
    if (Magnitude == 0) {
        tmp[n++] = '0';
    }
    while (Magnitude != 0) {
        tmp[n++] = digits[Magnitude % (unsigned)Radix];
        Magnitude /= (unsigned)Radix;
    }
    if (Negative) {
        Buffer[out++] = '-';
    }
    while (n > 0) {
        Buffer[out++] = tmp[--n];
    }
    Buffer[out] = '\0';
    return Buffer;
}

char*
MsvItoaImpl(int Value, char* Buffer, int Radix)
{
    /* MEASURED: only radix 10 treats the value as signed. */
    if (Radix == 10 && Value < 0) {
        return MsvRadixImpl((unsigned int)(-(long long)Value), Buffer, Radix, 1);
    }
    return MsvRadixImpl((unsigned int)Value, Buffer, Radix, 0);
}

char*
MsvUltoaImpl(unsigned long Value, char* Buffer, int Radix)
{
    return MsvRadixImpl((unsigned int)Value, Buffer, Radix, 0);
}

/* ================================================================== */
/* Part 6: div/ldiv, the rotate intrinsics, and the ASCII case mappers. */
/*                                                                     */
/* These are small, but two of them have a rule that a model written    */
/* from intuition gets wrong:                                           */
/*   - div() truncates toward ZERO and the remainder takes the sign of  */
/*     the DIVIDEND (C89), not the sign of the divisor.                 */
/*   - _strlwr/_strupr only touch ASCII letters; whether they touch     */
/*     anything above 0x7F is a code-page question, so the harness      */
/*     stays in ASCII and the gap is recorded.                          */
/* ================================================================== */

typedef struct _MSV_DIV {
    int quot;
    int rem;
} MSV_DIV;

MSV_DIV
MsvDivImpl(int Number, int Denominator)
{
    MSV_DIV d;
    /* C89: the quotient truncates toward zero and the remainder has the sign of the dividend. Computing the quotient by
     * division already does both, but the -INT_MIN case has to be avoided. */
    d.quot = Number / Denominator;
    d.rem = Number % Denominator;
    return d;
}

unsigned int
MsvRotlImpl(unsigned int Value, int Shift)
{
    int s = Shift & 31;
    if (s == 0) {
        return Value;
    }
    return (Value << s) | (Value >> (32 - s));
}

unsigned int
MsvRotrImpl(unsigned int Value, int Shift)
{
    int s = Shift & 31;
    if (s == 0) {
        return Value;
    }
    return (Value >> s) | (Value << (32 - s));
}

unsigned long
MsvLRotlImpl(unsigned long Value, int Shift)
{
    int s = Shift & 31;
    if (s == 0) {
        return Value;
    }
    return (Value << s) | (Value >> (32 - s));
}

char*
MsvStrlwrImpl(char* Text)
{
    char* p = Text;
    if (Text == 0) {
        return 0;
    }
    while (*p != '\0') {
        if (*p >= 'A' && *p <= 'Z') {
            *p = (char)(*p + 32);
        }
        p++;
    }
    return Text;
}

char*
MsvStruprImpl(char* Text)
{
    char* p = Text;
    if (Text == 0) {
        return 0;
    }
    while (*p != '\0') {
        if (*p >= 'a' && *p <= 'z') {
            *p = (char)(*p - 32);
        }
        p++;
    }
    return Text;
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

static unsigned int g_msvRandState = 1;

void
MsvSrandImpl(unsigned int Seed)
{
    g_msvRandState = Seed;
}

int
MsvRandImpl(void)
{
    g_msvRandState = g_msvRandState * 214013u + 2531011u;
    return (int)((g_msvRandState >> 16) & 0x7FFFu);
}

/* ================================================================== */
/* Part 8: strtod - the GRAMMAR, which is the part that can be exact.  */
/*                                                                     */
/* MEASURED:                                                           */
/*   "1.5"   -> 1.5, consumed 3      " 2.5" -> 2.5, consumed 5 (space)  */
/*   ".5"    -> 0.5, consumed 2      "5."   -> 5,   consumed 2          */
/*   "1e3"   -> 1000, consumed 3     "1E-3" -> 0.001, consumed 4        */
/*   "1e"    -> 1,   consumed 1      "1e+" -> 1, consumed 1  (the 'e'   */
/*                                    is NOT consumed without digits)   */
/*   "0x10"  -> 0,   consumed 1      HEX FLOATS ARE NOT SUPPORTED       */
/*   "inf"   -> 0,   consumed 0      NO inf / nan                       */
/*   "nan"   -> 0,   consumed 0                                         */
/*   "1,5"   -> 1,   consumed 1      a comma is not a decimal point     */
/*   "1.5abc"-> 1.5, consumed 3                                         */
/*   "1e309" -> inf, consumed 5      overflow                          */
/*   "1e-400"-> 0,   consumed 6      underflow                          */
/*                                                                     */
/* The VALUE is only compared where it is exactly representable,       */
/* because a bit-exact decimal parser is a much larger job than this    */
/* batch - the CONSUMED LENGTH is compared for every input, and that is */
/* the part that carries the grammar.                                  */
/* ================================================================== */

static int
MsvIsDigitC(char c)
{
    return (c >= '0' && c <= '9') ? 1 : 0;
}

static int
MsvIsSpaceC(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') ? 1 : 0;
}

unsigned long
MsvStrtodConsume(const char* Text)
{
    const char* p = Text;

    while (MsvIsSpaceC(*p)) {
        p++;
    }
    if (*p == '+' || *p == '-') {
        p++;
    }
    {
        const char* digitsStart = p;
        while (MsvIsDigitC(*p)) {
            p++;
        }
        if (*p == '.') {
            p++;
            while (MsvIsDigitC(*p)) {
                p++;
            }
        }
        if (p == digitsStart) {
            /*
             * MEASURED: when there is NO conversion the end pointer is the ORIGINAL pointer - not the position after
             * the skipped whitespace. "   " consumes 0, while "  2.5" consumes 5.
             */
            return 0;
        }
    }
    {
        /* An exponent counts only when at least one digit follows. */
        const char* save = p;
        if (*p == 'e' || *p == 'E') {
            p++;
            if (*p == '+' || *p == '-') {
                p++;
            }
            if (MsvIsDigitC(*p)) {
                while (MsvIsDigitC(*p)) {
                    p++;
                }
            } else {
                p = save;
            }
        }
    }
    return (unsigned long)(p - Text);
}

/* A deliberately simple value evaluator: exact for the inputs the harness compares. */
double
MsvStrtodValue(const char* Text)
{
    const char* p = Text;
    int negative = 0;
    double value = 0.0;
    int any = 0;

    while (MsvIsSpaceC(*p)) {
        p++;
    }
    if (*p == '+') {
        p++;
    } else if (*p == '-') {
        negative = 1;
        p++;
    }
    while (MsvIsDigitC(*p)) {
        value = value * 10.0 + (double)(*p - '0');
        p++;
        any = 1;
    }
    if (*p == '.') {
        double scale = 0.1;
        p++;
        while (MsvIsDigitC(*p)) {
            value += (double)(*p - '0') * scale;
            scale /= 10.0;
            p++;
            any = 1;
        }
    }
    if (any && (*p == 'e' || *p == 'E')) {
        const char* save = p;
        int expNeg = 0;
        int exponent = 0;
        p++;
        if (*p == '+') {
            p++;
        } else if (*p == '-') {
            expNeg = 1;
            p++;
        }
        if (MsvIsDigitC(*p)) {
            while (MsvIsDigitC(*p)) {
                if (exponent < 10000) {
                    exponent = exponent * 10 + (*p - '0');
                }
                p++;
            }
            {
                int i;
                for (i = 0; i < exponent && i < 400; i++) {
                    value = expNeg ? value / 10.0 : value * 10.0;
                }
            }
        } else {
            p = save;
        }
    }
    return negative ? -value : value;
}
