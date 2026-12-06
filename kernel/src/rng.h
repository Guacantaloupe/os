#ifndef KERNEL_RNG_H
#define KERNEL_RNG_H

#include <stddef.h>
#include <stdint.h>

/* Initialize once, before SMP and before the stack canary is installed.
 * Returns zero only if a hardware seed source was mixed, or if at least four
 * distinct nonzero boot entropy words passed the structural check. This is not
 * an entropy measurement: RDRAND, RNDR and RNDRRS are hardware DRBG outputs,
 * and bootloader values are trusted boot input. Only RDSEED is treated as an
 * x86 entropy source. */
int kernel_rng_init(const uint64_t *boot_entropy, size_t boot_entropy_count);

/* Cryptographic pseudorandom bytes from the kernel DRBG, not raw entropy.
 * Fails closed when the DRBG is unready or its counter would wrap. */
int kernel_rng_bytes(void *output, size_t length);

/* SHA-256 for persistent kernel-generated validation receipts. */
int kernel_sha256_digest(const void *input, size_t length,
                         uint8_t output[32]);

#endif
