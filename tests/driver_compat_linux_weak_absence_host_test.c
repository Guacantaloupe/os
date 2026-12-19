#include "driver_compat_linux_weak_absence.h"
#include "driver_compat_sha256.h"

#include <stdio.h>
#include <string.h>

static int from_hex(const char *hex, uint8_t output[32]) {
    for (uint32_t i = 0; i < 32U; ++i) {
        unsigned int value;
        if (sscanf(hex + i * 2U, "%2x", &value) != 1) return -1;
        output[i] = (uint8_t)value;
    }
    return 0;
}

int main(void) {
    static const uint8_t module[] = "tiny module bytes";
    static const char expected_hex[] =
        "3972ca8264996fc1ef98e780cef702f7"
        "886ff060a5252c6c40481051d73403d4";
    uint8_t module_hash[32], symvers_hash[32];
    if (from_hex(expected_hex, module_hash) != 0 ||
        driver_compat_sha256_digest(module, sizeof(module) - 1U,
                                    symvers_hash) != 0 ||
        driver_compat_linux_weak_absence_verify(
            module, sizeof(module) - 1U, module_hash, symvers_hash, 0, 0) == 0) {
        fprintf(stderr, "SHA-256 or empty-proof rejection failed\n");
        return 1;
    }
    static const driver_compat_linux_weak_absent_symbol_t absent[] = {
        {"optional_a", sizeof("optional_a") - 1U},
        {"optional_b", sizeof("optional_b") - 1U},
    };
    if (driver_compat_linux_weak_absence_verify(
            module, sizeof(module) - 1U, module_hash, symvers_hash,
            absent, 2U) != 0 ||
        !driver_compat_linux_weak_absence_contains(
            absent, 2U, "optional_b", sizeof("optional_b") - 1U) ||
        driver_compat_linux_weak_absence_contains(
            absent, 2U, "known_export", sizeof("known_export") - 1U)) {
        fprintf(stderr, "valid absence proof lookup failed\n");
        return 1;
    }
    uint8_t wrong_hash[32];
    memcpy(wrong_hash, module_hash, sizeof(wrong_hash));
    wrong_hash[0] ^= 1U;
    if (driver_compat_linux_weak_absence_verify(
            module, sizeof(module) - 1U, wrong_hash, symvers_hash,
            absent, 2U) == 0) {
        fprintf(stderr, "module digest mismatch was accepted\n");
        return 1;
    }
    static const driver_compat_linux_weak_absent_symbol_t unsorted[] = {
        {"optional_b", sizeof("optional_b") - 1U},
        {"optional_a", sizeof("optional_a") - 1U},
    };
    if (driver_compat_linux_weak_absence_verify(
            module, sizeof(module) - 1U, module_hash, symvers_hash,
            unsorted, 2U) == 0) {
        fprintf(stderr, "unsorted absence table was accepted\n");
        return 1;
    }
    memset(symvers_hash, 0, sizeof(symvers_hash));
    if (driver_compat_linux_weak_absence_verify(
            module, sizeof(module) - 1U, module_hash, symvers_hash,
            absent, 2U) == 0) {
        fprintf(stderr, "missing Module.symvers identity was accepted\n");
        return 1;
    }
    puts("Linux weak-absence proof validation passed");
    return 0;
}
