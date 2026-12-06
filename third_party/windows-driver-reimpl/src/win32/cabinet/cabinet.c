/*
 * cabinet.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 26, forwarders 0, EAT slots 45, ordinal-only 19
 */

typedef struct _CABINET_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CABINET_EXPORT;

const char* const g_CABINET_ModuleName = "cabinet.dll";
const int g_CABINET_NamedCount = 26;
const int g_CABINET_SlotCount = 45;

const CABINET_EXPORT g_CABINET_Exports[] = {
    { "CloseCompressor", 0 },
    { "CloseDecompressor", 0 },
    { "Compress", 0 },
    { "CreateCompressor", 0 },
    { "CreateDecompressor", 0 },
    { "Decompress", 0 },
    { "DeleteExtractedFiles", 0 },
    { "DllGetVersion", 0 },
    { "Extract", 0 },
    { "FCIAddFile", 0 },
    { "FCICreate", 0 },
    { "FCIDestroy", 0 },
    { "FCIFlushCabinet", 0 },
    { "FCIFlushFolder", 0 },
    { "FDICopy", 0 },
    { "FDICreate", 0 },
    { "FDIDestroy", 0 },
    { "FDIIsCabinet", 0 },
    { "FDITruncateCabinet", 0 },
    { "GetDllVersion", 0 },
    { "QueryCompressorInformation", 0 },
    { "QueryDecompressorInformation", 0 },
    { "ResetCompressor", 0 },
    { "ResetDecompressor", 0 },
    { "SetCompressorInformation", 0 },
    { "SetDecompressorInformation", 0 },
};

const int g_CABINET_ExportCount = 26;

/* ================================================================== */
/* Part 2: measured behaviour (see analysis/win32/cabinet_analysis.md) */
/*                                                                     */
/* cabinet.dll's error channel is ERF (erfOper/erfType/fError), NOT     */
/* GetLastError - measured: successful calls leave GetLastError at 0,  */
/* 0xDEAD or a stale unrelated value while ERF carries the error.      */
/* ================================================================== */

/* The CFHEADER is 36 bytes: MSCF, reserved1, cbCabinet, reserved2, coffFiles, reserved3,
 * versionMinor/Major, cFolders, cFiles, flags, setID, iCabinet. MEASURED: an empty cabinet
 * (FCICreate + FCIFlushCabinet with no FCIAddFile) is EXACTLY 36 bytes with cbCabinet=36,
 * coffFiles=36, cFolders=0, cFiles=0 - and iCabinet is written as 0 even when CCAB.iCab is 1. */
#define CAB_HEADER_SIZE 36u

static void CabPut16(unsigned char* p, unsigned int v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
}

static void CabPut32(unsigned char* p, unsigned long v)
{
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF);
    p[3] = (unsigned char)((v >> 24) & 0xFF);
}

unsigned int
CabEmptyImage(unsigned char* Out, unsigned int Cap)
{
    if (Out == 0 || Cap < CAB_HEADER_SIZE) {
        return 0;
    }
    Out[0] = 'M'; Out[1] = 'S'; Out[2] = 'C'; Out[3] = 'F';
    CabPut32(Out + 4, 0);                    /* reserved1 */
    CabPut32(Out + 8, CAB_HEADER_SIZE);      /* cbCabinet  */
    CabPut32(Out + 12, 0);                   /* reserved2  */
    CabPut32(Out + 16, CAB_HEADER_SIZE);     /* coffFiles  */
    CabPut32(Out + 20, 0);                   /* reserved3  */
    Out[24] = 3;                             /* versionMinor */
    Out[25] = 1;                             /* versionMajor */
    CabPut16(Out + 26, 0);                   /* cFolders */
    CabPut16(Out + 28, 0);                   /* cFiles   */
    CabPut16(Out + 30, 0);                   /* flags    */
    CabPut16(Out + 32, 0);                   /* setID    */
    CabPut16(Out + 34, 0);                   /* iCabinet: 0 even if CCAB.iCab is 1 */
    return CAB_HEADER_SIZE;
}

/* DllGetVersion: MEASURED - returns 1, writes build=0x00050000 and platform=1, and leaves
 * dwMajorVersion/dwMinorVersion UNTOUCHED.
 *
 * The probe that first measured this zeroed the struct, so "major=0 minor=0" looked like it had
 * been written. Re-measuring with the struct pre-filled with 0xCD showed the two fields still
 * holding 0xCDCDCDCD afterwards: the function never writes them. A model that wrote 0 there
 * would be inventing a value. A cbSize below the struct size returns garbage and writes
 * nothing; that path is not modelled either. */
int
CabDllGetVersion(unsigned int CbSize, unsigned long* Major, unsigned long* Minor,
                 unsigned long* Build, unsigned long* Platform)
{
    (void)Major;
    (void)Minor;
    if (CbSize < 20u) {
        return 0;
    }
    if (Build != 0) { *Build = 0x00050000ul; }
    if (Platform != 0) { *Platform = 1; }
    return 1;
}

/* FCICreate's silent validation of the reserve sizes. MEASURED predicate:
 *   cbReserveCFFolder <= 0xFF, cbReserveCFData <= 0xFF, cbReserveCFHeader <= 0x8001
 * A rejection returns NULL with ERF and GetLastError BOTH untouched - the only signal is
 * the NULL. (The mandatory-callback crashes are not modelled: a model must not emulate an
 * access violation.) */
int
CabCreateAcceptable(unsigned long ReserveFolder, unsigned long ReserveData, unsigned long ReserveHeader)
{
    if (ReserveFolder > 0xFFul) {
        return 0;
    }
    if (ReserveData > 0xFFul) {
        return 0;
    }
    if (ReserveHeader > 0x8001ul) {
        return 0;
    }
    return 1;
}

/* The CFDATA checksum, REVERSE-ENGINEERED from 12 measured points:
 *   csum = XOR over complete 4-byte groups, each read LITTLE-ENDIAN as uint32
 *        ^ XOR of the trailing 1..3 bytes accumulated BIG-ENDIAN
 *        ^ ((n << 16) | n)
 * Verified against: 1B 0x11 -> 0x00010010, 4B 11223344 -> 0x44372215,
 * 4B zeros -> 0x00040004, 8B 1122334455667788 -> 0xCC4C444C,
 * the 32768-byte block -> 0x80008000, the 7232-byte tail -> 0x1C401C40. */
unsigned long
CabChecksum(const unsigned char* Data, unsigned long Length)
{
    unsigned long sum = 0;
    unsigned long i = 0;
    if (Data == 0) {
        return 0;
    }
    while (i + 4 <= Length) {
        unsigned long v = (unsigned long)Data[i]
                        | ((unsigned long)Data[i + 1] << 8)
                        | ((unsigned long)Data[i + 2] << 16)
                        | ((unsigned long)Data[i + 3] << 24);
        sum ^= v;
        i += 4;
    }
    if (i < Length) {
        unsigned long ul = 0;
        while (i < Length) {
            ul = (ul << 8) | (unsigned long)Data[i];
            i++;
        }
        sum ^= ul;
    }
    sum ^= ((Length << 16) | (Length & 0xFFFFul));
    return sum;
}

/* MEASURED typeCompress acceptance for FCIAddFile. The set below is exactly what was probed;
 * anything else returns -1 ("not measured") rather than a guess, because the general rule is
 * only inferred: the low nibble looks like the codec (0 NONE, 1 MSZIP, 2 QUANTUM, 3 LZX) and
 * the reject codes differ per case (5 BAD_COMPR_TYPE, 8 MCI_FAIL, 2 ALLOC_FAIL). */
unsigned long CabCompressRejectOper(unsigned long Type);

int
CabCompressVerdict(unsigned long Type)
{
    switch (Type) {
    case 0x0000ul: return 1;   /* NONE   */
    case 0x0001ul: return 1;   /* MSZIP  */
    case 0x0011ul: return 1;   /* MSZIP with level 1 */
    case 0x0100ul: return 1;   /* low nibble 0 -> NONE */
    case 0x8000ul: return 1;   /* low nibble 0 -> NONE */
    case 0x1503ul: return 1;   /* LZX with window 0x15 */
    default: break;
    }
    if (CabCompressRejectOper(Type) != 0ul) {
        return 0;
    }
    return -1;
}

/* The erfOper the real FCI reports for a rejected typeCompress, or 0 when the type is accepted
 * or was never measured. */
unsigned long
CabCompressRejectOper(unsigned long Type)
{
    switch (Type) {
    case 0x0002ul: return 5;   /* QUANTUM            -> FCIERR_BAD_COMPR_TYPE */
    case 0x0A02ul: return 5;   /* QUANTUM, mem 10    -> FCIERR_BAD_COMPR_TYPE */
    case 0x0004ul: return 5;   /* unknown codec 4    -> FCIERR_BAD_COMPR_TYPE */
    case 0x0003ul: return 8;   /* bare LZX, window 0 -> FCIERR_MCI_FAIL */
    case 0x0103ul: return 8;   /* LZX, window 0x01   -> FCIERR_MCI_FAIL */
    case 0x000Full: return 2;  /* tcompBAD           -> FCIERR_ALLOC_FAIL */
    case 0xFFFFul: return 2;
    default: return 0;
    }
}

/* MEASURED: CFDATA blocks split at CB_MAX_CHUNK = 32768, NOT at cbFolderThresh. A 40000-byte
 * file produced two blocks (32768 and 7232) with typeCompress NONE. */
unsigned long
CabChunkCount(unsigned long Length)
{
    if (Length == 0ul) {
        return 0ul;
    }
    return (Length + 32767ul) / 32768ul;
}

/* ================================================================== */
/* Part 4: MSZIP (raw deflate) decoding.                               */
/*                                                                     */
/* MEASURED: a cabinet built with typeCompress = 0x0001 stores each    */
/* CFDATA payload as the two bytes 'C','K' followed by a raw deflate    */
/* stream, and the 32 KB window CONTINUES across CFDATA blocks of the   */
/* same folder. This decodes one block; the window carry-over is the    */
/* caller's problem and is NOT modelled yet.                            */
/*                                                                     */
/* The decoder is a standard inflate: stored, fixed-Huffman and         */
/* dynamic-Huffman blocks. It is here so the model can be compared      */
/* byte-for-byte against what the real FCI compressed.                  */
/* ================================================================== */

typedef struct {
    const unsigned char* in;
    unsigned long inLen;
    unsigned long inPos;
    unsigned int bitBuf;
    int bitCnt;
    unsigned char* out;
    unsigned long outCap;
    unsigned long outPos;
    int error;
} CAB_INFLATE;

static unsigned int CabGetBits(CAB_INFLATE* s, int n)
{
    unsigned int v;
    while (s->bitCnt < n) {
        if (s->inPos >= s->inLen) { s->error = 1; return 0; }
        s->bitBuf |= (unsigned int)s->in[s->inPos++] << s->bitCnt;
        s->bitCnt += 8;
    }
    v = s->bitBuf & ((1u << n) - 1u);
    s->bitBuf >>= n;
    s->bitCnt -= n;
    return v;
}

typedef struct {
    short count[16];
    short symbol[288];
} CAB_HUFF;

static void CabBuildHuff(CAB_HUFF* h, const unsigned char* lengths, int n)
{
    int i;
    short offs[16];
    for (i = 0; i < 16; i++) { h->count[i] = 0; }
    for (i = 0; i < n; i++) { h->count[lengths[i]]++; }
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) { offs[i + 1] = (short)(offs[i] + h->count[i]); }
    for (i = 0; i < n; i++) {
        if (lengths[i] != 0) { h->symbol[offs[lengths[i]]++] = (short)i; }
    }
}

static int CabDecodeSym(CAB_INFLATE* s, const CAB_HUFF* h)
{
    int code = 0, first = 0, index = 0;
    int len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= (int)CabGetBits(s, 1);
        if (s->error) { return -1; }
        count = h->count[len];
        if (code - first < count) { return h->symbol[index + (code - first)]; }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static const short CabLenBase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const short CabLenExtra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const short CabDistBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const short CabDistExtra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int CabInflateBlock(CAB_INFLATE* s, const CAB_HUFF* lit, const CAB_HUFF* dist)
{
    for (;;) {
        int sym = CabDecodeSym(s, lit);
        if (sym < 0) { return 0; }
        if (sym < 256) {
            if (s->outPos >= s->outCap) { return 0; }
            s->out[s->outPos++] = (unsigned char)sym;
        } else if (sym == 256) {
            return 1;
        } else {
            int li = sym - 257;
            unsigned long length, distance;
            int dsym;
            if (li >= 29) { return 0; }
            length = (unsigned long)CabLenBase[li] + CabGetBits(s, CabLenExtra[li]);
            dsym = CabDecodeSym(s, dist);
            if (dsym < 0 || dsym >= 30) { return 0; }
            distance = (unsigned long)CabDistBase[dsym] + CabGetBits(s, CabDistExtra[dsym]);
            if (distance > s->outPos) { return 0; }
            while (length-- > 0) {
                if (s->outPos >= s->outCap) { return 0; }
                s->out[s->outPos] = s->out[s->outPos - distance];
                s->outPos++;
            }
        }
        if (s->error) { return 0; }
    }
}

/* Returns 1 on success and fills *OutLen. `In` must point at the deflate stream, i.e. AFTER the
 * 'CK' signature bytes that MSZIP puts in front of every CFDATA payload. */
/* MEASURED: each CFDATA block of an MSZIP folder carries its own 'CK' + deflate stream, but the
 * 32 KB LZ77 window CONTINUES across blocks. So the decoder appends into one output buffer whose
 * earlier bytes serve as the window: *InOutPos is both the starting write position and the
 * returned write position. */
int
CabMsZipInflateBlock(const unsigned char* In, unsigned long InLen, unsigned char* Out,
                     unsigned long OutCap, unsigned long* InOutPos, int SkipCk)
{
    CAB_INFLATE s;
    CAB_HUFF lit, dist;
    int last = 0;

    if (In == 0 || Out == 0 || InOutPos == 0) {
        return 0;
    }
    s.in = In;
    s.inLen = InLen;
    s.inPos = 0;
    s.bitBuf = 0;
    s.bitCnt = 0;
    s.out = Out;
    s.outCap = OutCap;
    s.outPos = *InOutPos;
    s.error = 0;
    if (SkipCk) {
        if (InLen < 2 || In[0] != 'C' || In[1] != 'K') { return 0; }
        s.inPos = 2;
    }
    while (!last) {
        int type;
        last = (int)CabGetBits(&s, 1);
        type = (int)CabGetBits(&s, 2);
        if (s.error) { return 0; }
        if (type == 0) {
            unsigned int len, nlen;
            s.bitBuf = 0;
            s.bitCnt = 0;
            if (s.inPos + 4 > s.inLen) { return 0; }
            len = (unsigned int)s.in[s.inPos] | ((unsigned int)s.in[s.inPos + 1] << 8);
            nlen = (unsigned int)s.in[s.inPos + 2] | ((unsigned int)s.in[s.inPos + 3] << 8);
            s.inPos += 4;
            if ((len ^ 0xFFFFu) != nlen) { return 0; }
            while (len-- > 0) {
                if (s.inPos >= s.inLen || s.outPos >= s.outCap) { return 0; }
                s.out[s.outPos++] = s.in[s.inPos++];
            }
        } else if (type == 1) {
            unsigned char lengths[288];
            int i;
            for (i = 0; i < 144; i++) { lengths[i] = 8; }
            for (; i < 256; i++) { lengths[i] = 9; }
            for (; i < 280; i++) { lengths[i] = 7; }
            for (; i < 288; i++) { lengths[i] = 8; }
            CabBuildHuff(&lit, lengths, 288);
            for (i = 0; i < 30; i++) { lengths[i] = 5; }
            CabBuildHuff(&dist, lengths, 30);
            if (!CabInflateBlock(&s, &lit, &dist)) { return 0; }
        } else if (type == 2) {
            static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            unsigned char lengths[320];
            unsigned int hlit, hdist, hclen, n;
            unsigned char codeLen[19];
            CAB_HUFF clh;
            int i;
            hlit = CabGetBits(&s, 5) + 257u;
            hdist = CabGetBits(&s, 5) + 1u;
            hclen = CabGetBits(&s, 4) + 4u;
            for (i = 0; i < 19; i++) { codeLen[i] = 0; }
            for (i = 0; i < (int)hclen; i++) { codeLen[order[i]] = (unsigned char)CabGetBits(&s, 3); }
            if (s.error) { return 0; }
            CabBuildHuff(&clh, codeLen, 19);
            n = 0;
            while (n < hlit + hdist) {
                int sym = CabDecodeSym(&s, &clh);
                if (sym < 0) { return 0; }
                if (sym < 16) {
                    lengths[n++] = (unsigned char)sym;
                } else if (sym == 16) {
                    unsigned int rep = 3u + CabGetBits(&s, 2);
                    unsigned char prev;
                    if (n == 0) { return 0; }
                    prev = lengths[n - 1];
                    while (rep-- > 0 && n < 320) { lengths[n++] = prev; }
                } else if (sym == 17) {
                    unsigned int rep = 3u + CabGetBits(&s, 3);
                    while (rep-- > 0 && n < 320) { lengths[n++] = 0; }
                } else {
                    unsigned int rep = 11u + CabGetBits(&s, 7);
                    while (rep-- > 0 && n < 320) { lengths[n++] = 0; }
                }
                if (s.error) { return 0; }
            }
            CabBuildHuff(&lit, lengths, (int)hlit);
            CabBuildHuff(&dist, lengths + hlit, (int)hdist);
            if (!CabInflateBlock(&s, &lit, &dist)) { return 0; }
        } else {
            return 0;
        }
        if (s.error) { return 0; }
    }
    *InOutPos = s.outPos;
    return 1;
}

/* Single-block convenience wrapper: decodes one CFDATA payload starting at offset 0. */
int
CabMsZipInflate(const unsigned char* In, unsigned long InLen,
                unsigned char* Out, unsigned long OutCap, unsigned long* OutLen, int SkipCk)
{
    unsigned long pos = 0;
    if (!CabMsZipInflateBlock(In, InLen, Out, OutCap, &pos, SkipCk)) {
        return 0;
    }
    *OutLen = pos;
    return 1;
}
