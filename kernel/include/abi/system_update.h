#ifndef OS_ABI_SYSTEM_UPDATE_H
#define OS_ABI_SYSTEM_UPDATE_H

/*
 * Local system-update package format and slot layout.
 *
 * A package is a fixed header followed by one opaque payload.  The first
 * version has a local trust policy only: the user or an administrator places
 * the package at the fixed path, and the OS verifies its SHA-256.  There is no
 * publisher signature and no network source; signing_key_id must be zero and
 * trust_class must be LOCAL.  A real signature scheme can replace that policy
 * without changing the slot state machine.
 *
 * Slots live in OS_SYSTEM_UPDATE_ROOT: staged/ (validated, not yet active),
 * active/ (current system payload) and previous/ (rollback target).  Applying
 * a staged slot swaps active and staged atomically; confirming after a
 * successful boot deletes previous.  The boot-health record in
 * abi/system_boot.h decides whether an applied slot is verified or rolled
 * back.  Swapping the actual kernel image is not part of this first version.
 */

#include <stdint.h>

#define OS_SYSTEM_UPDATE_PACKAGE_MAGIC 0x5055534FU /* "OSUP" */
#define OS_SYSTEM_UPDATE_PACKAGE_VERSION 1U
#define OS_SYSTEM_UPDATE_TRUST_LOCAL 1U
#define OS_SYSTEM_UPDATE_MAX_PAYLOAD (16U * 1024U * 1024U)
#define OS_SYSTEM_UPDATE_RELEASE_MAX 64U
#define OS_SYSTEM_UPDATE_SOURCE_MAX 64U
#define OS_SYSTEM_UPDATE_PACKAGE_PATH "/data/system/update.osbin"
#define OS_SYSTEM_UPDATE_ROOT "/data/system/updates"
#define OS_SYSTEM_UPDATE_MANIFEST "manifest.bin"
#define OS_SYSTEM_UPDATE_PAYLOAD "payload.bin"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t header_size;
    uint32_t trust_class;
    uint64_t total_size;
    uint32_t build_number;
    uint32_t flags;
    char release[OS_SYSTEM_UPDATE_RELEASE_MAX];
    char source[OS_SYSTEM_UPDATE_SOURCE_MAX];
    uint8_t payload_sha256[32];
    uint8_t signing_key_id[16];
} os_system_update_package_v1_t;

_Static_assert(sizeof(os_system_update_package_v1_t) == 208,
               "system update package header layout changed");

static inline int os_system_update_release_valid(const char *text,
                                                  unsigned capacity) {
    unsigned length = 0;
    while (length < capacity && text[length]) ++length;
    if (!length || length >= capacity) return 0;
    for (unsigned i = length; i < capacity; ++i)
        if (text[i]) return 0;
    for (unsigned i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (ch < 0x20 || ch > 0x7e) return 0;
    }
    return 1;
}

static inline int os_system_update_header_valid(
    const os_system_update_package_v1_t *header, uint64_t file_size) {
    if (!header || header->magic != OS_SYSTEM_UPDATE_PACKAGE_MAGIC ||
        header->version != OS_SYSTEM_UPDATE_PACKAGE_VERSION ||
        header->header_size != sizeof(*header) ||
        header->trust_class != OS_SYSTEM_UPDATE_TRUST_LOCAL ||
        header->flags != 0 || !header->build_number ||
        file_size < sizeof(*header) ||
        header->total_size != file_size ||
        header->total_size - sizeof(*header) == 0 ||
        header->total_size - sizeof(*header) > OS_SYSTEM_UPDATE_MAX_PAYLOAD ||
        !os_system_update_release_valid(header->release,
                                        sizeof(header->release)) ||
        !os_system_update_release_valid(header->source,
                                        sizeof(header->source)))
        return 0;
    for (unsigned i = 0; i < sizeof(header->signing_key_id); ++i)
        if (header->signing_key_id[i]) return 0; /* no local signature */
    return 1;
}

#endif
