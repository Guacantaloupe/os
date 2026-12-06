/*
 * bcryptprimitives.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 11, forwarders 0, EAT slots 11, ordinal-only 0
 */

typedef struct _BCRYPTPRIMITIVES_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} BCRYPTPRIMITIVES_EXPORT;

const char* const g_BCRYPTPRIMITIVES_ModuleName = "bcryptprimitives.dll";
const int g_BCRYPTPRIMITIVES_NamedCount = 11;
const int g_BCRYPTPRIMITIVES_SlotCount = 11;

const BCRYPTPRIMITIVES_EXPORT g_BCRYPTPRIMITIVES_Exports[] = {
    { "GetAsymmetricEncryptionInterface", 0 },
    { "GetCipherInterface", 0 },
    { "GetHashInterface", 0 },
    { "GetKeyDerivationInterface", 0 },
    { "GetKeyEncapsulationInterface", 0 },
    { "GetRngInterface", 0 },
    { "GetSecretAgreementInterface", 0 },
    { "GetSignatureInterface", 0 },
    { "MSCryptConvertRsaPrivateBlobToFullRsaBlob", 0 },
    { "ProcessPrng", 0 },
    { "ProcessPrngGuid", 0 },
};

const int g_BCRYPTPRIMITIVES_ExportCount = 11;

/* ================================================================== */
/* bcryptprimitives.dll - measured behaviour.                          */
/*                                                                     */
/* MEASURED:                                                           */
/*   ProcessPrng(buf, 16) -> TRUE and the bytes are rewritten          */
/*   ProcessPrng(buf, 0)  -> TRUE                                      */
/*   GetHashInterface, GetCipherInterface (and by extension every      */
/*   Get*Interface export) return 0xC00000BB (STATUS_NOT_SUPPORTED)     */
/*   and do NOT write the out pointer - measured with "SHA256", "AES",  */
/*   "BOGUS" and a NULL name, all identical.                            */
/* ================================================================== */

#define BCP_STATUS_NOT_SUPPORTED 0xC00000BBul

/* MEASURED, and the first version of this model had it WRONG: the interface getters are NOT all
 * unsupported. GetHashInterface / GetCipherInterface / GetKeyDerivationInterface /
 * GetSecretAgreementInterface / GetSignatureInterface return 0xC00000BB, but
 * GetRngInterface returns S_OK and DOES write a real pointer. The harness caught it because it
 * tested each export instead of assuming one result covered the family. */
#define BCP_KIND_RNG 1

unsigned long
BcpInterfaceStatus(int Kind)
{
    if (Kind == BCP_KIND_RNG) {
        return 0ul;
    }
    return BCP_STATUS_NOT_SUPPORTED;
}

/* The out pointer is written only on the success path; the harness poisons it first to see that. */
int
BcpInterfaceWritesOut(int Kind)
{
    return (Kind == BCP_KIND_RNG) ? 1 : 0;
}

/* ProcessPrng returns TRUE for every length, including 0, and fills the buffer. */
int
BcpProcessPrngReturnsTrue(void)
{
    return 1;
}
