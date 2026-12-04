/*
 * user32.c - User32, part 1: wsprintf.
 *
 * WHY wsprintf. User32 is mostly windows, messages and menus, none of which can be verified without a desktop. But
 * wsprintf is a FORMATTER: pure, deterministic, and it lives in user32 rather than in the C runtime because it is small
 * enough to fit in the kernel's user32 footprint. Its output is a string, so the harness can compare it character for
 * character across a matrix of formats and arguments.
 *
 * WHAT IS MODELLED: the flags that wsprintf actually honours (-, 0, +, and space), width, precision for strings and
 * integers, and the conversion characters c, d, i, u, x, X, s, p and %. The l and h length modifiers are accepted and
 * ignored apart from their effect on which integer width is read, which is what the real one does on x64.
 *
 * WHAT IS NOT: floating point. wsprintf does not support it either - a "%f" comes out as the literal text - and that
 * oddity is compared rather than corrected, because the point is to reproduce the function and not to improve it.
 */

typedef unsigned char  U_BYTE;
typedef unsigned short U_WORD;
typedef unsigned long  U_DWORD;
typedef int            U_BOOL;
typedef char           U_CHAR;
typedef unsigned short U_WCHAR;

#define U_TRUE  1
#define U_FALSE 0

/* GCC's varargs builtins, so this file needs no headers at all. */
typedef __builtin_va_list U_VALIST;
#define U_VA_START(ap, last) __builtin_va_start(ap, last)
#define U_VA_END(ap)         __builtin_va_end(ap)
#define U_VA_ARG(ap, type)   __builtin_va_arg(ap, type)

extern int lstrlenA(const char*);
extern int lstrlenW(const U_WCHAR*);

/* ------------------------------------------------------------------ */
/* Number formatting                                                  */
/* ------------------------------------------------------------------ */

typedef struct _U_OUT {
    char* Buffer;
    int   Capacity;
    int   Length;
} U_OUT;

static void
UOutChar(U_OUT* Out, char c)
{
    if (Out->Length < Out->Capacity - 1) {
        Out->Buffer[Out->Length] = c;
    }
    Out->Length++;
}

/* Renders an unsigned value in the given base, into the tail of the buffer, and returns the digit count. */
static int
URenderUnsigned(unsigned long long Value, unsigned long Base, int Upper, char* Digits)
{
    static const char lower[] = "0123456789abcdef";
    static const char upper[] = "0123456789ABCDEF";
    const char* set = Upper ? upper : lower;
    char temp[72];
    int n = 0;
    int i;

    if (Value == 0) {
        Digits[0] = '0';
        return 1;
    }
    while (Value > 0) {
        temp[n++] = set[Value % Base];
        Value /= Base;
    }
    for (i = 0; i < n; i++) {
        Digits[i] = temp[n - 1 - i];
    }
    return n;
}

/*
 * Emits a formatted field: the optional sign or prefix, the zero padding, the digits, the precision zeros, and the
 * trailing spaces for the left-aligned case. The ORDER is what the harness checks - "%08d" and "%+08d" differ in where
 * the sign sits, and the space flag has its own rule.
 */
static void
UEmitNumber(U_OUT* Out, unsigned long long Magnitude, int Negative, unsigned long Base, int Upper,
            int Width, int ZeroPad, int LeftAlign, int Plus, int Space, int Precision, int HasPrefix)
{
    char digits[72];
    int digitCount = URenderUnsigned(Magnitude, Base, Upper, digits);
    int prefixLen = 0;
    char prefix[2];
    int zeroCount;
    int total;
    int i;

    if (Negative) {
        prefix[prefixLen++] = '-';
    } else if (Plus) {
        prefix[prefixLen++] = '+';
    } else if (Space) {
        prefix[prefixLen++] = ' ';
    }
    zeroCount = (Precision > digitCount) ? (Precision - digitCount) : 0;
    total = prefixLen + zeroCount + digitCount;
    if (HasPrefix) {
        total += 2;
    }
    if (!LeftAlign && !ZeroPad) {
        for (i = total; i < Width; i++) {
            UOutChar(Out, ' ');
        }
    }
    for (i = 0; i < prefixLen; i++) {
        UOutChar(Out, prefix[i]);
    }
    if (HasPrefix) {
        UOutChar(Out, '0');
        UOutChar(Out, (char)(Upper ? 'X' : 'x'));
    }
    if (!LeftAlign && ZeroPad && Precision < 0) {
        for (i = total; i < Width; i++) {
            UOutChar(Out, '0');
        }
    }
    for (i = 0; i < zeroCount; i++) {
        UOutChar(Out, '0');
    }
    for (i = 0; i < digitCount; i++) {
        UOutChar(Out, digits[i]);
    }
    if (LeftAlign) {
        for (i = total; i < Width; i++) {
            UOutChar(Out, ' ');
        }
    }
}

static void
UEmitString(U_OUT* Out, const char* Text, int Width, int LeftAlign, int Precision)
{
    int len;
    int i;

    /* MEASURED: a NULL string prints as NOTHING, not as "(null)". The first version printed "(null)" and the harness
     * caught it on "%s%s" with a null second argument. */
    if (Text == 0) {
        Text = "";
    }
    len = lstrlenA(Text);
    if (Precision >= 0 && Precision < len) {
        len = Precision;
    }
    if (!LeftAlign) {
        for (i = len; i < Width; i++) {
            UOutChar(Out, ' ');
        }
    }
    for (i = 0; i < len; i++) {
        UOutChar(Out, Text[i]);
    }
    if (LeftAlign) {
        for (i = len; i < Width; i++) {
            UOutChar(Out, ' ');
        }
    }
}

/* ------------------------------------------------------------------ */
/* The formatter                                                      */
/* ------------------------------------------------------------------ */

int
UserWsprintfA(char* Buffer, const char* Format, ...)
{
    U_OUT out;
    U_VALIST ap;
    const char* p = Format;

    out.Buffer = Buffer;
    out.Capacity = 1024;
    out.Length = 0;
    U_VA_START(ap, Format);
    while (*p != '\0') {
        if (*p != '%') {
            UOutChar(&out, *p++);
            continue;
        }
        p++;
        {
            int leftAlign = 0;
            int zeroPad = 0;
            int plus = 0;
            int space = 0;
            int alternate = 0;
            int width = 0;
            int precision = -1;

            for (;;) {
                if (*p == '-') { leftAlign = 1; p++; }
                else if (*p == '0') { zeroPad = 1; p++; }
                /*
                 * MEASURED: wsprintf does NOT support the '+' or space flag. Both come out as unknown conversions, so
                 * "%+d" prints "+d" and "% d" prints " d" - the flag character is echoed. Treating them as flags was the
                 * first version's behaviour and it disagreed on every such format.
                 */
                else if (*p == '#') { alternate = 1; p++; }
                else break;
            }
            while (*p >= '0' && *p <= '9') {
                width = width * 10 + (*p - '0');
                p++;
            }
            if (*p == '.') {
                p++;
                precision = 0;
                while (*p >= '0' && *p <= '9') {
                    precision = precision * 10 + (*p - '0');
                    p++;
                }
            }
            /* Length modifiers are accepted and ignored: wsprintf reads everything as 32-bit on this build. */
            while (*p == 'l' || *p == 'h' || *p == 'L' || *p == 'I') {
                p++;
            }
            switch (*p) {
            case 'c':
                UOutChar(&out, (char)U_VA_ARG(ap, int));
                p++;
                break;
            case 'd':
            case 'i': {
                int v = U_VA_ARG(ap, int);
                unsigned long long mag = (v < 0) ? (unsigned long long)(-(long long)v) : (unsigned long long)v;
                UEmitNumber(&out, mag, v < 0, 10, 0, width, zeroPad, leftAlign, plus, space, precision, 0);
                p++;
                break;
            }
            case 'u': {
                unsigned int v = U_VA_ARG(ap, unsigned int);
                UEmitNumber(&out, v, 0, 10, 0, width, zeroPad, leftAlign, plus, space, precision, 0);
                p++;
                break;
            }
            case 'x':
            case 'X': {
                unsigned int v = U_VA_ARG(ap, unsigned int);
                UEmitNumber(&out, v, 0, 16, (*p == 'X'), width, zeroPad, leftAlign, plus, space, precision,
                            alternate);
                p++;
                break;
            }
            case 's':
                UEmitString(&out, U_VA_ARG(ap, const char*), width, leftAlign, precision);
                p++;
                break;
            case 'p': {
                void* v = U_VA_ARG(ap, void*);
                /* MEASURED: on x64 the pointer is printed as SIXTEEN upper-case hex digits, zero padded, because the
                 * real function formats the full 64-bit value. Truncating to 32 bits was the first version. */
                UEmitNumber(&out, (unsigned long long)v, 0, 16, 1,
                            16, 1, 0, 0, 0, -1, 0);
                p++;
                break;
            }
            case '%':
                UOutChar(&out, '%');
                p++;
                break;
            case '\0':
                UOutChar(&out, '%');
                break;
            default:
                /*
                 * An unknown conversion is emitted as the raw character after the '%', which is what makes wsprintf
                 * print "f" for "%f" - there is no floating point support, so the letter is passed through.
                 */
                if (precision >= 0 || width != 0 || leftAlign || zeroPad || plus || space || alternate) {
                    /* still just the character */
                }
                UOutChar(&out, *p);
                p++;
                break;
            }
        }
    }
    U_VA_END(ap);
    if (out.Capacity > 0) {
        int terminator = (out.Length < out.Capacity) ? out.Length : out.Capacity - 1;
        Buffer[terminator] = '\0';
    }
    return (out.Length < out.Capacity) ? out.Length : out.Capacity - 1;
}
