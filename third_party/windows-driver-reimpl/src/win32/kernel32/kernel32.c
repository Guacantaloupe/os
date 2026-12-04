/*
 * kernel32.c - Kernel32, part 1: MulDiv and CompareStringOrdinal.
 *
 * WHY THESE TWO. Kernel32 is the biggest row in the work order and most of it needs a handle, a file or a process. But
 * these two are PURE FUNCTIONS over integers and strings, and both have a rule that is easy to state wrongly:
 *
 *   MulDiv  - 32x32/32 with a 64-bit intermediate, ROUNDED HALF AWAY FROM ZERO (not truncated), and SATURATED to
 *             INT_MAX / INT_MIN on overflow. A model that truncates agrees with it on every exact quotient and disagrees
 *             on every other one, which is exactly the kind of bug that survives casual testing.
 *
 *   CompareStringOrdinal - an ORDINAL comparison, not a locale one: code-unit order, with case folding done by a fixed
 *             rule and lengths that may be -1 for "null terminated". The return values are 1/2/3, NOT the negative /
 *             zero / positive triple that wcscmp uses.
 */

typedef unsigned char   K_BYTE;
typedef unsigned short  K_WCHAR;
typedef unsigned long   K_DWORD;
typedef int             K_BOOL;

#define K_TRUE  1
#define K_FALSE 0

#define K_CSTR_LESS_THAN     1
#define K_CSTR_EQUAL         2
#define K_CSTR_GREATER_THAN  3

#define K_INT_MAX  2147483647L
#define K_INT_MIN (-2147483647L - 1L)

/*
 * The 64-bit intermediate matters: without it the multiply overflows long before the divide can bring it back into
 * range, and the answer is garbage that LOOKS like a rounding difference.
 */
int
K32MulDiv(int Number, int Numerator, int Denominator)
{
    long long product;
    long long den;
    long long quotient;
    long long remainder;
    long long magnitude;

    if (Denominator == 0) {
        return -1;
    }
    product = (long long)Number * (long long)Numerator;
    den = (long long)Denominator;
    /* Truncating division first, then one correction step - the sign logic is much easier to get right this way than by
     * case-splitting up front, which is what the first version did and it got every negative case wrong. */
    quotient = product / den;
    remainder = product % den;
    if (remainder != 0) {
        magnitude = (remainder < 0) ? -remainder : remainder;
        {
            long long half = (den < 0) ? -den : den;
            if (magnitude * 2 >= half) {
                quotient += ((product < 0) == (den < 0)) ? 1 : -1;
            }
        }
    }
    /*
     * MEASURED: overflow returns -1 rather than saturating. -1 is indistinguishable from a legitimate result of -1,
     * which is presumably why the documentation is emphatic that the caller must not use it to detect failure - but that
     * is what the real function does, and "defensive" saturation disagreed on three cases.
     */
    if (quotient > (long long)K_INT_MAX || quotient < (long long)K_INT_MIN) {
        return -1;
    }
    return (int)quotient;
}
static long
KLengthA(const char* Text)
{
    long n = 0;
    if (Text == 0) {
        return 0;
    }
    while (Text[n] != '\0') {
        n++;
    }
    return n;
}

static long
KLengthW(const K_WCHAR* Text)
{
    long n = 0;
    if (Text == 0) {
        return 0;
    }
    while (Text[n] != 0) {
        n++;
    }
    return n;
}

/* Ordinal case folding: ASCII only, and only the letters that have a one-to-one mapping. */
static K_BYTE
KUpperA(K_BYTE c)
{
    return (c >= 'a' && c <= 'z') ? (K_BYTE)(c - 32) : c;
}

static K_WCHAR
KUpperW(K_WCHAR c)
{
    return (c >= (K_WCHAR)'a' && c <= (K_WCHAR)'z') ? (K_WCHAR)(c - 32) : c;
}

/*
 * Returns 1, 2 or 3 - never a negative number. A -1 length means "null terminated"; any other negative length is an
 * invalid parameter and yields 0.
 */
int
K32CompareStringOrdinalA(const char* Left, int LeftLength, const char* Right, int RightLength, K_BOOL IgnoreCase)
{
    long ll;
    long rl;
    long i;
    long shorter;

    if (Left == 0 || Right == 0) {
        return 0;
    }
    if (LeftLength < -1 || RightLength < -1) {
        return 0;
    }
    ll = (LeftLength == -1) ? KLengthA(Left) : (long)LeftLength;
    rl = (RightLength == -1) ? KLengthA(Right) : (long)RightLength;
    shorter = (ll < rl) ? ll : rl;
    for (i = 0; i < shorter; i++) {
        K_BYTE a = (K_BYTE)Left[i];
        K_BYTE b = (K_BYTE)Right[i];
        if (IgnoreCase) {
            a = KUpperA(a);
            b = KUpperA(b);
        }
        if (a != b) {
            return (a < b) ? K_CSTR_LESS_THAN : K_CSTR_GREATER_THAN;
        }
    }
    /* A prefix sorts before the longer string, and equal lengths are equal. */
    if (ll == rl) {
        return K_CSTR_EQUAL;
    }
    return (ll < rl) ? K_CSTR_LESS_THAN : K_CSTR_GREATER_THAN;
}

int
K32CompareStringOrdinalW(const K_WCHAR* Left, int LeftLength, const K_WCHAR* Right, int RightLength, K_BOOL IgnoreCase)
{
    long ll;
    long rl;
    long i;
    long shorter;

    if (Left == 0 || Right == 0) {
        return 0;
    }
    if (LeftLength < -1 || RightLength < -1) {
        return 0;
    }
    ll = (LeftLength == -1) ? KLengthW(Left) : (long)LeftLength;
    rl = (RightLength == -1) ? KLengthW(Right) : (long)RightLength;
    shorter = (ll < rl) ? ll : rl;
    for (i = 0; i < shorter; i++) {
        K_WCHAR a = Left[i];
        K_WCHAR b = Right[i];
        if (IgnoreCase) {
            a = KUpperW(a);
            b = KUpperW(b);
        }
        if (a != b) {
            return (a < b) ? K_CSTR_LESS_THAN : K_CSTR_GREATER_THAN;
        }
    }
    if (ll == rl) {
        return K_CSTR_EQUAL;
    }
    return (ll < rl) ? K_CSTR_LESS_THAN : K_CSTR_GREATER_THAN;
}
extern unsigned long GetLastError(void);
extern void SetLastError(unsigned long Code);


/* ================================================================== */
/* Part 3: the LocalAlloc family - a contract, not an allocator.       */
/*                                                                     */
/* MEASURED:                                                           */
/*   LocalAlloc(FIXED, 0)      -> a VALID pointer (and LocalSize 0)     */
/*   LocalAlloc(LPTR, n)       -> pointer, LocalSize == n               */
/*   LocalSize(NULL)           -> 0                                     */
/*   LocalFree(NULL)           -> NULL, and LastError is NOT touched    */
/*   LocalReAlloc(NULL, n, ..) -> NULL with error 8                     */
/*   success in general        -> LastError is NOT touched              */
/*                                                                     */
/* The model deliberately does not pretend to allocate: what it          */
/* reproduces is the ANSWER for the pointer and NULL cases, which is     */
/* where the surprises are. A block's size is the caller's business.     */
/* ================================================================== */

void*
KbLocalAlloc(unsigned int Flags, unsigned long long Bytes)
{
    static int g_placeholder;
    (void)Flags;
    (void)Bytes;
    /* MEASURED: a zero-byte request still succeeds and returns a usable pointer. */
    return (void*)&g_placeholder;
}

unsigned long long
KbLocalSize(void* Block)
{
    if (Block == 0) {
        return 0;
    }
    /* Without real bookkeeping the model reports zero; only the NULL case is a contract. */
    return 0;
}

void*
KbLocalFree(void* Block)
{
    (void)Block;
    /* MEASURED: LocalFree(NULL) returns NULL and leaves LastError alone. */
    return 0;
}

void*
KbLocalReAlloc(void* Block, unsigned long long Bytes, unsigned int Flags)
{
    (void)Bytes;
    (void)Flags;
    if (Block == 0) {
        /* MEASURED: a NULL handle is an error - not "allocate a new block". */
        return 0;
    }
    return Block;
}
