#include "kprintf.h"
#include "stack_guard.h"
#include "sync.h"

#include <stdint.h>
#include <stddef.h>

/* Keep a nonzero fallback for machines without a hardware RNG. */
uintptr_t __stack_chk_guard = (uintptr_t)0xD3A5C79B6E420000ULL;
static uint64_t random_seed;
static uint64_t random_counter;
static spinlock_t random_lock = SPINLOCK_INIT;

__attribute__((no_stack_protector))
void stack_guard_init(uint64_t boot_entropy) {
    uintptr_t guard = 0;
#if defined(__x86_64__)
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : : "memory");
    (void)ebx;
    (void)edx;
    if (ecx & (1U << 30)) { /* RDRAND */
        for (unsigned int attempt = 0; attempt < 10; ++attempt) {
            unsigned char ready;
            uintptr_t candidate;
            __asm__ volatile("rdrand %0; setc %1"
                             : "=r"(candidate), "=qm"(ready));
            if (ready) {
                guard = candidate;
                random_seed = (uint64_t)candidate;
                break;
            }
        }
    }
#endif
    /* Limine entropy is a portable fallback on systems without an available
     * hardware RNG, including the current AArch64 implementation. */
    if (!guard) guard = (uintptr_t)boot_entropy;
    if (!random_seed) random_seed = boot_entropy;
    /* A zero low byte helps catch sequential string-copy overruns. */
    if (guard) {
        guard &= ~(uintptr_t)0xFF;
        if (!guard) guard = (uintptr_t)0xD3A5C79B6E420000ULL;
        __stack_chk_guard = guard;
    }
}

static uint32_t rotate_left(uint32_t value, unsigned int amount) {
    return (value << amount) | (value >> (32U - amount));
}

#define CHACHA_QR(a, b, c, d) do { \
    (a) += (b); (d) ^= (a); (d) = rotate_left((d), 16); \
    (c) += (d); (b) ^= (c); (b) = rotate_left((b), 12); \
    (a) += (b); (d) ^= (a); (d) = rotate_left((d), 8);  \
    (c) += (d); (b) ^= (c); (b) = rotate_left((b), 7);  \
} while (0)

/* Boot-time entropy expansion for ELF AT_RANDOM. The seed comes from RDRAND
 * where available, otherwise from the bootloader entropy response. This is
 * intentionally unavailable when neither source supplied entropy. */
__attribute__((no_stack_protector))
int stack_guard_random_bytes(void *output, size_t length) {
    if ((!output && length) || !random_seed) return -1;
    uint64_t flags = spin_lock_irqsave(&random_lock);
    uint8_t *bytes = (uint8_t *)output;
    static const uint32_t constants[4] = {
        0x61707865U, 0x3320646eU, 0x79622d32U, 0x6b206574U
    };
    while (length) {
        uint32_t initial[16], state[16];
        for (unsigned int i = 0; i < 4; ++i) initial[i] = constants[i];
        uint64_t seed = random_seed;
        for (unsigned int i = 0; i < 4; ++i) {
            /* SplitMix64 expands boot entropy into the ChaCha key words. */
            seed += 0x9e3779b97f4a7c15ULL;
            uint64_t mixed = seed;
            mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ULL;
            mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebULL;
            mixed ^= mixed >> 31;
            initial[4 + i * 2] = (uint32_t)mixed;
            initial[5 + i * 2] = (uint32_t)(mixed >> 32);
        }
        initial[12] = (uint32_t)random_counter;
        initial[13] = (uint32_t)(random_counter >> 32);
        initial[14] = (uint32_t)random_seed;
        initial[15] = (uint32_t)(random_seed >> 32);
        ++random_counter;
        for (unsigned int i = 0; i < 16; ++i) state[i] = initial[i];
        for (unsigned int round = 0; round < 10; ++round) {
            CHACHA_QR(state[0], state[4], state[8], state[12]);
            CHACHA_QR(state[1], state[5], state[9], state[13]);
            CHACHA_QR(state[2], state[6], state[10], state[14]);
            CHACHA_QR(state[3], state[7], state[11], state[15]);
            CHACHA_QR(state[0], state[5], state[10], state[15]);
            CHACHA_QR(state[1], state[6], state[11], state[12]);
            CHACHA_QR(state[2], state[7], state[8], state[13]);
            CHACHA_QR(state[3], state[4], state[9], state[14]);
        }
        uint8_t block[64];
        for (unsigned int i = 0; i < 16; ++i) {
            uint32_t word = state[i] + initial[i];
            block[i * 4] = (uint8_t)word;
            block[i * 4 + 1] = (uint8_t)(word >> 8);
            block[i * 4 + 2] = (uint8_t)(word >> 16);
            block[i * 4 + 3] = (uint8_t)(word >> 24);
        }
        size_t amount = length < sizeof(block) ? length : sizeof(block);
        for (size_t i = 0; i < amount; ++i) bytes[i] = block[i];
        bytes += amount;
        length -= amount;
    }
    spin_unlock_irqrestore(&random_lock, flags);
    return 0;
}

#undef CHACHA_QR

__attribute__((noreturn, no_stack_protector))
void __stack_chk_fail(void) {
    kpanic("stack protector detected kernel stack corruption");
}
