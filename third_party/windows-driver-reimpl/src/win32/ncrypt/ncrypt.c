/*
 * ncrypt.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 162, forwarders 60
 */

typedef struct _NCRYPT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} NCRYPT_EXPORT;

const char* const g_NCRYPT_ModuleName = "ncrypt.dll";

const NCRYPT_EXPORT g_NCRYPT_Exports[] = {
    { "BCryptAddContextFunction", "BCRYPT.BCryptAddContextFunction" },
    { "BCryptAddContextFunctionProvider", "BCRYPT.BCryptAddContextFunctionProvider" },
    { "BCryptCloseAlgorithmProvider", "BCRYPT.BCryptCloseAlgorithmProvider" },
    { "BCryptConfigureContext", "BCRYPT.BCryptConfigureContext" },
    { "BCryptConfigureContextFunction", "BCRYPT.BCryptConfigureContextFunction" },
    { "BCryptCreateContext", "BCRYPT.BCryptCreateContext" },
    { "BCryptCreateHash", "BCRYPT.BCryptCreateHash" },
    { "BCryptCreateMultiHash", "BCRYPT.BCryptCreateMultiHash" },
    { "BCryptDecapsulate", "BCRYPT.BCryptDecapsulate" },
    { "BCryptDecrypt", "BCRYPT.BCryptDecrypt" },
    { "BCryptDeleteContext", "BCRYPT.BCryptDeleteContext" },
    { "BCryptDeriveKey", "BCRYPT.BCryptDeriveKey" },
    { "BCryptDeriveKeyCapi", "BCRYPT.BCryptDeriveKeyCapi" },
    { "BCryptDeriveKeyPBKDF2", "BCRYPT.BCryptDeriveKeyPBKDF2" },
    { "BCryptDestroyHash", "BCRYPT.BCryptDestroyHash" },
    { "BCryptDestroyKey", "BCRYPT.BCryptDestroyKey" },
    { "BCryptDestroySecret", "BCRYPT.BCryptDestroySecret" },
    { "BCryptDuplicateHash", "BCRYPT.BCryptDuplicateHash" },
    { "BCryptDuplicateKey", "BCRYPT.BCryptDuplicateKey" },
    { "BCryptEncapsulate", "BCRYPT.BCryptEncapsulate" },
    { "BCryptEncrypt", "BCRYPT.BCryptEncrypt" },
    { "BCryptEnumAlgorithms", "BCRYPT.BCryptEnumAlgorithms" },
    { "BCryptEnumContextFunctionProviders", "BCRYPT.BCryptEnumContextFunctionProviders" },
    { "BCryptEnumContextFunctions", "BCRYPT.BCryptEnumContextFunctions" },
    { "BCryptEnumContexts", "BCRYPT.BCryptEnumContexts" },
    { "BCryptEnumProviders", "BCRYPT.BCryptEnumProviders" },
    { "BCryptEnumRegisteredProviders", "BCRYPT.BCryptEnumRegisteredProviders" },
    { "BCryptExportKey", "BCRYPT.BCryptExportKey" },
    { "BCryptFinalizeKeyPair", "BCRYPT.BCryptFinalizeKeyPair" },
    { "BCryptFinishHash", "BCRYPT.BCryptFinishHash" },
    { "BCryptFreeBuffer", "BCRYPT.BCryptFreeBuffer" },
    { "BCryptGenRandom", "BCRYPT.BCryptGenRandom" },
    { "BCryptGenerateKeyPair", "BCRYPT.BCryptGenerateKeyPair" },
    { "BCryptGenerateSymmetricKey", "BCRYPT.BCryptGenerateSymmetricKey" },
    { "BCryptGetFipsAlgorithmMode", "BCRYPT.BCryptGetFipsAlgorithmMode" },
    { "BCryptGetProperty", "BCRYPT.BCryptGetProperty" },
    { "BCryptHash", "BCRYPT.BCryptHash" },
    { "BCryptHashData", "BCRYPT.BCryptHashData" },
    { "BCryptImportKey", "BCRYPT.BCryptImportKey" },
    { "BCryptImportKeyPair", "BCRYPT.BCryptImportKeyPair" },
    { "BCryptKeyDerivation", "BCRYPT.BCryptKeyDerivation" },
    { "BCryptOpenAlgorithmProvider", "BCRYPT.BCryptOpenAlgorithmProvider" },
    { "BCryptProcessMultiOperations", "BCRYPT.BCryptProcessMultiOperations" },
    { "BCryptQueryContextConfiguration", "BCRYPT.BCryptQueryContextConfiguration" },
    { "BCryptQueryContextFunctionConfiguration", "BCRYPT.BCryptQueryContextFunctionConfiguration" },
    { "BCryptQueryContextFunctionProperty", "BCRYPT.BCryptQueryContextFunctionProperty" },
    { "BCryptQueryProviderRegistration", "BCRYPT.BCryptQueryProviderRegistration" },
    { "BCryptRegisterConfigChangeNotify", "BCRYPT.BCryptRegisterConfigChangeNotify" },
    { "BCryptRegisterProvider", "BCRYPT.BCryptRegisterProvider" },
    { "BCryptRemoveContextFunction", "BCRYPT.BCryptRemoveContextFunction" },
    { "BCryptRemoveContextFunctionProvider", "BCRYPT.BCryptRemoveContextFunctionProvider" },
    { "BCryptResolveProviders", "BCRYPT.BCryptResolveProviders" },
    { "BCryptSecretAgreement", "BCRYPT.BCryptSecretAgreement" },
    { "BCryptSetAuditingInterface", "BCRYPT.BCryptSetAuditingInterface" },
    { "BCryptSetContextFunctionProperty", "BCRYPT.BCryptSetContextFunctionProperty" },
    { "BCryptSetProperty", "BCRYPT.BCryptSetProperty" },
    { "BCryptSignHash", "BCRYPT.BCryptSignHash" },
    { "BCryptUnregisterConfigChangeNotify", "BCRYPT.BCryptUnregisterConfigChangeNotify" },
    { "BCryptUnregisterProvider", "BCRYPT.BCryptUnregisterProvider" },
    { "BCryptVerifySignature", "BCRYPT.BCryptVerifySignature" },
    { "GetIsolationServerInterface", 0 },
    { "GetKeyStorageInterface", 0 },
    { "GetSChannelInterface", 0 },
    { "NCryptCloseKeyProtector", 0 },
    { "NCryptCloseProtectionDescriptor", 0 },
    { "NCryptCreateClaim", 0 },
    { "NCryptCreatePersistedKey", 0 },
    { "NCryptCreateProtectionDescriptor", 0 },
    { "NCryptDecapsulate", 0 },
    { "NCryptDecrypt", 0 },
    { "NCryptDeleteKey", 0 },
    { "NCryptDeriveKey", 0 },
    { "NCryptDuplicateKeyProtectorHandle", 0 },
    { "NCryptEncapsulate", 0 },
    { "NCryptEncrypt", 0 },
    { "NCryptEnumAlgorithms", 0 },
    { "NCryptEnumKeys", 0 },
    { "NCryptEnumStorageProviders", 0 },
    { "NCryptExportKey", 0 },
    { "NCryptFinalizeKey", 0 },
    { "NCryptFreeBuffer", 0 },
    { "NCryptFreeObject", 0 },
    { "NCryptGetProperty", 0 },
    { "NCryptGetProtectionDescriptorInfo", 0 },
    { "NCryptImportKey", 0 },
    { "NCryptIsAlgSupported", 0 },
    { "NCryptIsKeyHandle", 0 },
    { "NCryptKeyDerivation", 0 },
    { "NCryptNotifyChangeKey", 0 },
    { "NCryptOpenKey", 0 },
    { "NCryptOpenKeyProtector", 0 },
    { "NCryptOpenStorageProvider", 0 },
    { "NCryptProtectKey", 0 },
    { "NCryptProtectSecret", 0 },
    { "NCryptQueryProtectionDescriptorName", 0 },
    { "NCryptRegisterProtectionDescriptorName", 0 },
    { "NCryptSecretAgreement", 0 },
    { "NCryptSetAuditingInterface", 0 },
    { "NCryptSetProperty", 0 },
    { "NCryptSignHash", 0 },
    { "NCryptStreamClose", 0 },
    { "NCryptStreamOpenToProtect", 0 },
    { "NCryptStreamOpenToUnprotect", 0 },
    { "NCryptStreamOpenToUnprotectEx", 0 },
    { "NCryptStreamUpdate", 0 },
    { "NCryptTranslateHandle", 0 },
    { "NCryptUnprotectKey", 0 },
    { "NCryptUnprotectSecret", 0 },
    { "NCryptVerifyClaim", 0 },
    { "NCryptVerifySignature", 0 },
    { "SslChangeNotify", 0 },
    { "SslCombineKeys", 0 },
    { "SslComputeClientAuthHash", 0 },
    { "SslComputeEapKeyBlock", 0 },
    { "SslComputeFinishedHash", 0 },
    { "SslComputeSessionHash", 0 },
    { "SslCreateClientAuthHash", 0 },
    { "SslCreateEphemeralKey", 0 },
    { "SslCreateHandshakeHash", 0 },
    { "SslDecrementProviderReferenceCount", 0 },
    { "SslDecryptPacket", 0 },
    { "SslDeriveSessionTicketKey", 0 },
    { "SslDuplicateTranscriptHash", 0 },
    { "SslEncryptPacket", 0 },
    { "SslEnumCipherSuites", 0 },
    { "SslEnumCipherSuitesEx", 0 },
    { "SslEnumEccCurves", 0 },
    { "SslEnumGroups", 0 },
    { "SslEnumProtocolProviders", 0 },
    { "SslExpandBinderKey", 0 },
    { "SslExpandExporterMasterKey", 0 },
    { "SslExpandNextGenTrafficKey", 0 },
    { "SslExpandPreSharedKey", 0 },
    { "SslExpandResumptionMasterKey", 0 },
    { "SslExpandTrafficKeys", 0 },
    { "SslExpandWriteKey", 0 },
    { "SslExportKey", 0 },
    { "SslExportKeyingMaterial", 0 },
    { "SslExtractEarlyKey", 0 },
    { "SslExtractHandshakeKey", 0 },
    { "SslExtractMasterKey", 0 },
    { "SslFreeBuffer", 0 },
    { "SslFreeObject", 0 },
    { "SslGenerateMasterKey", 0 },
    { "SslGeneratePreMasterKey", 0 },
    { "SslGenerateSessionKeys", 0 },
    { "SslGetCipherSuitePRFHashAlgorithm", 0 },
    { "SslGetKeyProperty", 0 },
    { "SslGetProviderProperty", 0 },
    { "SslGetSessionTicketProtectionHeaderSize", 0 },
    { "SslHashHandshake", 0 },
    { "SslImportKey", 0 },
    { "SslImportMasterKey", 0 },
    { "SslIncrementProviderReferenceCount", 0 },
    { "SslLookupCipherLengths", 0 },
    { "SslLookupCipherSuiteInfo", 0 },
    { "SslOpenPrivateKey", 0 },
    { "SslOpenProvider", 0 },
    { "SslProtectSessionTicket", 0 },
    { "SslSignHash", 0 },
    { "SslUnprotectSessionTicket", 0 },
    { "SslVerifySignature", 0 },
};

const int g_NCRYPT_ExportCount = (int)(sizeof(g_NCRYPT_Exports) / sizeof(g_NCRYPT_Exports[0]));extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);


/* ================================================================== */
/* Part 2: the STATUS contract of the storage-provider API.            */
/*                                                                     */
/* ncrypt is the one library in this batch with a large forwarding     */
/* surface (60 of its 162 exports are forwarders onto NCryptProv/      */
/* bcrypt primitives), so the structure said WHERE the code lives.     */
/* This part says what four entry points RETURN.                       */
/*                                                                     */
/* MEASURED:                                                           */
/*   NCryptOpenStorageProvider(&p, NULL, 0, 0)        -> 0 + handle    */
/*   NCryptOpenStorageProvider(&p, KSP name, 0, 0)    -> 0 + handle    */
/*   NCryptOpenStorageProvider(&p, "No Such Provider")-> 0xC0000225    */
/*   NCryptOpenStorageProvider(NULL, ...)             -> 0x80090027    */
/*   NCryptFreeObject(NULL)                           -> 0x80090026    */
/*   NCryptFreeObject(valid handle)                   -> 0               */
/*                                                                     */
/* NOTE THE TWO ERROR FAMILIES: the provider lookup uses NTSTATUS      */
/* (0xC000....) while the parameter and handle checks use the NCrypt   */
/* NTE_ codes (0x800900..). They are not interchangeable, and a model  */
/* that returns one family everywhere would still look plausible.      */
/* ================================================================== */

#define NC_STATUS_NOT_FOUND      0x00000000ul
#define NC_NTE_NOT_FOUND         0xC0000225ul
#define NC_NTE_INVALID_PARAMETER 0x80090027ul
#define NC_NTE_INVALID_HANDLE    0x80090026ul
#define NC_STATUS_SUCCESS        0x00000000ul

typedef struct _NC_PROV {
    unsigned long Tag;
} NC_PROV;

#define NC_PROV_TAG 0x4E435031ul

static NC_PROV*
NcAsProv(void* Handle)
{
    NC_PROV* p = (NC_PROV*)Handle;
    if (p == 0 || p->Tag != NC_PROV_TAG) {
        return 0;
    }
    return p;
}

static int
NcIsDefaultName(const unsigned short* Name)
{
    static const char* def = "Microsoft Software Key Storage Provider";
    int k = 0;
    for (;;) {
        unsigned short a = Name[k];
        char b = def[k];
        if (a == 0 && b == 0) {
            return 1;
        }
        if (a != (unsigned short)(unsigned char)b) {
            return 0;
        }
        k++;
    }
}

unsigned long
NcOpenStorageProvider(void** Provider, const unsigned short* Name, unsigned long Flags, unsigned long Reserved)
{
    NC_PROV* p;
    (void)Flags;
    (void)Reserved;
    if (Provider == 0) {
        return NC_NTE_INVALID_PARAMETER;
    }
    if (Name != 0 && !NcIsDefaultName(Name)) {
        /* MEASURED: the out handle is NULLed on a failed lookup. */
        *Provider = 0;
        return NC_NTE_NOT_FOUND;
    }
    p = (NC_PROV*)LocalAlloc(0x0040, sizeof(NC_PROV));
    if (p == 0) {
        *Provider = 0;
        return NC_NTE_INVALID_PARAMETER;
    }
    p->Tag = NC_PROV_TAG;
    *Provider = (void*)p;
    return NC_STATUS_SUCCESS;
}

unsigned long
NcFreeObject(void* Object)
{
    NC_PROV* p = NcAsProv(Object);
    if (p == 0) {
        return NC_NTE_INVALID_HANDLE;
    }
    p->Tag = 0;
    LocalFree(p);
    return NC_STATUS_SUCCESS;
}
