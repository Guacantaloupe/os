/*
 * bcrypt.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 60, forwarders 0
 */

typedef struct _BCRYPT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} BCRYPT_EXPORT;

const char* const g_BCRYPT_ModuleName = "bcrypt.dll";

const BCRYPT_EXPORT g_BCRYPT_Exports[] = {
    { "BCryptAddContextFunction", 0 },
    { "BCryptAddContextFunctionProvider", 0 },
    { "BCryptCloseAlgorithmProvider", 0 },
    { "BCryptConfigureContext", 0 },
    { "BCryptConfigureContextFunction", 0 },
    { "BCryptCreateContext", 0 },
    { "BCryptCreateHash", 0 },
    { "BCryptCreateMultiHash", 0 },
    { "BCryptDecapsulate", 0 },
    { "BCryptDecrypt", 0 },
    { "BCryptDeleteContext", 0 },
    { "BCryptDeriveKey", 0 },
    { "BCryptDeriveKeyCapi", 0 },
    { "BCryptDeriveKeyPBKDF2", 0 },
    { "BCryptDestroyHash", 0 },
    { "BCryptDestroyKey", 0 },
    { "BCryptDestroySecret", 0 },
    { "BCryptDuplicateHash", 0 },
    { "BCryptDuplicateKey", 0 },
    { "BCryptEncapsulate", 0 },
    { "BCryptEncrypt", 0 },
    { "BCryptEnumAlgorithms", 0 },
    { "BCryptEnumContextFunctionProviders", 0 },
    { "BCryptEnumContextFunctions", 0 },
    { "BCryptEnumContexts", 0 },
    { "BCryptEnumProviders", 0 },
    { "BCryptEnumRegisteredProviders", 0 },
    { "BCryptExportKey", 0 },
    { "BCryptFinalizeKeyPair", 0 },
    { "BCryptFinishHash", 0 },
    { "BCryptFreeBuffer", 0 },
    { "BCryptGenRandom", 0 },
    { "BCryptGenerateKeyPair", 0 },
    { "BCryptGenerateSymmetricKey", 0 },
    { "BCryptGetFipsAlgorithmMode", 0 },
    { "BCryptGetProperty", 0 },
    { "BCryptHash", 0 },
    { "BCryptHashData", 0 },
    { "BCryptImportKey", 0 },
    { "BCryptImportKeyPair", 0 },
    { "BCryptKeyDerivation", 0 },
    { "BCryptOpenAlgorithmProvider", 0 },
    { "BCryptProcessMultiOperations", 0 },
    { "BCryptQueryContextConfiguration", 0 },
    { "BCryptQueryContextFunctionConfiguration", 0 },
    { "BCryptQueryContextFunctionProperty", 0 },
    { "BCryptQueryProviderRegistration", 0 },
    { "BCryptRegisterConfigChangeNotify", 0 },
    { "BCryptRegisterProvider", 0 },
    { "BCryptRemoveContextFunction", 0 },
    { "BCryptRemoveContextFunctionProvider", 0 },
    { "BCryptResolveProviders", 0 },
    { "BCryptSecretAgreement", 0 },
    { "BCryptSetAuditingInterface", 0 },
    { "BCryptSetContextFunctionProperty", 0 },
    { "BCryptSetProperty", 0 },
    { "BCryptSignHash", 0 },
    { "BCryptUnregisterConfigChangeNotify", 0 },
    { "BCryptUnregisterProvider", 0 },
    { "BCryptVerifySignature", 0 },
};

const int g_BCRYPT_ExportCount = (int)(sizeof(g_BCRYPT_Exports) / sizeof(g_BCRYPT_Exports[0]));
/* ================================================================== */
/* Part 2: the STATUS-CODE contract of the algorithm-provider API.     */
/*                                                                     */
/* The export table above says bcrypt has 60 exports and no forwarders.*/
/* This part models what four of them RETURN - which is the surface a  */
/* caller branches on, and which is fully deterministic.               */
/*                                                                     */
/* MEASURED status codes:                                              */
/*   Open(NULL out) / Open(NULL algid)      -> 0xC000000D INVALID_PARAM*/
/*   Open(unknown algorithm)                -> 0xC0000225 NOT_FOUND    */
/*   Close(NULL) / Close(foreign) / twice   -> 0xC0000008 INVALID_HANDLE*/
/*   GetProperty(NULL h)                    -> 0xC0000008              */
/*   GetProperty(unknown name)              -> 0xC00000BB NOT_FOUND    */
/*   GetProperty(size 0)                    -> 0xC0000023 BUFFER_TOO_SMALL */
/*   GenRandom(NULL h)                      -> 0xC0000008              */
/*                                                                     */
/* (HANDLE 0x1234 makes the real Close CRASH, so it is not tested.)     */
/* ================================================================== */

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);

typedef unsigned long CRY_NTSTATUS;

#define CRY_OK                  0x00000000ul
#define CRY_INVALID_HANDLE      0xC0000008ul
#define CRY_INVALID_PARAMETER   0xC000000Dul
#define CRY_NOT_FOUND           0xC0000225ul
#define CRY_BUFFER_TOO_SMALL    0xC0000023ul
#define CRY_NAME_NOT_FOUND      0xC00000BBul

typedef struct _CRY_ALG {
    unsigned long Tag;
    unsigned long Kind;
} CRY_ALG;

#define CRY_ALG_TAG 0x414C4731ul

static CRY_ALG*
CryAsAlg(void* Handle)
{
    CRY_ALG* a = (CRY_ALG*)Handle;
    if (a == 0 || a->Tag != CRY_ALG_TAG) {
        return 0;
    }
    return a;
}

static int
CryKnownAlgorithm(const unsigned short* AlgId)
{
    static const char* known[] = { "SHA256", "SHA1", "MD5", "AES", "RNG", "HMAC_SHA256", 0 };
    int i;
    if (AlgId == 0) {
        return -1;
    }
    for (i = 0; known[i] != 0; i++) {
        int k = 0;
        for (;;) {
            unsigned short a = AlgId[k];
            char b = known[i][k];
            if (a == 0 && b == 0) {
                return i;
            }
            if (a != (unsigned short)(unsigned char)b) {
                break;
            }
            k++;
        }
    }
    return -1;
}

CRY_NTSTATUS
CryOpenAlgorithmProvider(void** Algorithm, const unsigned short* AlgId, const unsigned short* Implementation,
                         unsigned long Flags)
{
    CRY_ALG* a;
    int kind;
    (void)Implementation;
    (void)Flags;
    if (Algorithm == 0 || AlgId == 0) {
        return CRY_INVALID_PARAMETER;
    }
    /* MEASURED: on failure the out handle is LEFT ALONE (the real Open(bogus) leaves it untouched). */
    kind = CryKnownAlgorithm(AlgId);
    if (kind < 0) {
        return CRY_NOT_FOUND;
    }
    a = (CRY_ALG*)LocalAlloc(0x0040, sizeof(CRY_ALG));
    if (a == 0) {
        return 8ul;
    }
    a->Tag = CRY_ALG_TAG;
    a->Kind = (unsigned long)kind;
    *Algorithm = (void*)a;
    return CRY_OK;
}

CRY_NTSTATUS
CryCloseAlgorithmProvider(void* Algorithm, unsigned long Flags)
{
    CRY_ALG* a = CryAsAlg(Algorithm);
    (void)Flags;
    if (a == 0) {
        return CRY_INVALID_HANDLE;
    }
    a->Tag = 0;
    LocalFree(a);
    return CRY_OK;
}

CRY_NTSTATUS
CryGetProperty(void* Algorithm, const unsigned short* Name, unsigned char* Output, unsigned long OutputSize,
               unsigned long* Result, unsigned long Flags)
{
    CRY_ALG* a = CryAsAlg(Algorithm);
    (void)Output;
    (void)Flags;
    if (a == 0) {
        return CRY_INVALID_HANDLE;
    }
    if (Name == 0) {
        return CRY_INVALID_PARAMETER;
    }
    /*
     * MEASURED, AND IT DEPENDS ON WHETHER THE BUFFER POINTER IS NULL:
     *   Output == NULL, size 0        -> SUCCESS, and the required size comes back in Result  (a size query)
     *   Output != NULL, size 0        -> BUFFER_TOO_SMALL
     * The first version treated both as BUFFER_TOO_SMALL, and the earlier probe "confirmed" it only because that call
     * passed a non-NULL buffer. Two calls that look the same are not the same.
     */
    if (Output == 0) {
        if (Result != 0) {
            *Result = 4;
        }
        return CRY_OK;
    }
    if (OutputSize == 0) {
        return CRY_BUFFER_TOO_SMALL;
    }
    {
        static const char* ok = "ObjectLength";
        int k = 0;
        int match = 1;
        for (;;) {
            unsigned short a2 = Name[k];
            char b = ok[k];
            if (a2 == 0 && b == 0) {
                break;
            }
            if (a2 != (unsigned short)(unsigned char)b) {
                match = 0;
                break;
            }
            k++;
        }
        if (!match) {
            return CRY_NAME_NOT_FOUND;
        }
    }
    if (Result != 0) {
        *Result = 4;
    }
    return CRY_OK;
}

CRY_NTSTATUS
CryGenRandom(void* Algorithm, unsigned char* Buffer, unsigned long Length, unsigned long Flags)
{
    CRY_ALG* a = CryAsAlg(Algorithm);
    (void)Flags;
    if (a == 0) {
        return CRY_INVALID_HANDLE;
    }
    if (Buffer == 0 || Length == 0) {
        return CRY_INVALID_HANDLE;
    }
    /* The bytes are random; only the status is modelled. */
    return CRY_OK;
}
