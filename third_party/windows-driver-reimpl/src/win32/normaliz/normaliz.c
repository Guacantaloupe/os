/*
 * normaliz.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 5, forwarders 5, EAT slots 5, ordinal-only 0
 */

typedef struct _NORMALIZ_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} NORMALIZ_EXPORT;

const char* const g_NORMALIZ_ModuleName = "normaliz.dll";
const int g_NORMALIZ_NamedCount = 5;
const int g_NORMALIZ_SlotCount = 5;

const NORMALIZ_EXPORT g_NORMALIZ_Exports[] = {
    { "IdnToAscii", "kernelbase.IdnToAscii" },
    { "IdnToNameprepUnicode", "kernelbase.IdnToNameprepUnicode" },
    { "IdnToUnicode", "kernelbase.IdnToUnicode" },
    { "IsNormalizedString", "kernelbase.IsNormalizedString" },
    { "NormalizeString", "kernelbase.NormalizeString" },
};

const int g_NORMALIZ_ExportCount = 5;

/* ================================================================== */
/* Part 2: IdnToAscii / IdnToUnicode, with a real punycode codec.      */
/*                                                                     */
/* MEASURED (see analysis/win32/normaliz_analysis.md):                 */
/*   IdnToAscii(L"example.com")        -> "example.com"    (12 incl NUL) */
/*   IdnToAscii(L"b\u00fccher.example")-> "xn--bcher-kva.example" (22)   */
/*   IdnToAscii(L"M\u00dcNCHEN.de")    -> "xn--mnchen-3ya.de" (18)       */
/*   IdnToAscii(L"xn--bcher-kva.example") -> unchanged     (22)          */
/*   IdnToAscii(L"")                   -> 0, LastError 0x7B (INVALID_NAME) */
/*   IdnToUnicode(L"xn--bcher-kva.example") -> "b\u00fccher.example" (15) */
/* Both buffers are WCHAR: the "Ascii" in the name is the DNS A-label     */
/* form, not the character type. The uppercase input is LOWERCASED before */
/* punycode ("M\u00dcNCHEN" -> "xn--mnchen-3ya").                          */
/* ================================================================== */

static int NlIsAssigned(unsigned short c);   /* defined at the end; used by NlIdnToAscii */

#define NL_PUNY_BASE 36
#define NL_PUNY_TMIN 1
#define NL_PUNY_TMAX 26
#define NL_PUNY_SKEW 38
#define NL_PUNY_DAMP 700
#define NL_PUNY_INITIAL_BIAS 72
#define NL_PUNY_INITIAL_N 128

static unsigned int NlPunyAdapt(unsigned long long Delta, unsigned int NumPoints, int FirstTime)
{
    unsigned int k = 0;
    Delta = FirstTime ? (Delta / NL_PUNY_DAMP) : (Delta / 2);
    Delta += Delta / NumPoints;
    while (Delta > ((NL_PUNY_BASE - NL_PUNY_TMIN) * NL_PUNY_TMAX) / 2) {
        Delta /= (NL_PUNY_BASE - NL_PUNY_TMIN);
        k += NL_PUNY_BASE;
    }
    return (unsigned int)(k + (((NL_PUNY_BASE - NL_PUNY_TMIN + 1) * Delta) / (Delta + NL_PUNY_SKEW)));
}

static unsigned int NlPunyThreshold(unsigned int k, unsigned int Bias)
{
    if (k <= Bias + NL_PUNY_TMIN) { return NL_PUNY_TMIN; }
    if (k >= Bias + NL_PUNY_TMAX) { return NL_PUNY_TMAX; }
    return k - Bias;
}

static unsigned short NlPunyDigit(unsigned int D)
{
    return (unsigned short)((D < 26) ? ('a' + D) : ('0' + (D - 26)));
}

static int NlPunyValue(unsigned short c)
{
    if (c >= 'a' && c <= 'z') { return (int)(c - 'a'); }
    if (c >= 'A' && c <= 'Z') { return (int)(c - 'A'); }
    if (c >= '0' && c <= '9') { return (int)(c - '0') + 26; }
    return -1;
}

/* Returns the number of characters written (no NUL), or 0 on failure. */
static unsigned long NlPunyEncode(const unsigned short* In, unsigned long InLen,
                                  unsigned short* Out, unsigned long Cap)
{
    unsigned long long n = NL_PUNY_INITIAL_N;
    unsigned long long delta = 0;
    unsigned int bias = NL_PUNY_INITIAL_BIAS;
    unsigned long b = 0, h = 0, out = 0;
    unsigned long i;

    for (i = 0; i < InLen; i++) {
        if (In[i] < 0x80u) {
            if (out >= Cap) { return 0; }
            Out[out++] = In[i];
            b++;
        }
    }
    h = b;
    if (b > 0) {
        if (out >= Cap) { return 0; }
        Out[out++] = '-';   /* the delimiter after the basic code points */
    }
    while (h < InLen) {
        unsigned long long m = 0xFFFFFFFFull;
        for (i = 0; i < InLen; i++) {
            if ((unsigned long long)In[i] >= n && (unsigned long long)In[i] < m) { m = In[i]; }
        }
        delta += (m - n) * (unsigned long long)(h + 1);
        n = m;
        for (i = 0; i < InLen; i++) {
            if ((unsigned long long)In[i] < n) {
                delta++;
            } else if ((unsigned long long)In[i] == n) {
                unsigned long long q = delta;
                unsigned int k;
                for (k = NL_PUNY_BASE; ; k += NL_PUNY_BASE) {
                    unsigned int t = NlPunyThreshold(k, bias);
                    if (q < t) { break; }
                    if (out >= Cap) { return 0; }
                    Out[out++] = NlPunyDigit((unsigned int)(t + (q - t) % (NL_PUNY_BASE - t)));
                    q = (q - t) / (NL_PUNY_BASE - t);
                }
                if (out >= Cap) { return 0; }
                Out[out++] = NlPunyDigit((unsigned int)q);
                bias = NlPunyAdapt(delta, (unsigned int)(h + 1), h == b);
                delta = 0;
                h++;
            }
        }
        delta++;
        n++;
    }
    return out;
}

/* Returns the number of characters written (no NUL), or 0 on failure. */
static unsigned long NlPunyDecode(const unsigned short* In, unsigned long InLen,
                                  unsigned short* Out, unsigned long Cap)
{
    unsigned long long n = NL_PUNY_INITIAL_N;
    unsigned long long i2 = 0;
    unsigned int bias = NL_PUNY_INITIAL_BIAS;
    unsigned long out = 0, b = 0;
    unsigned long lastDelim = 0xFFFFFFFFul;
    unsigned long p;

    for (p = 0; p < InLen; p++) {
        if (In[p] == (unsigned short)'-') { lastDelim = p; }
    }
    if (lastDelim != 0xFFFFFFFFul) {
        for (p = 0; p < lastDelim; p++) {
            if (In[p] >= 0x80u) { return 0; }
            if (out >= Cap) { return 0; }
            Out[out++] = In[p];
        }
        b = out;
        p = lastDelim + 1;
    } else {
        p = 0;
    }
    while (p < InLen) {
        unsigned long long oldi = i2, w = 1;
        unsigned int k;
        for (k = NL_PUNY_BASE; ; k += NL_PUNY_BASE) {
            int digit;
            unsigned int t;
            if (p >= InLen) { return 0; }
            digit = NlPunyValue(In[p]);
            if (digit < 0) { return 0; }
            p++;
            i2 += (unsigned long long)digit * w;
            t = NlPunyThreshold(k, bias);
            if ((unsigned int)digit < t) { break; }
            w *= (unsigned long long)(NL_PUNY_BASE - t);
            if (w > 0xFFFFFFFFull) { return 0; }
        }
        bias = NlPunyAdapt(i2 - oldi, (unsigned int)(out + 1), oldi == 0);
        n += i2 / (unsigned long long)(out + 1);
        i2 %= (unsigned long long)(out + 1);
        if (n > 0xFFFFull) { return 0; }
        if (out >= Cap) { return 0; }
        {
            unsigned long idx = (unsigned long)i2;
            unsigned long j;
            for (j = out; j > idx; j--) {
                Out[j] = Out[j - 1];
            }
        }
        Out[i2] = (unsigned short)n;
        out++;
        i2++;
    }
    (void)b;
    return out;
}

static unsigned short NlLower(unsigned short c)
{
    if (c >= (unsigned short)'A' && c <= (unsigned short)'Z') {
        return (unsigned short)(c - (unsigned short)'A' + (unsigned short)'a');
    }
    if (c >= 0xC0u && c <= 0xDEu && c != 0xD7u) {
        return (unsigned short)(c + 0x20u);
    }
    return c;
}

/* IdnToAscii: per label, lowercase; if every character is ASCII copy it, else "xn--" + punycode.
 * Returns the length INCLUDING the terminating NUL, or 0 with *Error = 0x7B for an empty input. */
unsigned long
NlIdnToAscii(const unsigned short* In, unsigned short* Out, unsigned long Cap, unsigned long Flags, unsigned long* Error)
{
    unsigned long inLen = 0;
    unsigned long i = 0;
    unsigned long out = 0;

    if (Error != 0) { *Error = 0; }
    if (In == 0 || Out == 0) {
        if (Error != 0) { *Error = 87u; }
        return 0;
    }
    while (In[inLen] != 0) { inLen++; }
    if (inLen == 0) {
        if (Error != 0) { *Error = 0x7Bu; }
        Out[0] = 0;
        return 0;
    }
    while (i <= inLen) {
        unsigned long start = i;
        unsigned long len;
        int isAscii = 1;
        unsigned long k;
        while (i < inLen && In[i] != (unsigned short)'.') { i++; }
        len = i - start;
        /* MEASURED: a label longer than 63 characters is rejected with 0x7B (a 63-char
         * label is accepted and returns 64). */
        if (len > 63) {
            if (Error != 0) { *Error = 0x7Bu; }
            Out[0] = 0;
            return 0;
        }
        for (k = 0; k < len; k++) {
            if (In[start + k] >= 0x80u) { isAscii = 0; break; }
        }
        /* MEASURED: with IDN_USE_STD3_ASCII_RULES (2) a label containing anything that is
         * not [A-Za-z0-9-] is rejected with 0x7B - "a_b.com" fails only when the flag is set. */
        if (isAscii && (Flags & 2u) != 0u) {
            for (k = 0; k < len; k++) {
                unsigned short c = In[start + k];
                int okc = ((c >= (unsigned short)'a' && c <= (unsigned short)'z') ||
                           (c >= (unsigned short)'A' && c <= (unsigned short)'Z') ||
                           (c >= (unsigned short)'0' && c <= (unsigned short)'9') ||
                           c == (unsigned short)'-');
                if (!okc) {
                    if (Error != 0) { *Error = 0x7Bu; }
                    Out[0] = 0;
                    return 0;
                }
            }
        }
        if (isAscii && !(len > 4 && In[start] == (unsigned short)'x' && In[start + 1] == (unsigned short)'n'
                         && In[start + 2] == (unsigned short)'-' && In[start + 3] == (unsigned short)'-')) {
            for (k = 0; k < len; k++) {
                /* MEASURED: a pure-ASCII label is copied UNCHANGED - "EXAMPLE.COM" comes back
                 * as "EXAMPLE.COM". Only the label that is being punycode-encoded is
                 * lowercased ("MÜNCHEN" -> "xn--mnchen-3ya"). */
                if (out + 1 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
                Out[out++] = In[start + k];
            }
        } else if (len > 4 && In[start] == (unsigned short)'x' && In[start + 1] == (unsigned short)'n'
                   && In[start + 2] == (unsigned short)'-' && In[start + 3] == (unsigned short)'-') {
            for (k = 0; k < len; k++) {
                if (out + 1 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
                Out[out++] = NlLower(In[start + k]);
            }
        } else {
            unsigned short lowered[256];
            unsigned long n;
            if (len > 256) { if (Error != 0) { *Error = 0x7Bu; } return 0; }
            for (k = 0; k < len; k++) { lowered[k] = NlLower(In[start + k]); }
            /* MEASURED: unassigned code points are rejected unless IDN_ALLOW_UNASSIGNED (bit 0). */
            if ((Flags & 1u) == 0u) {
                for (k = 0; k < len; k++) {
                    if (lowered[k] >= 0x80u && !NlIsAssigned(lowered[k])) {
                        if (Error != 0) { *Error = 0x7Bu; }
                        Out[0] = 0;
                        return 0;
                    }
                }
            }
            if (out + 4 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
            Out[out++] = (unsigned short)'x';
            Out[out++] = (unsigned short)'n';
            Out[out++] = (unsigned short)'-';
            Out[out++] = (unsigned short)'-';
            n = NlPunyEncode(lowered, len, Out + out, Cap - out - 1);
            if (n == 0) { if (Error != 0) { *Error = 0x7Bu; } return 0; }
            out += n;
        }
        if (i < inLen) {
            if (out + 1 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
            Out[out++] = (unsigned short)'.';
            i++;
        } else {
            break;
        }
    }
    Out[out] = 0;
    return out + 1;
}

/* IdnToUnicode: per label, if it is an A-label ("xn--"), punycode-decode it; else copy. */
unsigned long
NlIdnToUnicode(const unsigned short* In, unsigned short* Out, unsigned long Cap, unsigned long Flags, unsigned long* Error)
{
    unsigned long inLen = 0;
    unsigned long i = 0;
    unsigned long out = 0;

    if (Error != 0) { *Error = 0; }
    (void)Flags;   /* the STD3 flag was only measured on the IdnToAscii side */
    if (In == 0 || Out == 0) {
        if (Error != 0) { *Error = 87u; }
        return 0;
    }
    while (In[inLen] != 0) { inLen++; }
    if (inLen == 0) {
        if (Error != 0) { *Error = 0x7Bu; }
        Out[0] = 0;
        return 0;
    }
    while (i <= inLen) {
        unsigned long start = i;
        unsigned long len;
        unsigned long k;
        while (i < inLen && In[i] != (unsigned short)'.') { i++; }
        len = i - start;
        if (len > 4 && (In[start] == (unsigned short)'x' || In[start] == (unsigned short)'X')
                     && (In[start + 1] == (unsigned short)'n' || In[start + 1] == (unsigned short)'N')
                     && In[start + 2] == (unsigned short)'-' && In[start + 3] == (unsigned short)'-') {
            unsigned long n = NlPunyDecode(In + start + 4, len - 4, Out + out, Cap - out - 1);
            if (n == 0) { if (Error != 0) { *Error = 0x7Bu; } return 0; }
            out += n;
        } else {
            for (k = 0; k < len; k++) {
                if (out + 1 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
                Out[out++] = In[start + k];
            }
        }
        if (i < inLen) {
            if (out + 1 >= Cap) { if (Error != 0) { *Error = 122u; } return 0; }
            Out[out++] = (unsigned short)'.';
            i++;
        } else {
            break;
        }
    }
    Out[out] = 0;
    return out + 1;
}

/* MEASURED: an unassigned code point makes IdnToAscii fail with 0x7B unless
 * IDN_ALLOW_UNASSIGNED (bit 0) is set. U+0378 is rejected without the flag and accepted with it
 * (producing "xn--ab-g4b"), and U+00FC / U+00DC / U+4E2D are all accepted without it.
 *
 * GAP: this is a STUB, not a Unicode assignment table. Only the code points that were measured
 * are listed; everything else is treated as assigned. A full model would need the Unicode
 * database, and claiming one here would be a lie. */
static int
NlIsAssigned(unsigned short c)
{
    if (c == 0x0378u) { return 0; }   /* measured unassigned */
    if (c == 0x0379u) { return 0; }   /* the other unassigned slot in the Greek block */
    return 1;
}
