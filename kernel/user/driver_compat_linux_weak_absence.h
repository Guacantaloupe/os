#ifndef OS_USER_DRIVER_COMPAT_LINUX_WEAK_ABSENCE_H
#define OS_USER_DRIVER_COMPAT_LINUX_WEAK_ABSENCE_H

#include "driver_compat_linux_shims.h"

int driver_compat_linux_weak_absence_verify(
    const uint8_t *module, uint64_t module_size,
    const uint8_t module_sha256[32], const uint8_t module_symvers_sha256[32],
    const driver_compat_linux_weak_absent_symbol_t *symbols,
    uint32_t symbol_count);
int driver_compat_linux_weak_absence_contains(
    const driver_compat_linux_weak_absent_symbol_t *symbols,
    uint32_t symbol_count, const char *name, uint32_t name_length);

#endif
