/*
 * Intel i915 GuC 70.44.1 CSS/WOPCM CPU-only preflight.
 *
 * This service validates the exact ADLP firmware image and, only when a
 * computes the source-derived WOPCM layout and optionally checks an explicit
 * read-only register snapshot. It has no PCI device
 * capability, BAR mapping, DMA mapping, GGTT access, or register-write path.
 */

#include "../include/abi/syscall.h"
#include "intel_guc_layout_profile.h"

#define I915_GUC_FIRMWARE_CAP 0U
#define I915_GUC_FIRMWARE_VA 0x50000000ULL
#define I915_GUC_PAGE_SIZE 4096ULL
#define I915_GUC_CSS_BYTES 128ULL
#define I915_GUC_CSS_DWORDS 32U
#define I915_GUC_RSA_DWORDS 64U
#define I915_GUC_EXPECTED_VENDOR 0x8086U
#define I915_GUC_EXPECTED_DEVICE 0xA7A8U
#define I915_GUC_EXPECTED_MAJOR 70U
#define I915_GUC_EXPECTED_MINOR 44U
#define I915_GUC_EXPECTED_PATCH 1U
#define I915_GUC_EXPECTED_SUBMISSION 0x00011401U
#define I915_GUC_VERSION_OFFSET 64U
#define I915_GUC_SUBMISSION_OFFSET 68U
#define I915_GUC_PRIVATE_DATA_OFFSET 120U

/* Values and field locations are copied from upstream intel_guc_reg.h and
 * intel_wopcm.c. These are format masks, not guessed register snapshots. */
#define I915_GUC_WOPCM_OFFSET_VALID (1U << 0)
#define I915_GUC_WOPCM_OFFSET_HUC_AGENT (1U << 1)
#define I915_GUC_WOPCM_OFFSET_SHIFT 14U
#define I915_GUC_WOPCM_OFFSET_MASK (0x3FFFFU << I915_GUC_WOPCM_OFFSET_SHIFT)
#define I915_GUC_WOPCM_SIZE_LOCKED (1U << 0)
#define I915_GUC_WOPCM_SIZE_SHIFT 12U
#define I915_GUC_WOPCM_SIZE_MASK (0xFFFFFU << I915_GUC_WOPCM_SIZE_SHIFT)
#define I915_GUC_WOPCM_TOTAL_GEN11_PLUS (2ULL * 1024ULL * 1024ULL)
#define I915_GUC_WOPCM_CONTEXT_RESERVED_GEN10_PLUS (36ULL * 1024ULL)
#define I915_GUC_WOPCM_HUC_RESERVED (16ULL * 1024ULL)
#define I915_GUC_WOPCM_GUC_RESERVED (16ULL * 1024ULL)
#define I915_GUC_WOPCM_GUC_STACK_RESERVED (8ULL * 1024ULL)
#define I915_GUC_WOPCM_OFFSET_ALIGNMENT (1ULL << I915_GUC_WOPCM_OFFSET_SHIFT)

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

#if I915_GUC_LAYOUT_PROFILE_SIZE_BYTES == 0U
_Static_assert(I915_GUC_LAYOUT_PROFILE_PAGES == 0U,
               "compile-only layout profile must contain no firmware");
#else
_Static_assert(I915_GUC_LAYOUT_PROFILE_SIZE_BYTES == 341696U,
               "layout profile must pin the validated ADLP firmware size");
_Static_assert(I915_GUC_LAYOUT_PROFILE_PAGES ==
                   (I915_GUC_LAYOUT_PROFILE_SIZE_BYTES +
                    I915_GUC_PAGE_SIZE - 1U) / I915_GUC_PAGE_SIZE,
               "profile page count must cover the exact firmware blob");
#endif

typedef struct {
    u32 header_size_dwords;
    u32 image_size_dwords;
    u32 key_size_dwords;
    u32 modulus_size_dwords;
    u32 exponent_size_dwords;
    u32 firmware_version;
    u32 submission_version;
    u32 private_data_size;
    u64 upload_bytes;
    u64 rsa_offset_bytes;
    u64 rsa_bytes;
} i915_guc_css_info_t;

static const u8 expected_sha256[32] =
    I915_GUC_LAYOUT_PROFILE_SHA256_BYTES;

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
    if (!I915_GUC_LAYOUT_PROFILE_FIRMWARE_ID ||
        !I915_GUC_LAYOUT_PROFILE_SIZE_BYTES ||
        syscall3(SYS_FIRMWARE_BLOB_INFO, I915_GUC_FIRMWARE_CAP,
                 (u64)(uintptr_t)&info, sizeof(info)) != sizeof(info) ||
        info.size < sizeof(info) || info.version != 1U ||
        info.reserved != 0U || info.reserved1 != 0U ||
        info.firmware_id != I915_GUC_LAYOUT_PROFILE_FIRMWARE_ID ||
        info.byte_size != I915_GUC_LAYOUT_PROFILE_SIZE_BYTES ||
        !bytes_equal(info.sha256, expected_sha256, sizeof(info.sha256)))
        return 0;
    return 1;
}

/* The checks mirror upstream __check_ccs_header(): fixed 128-byte CSS
 * structure, checked dword arithmetic, mandatory CSS/uKernel/RSA spans, and
 * exact profile version. This profile pins one known firmware image, so its
 * declared components must cover the complete file with no trailing bytes. */
static int parse_css(const u8 *firmware, u64 firmware_bytes,
                     i915_guc_css_info_t *css) {
    if (!firmware || !css || firmware_bytes != 341696U ||
        firmware_bytes < I915_GUC_CSS_BYTES)
        return -1;

    u32 header_dwords = read_le32(firmware + 4U);
    u32 image_dwords = read_le32(firmware + 24U);
    u32 key_dwords = read_le32(firmware + 28U);
    u32 modulus_dwords = read_le32(firmware + 32U);
    u32 exponent_dwords = read_le32(firmware + 36U);
    u64 rsa_header_dwords = (u64)key_dwords + modulus_dwords +
                            exponent_dwords;
    if (rsa_header_dwords > header_dwords ||
        header_dwords - rsa_header_dwords != I915_GUC_CSS_DWORDS ||
        image_dwords < header_dwords || key_dwords != I915_GUC_RSA_DWORDS)
        return -1;

    u64 ucode_bytes = ((u64)image_dwords - header_dwords) * 4ULL;
    u64 upload_bytes = I915_GUC_CSS_BYTES + ucode_bytes;
    u64 rsa_bytes = (u64)key_dwords * 4ULL;
    if (!ucode_bytes || upload_bytes > firmware_bytes ||
        rsa_bytes > firmware_bytes - upload_bytes ||
        upload_bytes + rsa_bytes != firmware_bytes)
        return -1;

    u32 version = read_le32(firmware + I915_GUC_VERSION_OFFSET);
    u32 major = (version >> 16) & 0xFFU;
    u32 minor = (version >> 8) & 0xFFU;
    u32 patch = version & 0xFFU;
    u32 submission = read_le32(firmware + I915_GUC_SUBMISSION_OFFSET);
    if (major != I915_GUC_EXPECTED_MAJOR ||
        minor != I915_GUC_EXPECTED_MINOR ||
        patch != I915_GUC_EXPECTED_PATCH ||
        submission != I915_GUC_EXPECTED_SUBMISSION)
        return -1;

    css->header_size_dwords = header_dwords;
    css->image_size_dwords = image_dwords;
    css->key_size_dwords = key_dwords;
    css->modulus_size_dwords = modulus_dwords;
    css->exponent_size_dwords = exponent_dwords;
    css->firmware_version = version;
    css->submission_version = submission;
    css->private_data_size = read_le32(firmware + I915_GUC_PRIVATE_DATA_OFFSET);
    css->upload_bytes = upload_bytes;
    css->rsa_offset_bytes = upload_bytes;
    css->rsa_bytes = rsa_bytes;
    return 0;
}

/* If provided, this validates an explicit external snapshot of the two
 * lock/valid registers. It does not read them from hardware; no snapshot is
 * required to compute the planned layout below. */
/* Mirrors upstream intel_wopcm_init() for ADLP with the GuC image size and
 * optional HuC image size supplied by the profile. The result is a plan only:
 * this program never writes the WOPCM registers or starts the GT. */
static int calculate_wopcm_layout(const i915_guc_css_info_t *css,
                                  u64 *base_out, u64 *size_out) {
    if (!css || I915_GUC_LAYOUT_WOPCM_TOTAL_BYTES !=
            I915_GUC_WOPCM_TOTAL_GEN11_PLUS ||
        I915_GUC_LAYOUT_CONTEXT_RESERVED_BYTES !=
            I915_GUC_WOPCM_CONTEXT_RESERVED_GEN10_PLUS ||
        I915_GUC_LAYOUT_HUC_UPLOAD_BYTES >=
            I915_GUC_WOPCM_TOTAL_GEN11_PLUS ||
        css->upload_bytes >= I915_GUC_WOPCM_TOTAL_GEN11_PLUS ||
        !base_out || !size_out)
        return -1;

    u64 usable_total = I915_GUC_WOPCM_TOTAL_GEN11_PLUS -
                       I915_GUC_WOPCM_CONTEXT_RESERVED_GEN10_PLUS;
    u64 huc_bytes = I915_GUC_LAYOUT_HUC_UPLOAD_BYTES;
    if (huc_bytes > UINT64_MAX - I915_GUC_WOPCM_HUC_RESERVED -
                        (I915_GUC_WOPCM_OFFSET_ALIGNMENT - 1U))
        return -1;
    u64 base = huc_bytes + I915_GUC_WOPCM_HUC_RESERVED;
    base = (base + I915_GUC_WOPCM_OFFSET_ALIGNMENT - 1U) &
           ~(I915_GUC_WOPCM_OFFSET_ALIGNMENT - 1U);
    if (base > usable_total) base = usable_total;

    u64 size = usable_total - base;
    size &= I915_GUC_WOPCM_SIZE_MASK;
    u64 minimum_guc_size = css->upload_bytes +
        I915_GUC_WOPCM_GUC_RESERVED + I915_GUC_WOPCM_GUC_STACK_RESERVED;
    if (!base || !size || (base & (I915_GUC_WOPCM_OFFSET_ALIGNMENT - 1U)) ||
        huc_bytes > base ||
        I915_GUC_WOPCM_HUC_RESERVED > base - huc_bytes ||
        base > usable_total || size > usable_total - base ||
        size < minimum_guc_size)
        return -1;

    *base_out = base;
    *size_out = size;
    log_value("intel-guc-layout: planned GuC WOPCM base bytes", base);
    log_value("intel-guc-layout: planned GuC WOPCM size bytes", size);
    return 0;
}

/* A register snapshot is optional. If supplied, it is an additional offline
 * consistency check against the hardware state captured by an external
 * trusted tool; the normal i915 startup path calculates and writes these
 * values before loading GuC, so an already-locked snapshot is not a startup
 * prerequisite. */
static int validate_wopcm_snapshot(const i915_guc_css_info_t *css) {
    if (!I915_GUC_LAYOUT_WOPCM_SNAPSHOT_PRESENT) return 0;
    if (!css || I915_GUC_LAYOUT_SNAPSHOT_VENDOR != I915_GUC_EXPECTED_VENDOR ||
        I915_GUC_LAYOUT_SNAPSHOT_DEVICE != I915_GUC_EXPECTED_DEVICE ||
        I915_GUC_LAYOUT_SNAPSHOT_GENERATION != 12U)
        return -1;

    u32 offset_reg = I915_GUC_LAYOUT_DMA_GUC_WOPCM_OFFSET_RAW;
    u32 size_reg = I915_GUC_LAYOUT_GUC_WOPCM_SIZE_RAW;
    const u32 offset_allowed = I915_GUC_WOPCM_OFFSET_MASK |
        I915_GUC_WOPCM_OFFSET_VALID | I915_GUC_WOPCM_OFFSET_HUC_AGENT;
    const u32 size_allowed = I915_GUC_WOPCM_SIZE_MASK |
                             I915_GUC_WOPCM_SIZE_LOCKED;
    if (!(offset_reg & I915_GUC_WOPCM_OFFSET_VALID) ||
        !(size_reg & I915_GUC_WOPCM_SIZE_LOCKED) ||
        (offset_reg & ~offset_allowed) || (size_reg & ~size_allowed))
        return -1;

    u64 base = offset_reg & I915_GUC_WOPCM_OFFSET_MASK;
    u64 size = size_reg & I915_GUC_WOPCM_SIZE_MASK;
    u64 usable_total = I915_GUC_WOPCM_TOTAL_GEN11_PLUS -
                       I915_GUC_WOPCM_CONTEXT_RESERVED_GEN10_PLUS;
    u64 minimum_guc_size = css->upload_bytes +
        I915_GUC_WOPCM_GUC_RESERVED + I915_GUC_WOPCM_GUC_STACK_RESERVED;
    u64 minimum_base = I915_GUC_LAYOUT_HUC_UPLOAD_BYTES +
                       I915_GUC_WOPCM_HUC_RESERVED;

    if (!base || !size || (base & (I915_GUC_WOPCM_OFFSET_ALIGNMENT - 1U)) ||
        base > usable_total || size > usable_total - base ||
        base < minimum_base || size < minimum_guc_size)
        return -1;

    log_value("intel-guc-layout: snapshot GuC WOPCM base bytes", base);
    log_value("intel-guc-layout: snapshot GuC WOPCM size bytes", size);
    return 0;
}

static int run_preflight(void) {
    if (!I915_GUC_LAYOUT_PROFILE_SIZE_BYTES ||
        !I915_GUC_LAYOUT_PROFILE_PAGES) {
        log_value("intel-guc-layout: compile-only profile refuses runtime", 1U);
        return -1;
    }
    if (!firmware_capability_matches()) {
        log_value("intel-guc-layout: firmware ID/size/hash mismatch", 1U);
        return -1;
    }

    u64 pages = syscall1(SYS_MEMOBJ_GET_PAGES, I915_GUC_FIRMWARE_CAP);
    if (pages != I915_GUC_LAYOUT_PROFILE_PAGES ||
        syscall3(SYS_MEMOBJ_MAP, I915_GUC_FIRMWARE_CAP,
                 I915_GUC_FIRMWARE_VA, 0U) != 0) {
        log_value("intel-guc-layout: read-only firmware map/page check failed",
                  pages);
        return -1;
    }

    i915_guc_css_info_t css = {0};
    const u8 *firmware = (const u8 *)(uintptr_t)I915_GUC_FIRMWARE_VA;
    int css_status = parse_css(firmware,
                               I915_GUC_LAYOUT_PROFILE_SIZE_BYTES, &css);
    int unmap_status = syscall2(SYS_MEMOBJ_UNMAP, I915_GUC_FIRMWARE_CAP,
                                I915_GUC_FIRMWARE_VA);
    if (css_status != 0 || unmap_status != 0) {
        log_value("intel-guc-layout: CSS validation or source unmap failed", 1U);
        return -1;
    }

    log_value("intel-guc-layout: CSS-plus-uKernel transfer bytes",
              css.upload_bytes);
    log_value("intel-guc-layout: RSA scratch span bytes", css.rsa_bytes);
    u64 planned_base = 0U;
    u64 planned_size = 0U;
    if (calculate_wopcm_layout(&css, &planned_base, &planned_size) != 0 ||
        validate_wopcm_snapshot(&css) != 0)
        return -1;

    log_value("intel-guc-layout: WOPCM layout calculated from upstream rules",
              1U);
    log_value("intel-guc-layout: external locked snapshot supplied",
              I915_GUC_LAYOUT_WOPCM_SNAPSHOT_PRESENT);
    log_value("intel-guc-layout: no GT/MMIO/GGTT/DMA/BME/GuC execution", 1U);
    return 0;
}

void _start(void) {
    int status = run_preflight();
    (void)syscall1(SYS_THREAD_EXIT, status == 0 ? 0U : 1U);
    for (;;) { }
}
