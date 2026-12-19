#ifndef OS_USER_DRIVER_COMPAT_SHA256_H
#define OS_USER_DRIVER_COMPAT_SHA256_H

#include <stddef.h>
#include <stdint.h>

int driver_compat_sha256_digest(const void *data, size_t size,
                                uint8_t digest[32]);

#endif
