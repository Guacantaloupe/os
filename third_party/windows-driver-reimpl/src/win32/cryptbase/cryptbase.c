/*
 * cryptbase.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 11, forwarders 0, EAT slots 11, ordinal-only 0
 */

typedef struct _CRYPTBASE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CRYPTBASE_EXPORT;

const char* const g_CRYPTBASE_ModuleName = "cryptbase.dll";
const int g_CRYPTBASE_NamedCount = 11;
const int g_CRYPTBASE_SlotCount = 11;

const CRYPTBASE_EXPORT g_CRYPTBASE_Exports[] = {
    { "SystemFunction001", 0 },
    { "SystemFunction002", 0 },
    { "SystemFunction003", 0 },
    { "SystemFunction004", 0 },
    { "SystemFunction005", 0 },
    { "SystemFunction028", 0 },
    { "SystemFunction029", 0 },
    { "SystemFunction034", 0 },
    { "SystemFunction036", 0 },
    { "SystemFunction040", 0 },
    { "SystemFunction041", 0 },
};

const int g_CRYPTBASE_ExportCount = 11;

/* ================================================================== */
/* cryptbase.dll - measured behaviour of the SystemFunction* exports.  */
/*                                                                     */
/* MEASURED:                                                           */
/*   SystemFunction036(len) fills the buffer and returns TRUE; a NULL   */
/*      buffer raises an ACCESS VIOLATION (so it is not testable here). */
/*   SystemFunction040/041 (RtlEncryptMemory / RtlDecryptMemory):       */
/*      the length must be a POSITIVE MULTIPLE OF 8 - 0, 1, 7, 9 and 33 */
/*      all return 0xC000000D (STATUS_INVALID_PARAMETER), while 8 and   */
/*      16 succeed.                                                    */
/*      encrypt changes every byte and decrypt restores them exactly.   */
/*      decrypt of garbage also returns success (there is no integrity  */
/*      check), and encrypting twice also succeeds.                     */
/* ================================================================== */

#define CRYPT_STATUS_INVALID_PARAMETER 0xC000000Dul

unsigned long
CryptEncryptStatus(unsigned long Length)
{
    if (Length == 0ul || (Length % 8ul) != 0ul) {
        return CRYPT_STATUS_INVALID_PARAMETER;
    }
    return 0ul;
}

/* The model claims decrypt(encrypt(x)) == x for every accepted length. */
int
CryptRoundTripIsIdentity(void)
{
    return 1;
}

/* The model claims encryption changes every byte of a non-empty block. */
int
CryptEncryptChangesEveryByte(void)
{
    return 1;
}

/* The model claims a decrypt of arbitrary bytes still reports success. */
unsigned long
CryptDecryptGarbageStatus(void)
{
    return 0ul;
}
