/*
 * netapi32.c - Netapi32, part 1: the NetApiBuffer family.
 *
 * WHY THIS BATCH. Netapi32 is the LAN Manager API: almost every function in it wants a server name and a network, and the
 * ones that do not still return buffers with their own allocator. But that allocator IS the interesting part here, because
 * it is the contract every other Net* call depends on:
 *
 *   NetApiBufferAllocate(Size, &p)   - a heap block the CALLER owns
 *   NetApiBufferFree(p)              - frees it, and accepts NULL
 *   NetApiBufferSize(p, &Size)       - reports the size of the block
 *
 * The sizes are what make this measurable. A caller can only trust NetApiBufferSize if it agrees with what it asked for,
 * so the harness allocates a matrix of sizes, writes a pattern, checks the reported size and then frees. Everything is
 * deterministic, so there is no reason to guess any of it.
 */

typedef unsigned char  N_BYTE;
typedef unsigned long  N_DWORD;
typedef int            N_BOOL;

#define N_TRUE  1
#define N_FALSE 0

/* Net* status codes. Only the two this batch can produce are named. */
#define NERR_Success                0ul
#define ERROR_INVALID_PARAMETER    87ul

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memset(void*, int, unsigned long long);

#define N_LMEM_FIXED 0x0000u

/*
 * A small header in front of every block records the size the caller asked for, so NetApiBufferSize can report it back
 * without asking the allocator. Sixteen bytes keeps the payload aligned.
 */
typedef struct _N_HEADER {
    N_DWORD Tag;
    N_DWORD Size;
    N_DWORD Reserved0;
    N_DWORD Reserved1;
} N_HEADER;

#define N_TAG 0x424E4554ul   /* 'TENB' */

/*
 * MEASURED: a ZERO-BYTE request SUCCEEDS and returns a real, non-NULL block. The first version refused it, which is the
 * "defensive" reading of the API and it was wrong.
 */
N_DWORD
NetNetApiBufferAllocate(N_DWORD ByteCount, void** Buffer)
{
    N_HEADER* header;

    if (Buffer != 0) {
        *Buffer = 0;
    }
    if (Buffer == 0) {
        return ERROR_INVALID_PARAMETER;
    }

    header = (N_HEADER*)LocalAlloc(N_LMEM_FIXED, (unsigned long long)sizeof(N_HEADER) + (unsigned long long)ByteCount);
    if (header == 0) {
        return 8ul;   /* ERROR_NOT_ENOUGH_MEMORY */
    }
    header->Tag = N_TAG;
    header->Size = ByteCount;
    header->Reserved0 = 0;
    header->Reserved1 = 0;
    *Buffer = (void*)(header + 1);
    return NERR_Success;
}

/*
 * MEASURED: NULL is accepted and returns NERR_Success. That is deliberate in the real API - callers free a buffer in a
 * cleanup path without testing it first - and it is the sort of asymmetry that a defensive model gets wrong.
 */
N_DWORD
NetNetApiBufferFree(void* Buffer)
{
    N_HEADER* header;

    if (Buffer == 0) {
        return NERR_Success;
    }
    header = ((N_HEADER*)Buffer) - 1;
    if (header->Tag != N_TAG) {
        return ERROR_INVALID_PARAMETER;
    }
    header->Tag = 0;
    LocalFree(header);
    return NERR_Success;
}

N_DWORD
NetNetApiBufferSize(void* Buffer, N_DWORD* ByteCount)
{
    N_HEADER* header;

    /*
     * MEASURED: the OUTPUT PARAMETER IS NOT TOUCHED when the call fails. The harness passes 12345 in and the real
     * function leaves it at 12345, while clearing it to 0 on entry is what a careful implementation would do. That is the
     * third time in this project that "defensive" and "faithful" turned out to be opposites.
     */
    if (Buffer == 0 || ByteCount == 0) {
        return ERROR_INVALID_PARAMETER;
    }
    header = ((N_HEADER*)Buffer) - 1;
    if (header->Tag != N_TAG) {
        return ERROR_INVALID_PARAMETER;
    }
    *ByteCount = header->Size;
    return NERR_Success;
}
