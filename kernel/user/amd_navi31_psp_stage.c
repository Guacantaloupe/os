/*
 * Opt-in, CPU-only Navi 31 PSP SOS staging service.
 *
 * The service binds the exact PCI profile 1002:744C to the kernel-installed
 * psp_13_0_0_sos.bin capability, verifies the profile metadata and container,
 * copies the complete blob into its broker quota, drops all CPU write
 * authority, verifies the read-only copy byte-for-byte, and offers only a
 * CAP_READ derivative through a manifest-private endpoint.
 *
 * It does not create a DMA mapping, enable PCI Bus Master, map GPU MMIO, write
 * a device register, send a PSP mailbox command, upload firmware, or start the
 * PSP. The broker-backed object is CPU-side staging only.
 */

#include "../include/abi/syscall.h"
#include "driver_pci.h"
#include "amd_navi31_psp_stage_profile.h"

#define AMD_NAVI31_PCI_CAP 0U
#define AMD_NAVI31_BROKER_CAP 1U
#define AMD_NAVI31_FIRMWARE_CAP 2U
#define AMD_NAVI31_ENDPOINT_CAP 3U

#define AMD_NAVI31_SOURCE_VA 0x50000000ULL
#define AMD_NAVI31_STAGE_WRITE_VA 0x51000000ULL
#define AMD_NAVI31_STAGE_READ_VA 0x52000000ULL
#define AMD_NAVI31_PAGE_SIZE 4096U
#define AMD_NAVI31_MAX_FIRMWARE_BYTES AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES

#define AMD_NAVI31_STAGE_REQUEST_LABEL 0x4F53414D44505330ULL
#define AMD_NAVI31_STAGE_REPLY_LABEL   0x4F53414D44505331ULL
#define AMD_NAVI31_STAGE_PROTOCOL_VERSION 1U

typedef unsigned char amd_u8;
typedef unsigned short amd_u16;
typedef unsigned int amd_u32;
typedef unsigned long long amd_u64;

#include "amd_navi31_psp_layout.h"

#if AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES == 0U
_Static_assert(AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT == 0U,
               "compile-only profile must not claim firmware pages");
#else
_Static_assert(AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES >=
                   AMD_NAVI31_PSP_V2_HEADER_BYTES &&
                   AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES <=
                       AMD_NAVI31_MAX_FIRMWARE_BYTES,
               "Navi 31 PSP stage profile has an unsupported size");
_Static_assert(AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT ==
                   (AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES +
                    AMD_NAVI31_PAGE_SIZE - 1U) / AMD_NAVI31_PAGE_SIZE,
               "Navi 31 PSP stage page count does not match exact size");
_Static_assert(AMD_NAVI31_STAGE_PROFILE_FIRMWARE_ID >= 0x4A000000U &&
                   AMD_NAVI31_STAGE_PROFILE_FIRMWARE_ID <= 0x4AFFFFFFU,
               "Navi 31 PSP firmware ID is outside the AMD profile range");
#endif

static const amd_u8 expected_sha256[32] =
    AMD_NAVI31_STAGE_PROFILE_SHA256_BYTES;

static amd_u64 staged_capability = UINT64_MAX;
static int source_mapped;
static int stage_write_mapped;
static int stage_read_mapped;

static void log_value(const char *label, amd_u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (amd_u64)(uintptr_t)label, value);
}

static int bytes_equal(const amd_u8 *left, const amd_u8 *right,
                       amd_u64 size) {
    if (!left || !right) return 0;
    amd_u8 difference = 0U;
    for (amd_u64 index = 0U; index < size; ++index)
        difference |= (amd_u8)(left[index] ^ right[index]);
    return difference == 0U;
}

static void copy_bytes(amd_u8 *destination, const amd_u8 *source,
                       amd_u64 size) {
    for (amd_u64 index = 0U; index < size; ++index)
        destination[index] = source[index];
}

static void zero_bytes(amd_u8 *destination, amd_u64 size) {
    for (amd_u64 index = 0U; index < size; ++index)
        destination[index] = 0U;
}

static int profile_capabilities_match(void) {
    kernel_device_info_t device = {0};
    kernel_firmware_blob_info_t firmware = {0};

    if (driver_pci_get_info(AMD_NAVI31_PCI_CAP, &device) != 0 ||
        device.size < KERNEL_DEVICE_INFO_LEGACY_SIZE ||
        device.vendor_id != 0x1002U || device.device_id != 0x744CU ||
        (device.class_code & 0xFF0000U) != 0x030000U) {
        log_value("amd-navi31-psp-stage: exact 1002:744C PCI capability rejected",
                  1U);
        return 0;
    }

    if (syscall3(SYS_FIRMWARE_BLOB_INFO, AMD_NAVI31_FIRMWARE_CAP,
                 (amd_u64)(uintptr_t)&firmware, sizeof(firmware)) !=
            sizeof(firmware) ||
        firmware.size != sizeof(firmware) || firmware.version != 1U ||
        firmware.reserved != 0U || firmware.reserved1 != 0U ||
        firmware.firmware_id != AMD_NAVI31_STAGE_PROFILE_FIRMWARE_ID ||
        firmware.byte_size != AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES ||
        !bytes_equal(firmware.sha256, expected_sha256,
                     sizeof(firmware.sha256))) {
        log_value("amd-navi31-psp-stage: firmware ID/size/SHA256 mismatch",
                  1U);
        return 0;
    }
    return 1;
}

/* Revoke every capability if setup fails. A successful CAP_WRITE revocation
 * is preserved during normal operation so the stage object remains readable
 * and grantable only through its private endpoint. */
static int release_partial_stage(void) {
    int failed = 0;
    if (stage_read_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                     AMD_NAVI31_STAGE_READ_VA) == 0)
            stage_read_mapped = 0;
        else
            failed = 1;
    }
    if (stage_write_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                     AMD_NAVI31_STAGE_WRITE_VA) == 0)
            stage_write_mapped = 0;
        else
            failed = 1;
    }
    if (source_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, AMD_NAVI31_FIRMWARE_CAP,
                     AMD_NAVI31_SOURCE_VA) == 0)
            source_mapped = 0;
        else if (syscall2(SYS_CAP_REVOKE, AMD_NAVI31_FIRMWARE_CAP,
                          CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
            source_mapped = 0;
        else
            failed = 1;
    }
    if (staged_capability != UINT64_MAX) {
        if (syscall2(SYS_CAP_REVOKE, staged_capability,
                     CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT) == 0) {
            staged_capability = UINT64_MAX;
            /* Root-cap revocation synchronously removes any remaining maps. */
            stage_read_mapped = 0;
            stage_write_mapped = 0;
        } else {
            failed = 1;
        }
    }
    return failed ? -1 : 0;
}

static int prepare_read_only_copy(amd_psp_sos_info_t *info) {
    if (!AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT ||
        !profile_capabilities_match())
        return -1;

    amd_u64 source_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                    AMD_NAVI31_FIRMWARE_CAP);
    if (source_pages != AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT ||
        syscall3(SYS_MEMOBJ_MAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA, 0U) != 0) {
        log_value("amd-navi31-psp-stage: source page check or RO map failed",
                  source_pages);
        return -1;
    }
    source_mapped = 1;

    const amd_u8 *source =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_SOURCE_VA;
    if (amd_psp_parse_v2_0(source, AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES,
                           info) != 0) {
        log_value("amd-navi31-psp-stage: source PSP v2 descriptors invalid", 1U);
        (void)release_partial_stage();
        return -1;
    }

    staged_capability = syscall2(SYS_MEMOBJ_CREATE, AMD_NAVI31_BROKER_CAP,
                                  AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT);
    if (staged_capability == UINT64_MAX ||
        staged_capability >= CAP_HANDLE_LIMIT) {
        staged_capability = UINT64_MAX;
        log_value("amd-navi31-psp-stage: broker MemoryObject allocation failed",
                  AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall1(SYS_MEMOBJ_GET_PAGES, staged_capability) !=
        AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT) {
        log_value("amd-navi31-psp-stage: broker object page count mismatch",
                  AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) != 0) {
        log_value("amd-navi31-psp-stage: writable staging map failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 1;

    amd_u8 *destination =
        (amd_u8 *)(uintptr_t)AMD_NAVI31_STAGE_WRITE_VA;
    amd_u64 allocation_bytes =
        AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT * AMD_NAVI31_PAGE_SIZE;
    zero_bytes(destination, allocation_bytes);
    copy_bytes(destination, source, AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES);
    if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                 AMD_NAVI31_STAGE_WRITE_VA) != 0) {
        log_value("amd-navi31-psp-stage: writable alias removal failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 0;

    /* CPU-only object: the generic DMA write-seal syscall is inapplicable;
     * root CAP_WRITE revocation is the available irreversible rights drop. */
    if (syscall2(SYS_CAP_REVOKE, staged_capability, CAP_WRITE) != 0) {
        log_value("amd-navi31-psp-stage: CAP_WRITE revocation failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) == 0) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                       AMD_NAVI31_STAGE_WRITE_VA);
        log_value("amd-navi31-psp-stage: write map still succeeded after revoke",
                  1U);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability,
                 AMD_NAVI31_STAGE_READ_VA, 0U) != 0) {
        log_value("amd-navi31-psp-stage: read-only verification map failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_read_mapped = 1;

    const amd_u8 *staged =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_STAGE_READ_VA;
    if (!bytes_equal(source, staged, AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES) ||
        amd_psp_parse_v2_0(staged, AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES,
                           info) != 0) {
        log_value("amd-navi31-psp-stage: staged PSP SOS copy mismatch", 1U);
        (void)release_partial_stage();
        return -1;
    }
    for (amd_u64 index = AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES;
         index < allocation_bytes; ++index) {
        if (staged[index] != 0U) {
            log_value("amd-navi31-psp-stage: nonzero bytes in page padding",
                      index);
            (void)release_partial_stage();
            return -1;
        }
    }

    if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                 AMD_NAVI31_STAGE_READ_VA) != 0) {
        log_value("amd-navi31-psp-stage: verification map unmap failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_read_mapped = 0;
    if (syscall2(SYS_MEMOBJ_UNMAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA) != 0) {
        log_value("amd-navi31-psp-stage: source firmware unmap failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    source_mapped = 0;

    return 0;
}

static int valid_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == AMD_NAVI31_STAGE_REQUEST_LABEL &&
        message->data[0] == AMD_NAVI31_STAGE_PROTOCOL_VERSION &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void fill_reply(ipc_msg_t *message, amd_u32 status) {
    message->label = AMD_NAVI31_STAGE_REPLY_LABEL;
    message->data[0] =
        ((amd_u64)AMD_NAVI31_STAGE_PROTOCOL_VERSION << 32) | status;
    message->data[1] = AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES;
    message->data[2] = AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT;
    /* The root retains CAP_READ|CAP_GRANT; the recipient receives CAP_READ. */
    message->cap_handle = status == 0U ? (int32_t)staged_capability : -1;
    message->cap_rights = status == 0U ? CAP_READ : 0U;
    message->cap_flags = status == 0U ? IPC_CAP_PRESENT : 0U;
    message->reserved = 0U;
}

static void serve_staged_firmware(void) {
    for (;;) {
        ipc_msg_t message = {0};
        message.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, AMD_NAVI31_ENDPOINT_CAP,
                     (amd_u64)(uintptr_t)&message) != 0) {
            (void)syscall1(SYS_YIELD, 0U);
            continue;
        }

        /* Reject and drop any unexpected incoming capability before parsing
         * the request so malformed IPC cannot leak a handle in this service. */
        if (message.cap_handle >= 0)
            (void)syscall2(SYS_CAP_REVOKE, (amd_u32)message.cap_handle,
                           CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                               CAP_INPUT);

        amd_u32 status = valid_request(&message) ? 0U : 1U;
        fill_reply(&message, status);
        if (syscall2(SYS_EP_REPLY, AMD_NAVI31_ENDPOINT_CAP,
                     (amd_u64)(uintptr_t)&message) != 0)
            log_value("amd-navi31-psp-stage: private endpoint reply failed",
                      1U);
    }
}

void _start(void) {
    if (!AMD_NAVI31_STAGE_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_STAGE_PROFILE_PAGE_COUNT) {
        log_value("amd-navi31-psp-stage: compile-only profile refuses runtime",
                  1U);
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    amd_psp_sos_info_t info = {0};
    if (prepare_read_only_copy(&info) != 0) {
        (void)release_partial_stage();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    log_value("amd-navi31-psp-stage: broker copy verified and CPU writes revoked",
              AMD_NAVI31_STAGE_PROFILE_FIRMWARE_ID);
    log_value("amd-navi31-psp-stage: recipient capability rights",
              CAP_READ);
    log_value("amd-navi31-psp-stage: SysDrv absolute offset/bytes",
              ((amd_u64)info.sysdrv.absolute_offset_bytes << 32) |
                  info.sysdrv.size_bytes);
    log_value("amd-navi31-psp-stage: SOS absolute offset/bytes",
              ((amd_u64)info.sos.absolute_offset_bytes << 32) |
                  info.sos.size_bytes);
    log_value("amd-navi31-psp-stage: PSP v2 descriptor count",
              info.descriptor_count);
    log_value("amd-navi31-psp-stage: no DMA/MMIO/BME/PSP command/start", 1U);
    serve_staged_firmware();
}
