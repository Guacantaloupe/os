/*
 * user32.c - User32, part 2: the character classification and case-mapping family.
 *
 * WHY THIS BATCH. These are pure functions over a single unit - no window, no DC, no state - and they carry a quirk that
 * a model written from the documentation alone gets wrong:
 *
 *   THE SINGLE-CHARACTER CONVENTION. CharUpperA/CharLowerA take an LPCSTR that is EITHER a pointer to a string OR a
 *   character packed into the low word. When the whole value fits in 16 bits it is a character, the function maps it and
 *   returns it AS A POINTER-SIZED VALUE, and nothing is written through it. That is why the prototypes return LPSTR and
 *   why callers can write (char)CharUpperA((LPSTR)"a").
 *
 *   CharUpperBuffA/CharLowerBuffA DO NOT do that - they always take a buffer and a count. Mixing the two conventions is
 *   the classic bug.
 *
 * WHAT IS MODELLED: ASCII only. Case mapping above 0x7F depends on the system ANSI code page, which on this machine is
 * 936, and a table for that is a GAP rather than something to guess. The harness therefore stays in ASCII and the gap is
 * recorded.
 */

typedef unsigned char  U2_BYTE;
typedef unsigned short U2_WORD;
typedef unsigned long  U2_DWORD;
typedef int            U2_BOOL;

#define U2_TRUE  1
#define U2_FALSE 0

extern int lstrlenA(const char*);

static U2_BOOL
U2IsAlphaA(U2_BYTE c)
{
    return ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) ? U2_TRUE : U2_FALSE;
}

static U2_BOOL
U2IsDigitA(U2_BYTE c)
{
    return (c >= '0' && c <= '9') ? U2_TRUE : U2_FALSE;
}

static U2_BYTE
U2UpperA(U2_BYTE c)
{
    return (c >= 'a' && c <= 'z') ? (U2_BYTE)(c - 32) : c;
}

static U2_BYTE
U2LowerA(U2_BYTE c)
{
    return (c >= 'A' && c <= 'Z') ? (U2_BYTE)(c + 32) : c;
}

/* ------------------------------------------------------------------ */
/* The single-character convention                                    */
/* ------------------------------------------------------------------ */

/*
 * A value with nothing in the high bits is a CHARACTER, not an address. The test is on the whole pointer-sized value, and
 * the mapped character comes back in the same pointer-sized result.
 */
static int
U2IsPackedCharA(const char* Value)
{
    unsigned long long raw = (unsigned long long)Value;
    return (raw <= 0xFFFFull) ? 1 : 0;
}

char*
UserCharUpperA(char* Value)
{
    if (Value == 0) {
        return 0;
    }
    if (U2IsPackedCharA(Value)) {
        unsigned long long raw = (unsigned long long)Value;
        return (char*)(unsigned long long)U2UpperA((U2_BYTE)(raw & 0xFFull));
    }
    {
        char* p = Value;
        while (*p != '\0') {
            *p = (char)U2UpperA((U2_BYTE)*p);
            p++;
        }
    }
    return Value;
}

char*
UserCharLowerA(char* Value)
{
    if (Value == 0) {
        return 0;
    }
    if (U2IsPackedCharA(Value)) {
        unsigned long long raw = (unsigned long long)Value;
        return (char*)(unsigned long long)U2LowerA((U2_BYTE)(raw & 0xFFull));
    }
    {
        char* p = Value;
        while (*p != '\0') {
            *p = (char)U2LowerA((U2_BYTE)*p);
            p++;
        }
    }
    return Value;
}

/*
 * The wide versions use the same convention but the packed value is a WCHAR, so the cutoff is 0xFFFF and only the low 16
 * bits are mapped.
 */
U2_WORD*
UserCharUpperW(U2_WORD* Value)
{
    if (Value == 0) {
        return 0;
    }
    if (U2IsPackedCharA((const char*)Value)) {
        U2_WORD c = (U2_WORD)((unsigned long long)Value);
        if (c >= (U2_WORD)'a' && c <= (U2_WORD)'z') {
            c = (U2_WORD)(c - 32);
        }
        return (U2_WORD*)(unsigned long long)c;
    }
    {
        U2_WORD* p = Value;
        while (*p != 0) {
            if (*p >= (U2_WORD)'a' && *p <= (U2_WORD)'z') {
                *p = (U2_WORD)(*p - 32);
            }
            p++;
        }
    }
    return Value;
}

U2_WORD*
UserCharLowerW(U2_WORD* Value)
{
    if (Value == 0) {
        return 0;
    }
    if (U2IsPackedCharA((const char*)Value)) {
        U2_WORD c = (U2_WORD)((unsigned long long)Value);
        if (c >= (U2_WORD)'A' && c <= (U2_WORD)'Z') {
            c = (U2_WORD)(c + 32);
        }
        return (U2_WORD*)(unsigned long long)c;
    }
    {
        U2_WORD* p = Value;
        while (*p != 0) {
            if (*p >= (U2_WORD)'A' && *p <= (U2_WORD)'Z') {
                *p = (U2_WORD)(*p + 32);
            }
            p++;
        }
    }
    return Value;
}

/* ------------------------------------------------------------------ */
/* The buffer convention                                              */
/* ------------------------------------------------------------------ */

/*
 * These ALWAYS treat the argument as an address, even when the value would fit in 16 bits. They also return the number of
 * characters converted, not the buffer.
 */
U2_DWORD
UserCharUpperBuffA(char* Buffer, U2_DWORD Count)
{
    U2_DWORD i;
    if (Buffer == 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        Buffer[i] = (char)U2UpperA((U2_BYTE)Buffer[i]);
    }
    return Count;
}

U2_DWORD
UserCharLowerBuffA(char* Buffer, U2_DWORD Count)
{
    U2_DWORD i;
    if (Buffer == 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        Buffer[i] = (char)U2LowerA((U2_BYTE)Buffer[i]);
    }
    return Count;
}

U2_DWORD
UserCharUpperBuffW(U2_WORD* Buffer, U2_DWORD Count)
{
    U2_DWORD i;
    if (Buffer == 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        if (Buffer[i] >= (U2_WORD)'a' && Buffer[i] <= (U2_WORD)'z') {
            Buffer[i] = (U2_WORD)(Buffer[i] - 32);
        }
    }
    return Count;
}

U2_DWORD
UserCharLowerBuffW(U2_WORD* Buffer, U2_DWORD Count)
{
    U2_DWORD i;
    if (Buffer == 0) {
        return 0;
    }
    for (i = 0; i < Count; i++) {
        if (Buffer[i] >= (U2_WORD)'A' && Buffer[i] <= (U2_WORD)'Z') {
            Buffer[i] = (U2_WORD)(Buffer[i] + 32);
        }
    }
    return Count;
}

/* ------------------------------------------------------------------ */
/* Classification                                                     */
/* ------------------------------------------------------------------ */

U2_BOOL
UserIsCharAlphaA(char c)
{
    return U2IsAlphaA((U2_BYTE)c);
}

U2_BOOL
UserIsCharAlphaNumericA(char c)
{
    U2_BYTE b = (U2_BYTE)c;
    return (U2IsAlphaA(b) || U2IsDigitA(b)) ? U2_TRUE : U2_FALSE;
}

U2_BOOL
UserIsCharUpperA(char c)
{
    U2_BYTE b = (U2_BYTE)c;
    if (!U2IsAlphaA(b)) {
        return U2_FALSE;
    }
    return (b >= 'A' && b <= 'Z') ? U2_TRUE : U2_FALSE;
}

U2_BOOL
UserIsCharLowerA(char c)
{
    U2_BYTE b = (U2_BYTE)c;
    if (!U2IsAlphaA(b)) {
        return U2_FALSE;
    }
    return (b >= 'a' && b <= 'z') ? U2_TRUE : U2_FALSE;
}

U2_BOOL
UserIsCharAlphaW(U2_WORD c)
{
    return ((c >= (U2_WORD)'A' && c <= (U2_WORD)'Z') || (c >= (U2_WORD)'a' && c <= (U2_WORD)'z')) ? U2_TRUE : U2_FALSE;
}

U2_BOOL
UserIsCharAlphaNumericW(U2_WORD c)
{
    if (c >= (U2_WORD)'0' && c <= (U2_WORD)'9') {
        return U2_TRUE;
    }
    return UserIsCharAlphaW(c);
}

U2_BOOL
UserIsCharUpperW(U2_WORD c)
{
    return (c >= (U2_WORD)'A' && c <= (U2_WORD)'Z') ? U2_TRUE : U2_FALSE;
}

U2_BOOL
UserIsCharLowerW(U2_WORD c)
{
    return (c >= (U2_WORD)'a' && c <= (U2_WORD)'z') ? U2_TRUE : U2_FALSE;
}

/* ------------------------------------------------------------------ */
/* Walking a string                                                   */
/* ------------------------------------------------------------------ */

/*
 * CharNextA advances by one character, which in a multi-byte code page can be two bytes; CharNextA on a NUL stays on the
 * NUL. CharPrevA walks back one character and never goes before the start.
 */
char*
UserCharNextA(const char* p)
{
    if (p == 0 || *p == '\0') {
        return (char*)p;
    }
    p++;
    if ((*p & 0xC0) == 0x80) {
        p++;
        if ((*p & 0xC0) == 0x80) {
            p++;
        }
    }
    return (char*)p;
}

char*
UserCharPrevA(const char* Start, const char* Current)
{
    if (Current <= Start) {
        return (char*)Start;
    }
    Current--;
    while (Current > Start && ((*Current & 0xC0) == 0x80)) {
        Current--;
    }
    return (char*)Current;
}
