/*
 * advapi32.c - Advapi32, part 1: the security descriptor binary format.
 *
 * WHY THIS PART OF ADVAPI32 FIRST. Advapi32 is mostly a facade: the import graph puts it in the middle of the core
 * cycle, and most of its registry, service and audit surface forwards into KernelBase, sechost and rpcrt4, so a model
 * of those entry points would be a model of somebody else's answer. The SECURITY DESCRIPTOR layer is different: the
 * SID, ACL and security-descriptor APIs are pure functions over a documented binary layout, they read no system
 * state, and their contract is "produce exactly these bytes". That makes them the part of advapi32 that can actually
 * be verified by comparison.
 *
 * THE LAYOUTS, all of which the byte comparison enforces:
 *
 *   SID      Revision (1 byte), SubAuthorityCount (1), IdentifierAuthority (6), SubAuthority[count] (4 each)
 *            so the length is 8 + 4*count, and a SID with 15 sub-authorities is 68 bytes.
 *
 *   ACL      AclRevision (1), Sbz1 (1), AclSize (2), AceCount (2), Sbz2 (2), then the ACEs.
 *
 *   ACE      AceType (1), AceFlags (1), AceSize (2), then the body. An ACCESS_ALLOWED_ACE continues with
 *            ACCESS_MASK (4) and the SID inline.
 *
 *   SECURITY_DESCRIPTOR  Revision (1), Sbz1 (1), Control (2), then Owner, Group, Sacl, Dacl as pointers. A
 *            self-relative descriptor replaces those pointers with offsets and is what the ACL APIs operate on.
 *
 * WHAT IS NOT MODELLED: anything that needs a token, a registry key or a service database. Those are recorded as
 * GAPs in the analysis document. FreeSid/AllocateAndInitializeSid are also absent because they cross the allocator
 * boundary, which this project already learned to keep out of a differential test.
 */

typedef unsigned char  ADV_BYTE;
typedef unsigned short ADV_WORD;
typedef unsigned long  ADV_DWORD;
typedef int            ADV_BOOL;
typedef void*          ADV_PSID;
typedef void*          ADV_PACL;
typedef void*          ADV_PSECURITY_DESCRIPTOR;

#define ADV_TRUE  1
#define ADV_FALSE 0

typedef struct _ADV_SID_IDENTIFIER_AUTHORITY {
    ADV_BYTE Value[6];
} ADV_SID_IDENTIFIER_AUTHORITY;

typedef struct _ADV_SID {
    ADV_BYTE Revision;
    ADV_BYTE SubAuthorityCount;
    ADV_SID_IDENTIFIER_AUTHORITY IdentifierAuthority;
    ADV_DWORD SubAuthority[1];
} ADV_SID;

typedef struct _ADV_ACL {
    ADV_BYTE AclRevision;
    ADV_BYTE Sbz1;
    ADV_WORD AclSize;
    ADV_WORD AceCount;
    ADV_WORD Sbz2;
} ADV_ACL;

typedef struct _ADV_ACE_HEADER {
    ADV_BYTE AceType;
    ADV_BYTE AceFlags;
    ADV_WORD AceSize;
} ADV_ACE_HEADER;

typedef struct _ADV_ACCESS_ALLOWED_ACE {
    ADV_ACE_HEADER Header;
    ADV_DWORD Mask;
    ADV_DWORD SidStart;
} ADV_ACCESS_ALLOWED_ACE;

/*
 * THE FOUR COMPONENT FIELDS ARE POINTER-SIZED, and getting that wrong cost a measurement.
 *
 * The self-relative wire format stores them as 32-bit OFFSETS, so a model that uses ADV_DWORD for them produces a
 * 20-byte structure. Measured: the real GetSecurityDescriptorLength returns 40 for a freshly initialised descriptor,
 * and the harness caught the 20-vs-40 mismatch immediately. On x64 the in-memory SECURITY_DESCRIPTOR uses PVOID for
 * all four, so the structure is 1 + 1 + 2 + 4*8 = 40 bytes.
 */
typedef struct _ADV_SECURITY_DESCRIPTOR {
    ADV_BYTE           Revision;
    ADV_BYTE           Sbz1;
    ADV_WORD           Control;
    unsigned long long Owner;
    unsigned long long Group;
    unsigned long long Sacl;
    unsigned long long Dacl;
} ADV_SECURITY_DESCRIPTOR;

typedef struct _ADV_ACL_SIZE_INFORMATION {
    ADV_DWORD AceCount;
    ADV_DWORD AclBytesInUse;
    ADV_DWORD AclBytesFree;
} ADV_ACL_SIZE_INFORMATION;

#define ADV_SID_REVISION      1
#define ADV_ACL_REVISION      2
#define ADV_SD_REVISION       1
#define ADV_SE_SELF_RELATIVE  0x8000
#define ADV_SE_DACL_PRESENT   0x0004
#define ADV_VALID_SID_COUNT   15
#define ADV_ACCESS_ALLOWED_ACE_TYPE 0x00
#define ADV_ACCESS_DENIED_ACE_TYPE  0x01
#define ADV_AclSizeInformation      2

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);
extern int   lstrlenA(const char*);

/* Declared here rather than relying on the runtime's memcmp: this file must not depend on which CRT the harness
 * linked, and the comparison result is only ever tested against zero. */
static int AdvMemcmpLocal(const void* A, const void* B, unsigned long long N);

/* ------------------------------------------------------------------ */
/* SID: length, validity, copy, comparison                           */
/* ------------------------------------------------------------------ */

ADV_DWORD
AdvGetSidLengthRequired(ADV_BYTE SubAuthorityCount)
{
    /* 8 fixed bytes plus four per sub-authority. Measured: a 15-sub-authority SID is 68 bytes and the API refuses
     * a count above 15, so 68 is the maximum this can return. */
    return 8ul + 4ul * (ADV_DWORD)SubAuthorityCount;
}

ADV_DWORD
AdvGetLengthSid(ADV_PSID Sid)
{
    const ADV_SID* s = (const ADV_SID*)Sid;
    if (s == 0) {
        return 0;
    }
    return AdvGetSidLengthRequired(s->SubAuthorityCount);
}

/*
 * Validity is structural, not semantic: revision 1 and at most 15 sub-authorities. Nothing checks that the
 * authority or the sub-authorities mean anything, and the harness confirms that a SID with a nonsense authority is
 * still "valid".
 */
ADV_BOOL
AdvIsValidSid(ADV_PSID Sid)
{
    const ADV_SID* s = (const ADV_SID*)Sid;
    if (s == 0) {
        return ADV_FALSE;
    }
    if (s->Revision != ADV_SID_REVISION) {
        return ADV_FALSE;
    }
    return (s->SubAuthorityCount <= ADV_VALID_SID_COUNT) ? ADV_TRUE : ADV_FALSE;
}

ADV_BOOL
AdvCopySid(ADV_DWORD DestinationLength, ADV_PSID Destination, ADV_PSID Source)
{
    ADV_DWORD need;
    if (!AdvIsValidSid(Source)) {
        return ADV_FALSE;
    }
    need = AdvGetLengthSid(Source);
    if (DestinationLength < need || Destination == 0) {
        return ADV_FALSE;
    }
    memcpy(Destination, Source, need);
    return ADV_TRUE;
}

/*
 * EqualSid compares the LENGTH first and then the bytes. That order matters for the harness: two SIDs with the same
 * bytes but different counts cannot exist, but a longer SID compared against a shorter prefix must answer FALSE, and
 * comparing only the shorter length would answer TRUE.
 */
static int
AdvMemcmpLocal(const void* A, const void* B, unsigned long long N)
{
    const unsigned char* a = (const unsigned char*)A;
    const unsigned char* b = (const unsigned char*)B;
    while (N-- > 0) {
        if (*a != *b) {
            return (int)(*a - *b);
        }
        a++;
        b++;
    }
    return 0;
}

ADV_BOOL
AdvEqualSid(ADV_PSID A, ADV_PSID B)
{
    ADV_DWORD la;
    ADV_DWORD lb;
    if (!AdvIsValidSid(A) || !AdvIsValidSid(B)) {
        return ADV_FALSE;
    }
    la = AdvGetLengthSid(A);
    lb = AdvGetLengthSid(B);
    if (la != lb) {
        return ADV_FALSE;
    }
    return (AdvMemcmpLocal(A, B, la) == 0) ? ADV_TRUE : ADV_FALSE;
}

/*
 * MEASURED: there is NO bounds check. The real function returns a pointer for any index at all - the harness asked
 * for index 20 on a SID with 0 sub-authorities and got a non-NULL pointer at offset 8+4*20. Returning NULL past the
 * count was the first version's behaviour and it disagreed on 19 cases.
 */
ADV_PSID
AdvGetSidSubAuthority(ADV_PSID Sid, ADV_DWORD Index)
{
    ADV_SID* s = (ADV_SID*)Sid;
    if (s == 0) {
        return 0;
    }
    return (ADV_PSID)&s->SubAuthority[Index];
}

ADV_BYTE*
AdvGetSidSubAuthorityCount(ADV_PSID Sid)
{
    ADV_SID* s = (ADV_SID*)Sid;
    if (s == 0) {
        return 0;
    }
    return &s->SubAuthorityCount;
}

ADV_SID_IDENTIFIER_AUTHORITY*
AdvGetSidIdentifierAuthority(ADV_PSID Sid)
{
    ADV_SID* s = (ADV_SID*)Sid;
    if (s == 0) {
        return 0;
    }
    return &s->IdentifierAuthority;
}

/* ------------------------------------------------------------------ */
/* ACL                                                               */
/* ------------------------------------------------------------------ */

ADV_BOOL
AdvInitializeAcl(ADV_PACL Acl, ADV_DWORD AclLength, ADV_DWORD AclRevision)
{
    ADV_ACL* a = (ADV_ACL*)Acl;
    if (a == 0 || AclLength < (ADV_DWORD)sizeof(ADV_ACL)) {
        return ADV_FALSE;
    }
    if (AclRevision != ADV_ACL_REVISION && AclRevision != 3 && AclRevision != 4) {
        return ADV_FALSE;
    }
    memset(a, 0, sizeof(ADV_ACL));
    a->AclRevision = (ADV_BYTE)AclRevision;
    a->AclSize = (ADV_WORD)AclLength;
    a->AceCount = 0;
    return ADV_TRUE;
}

ADV_BOOL
AdvIsValidAcl(ADV_PACL Acl)
{
    const ADV_ACL* a = (const ADV_ACL*)Acl;
    if (a == 0) {
        return ADV_FALSE;
    }
    if (a->AclRevision != ADV_ACL_REVISION && a->AclRevision != 3 && a->AclRevision != 4) {
        return ADV_FALSE;
    }
    return (a->AclSize >= sizeof(ADV_ACL)) ? ADV_TRUE : ADV_FALSE;
}

ADV_BOOL
AdvGetAclInformation(ADV_PACL Acl, void* Info, ADV_DWORD InfoLength, ADV_DWORD InfoClass)
{
    const ADV_ACL* a = (const ADV_ACL*)Acl;
    ADV_ACL_SIZE_INFORMATION* si = (ADV_ACL_SIZE_INFORMATION*)Info;
    if (!AdvIsValidAcl(Acl) || Info == 0) {
        return ADV_FALSE;
    }
    if (InfoClass != ADV_AclSizeInformation) {
        return ADV_FALSE;
    }
    if (InfoLength < sizeof(ADV_ACL_SIZE_INFORMATION)) {
        return ADV_FALSE;
    }
    si->AceCount = a->AceCount;
    si->AclBytesInUse = sizeof(ADV_ACL);
    {
        /* Walk the ACEs to find the used size, because AclSize is the capacity, not the use. */
        ADV_DWORD offset = 0;
        ADV_DWORD i;
        const ADV_BYTE* base = (const ADV_BYTE*)Acl + sizeof(ADV_ACL);
        for (i = 0; i < a->AceCount; i++) {
            const ADV_ACE_HEADER* h = (const ADV_ACE_HEADER*)(base + offset);
            if (h->AceSize == 0) {
                break;
            }
            offset += h->AceSize;
            if ((ADV_DWORD)sizeof(ADV_ACL) + offset > a->AclSize) {
                break;
            }
        }
        si->AclBytesInUse = (ADV_DWORD)sizeof(ADV_ACL) + offset;
    }
    si->AclBytesFree = (ADV_DWORD)a->AclSize - si->AclBytesInUse;
    return ADV_TRUE;
}

ADV_BOOL
AdvGetAce(ADV_PACL Acl, ADV_DWORD Index, void** Ace)
{
    const ADV_ACL* a = (const ADV_ACL*)Acl;
    ADV_DWORD offset = 0;
    ADV_DWORD i;
    const ADV_BYTE* base;

    if (Ace != 0) {
        *Ace = 0;
    }
    if (!AdvIsValidAcl(Acl) || Ace == 0) {
        return ADV_FALSE;
    }
    if (Index >= a->AceCount) {
        return ADV_FALSE;
    }
    base = (const ADV_BYTE*)Acl + sizeof(ADV_ACL);
    for (i = 0; i < Index; i++) {
        const ADV_ACE_HEADER* h = (const ADV_ACE_HEADER*)(base + offset);
        if (h->AceSize == 0) {
            return ADV_FALSE;
        }
        offset += h->AceSize;
    }
    *Ace = (void*)(base + offset);
    return ADV_TRUE;
}

/*
 * AddAce inserts at an index, and an index past the count appends - the same convention DSA and DPA use. The ACE is
 * copied after the last one and the header is updated: AceCount + 1 and no change to AclSize, because AclSize is the
 * capacity the caller declared.
 */
ADV_BOOL
AdvAddAce(ADV_PACL Acl, ADV_DWORD AclRevision, ADV_DWORD Index, const void* Ace, ADV_DWORD AceLength)
{
    ADV_ACL* a = (ADV_ACL*)Acl;
    const ADV_ACE_HEADER* h = (const ADV_ACE_HEADER*)Ace;
    ADV_DWORD used;
    ADV_DWORD at;
    ADV_DWORD i;
    ADV_DWORD offset = 0;
    ADV_BYTE* base;
    ADV_BYTE* insertPoint;

    if (!AdvIsValidAcl(Acl) || Ace == 0 || AceLength < sizeof(ADV_ACE_HEADER)) {
        return ADV_FALSE;
    }
    if (AclRevision != a->AclRevision) {
        return ADV_FALSE;
    }
    if (h->AceSize != AceLength) {
        /* Measured behaviour: the header's AceSize must agree with the length argument, and a mismatch is refused. */
        return ADV_FALSE;
    }
    {
        ADV_ACL_SIZE_INFORMATION si;
        if (!AdvGetAclInformation(Acl, &si, sizeof(si), ADV_AclSizeInformation)) {
            return ADV_FALSE;
        }
        used = si.AclBytesInUse;
    }
    if (used + AceLength > a->AclSize) {
        return ADV_FALSE;
    }
    at = (Index > a->AceCount) ? a->AceCount : Index;
    base = (ADV_BYTE*)Acl + sizeof(ADV_ACL);
    for (i = 0; i < at; i++) {
        offset += ((const ADV_ACE_HEADER*)(base + offset))->AceSize;
    }
    insertPoint = base + offset;
    /* Shift the tail up to make room. */
    {
        ADV_DWORD tail = used - (ADV_DWORD)sizeof(ADV_ACL) - offset;
        ADV_DWORD k;
        for (k = tail; k > 0; k--) {
            insertPoint[AceLength + k - 1] = insertPoint[k - 1];
        }
    }
    memcpy(insertPoint, Ace, AceLength);
    a->AceCount = (ADV_WORD)(a->AceCount + 1);
    return ADV_TRUE;
}

ADV_BOOL
AdvAddAccessAllowedAce(ADV_PACL Acl, ADV_DWORD AclRevision, ADV_DWORD AccessMask, ADV_PSID Sid)
{
    ADV_BYTE buffer[256];
    ADV_ACCESS_ALLOWED_ACE* ace = (ADV_ACCESS_ALLOWED_ACE*)buffer;
    ADV_DWORD sidLen;

    if (!AdvIsValidSid(Sid)) {
        return ADV_FALSE;
    }
    sidLen = AdvGetLengthSid(Sid);
    memset(buffer, 0, sizeof(buffer));
    ace->Header.AceType = ADV_ACCESS_ALLOWED_ACE_TYPE;
    ace->Header.AceFlags = 0;
    ace->Header.AceSize = (ADV_WORD)(4 + 4 + sidLen);
    ace->Mask = AccessMask;
    memcpy(&ace->SidStart, Sid, sidLen);
    return AdvAddAce(Acl, AclRevision, 0xFFFFFFFFul, buffer, ace->Header.AceSize);
}

/* ------------------------------------------------------------------ */
/* Security descriptor                                               */
/* ------------------------------------------------------------------ */

ADV_BOOL
AdvInitializeSecurityDescriptor(ADV_PSECURITY_DESCRIPTOR Descriptor, ADV_DWORD Revision)
{
    ADV_SECURITY_DESCRIPTOR* sd = (ADV_SECURITY_DESCRIPTOR*)Descriptor;
    if (sd == 0 || Revision != ADV_SD_REVISION) {
        return ADV_FALSE;
    }
    memset(sd, 0, sizeof(ADV_SECURITY_DESCRIPTOR));
    sd->Revision = (ADV_BYTE)Revision;
    /* MEASURED: Control is left at ZERO. The obvious implementation sets SE_SELF_RELATIVE, and that is what the
     * first version did - byte 3 of the descriptor then read 0x80 where the real function has 0x00, and the
     * GetSecurityDescriptorControl query returned 32768 against the real 0. */
    sd->Control = 0;
    return ADV_TRUE;
}

ADV_BOOL
AdvIsValidSecurityDescriptor(ADV_PSECURITY_DESCRIPTOR Descriptor)
{
    const ADV_SECURITY_DESCRIPTOR* sd = (const ADV_SECURITY_DESCRIPTOR*)Descriptor;
    if (sd == 0) {
        return ADV_FALSE;
    }
    return (sd->Revision == ADV_SD_REVISION) ? ADV_TRUE : ADV_FALSE;
}

ADV_DWORD
AdvGetSecurityDescriptorLength(ADV_PSECURITY_DESCRIPTOR Descriptor)
{
    const ADV_SECURITY_DESCRIPTOR* sd = (const ADV_SECURITY_DESCRIPTOR*)Descriptor;
    ADV_DWORD total;
    if (!AdvIsValidSecurityDescriptor(Descriptor)) {
        return 0;
    }
    total = sizeof(ADV_SECURITY_DESCRIPTOR);
    if ((sd->Control & ADV_SE_SELF_RELATIVE) != 0) {
        /* Self-relative: the four "pointers" are offsets into the descriptor's own buffer. */
        if (sd->Owner != 0) {
            total += AdvGetLengthSid((ADV_BYTE*)Descriptor + sd->Owner);
        }
        if (sd->Group != 0) {
            total += AdvGetLengthSid((ADV_BYTE*)Descriptor + sd->Group);
        }
        if (sd->Sacl != 0) {
            total += ((const ADV_ACL*)((const ADV_BYTE*)Descriptor + sd->Sacl))->AclSize;
        }
        if (sd->Dacl != 0) {
            total += ((const ADV_ACL*)((const ADV_BYTE*)Descriptor + sd->Dacl))->AclSize;
        }
    }
    return total;
}

ADV_BOOL
AdvGetSecurityDescriptorControl(ADV_PSECURITY_DESCRIPTOR Descriptor, ADV_WORD* Control, ADV_DWORD* Revision)
{
    const ADV_SECURITY_DESCRIPTOR* sd = (const ADV_SECURITY_DESCRIPTOR*)Descriptor;
    if (!AdvIsValidSecurityDescriptor(Descriptor) || Control == 0 || Revision == 0) {
        return ADV_FALSE;
    }
    *Control = sd->Control;
    *Revision = sd->Revision;
    return ADV_TRUE;
}

/* ------------------------------------------------------------------ */
/* Batch 2: the SID string form                                      */
/* ------------------------------------------------------------------ */

/*
 * The textual SID form is "S-<revision>-<authority>-<sub>-<sub>...". The one rule that is easy to get wrong is the
 * AUTHORITY: it is printed in DECIMAL when it fits in 32 bits and as "0x" plus twelve hex digits otherwise. That is
 * not a style choice - a 48-bit authority such as SECURITY_NT_AUTHORITY (0x000000000005) prints as "5", while an
 * authority with the high half set has to print in hex. The harness checks both.
 *
 * Both converters allocate with LocalAlloc, which is a process-wide heap in kernel32, so the harness can free a block
 * from either side. That is exactly the property the CRT duplicated-handle case did NOT have, and the reason this
 * pair of functions is safe to test.
 */

static char*
AdvAppendUnsigned(char* Out, ADV_DWORD Value)
{
    char digits[16];
    int n = 0;
    if (Value == 0) {
        *Out++ = '0';
        return Out;
    }
    while (Value > 0) {
        digits[n++] = (char)('0' + (Value % 10ul));
        Value /= 10ul;
    }
    while (n > 0) {
        *Out++ = digits[--n];
    }
    return Out;
}

static char*
AdvAppendHexByte(char* Out, ADV_BYTE Byte)
{
    static const char kHex[] = "0123456789ABCDEF";   /* measured: the real form is UPPERCASE */
    *Out++ = kHex[(Byte >> 4) & 0x0F];
    *Out++ = kHex[Byte & 0x0F];
    return Out;
}

ADV_BOOL
AdvConvertSidToStringSidA(ADV_PSID Sid, char** StringSid)
{
    const ADV_SID* s = (const ADV_SID*)Sid;
    char buffer[256];
    char* w = buffer;
    ADV_DWORD i;

    if (StringSid != 0) {
        *StringSid = 0;
    }
    if (!AdvIsValidSid(Sid) || StringSid == 0) {
        return ADV_FALSE;
    }
    *w++ = 'S';
    *w++ = '-';
    w = AdvAppendUnsigned(w, s->Revision);
    *w++ = '-';
    {
        /* The authority counts as 32-bit if the first two bytes are zero, and prints as twelve hex digits otherwise. */
        unsigned long long authority = 0;
        for (i = 0; i < 6; i++) {
            authority = (authority << 8) | (unsigned long long)s->IdentifierAuthority.Value[i];
        }
        if (authority <= 0xFFFFFFFFull) {
            w = AdvAppendUnsigned(w, (ADV_DWORD)authority);
        } else {
            *w++ = '0';
            *w++ = 'x';
            for (i = 0; i < 6; i++) {
                w = AdvAppendHexByte(w, s->IdentifierAuthority.Value[i]);
            }
        }
    }
    for (i = 0; i < s->SubAuthorityCount; i++) {
        *w++ = '-';
        w = AdvAppendUnsigned(w, s->SubAuthority[i]);
    }
    *w = '\0';
    {
        ADV_DWORD len = (ADV_DWORD)(w - buffer) + 1ul;
        char* out = (char*)LocalAlloc(0x0040, len);
        if (out == 0) {
            return ADV_FALSE;
        }
        memcpy(out, buffer, len);
        *StringSid = out;
    }
    return ADV_TRUE;
}

static int
AdvHexDigit(char C)
{
    if (C >= '0' && C <= '9') {
        return C - '0';
    }
    if (C >= 'a' && C <= 'f') {
        return C - 'a' + 10;
    }
    if (C >= 'A' && C <= 'F') {
        return C - 'A' + 10;
    }
    return -1;
}

ADV_BOOL
AdvConvertStringSidToSidA(const char* StringSid, ADV_PSID* Sid)
{
    ADV_BYTE buffer[256];
    ADV_SID* s = (ADV_SID*)buffer;
    const char* p = StringSid;
    ADV_DWORD count = 0;

    if (Sid != 0) {
        *Sid = 0;
    }
    if (StringSid == 0 || Sid == 0) {
        return ADV_FALSE;
    }
    if (p[0] != 'S' && p[0] != 's') {
        return ADV_FALSE;
    }
    if (p[1] != '-') {
        return ADV_FALSE;
    }
    p += 2;
    memset(buffer, 0, sizeof(buffer));
    /* Revision. */
    {
        ADV_DWORD value = 0;
        int any = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10ul + (ADV_DWORD)(*p - '0');
            any = 1;
            p++;
        }
        if (!any) {
            return ADV_FALSE;
        }
        s->Revision = (ADV_BYTE)value;
    }
    if (*p++ != '-') {
        return ADV_FALSE;
    }
    /* Authority: twelve hex digits after 0x, or a decimal that must fit in 32 bits. */
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        int k;
        p += 2;
        for (k = 0; k < 6; k++) {
            int hi = AdvHexDigit(p[0]);
            int lo = AdvHexDigit(p[1]);
            if (hi < 0 || lo < 0) {
                return ADV_FALSE;
            }
            s->IdentifierAuthority.Value[k] = (ADV_BYTE)((hi << 4) | lo);
            p += 2;
        }
    } else {
        unsigned long long value = 0;
        int any = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10ull + (unsigned long long)(*p - '0');
            if (value > 0xFFFFFFFFull) {
                return ADV_FALSE;
            }
            any = 1;
            p++;
        }
        if (!any) {
            return ADV_FALSE;
        }
        s->IdentifierAuthority.Value[0] = 0;
        s->IdentifierAuthority.Value[1] = 0;
        s->IdentifierAuthority.Value[2] = (ADV_BYTE)((value >> 24) & 0xFF);
        s->IdentifierAuthority.Value[3] = (ADV_BYTE)((value >> 16) & 0xFF);
        s->IdentifierAuthority.Value[4] = (ADV_BYTE)((value >> 8) & 0xFF);
        s->IdentifierAuthority.Value[5] = (ADV_BYTE)(value & 0xFF);
    }
    while (*p == '-') {
        unsigned long long value = 0;
        int any = 0;
        p++;
        while (*p >= '0' && *p <= '9') {
            value = value * 10ull + (unsigned long long)(*p - '0');
            /* MEASURED: a sub-authority above 0xFFFFFFFF SATURATES rather than wrapping. The harness fed
             * "S-1-5-4294967296" and the real function produced 0xFFFFFFFF, which round-trips back as
             * "S-1-5-4294967295"; the model wrapped to 0 and produced "S-1-5-0". */
            if (value > 0xFFFFFFFFull) {
                value = 0xFFFFFFFFull;
            }
            any = 1;
            p++;
        }
        if (!any || count >= ADV_VALID_SID_COUNT) {
            return ADV_FALSE;
        }
        s->SubAuthority[count++] = (ADV_DWORD)value;
    }
    if (*p != '\0') {
        return ADV_FALSE;
    }
    s->SubAuthorityCount = (ADV_BYTE)count;
    {
        ADV_DWORD len = AdvGetLengthSid(buffer);
        ADV_BYTE* out = (ADV_BYTE*)LocalAlloc(0x0040, len);
        if (out == 0) {
            return ADV_FALSE;
        }
        memcpy(out, buffer, len);
        *Sid = out;
    }
    return ADV_TRUE;
}
/* ================================================================== */
/* Part 5: ConvertStringSidToSidA - the "S-1-5-32-544" parser.          */
/*                                                                     */
/* MEASURED, and five of these are not what a hand-written parser does: */
/*   "S-1-5-32-544"     -> OK                                          */
/*   "s-1-5-32-544"     -> OK        the "S" is case-INSENSITIVE        */
/*   "S-2-5-32"         -> OK        the REVISION is not validated here */
/*   "S-1"              -> FAIL 1337 at least an authority is required  */
/*   "S-1-5-32-544 "    -> FAIL      a trailing space kills it          */
/*   "S-1--5"           -> FAIL      an empty component kills it        */
/*   "S-1-5-0x10"       -> OK, 16    HEX is accepted for sub-authorities*/
/*   "S-1-5-032"        -> OK, 32    leading zeros are fine (decimal)   */
/*   "S-1-5-4294967296" -> OK, 4294967295   a too-large value SATURATES */
/*                                                                     */
/* The length rule is the one from GetLengthSid: 8 + 4 * count.         */
/* ================================================================== */


static unsigned long
AdSidParseNumber(const char** Cursor, int* Ok)
{
    const char* p = *Cursor;
    unsigned long long value = 0;
    int digits = 0;
    int hex = 0;

    *Ok = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        hex = 1;
        p += 2;
    }
    while (1) {
        int v;
        char c = *p;
        if (c >= '0' && c <= '9') {
            v = c - '0';
        } else if (hex && c >= 'a' && c <= 'f') {
            v = c - 'a' + 10;
        } else if (hex && c >= 'A' && c <= 'F') {
            v = c - 'A' + 10;
        } else {
            break;
        }
        value = value * (hex ? 16 : 10) + (unsigned long long)v;
        digits++;
        p++;
    }
    if (digits == 0) {
        return 0;
    }
    /* MEASURED: a value that does not fit SATURATES rather than wrapping (4294967296 -> 4294967295). */
    if (value > 0xFFFFFFFFull) {
        value = 0xFFFFFFFFull;
    }
    *Cursor = p;
    *Ok = 1;
    return (unsigned long)value;
}

int
AdStringSidToSidA(const char* Text, unsigned char* Sid, unsigned long Cap, unsigned long* SidLen)
{
    const char* p = Text;
    unsigned long revision;
    unsigned long authority;
    unsigned long subs[16];
    int count = 0;
    int ok;
    int i;

    if (Text == 0 || Sid == 0 || SidLen == 0) {
        return 0;
    }
    if (!(p[0] == 'S' || p[0] == 's') || p[1] != '-') {
        return 0;
    }
    p += 2;
    revision = AdSidParseNumber(&p, &ok);
    if (!ok || *p != '-') {
        return 0;
    }
    p++;
    authority = AdSidParseNumber(&p, &ok);
    if (!ok) {
        return 0;
    }
    while (*p == '-') {
        unsigned long v;
        p++;
        if (count >= 15) {
            return 0;
        }
        v = AdSidParseNumber(&p, &ok);
        if (!ok) {
            return 0;
        }
        subs[count++] = v;
    }
    if (*p != '\0') {
        return 0;
    }
    if (8ul + 4ul * (unsigned long)count > Cap) {
        return 0;
    }
    Sid[0] = (unsigned char)revision;
    Sid[1] = (unsigned char)count;
    /*
     * The SID authority is six bytes, but the decimal value only fills the low 32 bits, so the two high bytes stay
     * zero - which is what every real SID does (SECURITY_NT_AUTHORITY is 5).
     */
    Sid[2] = 0;
    Sid[3] = 0;
    Sid[4] = (unsigned char)((authority >> 24) & 0xFF);
    Sid[5] = (unsigned char)((authority >> 16) & 0xFF);
    Sid[6] = (unsigned char)((authority >> 8) & 0xFF);
    Sid[7] = (unsigned char)(authority & 0xFF);
    for (i = 0; i < count; i++) {
        Sid[8 + i * 4] = (unsigned char)(subs[i] & 0xFF);
        Sid[8 + i * 4 + 1] = (unsigned char)((subs[i] >> 8) & 0xFF);
        Sid[8 + i * 4 + 2] = (unsigned char)((subs[i] >> 16) & 0xFF);
        Sid[8 + i * 4 + 3] = (unsigned char)((subs[i] >> 24) & 0xFF);
    }
    *SidLen = 8ul + 4ul * (unsigned long)count;
    return 1;
}
