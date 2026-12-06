#include "rng.h"
#include "sync.h"

#include <stddef.h>
#include <stdint.h>

#define NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#define BOOT_ENTROPY_MAX_WORDS 8U
/* Input-size floor, not an entropy measurement. Four 64-bit words are the
 * minimum needed to fill the 256-bit DRBG key without claiming that the
 * bootloader values are uniform or independent. */
#define BOOT_ENTROPY_MIN_WORDS 4U
#define RNG_RESEED_BYTES (1024U * 1024U)
#define RNG_MAX_REQUEST (1024U * 1024U)
#define HW_SAMPLE_WORDS 4U
#define HW_RETRIES 16U

typedef struct {
    uint32_t h[8];
    uint64_t total_bytes;
    uint8_t block[64];
    size_t used;
} sha256_ctx_t;

typedef struct {
    uint64_t rdseed[HW_SAMPLE_WORDS];
    uint64_t rdrand[HW_SAMPLE_WORDS];
    uint64_t rndrrs[HW_SAMPLE_WORDS];
    uint64_t rndr[HW_SAMPLE_WORDS];
    /* RDSEED is the x86 entropy source. RDRAND, RNDRRS and RNDR are hardware
     * DRBG outputs, so they are seed material rather than measured entropy. */
    int have_rdseed;
    int have_rdrand;
    int have_rndrrs;
    int have_rndr;
} hardware_samples_t;

static uint8_t rng_key[32];
static uint64_t rng_counter;
static uint64_t rng_bytes_since_reseed;
static int rng_ready;
static spinlock_t rng_lock = SPINLOCK_INIT;

static const uint32_t sha256_k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static NO_STACK_PROTECTOR uint32_t rotate_right32(uint32_t value,
                                                   unsigned int amount) {
    return (value >> amount) | (value << (32U - amount));
}

static NO_STACK_PROTECTOR uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static NO_STACK_PROTECTOR void store_be32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static NO_STACK_PROTECTOR void store_le64(uint8_t *p, uint64_t value) {
    for (unsigned int i = 0; i < 8; ++i)
        p[i] = (uint8_t)(value >> (i * 8U));
}

static NO_STACK_PROTECTOR void secure_zero(void *buffer, size_t length) {
    volatile uint8_t *p = (volatile uint8_t *)buffer;
    while (length--) *p++ = 0;
}

/* This is structural hygiene, not an entropy measurement. It rejects an
 * all-zero sample and any repeated word, including a two-cycle stuck source
 * such as {a, b, a, b} that an adjacent-only comparison would accept. */
static NO_STACK_PROTECTOR int words_are_plausible(const uint64_t *words,
                                                   size_t count) {
    int any_nonzero = 0;
    for (size_t i = 0; i < count; ++i) {
        if (words[i]) any_nonzero = 1;
        for (size_t j = 0; j < i; ++j)
            if (words[i] == words[j]) return 0;
    }
    return any_nonzero;
}

/* words_are_plausible() has already rejected duplicates, so these are distinct
 * inputs. A zero word is treated as absent padding rather than as 64 bits of
 * seed material. */
static NO_STACK_PROTECTOR size_t nonzero_word_count(const uint64_t *words,
                                                    size_t count) {
    size_t nonzero = 0;
    for (size_t i = 0; i < count; ++i)
        if (words[i]) ++nonzero;
    return nonzero;
}

static NO_STACK_PROTECTOR void sha256_compress(sha256_ctx_t *ctx,
                                                const uint8_t block[64]) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    for (unsigned int i = 0; i < 16; ++i) w[i] = load_be32(block + i * 4U);
    for (unsigned int i = 16; i < 64; ++i) {
        uint32_t s0 = rotate_right32(w[i - 15], 7) ^
                      rotate_right32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotate_right32(w[i - 2], 17) ^
                      rotate_right32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
    e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];
    for (unsigned int i = 0; i < 64; ++i) {
        uint32_t s1 = rotate_right32(e, 6) ^ rotate_right32(e, 11) ^
                      rotate_right32(e, 25);
        uint32_t choice = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + choice + sha256_k[i] + w[i];
        uint32_t s0 = rotate_right32(a, 2) ^ rotate_right32(a, 13) ^
                      rotate_right32(a, 22);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + majority;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
    secure_zero(w, sizeof(w));
    secure_zero(&a, sizeof(a)); secure_zero(&b, sizeof(b));
    secure_zero(&c, sizeof(c)); secure_zero(&d, sizeof(d));
    secure_zero(&e, sizeof(e)); secure_zero(&f, sizeof(f));
    secure_zero(&g, sizeof(g)); secure_zero(&h, sizeof(h));
}

static NO_STACK_PROTECTOR void sha256_init(sha256_ctx_t *ctx) {
    static const uint32_t initial[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    for (unsigned int i = 0; i < 8; ++i) ctx->h[i] = initial[i];
    ctx->total_bytes = 0;
    ctx->used = 0;
    for (unsigned int i = 0; i < sizeof(ctx->block); ++i) ctx->block[i] = 0;
}

static NO_STACK_PROTECTOR void sha256_update(sha256_ctx_t *ctx,
                                              const void *input,
                                              size_t length) {
    const uint8_t *bytes = (const uint8_t *)input;
    ctx->total_bytes += length;
    while (length) {
        size_t amount = sizeof(ctx->block) - ctx->used;
        if (amount > length) amount = length;
        for (size_t i = 0; i < amount; ++i)
            ctx->block[ctx->used + i] = bytes[i];
        ctx->used += amount;
        bytes += amount;
        length -= amount;
        if (ctx->used == sizeof(ctx->block)) {
            sha256_compress(ctx, ctx->block);
            ctx->used = 0;
        }
    }
}

static NO_STACK_PROTECTOR void sha256_final(sha256_ctx_t *ctx,
                                             uint8_t output[32]) {
    uint64_t bit_length = ctx->total_bytes * 8U;
    ctx->block[ctx->used++] = 0x80U;
    if (ctx->used > 56U) {
        while (ctx->used < sizeof(ctx->block)) ctx->block[ctx->used++] = 0;
        sha256_compress(ctx, ctx->block);
        ctx->used = 0;
    }
    while (ctx->used < 56U) ctx->block[ctx->used++] = 0;
    for (unsigned int i = 0; i < 8; ++i)
        ctx->block[56U + i] = (uint8_t)(bit_length >> (56U - i * 8U));
    sha256_compress(ctx, ctx->block);
    for (unsigned int i = 0; i < 8; ++i) store_be32(output + i * 4U, ctx->h[i]);
    secure_zero(ctx, sizeof(*ctx));
}

NO_STACK_PROTECTOR int kernel_sha256_digest(const void *input, size_t length,
                                            uint8_t output[32]) {
    if ((!input && length) || !output) return -1;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    if (length) sha256_update(&ctx, input, length);
    sha256_final(&ctx, output);
    secure_zero(&ctx, sizeof(ctx));
    return 0;
}

#if defined(__x86_64__)
static NO_STACK_PROTECTOR int x86_rdseed64(uint64_t *value) {
    unsigned char ready;
    __asm__ volatile("rdseed %0; setc %1"
                     : "=r"(*value), "=qm"(ready) : : "cc");
    return ready != 0;
}

static NO_STACK_PROTECTOR int x86_rdrand64(uint64_t *value) {
    unsigned char ready;
    __asm__ volatile("rdrand %0; setc %1"
                     : "=r"(*value), "=qm"(ready) : : "cc");
    return ready != 0;
}

/* RDSEED samples the CPU entropy source; RDRAND samples a hardware DRBG.
 * Both are bounded-retry and fail closed for this individual source. */
static NO_STACK_PROTECTOR int x86_collect_source(
    int use_rdseed, uint64_t words[HW_SAMPLE_WORDS]) {
    uint32_t eax = 0, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : : "memory");
    (void)ebx; (void)ecx; (void)edx;
    uint32_t max_leaf = eax;
    int supported = 0;
    if (use_rdseed) {
        if (max_leaf < 7U) return 0;
        eax = 7U; ecx = 0;
        __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx),
                         "=d"(edx) : : "memory");
        supported = (ebx & (1U << 18)) != 0;
    } else {
        if (max_leaf < 1U) return 0;
        eax = 1U; ecx = 0;
        __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx),
                         "=d"(edx) : : "memory");
        supported = (ecx & (1U << 30)) != 0;
    }
    if (!supported) return 0;
    for (unsigned int i = 0; i < HW_SAMPLE_WORDS; ++i) {
        int ready = 0;
        for (unsigned int retry = 0; retry < HW_RETRIES; ++retry) {
            ready = use_rdseed ? x86_rdseed64(&words[i]) :
                                 x86_rdrand64(&words[i]);
            if (ready) break;
            __asm__ volatile("pause");
        }
        if (!ready) {
            secure_zero(words, sizeof(uint64_t) * HW_SAMPLE_WORDS);
            return 0;
        }
    }
    if (!words_are_plausible(words, HW_SAMPLE_WORDS)) {
        secure_zero(words, sizeof(uint64_t) * HW_SAMPLE_WORDS);
        return 0;
    }
    return 1;
}
#elif defined(__aarch64__)
static NO_STACK_PROTECTOR int arm_has_rng(void) {
    uint64_t isar0;
    __asm__ volatile("mrs %0, ID_AA64ISAR0_EL1" : "=r"(isar0));
    /* ID_AA64ISAR0_EL1.RNDR[63:60] is zero when neither RNDR nor RNDRRS is
     * implemented. Both instructions are covered by this one feature field. */
    return ((isar0 >> 60) & 0xfU) != 0;
}

/* Reads of RNDR/RNDRRS set Z when no value is available. Both instructions
 * return a hardware DRBG output; RNDRRS reseeds that DRBG for each use, so it
 * is the preferred seed source on this architecture. The "cc" clobber is
 * required because the read changes PSTATE.NZCV. */
static NO_STACK_PROTECTOR int arm_rndr64(uint64_t *value) {
    uint64_t candidate, nzcv;
    __asm__ volatile("mrs %0, S3_3_C2_C4_0\n\t"
                     "mrs %1, NZCV"
                     : "=r"(candidate), "=r"(nzcv) : : "memory", "cc");
    if (nzcv & (1ULL << 30)) return 0;
    *value = candidate;
    return 1;
}

static NO_STACK_PROTECTOR int arm_rndrrs64(uint64_t *value) {
    uint64_t candidate, nzcv;
    __asm__ volatile("mrs %0, S3_3_C2_C4_1\n\t"
                     "mrs %1, NZCV"
                     : "=r"(candidate), "=r"(nzcv) : : "memory", "cc");
    if (nzcv & (1ULL << 30)) return 0;
    *value = candidate;
    return 1;
}

static NO_STACK_PROTECTOR int arm_collect_source(
    int use_rndrrs, uint64_t words[HW_SAMPLE_WORDS]) {
    if (!arm_has_rng()) return 0;
    for (unsigned int i = 0; i < HW_SAMPLE_WORDS; ++i) {
        int ready = 0;
        for (unsigned int retry = 0; retry < HW_RETRIES; ++retry) {
            ready = use_rndrrs ? arm_rndrrs64(&words[i]) :
                                 arm_rndr64(&words[i]);
            if (ready) break;
            __asm__ volatile("yield");
        }
        if (!ready) {
            secure_zero(words, sizeof(uint64_t) * HW_SAMPLE_WORDS);
            return 0;
        }
    }
    if (!words_are_plausible(words, HW_SAMPLE_WORDS)) {
        secure_zero(words, sizeof(uint64_t) * HW_SAMPLE_WORDS);
        return 0;
    }
    return 1;
}
#endif

static NO_STACK_PROTECTOR void collect_hardware(hardware_samples_t *samples) {
    secure_zero(samples, sizeof(*samples));
#if defined(__x86_64__)
    samples->have_rdseed = x86_collect_source(1, samples->rdseed);
    samples->have_rdrand = x86_collect_source(0, samples->rdrand);
#elif defined(__aarch64__)
    samples->have_rndrrs = arm_collect_source(1, samples->rndrrs);
    samples->have_rndr = arm_collect_source(0, samples->rndr);
#endif
}

/* Structural check only; this is not a statistical entropy test. */
static NO_STACK_PROTECTOR int boot_entropy_plausible(const uint64_t *words,
                                                      size_t count) {
    if (!words || !count) return 0;
    return words_are_plausible(words, count);
}

static NO_STACK_PROTECTOR void sha256_add_words(sha256_ctx_t *ctx,
                                                 const char *label,
                                                 size_t label_length,
                                                 const uint64_t *words,
                                                 size_t count) {
    uint8_t encoded_count[8];
    store_le64(encoded_count, count);
    /* Hash the exact label length. A fixed eight-byte label would silently
     * collide "ARM RNDR" and "ARM RNDRRS" in the mixing transcript. */
    sha256_update(ctx, label, label_length);
    sha256_update(ctx, encoded_count, sizeof(encoded_count));
    for (size_t i = 0; i < count; ++i) {
        uint8_t encoded[8];
        store_le64(encoded, words[i]);
        sha256_update(ctx, encoded, sizeof(encoded));
        secure_zero(encoded, sizeof(encoded));
    }
    secure_zero(encoded_count, sizeof(encoded_count));
}

static NO_STACK_PROTECTOR int add_hardware_samples(sha256_ctx_t *ctx,
                                                    const hardware_samples_t *s) {
    int have = 0;
    if (s->have_rdseed) {
        sha256_add_words(ctx, "RDSEEDv1", sizeof("RDSEEDv1") - 1U,
                         s->rdseed, HW_SAMPLE_WORDS);
        have = 1;
    }
    if (s->have_rndrrs) {
        sha256_add_words(ctx, "ARM RNDRRS", sizeof("ARM RNDRRS") - 1U,
                         s->rndrrs, HW_SAMPLE_WORDS);
        have = 1;
    }
    if (s->have_rdrand) {
        sha256_add_words(ctx, "RDRANDv1", sizeof("RDRANDv1") - 1U,
                         s->rdrand, HW_SAMPLE_WORDS);
        have = 1;
    }
    if (s->have_rndr) {
        sha256_add_words(ctx, "ARM RNDR", sizeof("ARM RNDR") - 1U,
                         s->rndr, HW_SAMPLE_WORDS);
        have = 1;
    }
    return have;
}

NO_STACK_PROTECTOR int kernel_rng_init(const uint64_t *boot_entropy,
                                      size_t boot_entropy_count) {
    if ((boot_entropy_count && !boot_entropy) ||
        boot_entropy_count > BOOT_ENTROPY_MAX_WORDS || rng_ready)
        return -1;

    static const uint8_t domain[] = "OS kernel RNG seed v1";
    sha256_ctx_t hash;
    hardware_samples_t samples;
    uint8_t encoded_count[8];
    /* These flags record which sources contributed to the SHA-256 transcript.
     * They are not an entropy measurement: RDRAND, RNDR and RNDRRS are
     * hardware DRBG outputs, and even Limine values are only trusted boot
     * input. */
    int have_boot_entropy = 0;
    int have_hardware_seed = 0;
    sha256_init(&hash);
    sha256_update(&hash, domain, sizeof(domain));
    if (boot_entropy_plausible(boot_entropy, boot_entropy_count)) {
        store_le64(encoded_count, boot_entropy_count);
        sha256_update(&hash, "LIMINEv1", sizeof("LIMINEv1") - 1U);
        sha256_update(&hash, encoded_count, sizeof(encoded_count));
        for (size_t i = 0; i < boot_entropy_count; ++i) {
            uint8_t encoded[8];
            store_le64(encoded, boot_entropy[i]);
            sha256_update(&hash, encoded, sizeof(encoded));
            secure_zero(encoded, sizeof(encoded));
        }
        have_boot_entropy = 1;
    }
    collect_hardware(&samples);
    have_hardware_seed = add_hardware_samples(&hash, &samples);
    secure_zero(&samples, sizeof(samples));
    secure_zero(encoded_count, sizeof(encoded_count));
    /* A hardware seed source satisfies the input floor by itself. Without one,
     * a short bootloader value must not be accepted as the sole seed for a
     * 256-bit DRBG: a single 64-bit word leaves at most 64 bits of input
     * uncertainty. This is a size floor, not proof of entropy quality. */
    if (!have_hardware_seed &&
        (!have_boot_entropy ||
         nonzero_word_count(boot_entropy, boot_entropy_count) <
             BOOT_ENTROPY_MIN_WORDS)) {
        secure_zero(&hash, sizeof(hash));
        secure_zero(rng_key, sizeof(rng_key));
        rng_ready = 0;
        return -1;
    }

    sha256_final(&hash, rng_key);
    rng_counter = 0;
    rng_bytes_since_reseed = 0;
    rng_ready = 1;
    return 0;
}

static NO_STACK_PROTECTOR uint32_t rotate_left32(uint32_t value,
                                                  unsigned int amount) {
    return (value << amount) | (value >> (32U - amount));
}

#define CHACHA_QR(a, b, c, d) do { \
    (a) += (b); (d) ^= (a); (d) = rotate_left32((d), 16); \
    (c) += (d); (b) ^= (c); (b) = rotate_left32((b), 12); \
    (a) += (b); (d) ^= (a); (d) = rotate_left32((d), 8);  \
    (c) += (d); (b) ^= (c); (b) = rotate_left32((b), 7);  \
} while (0)

static NO_STACK_PROTECTOR void chacha20_block(uint64_t counter,
                                               const uint8_t key[32],
                                               uint8_t output[64]) {
    static const uint32_t constants[4] = {
        0x61707865U, 0x3320646eU, 0x79622d32U, 0x6b206574U
    };
    uint32_t initial[16], state[16];
    for (unsigned int i = 0; i < 4; ++i) initial[i] = constants[i];
    for (unsigned int i = 0; i < 8; ++i) {
        unsigned int j = i * 4U;
        initial[4 + i] = (uint32_t)key[j] |
                         ((uint32_t)key[j + 1] << 8) |
                         ((uint32_t)key[j + 2] << 16) |
                         ((uint32_t)key[j + 3] << 24);
    }
    initial[12] = (uint32_t)counter;
    initial[13] = (uint32_t)(counter >> 32);
    initial[14] = 0;
    initial[15] = 0;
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
    for (unsigned int i = 0; i < 16; ++i) {
        uint32_t word = state[i] + initial[i];
        output[i * 4] = (uint8_t)word;
        output[i * 4 + 1] = (uint8_t)(word >> 8);
        output[i * 4 + 2] = (uint8_t)(word >> 16);
        output[i * 4 + 3] = (uint8_t)(word >> 24);
    }
    secure_zero(initial, sizeof(initial));
    secure_zero(state, sizeof(state));
}

#undef CHACHA_QR

static NO_STACK_PROTECTOR void reseed_locked(void) {
    static const uint8_t domain[] = "OS kernel RNG reseed v1";
    hardware_samples_t samples;
    sha256_ctx_t hash;
    collect_hardware(&samples);
    if (samples.have_rdseed || samples.have_rdrand ||
        samples.have_rndrrs || samples.have_rndr) {
        sha256_init(&hash);
        sha256_update(&hash, domain, sizeof(domain));
        sha256_update(&hash, rng_key, sizeof(rng_key));
        (void)add_hardware_samples(&hash, &samples);
        sha256_final(&hash, rng_key);
        rng_counter = 0;
    }
    /* If no sample was available, retain the current 256-bit DRBG state and
     * retry after another RNG_RESEED_BYTES. Do not disable the DRBG merely
     * because an optional hardware reseed is temporarily unavailable. */
    rng_bytes_since_reseed = 0;
    secure_zero(&samples, sizeof(samples));
}

/* Cryptographic DRBG output, not raw hardware entropy. The spinlock
 * serializes key replacement and counter use across CPUs. */
int kernel_rng_bytes(void *output, size_t length) {
    if (!output && length) return -1;
    if (!length) return 0;
    if (length > RNG_MAX_REQUEST) return -1;

    uint64_t flags = spin_lock_irqsave(&rng_lock);
    if (!rng_ready) {
        spin_unlock_irqrestore(&rng_lock, flags);
        return -1;
    }
    uint8_t *bytes = (uint8_t *)output;
    size_t remaining = length;
    while (remaining) {
        if (rng_counter == UINT64_MAX) {
            rng_ready = 0;
            secure_zero(rng_key, sizeof(rng_key));
            spin_unlock_irqrestore(&rng_lock, flags);
            return -1;
        }
        uint8_t block[64];
        chacha20_block(rng_counter++, rng_key, block);
        size_t amount = remaining < 32U ? remaining : 32U;
        for (size_t i = 0; i < amount; ++i) bytes[i] = block[i];
        /* The second half is never returned and replaces the DRBG key. */
        for (unsigned int i = 0; i < sizeof(rng_key); ++i)
            rng_key[i] = block[32U + i];
        secure_zero(block, sizeof(block));
        bytes += amount;
        remaining -= amount;
    }
    if (rng_bytes_since_reseed >= RNG_RESEED_BYTES ||
        length >= RNG_RESEED_BYTES - rng_bytes_since_reseed)
        reseed_locked();
    else
        rng_bytes_since_reseed += length;
    spin_unlock_irqrestore(&rng_lock, flags);
    return 0;
}
