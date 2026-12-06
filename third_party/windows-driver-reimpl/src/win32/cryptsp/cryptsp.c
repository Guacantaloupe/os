/*
 * cryptsp.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 65, forwarders 0, EAT slots 65, ordinal-only 0
 */

typedef struct _CRYPTSP_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CRYPTSP_EXPORT;

const char* const g_CRYPTSP_ModuleName = "cryptsp.dll";
const int g_CRYPTSP_NamedCount = 65;
const int g_CRYPTSP_SlotCount = 65;

const CRYPTSP_EXPORT g_CRYPTSP_Exports[] = {
    { "CheckSignatureInFile", 0 },
    { "CryptAcquireContextA", 0 },
    { "CryptAcquireContextW", 0 },
    { "CryptContextAddRef", 0 },
    { "CryptCreateHash", 0 },
    { "CryptDecrypt", 0 },
    { "CryptDeriveKey", 0 },
    { "CryptDestroyHash", 0 },
    { "CryptDestroyKey", 0 },
    { "CryptDuplicateHash", 0 },
    { "CryptDuplicateKey", 0 },
    { "CryptEncrypt", 0 },
    { "CryptEnumProviderTypesA", 0 },
    { "CryptEnumProviderTypesW", 0 },
    { "CryptEnumProvidersA", 0 },
    { "CryptEnumProvidersW", 0 },
    { "CryptExportKey", 0 },
    { "CryptGenKey", 0 },
    { "CryptGenRandom", 0 },
    { "CryptGetDefaultProviderA", 0 },
    { "CryptGetDefaultProviderW", 0 },
    { "CryptGetHashParam", 0 },
    { "CryptGetKeyParam", 0 },
    { "CryptGetProvParam", 0 },
    { "CryptGetUserKey", 0 },
    { "CryptHashData", 0 },
    { "CryptHashSessionKey", 0 },
    { "CryptImportKey", 0 },
    { "CryptReleaseContext", 0 },
    { "CryptSetHashParam", 0 },
    { "CryptSetKeyParam", 0 },
    { "CryptSetProvParam", 0 },
    { "CryptSetProviderA", 0 },
    { "CryptSetProviderExA", 0 },
    { "CryptSetProviderExW", 0 },
    { "CryptSetProviderW", 0 },
    { "CryptSignHashA", 0 },
    { "CryptSignHashW", 0 },
    { "CryptVerifySignatureA", 0 },
    { "CryptVerifySignatureW", 0 },
    { "SystemFunction006", 0 },
    { "SystemFunction007", 0 },
    { "SystemFunction008", 0 },
    { "SystemFunction009", 0 },
    { "SystemFunction010", 0 },
    { "SystemFunction011", 0 },
    { "SystemFunction012", 0 },
    { "SystemFunction013", 0 },
    { "SystemFunction014", 0 },
    { "SystemFunction015", 0 },
    { "SystemFunction016", 0 },
    { "SystemFunction018", 0 },
    { "SystemFunction020", 0 },
    { "SystemFunction021", 0 },
    { "SystemFunction022", 0 },
    { "SystemFunction023", 0 },
    { "SystemFunction024", 0 },
    { "SystemFunction025", 0 },
    { "SystemFunction026", 0 },
    { "SystemFunction027", 0 },
    { "SystemFunction030", 0 },
    { "SystemFunction031", 0 },
    { "SystemFunction032", 0 },
    { "SystemFunction033", 0 },
    { "SystemFunction035", 0 },
};

const int g_CRYPTSP_ExportCount = 65;

/* ================================================================== */
/* Part 2: MD5 / SHA-1 / SHA-256, so the hash half of cryptsp can be   */
/* checked against the real provider instead of only its export table. */
/*                                                                     */
/* cryptsp exports the whole CryptoAPI hash family (CryptCreateHash,    */
/* CryptHashData, CryptGetHashParam, CryptDestroyHash), and those are   */
/* real algorithms with published test vectors - the one place in this  */
/* project where a model can be compared value-for-value against a      */
/* cryptographic implementation without any machine state.              */
/* ================================================================== */

typedef struct {
    unsigned int h[8];
    unsigned long long bits;
    unsigned char buf[64];
    unsigned int used;
} CS_CTX;

static unsigned int CsRotl(unsigned int v, int n) { return (v << n) | (v >> (32 - n)); }
static unsigned int CsRotr(unsigned int v, int n) { return (v >> n) | (v << (32 - n)); }

/* ---------------- MD5 ---------------- */
static const unsigned int CS_MD5_K[64] = {
    0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
    0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
    0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
    0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
    0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
    0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
    0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
    0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
};
static const int CS_MD5_S[64] = {
    7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
    5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
    4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
    6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
};

static void CsMd5Block(CS_CTX* c, const unsigned char* p)
{
    unsigned int m[16];
    unsigned int a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    int i;
    for (i = 0; i < 16; i++) {
        m[i] = (unsigned int)p[i * 4] | ((unsigned int)p[i * 4 + 1] << 8)
             | ((unsigned int)p[i * 4 + 2] << 16) | ((unsigned int)p[i * 4 + 3] << 24);
    }
    for (i = 0; i < 64; i++) {
        unsigned int f;
        int g;
        if (i < 16) { f = (b & cc) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & cc); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ cc ^ d; g = (3 * i + 5) & 15; }
        else { f = cc ^ (b | ~d); g = (7 * i) & 15; }
        {
            unsigned int tmp = d;
            d = cc;
            cc = b;
            b = b + CsRotl(a + f + CS_MD5_K[i] + m[g], CS_MD5_S[i]);
            a = tmp;
        }
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
}

/* ---------------- SHA-1 ---------------- */
static void CsSha1Block(CS_CTX* c, const unsigned char* p)
{
    unsigned int w[80];
    unsigned int a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16)
             | ((unsigned int)p[i * 4 + 2] << 8) | (unsigned int)p[i * 4 + 3];
    }
    for (i = 16; i < 80; i++) {
        w[i] = CsRotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    for (i = 0; i < 80; i++) {
        unsigned int f, k, t;
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; }
        else { f = b ^ cc ^ d; k = 0xCA62C1D6u; }
        t = CsRotl(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = CsRotl(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

/* ---------------- SHA-256 ---------------- */
static const unsigned int CS_SHA256_K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static void CsSha256Block(CS_CTX* c, const unsigned char* p)
{
    unsigned int w[64];
    unsigned int a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    unsigned int e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16)
             | ((unsigned int)p[i * 4 + 2] << 8) | (unsigned int)p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        unsigned int s0 = CsRotr(w[i - 15], 7) ^ CsRotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        unsigned int s1 = CsRotr(w[i - 2], 17) ^ CsRotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (i = 0; i < 64; i++) {
        unsigned int S1 = CsRotr(e, 6) ^ CsRotr(e, 11) ^ CsRotr(e, 25);
        unsigned int ch = (e & f) ^ (~e & g);
        unsigned int t1 = h + S1 + ch + CS_SHA256_K[i] + w[i];
        unsigned int S0 = CsRotr(a, 2) ^ CsRotr(a, 13) ^ CsRotr(a, 22);
        unsigned int maj = (a & b) ^ (a & cc) ^ (b & cc);
        unsigned int t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

/* ---------------- shared driver ---------------- */
#define CS_MD5    0u
#define CS_SHA1   1u
#define CS_SHA256 2u

static void CsInit(CS_CTX* c, unsigned int Alg)
{
    int i;
    for (i = 0; i < 8; i++) { c->h[i] = 0; }
    c->bits = 0;
    c->used = 0;
    if (Alg == CS_MD5) {
        c->h[0] = 0x67452301u; c->h[1] = 0xefcdab89u; c->h[2] = 0x98badcfeu; c->h[3] = 0x10325476u;
    } else if (Alg == CS_SHA1) {
        c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu;
        c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u;
    } else {
        c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
        c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu; c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    }
}

static void CsBlock(CS_CTX* c, unsigned int Alg, const unsigned char* p)
{
    if (Alg == CS_MD5) { CsMd5Block(c, p); }
    else if (Alg == CS_SHA1) { CsSha1Block(c, p); }
    else { CsSha256Block(c, p); }
}

unsigned int
CsHash(unsigned int Alg, const unsigned char* Data, unsigned long Length, unsigned char* Out)
{
    CS_CTX c;
    unsigned long i;
    unsigned int outLen;
    int words;
    int w;

    if (Out == 0 || (Data == 0 && Length != 0)) {
        return 0;
    }
    if (Alg != CS_MD5 && Alg != CS_SHA1 && Alg != CS_SHA256) {
        return 0;
    }
    CsInit(&c, Alg);
    for (i = 0; i < Length; i++) {
        c.buf[c.used++] = Data[i];
        if (c.used == 64) {
            CsBlock(&c, Alg, c.buf);
            c.used = 0;
        }
    }
    c.bits = (unsigned long long)Length * 8ull;
    /* padding: 0x80, zeros, then the 64-bit length (big-endian for SHA, little-endian for MD5) */
    c.buf[c.used++] = 0x80;
    if (c.used > 56) {
        while (c.used < 64) { c.buf[c.used++] = 0; }
        CsBlock(&c, Alg, c.buf);
        c.used = 0;
    }
    while (c.used < 56) { c.buf[c.used++] = 0; }
    if (Alg == CS_MD5) {
        for (w = 0; w < 8; w++) {
            c.buf[56 + w] = (unsigned char)((c.bits >> (8 * w)) & 0xFF);
        }
    } else {
        for (w = 0; w < 8; w++) {
            c.buf[56 + w] = (unsigned char)((c.bits >> (8 * (7 - w))) & 0xFF);
        }
    }
    CsBlock(&c, Alg, c.buf);

    if (Alg == CS_MD5) { words = 4; outLen = 16u; }
    else if (Alg == CS_SHA1) { words = 5; outLen = 20u; }
    else { words = 8; outLen = 32u; }
    for (w = 0; w < words; w++) {
        /* MD5 emits little-endian words, SHA-1/SHA-256 emit big-endian words */
        if (Alg == CS_MD5) {
            Out[w * 4 + 0] = (unsigned char)(c.h[w] & 0xFF);
            Out[w * 4 + 1] = (unsigned char)((c.h[w] >> 8) & 0xFF);
            Out[w * 4 + 2] = (unsigned char)((c.h[w] >> 16) & 0xFF);
            Out[w * 4 + 3] = (unsigned char)((c.h[w] >> 24) & 0xFF);
        } else {
            Out[w * 4 + 0] = (unsigned char)((c.h[w] >> 24) & 0xFF);
            Out[w * 4 + 1] = (unsigned char)((c.h[w] >> 16) & 0xFF);
            Out[w * 4 + 2] = (unsigned char)((c.h[w] >> 8) & 0xFF);
            Out[w * 4 + 3] = (unsigned char)(c.h[w] & 0xFF);
        }
    }
    return outLen;
}
