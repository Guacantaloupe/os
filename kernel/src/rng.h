#ifndef KERNEL_RNG_H
#define KERNEL_RNG_H

#include <stddef.h>
#include <stdint.h>

/* Initialize once, before SMP and before the stack canary is installed.
 * Returns zero only if at least one entropy source supplied seed material. */
int kernel_rng_init(const uint64_t *boot_entropy, size_t boot_entropy_count);

/* Cryptographic random bytes from the kernel DRBG; fails closed when unready. */
int kernel_rng_bytes(void *output, size_t length);

/* SHA-256 for persistent kernel-generated validation receipts. */
int kernel_sha256_digest(const void *input, size_t length,
                         uint8_t output[32]);

#endif
