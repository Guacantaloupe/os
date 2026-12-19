/*
 * Native Intel i915 GuC firmware capability and CSS validation preflight.
 *
 * Raptor Lake-P (8086:A7A8) uses the upstream ADLP GuC firmware family.
 * This one-shot Ring 3 service receives only a read-only firmware capability,
 * validates the CSS image bounds and GuC ABI version, then releases the source
 * mapping. It does not map GPU MMIO, upload/execute firmware, enable Bus
 * Master, reset the GT, or submit GPU work. Those operations remain blocked by
 * the Intel display-ownership and engine-submission gates.
 */

#include "../include/abi/syscall.h"
#include "intel_guc_firmware_profile.h"

#define INTEL_GUC_FIRMWARE_CAP 0U
#define INTEL_GUC_SOURCE_VA 0x50000000ULL
#define INTEL_GUC_PAGE_SIZE 4096U
#define INTEL_GUC_MAX_FIRMWARE_BYTES (8U * 1024U * 1024U)
#define INTEL_GUC_CSS_HEADER_DWORDS 32U
#define INTEL_GUC_RSA_SCRATCH_DWORDS 64U
#define INTEL_GUC_EXPECTED_MAJOR 70U
#define INTEL_GUC_VERSION_OFFSET 64U
#define INTEL_GUC_SUBMISSION_VERSION_OFFSET 68U

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

#if INTEL_GUC_PROFILE_SIZE_BYTES == 0U
_Static_assert(INTEL_GUC_PROFILE_DMA_PAGES == 0U,
               "compile-only GuC profile must have no firmware pages");
#else
_Static_assert(INTEL_GUC_PROFILE_SIZE_BYTES >= 128U &&
                   INTEL_GUC_PROFILE_SIZE_BYTES <=
                       INTEL_GUC_MAX_FIRMWARE_BYTES,
               "GuC profile size is outside the supported bounds");
_Static_assert(INTEL_GUC_PROFILE_DMA_PAGES ==
                   (INTEL_GUC_PROFILE_SIZE_BYTES +
                    INTEL_GUC_PAGE_SIZE - 1U) / INTEL_GUC_PAGE_SIZE,
               "GuC profile page count does not match its exact size");
#endif

static const u8 expected_sha256[32] =
    INTEL_GUC_PROFILE_SHA256_BYTES;

typedef struct {
    u32 header_size_dwords;
    u32 image_size_dwords;
    u32 key_size_dwords;
    u32 modulus_size_dwords;
    u32 exponent_size_dwords;
    u32 firmware_version;
    u32 submission_version;
    u32 private_data_size;
    u64 ucode_offset;
    u64 ucode_size;
} guc_css_info_t;

static void log_value(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)label, value);
}

static int bytes_equal(const u8 *left, const u8 *right, u64 size) {
    if (!left || !right) return 0;
    u8 difference = 0U;
    for (u64 index = 0U; index < size; ++index)
        difference |= (u8)(left[index] ^ right[index]);
    return difference == 0U;
}

static u32 read_le32(const u8 *bytes) {
    return (u32)bytes[0] | ((u32)bytes[1] << 8) |
           ((u32)bytes[2] << 16) | ((u32)bytes[3] << 24);
}

static int firmware_capability_matches(void) {
    kernel_firmware_blob_info_t info = {0};
    if (syscall3(SYS_FIRMWARE_BLOB_INFO, INTEL_GUC_FIRMWARE_CAP,
                 (u64)(uintptr_t)&info, sizeof(info)) != sizeof(info) ||
        info.size < sizeof(info) || info.version != 1U ||
        info.reserved != 0U || info.reserved1 != 0U ||
        info.firmware_id != INTEL_GUC_PROFILE_FIRMWARE_ID ||
        info.byte_size != INTEL_GUC_PROFILE_SIZE_BYTES ||
        !bytes_equal(info.sha256, expected_sha256, sizeof(info.sha256)))
        return 0;
    return 1;
}

/* Parse the source-derived 128-byte i915 uc_css_header without unaligned
 * structure loads. Validate all dword arithmetic before deriving byte spans.
 */
static int validate_css(const u8 *firmware, u64 firmware_bytes,
                        guc_css_info_t *info) {
    if (!firmware || !info || firmware_bytes < 128U ||
        firmware_bytes > INTEL_GUC_MAX_FIRMWARE_BYTES)
        return -1;

    u32 header_dwords = read_le32(firmware + 4U);
    u32 image_dwords = read_le32(firmware + 24U);
    u32 key_dwords = read_le32(firmware + 28U);
    u32 modulus_dwords = read_le32(firmware + 32U);
    u32 exponent_dwords = read_le32(firmware + 36U);
    u64 non_header_dwords = (u64)key_dwords + modulus_dwords +
                            exponent_dwords;

    /* Upstream requires header_size minus the RSA components to be exactly
     * sizeof(uc_css_header) / 4. The checked arithmetic below rejects the
     * unsigned underflow possible in a direct C translation of that check.
     */
    if (non_header_dwords > header_dwords ||
        header_dwords - non_header_dwords != INTEL_GUC_CSS_HEADER_DWORDS ||
        image_dwords < header_dwords)
        return -1;

    u64 ucode_offset = (u64)INTEL_GUC_CSS_HEADER_DWORDS * 4U;
    u64 ucode_bytes = (u64)(image_dwords - header_dwords) * 4U;
    u64 rsa_bytes = (u64)key_dwords * 4U;
    if (key_dwords != INTEL_GUC_RSA_SCRATCH_DWORDS || !ucode_bytes ||
        ucode_offset > firmware_bytes ||
        ucode_bytes > firmware_bytes - ucode_offset ||
        rsa_bytes > firmware_bytes - ucode_offset - ucode_bytes)
        return -1;

    u32 version = read_le32(firmware + INTEL_GUC_VERSION_OFFSET);
    u32 major = (version >> 16) & 0xFFU;
    if (major != INTEL_GUC_EXPECTED_MAJOR)
        return -1;

    u32 submission_version =
        read_le32(firmware + INTEL_GUC_SUBMISSION_VERSION_OFFSET);

    info->header_size_dwords = header_dwords;
    info->image_size_dwords = image_dwords;
    info->key_size_dwords = key_dwords;
    info->modulus_size_dwords = modulus_dwords;
    info->exponent_size_dwords = exponent_dwords;
    info->firmware_version = version;
    info->submission_version = submission_version;
    info->private_data_size = read_le32(firmware + 120U);
    info->ucode_offset = ucode_offset;
    info->ucode_size = ucode_bytes;
    return 0;
}

static int run_preflight(void) {
    if (!INTEL_GUC_PROFILE_SIZE_BYTES) {
        log_value("intel-guc-preflight: compile-only profile refuses runtime", 1U);
        return -1;
    }
    if (!firmware_capability_matches()) {
        log_value("intel-guc-preflight: firmware capability ID/size/hash mismatch", 1U);
        return -1;
    }

    u64 expected_pages = INTEL_GUC_PROFILE_DMA_PAGES;
    u64 actual_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                INTEL_GUC_FIRMWARE_CAP);
    if (!expected_pages || actual_pages != expected_pages) {
        log_value("intel-guc-preflight: firmware source page count mismatch",
                  actual_pages);
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, INTEL_GUC_FIRMWARE_CAP,
                 INTEL_GUC_SOURCE_VA, 0U) != 0) {
        log_value("intel-guc-preflight: read-only source map failed", 1U);
        return -1;
    }

    const u8 *firmware = (const u8 *)(uintptr_t)INTEL_GUC_SOURCE_VA;
    guc_css_info_t css = {0};
    int valid = validate_css(firmware, INTEL_GUC_PROFILE_SIZE_BYTES, &css);
    int unmap_status = syscall2(SYS_MEMOBJ_UNMAP, INTEL_GUC_FIRMWARE_CAP,
                                INTEL_GUC_SOURCE_VA);
    if (valid != 0) {
        log_value("intel-guc-preflight: CSS header, bounds, or major version invalid", 1U);
        return -1;
    }
    if (unmap_status != 0) {
        log_value("intel-guc-preflight: firmware source unmap failed", 1U);
        return -1;
    }

    log_value("intel-guc-preflight: validated GuC firmware version",
              css.firmware_version);
    log_value("intel-guc-preflight: validated submission ABI version",
              css.submission_version);
    log_value("intel-guc-preflight: validated uKernel byte length",
              css.ucode_size);
    log_value("intel-guc-preflight: GuC not uploaded; GT remains uninitialized",
              1U);
    return 0;
}

void _start(void) {
    int status = run_preflight();
    (void)syscall1(SYS_THREAD_EXIT, status == 0 ? 0U : 1U);
    for (;;) { }
}
