#include "driver_compat_linux_weak_absence.h"

#include "driver_compat_sha256.h"

static int digest_nonzero(const uint8_t digest[32]) {
    uint8_t value = 0U;
    if (!digest) return 0;
    for (uint32_t i = 0; i < 32U; ++i) value |= digest[i];
    return value != 0U;
}

static int digest_equal(const uint8_t left[32], const uint8_t right[32]) {
    uint8_t difference = 0U;
    for (uint32_t i = 0U; i < 32U; ++i)
        difference |= (uint8_t)(left[i] ^ right[i]);
    return difference == 0U;
}

static int name_compare(const char *left, uint32_t left_length,
                        const char *right, uint32_t right_length) {
    uint32_t common = left_length < right_length ? left_length : right_length;
    for (uint32_t i = 0; i < common; ++i) {
        uint8_t a = (uint8_t)left[i], b = (uint8_t)right[i];
        if (a != b) return a < b ? -1 : 1;
    }
    return left_length == right_length ? 0 :
           (left_length < right_length ? -1 : 1);
}

int driver_compat_linux_weak_absence_verify(
    const uint8_t *module, uint64_t module_size,
    const uint8_t module_sha256[32], const uint8_t module_symvers_sha256[32],
    const driver_compat_linux_weak_absent_symbol_t *symbols,
    uint32_t symbol_count) {
    uint8_t actual[32];
    if (!module || !module_size || module_size > SIZE_MAX ||
        !digest_nonzero(module_sha256) ||
        !digest_nonzero(module_symvers_sha256) || !symbols ||
        !symbol_count ||
        driver_compat_sha256_digest(module, (size_t)module_size, actual) != 0 ||
        !digest_equal(actual, module_sha256))
        return -1;
    for (uint32_t i = 0; i < symbol_count; ++i) {
        const driver_compat_linux_weak_absent_symbol_t *entry = &symbols[i];
        if (!entry->name || !entry->name_length ||
            entry->name_length >= DRIVER_COMPAT_LINUX_SHIM_NAME_MAX ||
            entry->name[entry->name_length] != '\0')
            return -1;
        for (uint32_t j = 0; j < entry->name_length; ++j)
            if (entry->name[j] == '\0') return -1;
        if (i && name_compare(symbols[i - 1U].name,
                              symbols[i - 1U].name_length,
                              entry->name, entry->name_length) >= 0)
            return -1;
    }
    for (uint32_t i = 0U; i < sizeof(actual); ++i) actual[i] = 0U;
    return 0;
}

int driver_compat_linux_weak_absence_contains(
    const driver_compat_linux_weak_absent_symbol_t *symbols,
    uint32_t symbol_count, const char *name, uint32_t name_length) {
    if (!symbols || !symbol_count || !name || !name_length) return 0;
    uint32_t low = 0U, high = symbol_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2U;
        int comparison = name_compare(name, name_length,
                                      symbols[middle].name,
                                      symbols[middle].name_length);
        if (comparison == 0) return 1;
        if (comparison < 0) high = middle;
        else low = middle + 1U;
    }
    return 0;
}
