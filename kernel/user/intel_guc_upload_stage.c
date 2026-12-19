/*
 * Intel i915 GuC upload-preparation service for PCI 8086:A7A8 only.
 *
 * This Ring 3 component verifies the kernel-installed ADLP firmware blob,
 * validates its CSS spans, and copies the exact firmware into a broker-backed
 * MemoryObject. It then revokes CPU write authority and offers only a
 * read-only capability through a private endpoint. It does not map BARs,
 * create IOMMU mappings, enable Bus Master, touch GT registers, upload GuC, or
 * submit commands. Display ownership and the kernel GT execution lease are
 * still required before any hardware-facing loader may be added.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/intel_i915_guc.h"
#include "intel_guc_upload_stage_profile.h"

#define I915_PCI_CAP 0U
#define I915_MEMORY_BROKER_CAP 1U
#define I915_FIRMWARE_CAP 2U
#define I915_STAGE_ENDPOINT_CAP 3U

#define I915_SOURCE_VA 0x50000000ULL
#define I915_STAGE_WRITE_VA 0x51000000ULL
#define I915_STAGE_READ_VA 0x52000000ULL
#define I915_PAGE_SIZE 4096U
#define I915_MAX_FIRMWARE_BYTES (8U * 1024U * 1024U)
#define I915_CSS_HEADER_DWORDS 32U
#define I915_RSA_SCRATCH_DWORDS 64U
#define I915_EXPECTED_GUC_MAJOR 70U
#define I915_EXPECTED_VENDOR_ID 0x8086U
#define I915_EXPECTED_DEVICE_ID 0xA7A8U
#define I915_EXPECTED_DISPLAY_CLASS 0x030000U

#define I915_STAGE_REQUEST_LABEL 0x4F53494755435010ULL
#define I915_STAGE_REPLY_LABEL   0x4F53494755435011ULL
#define I915_STAGE_PROTOCOL_VERSION 1U

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

#if I915_STAGE_PROFILE_SIZE_BYTES == 0U
_Static_assert(I915_STAGE_PROFILE_PAGES == 0U,
               "compile-only stage profile must not advertise pages");
#else
_Static_assert(I915_STAGE_PROFILE_SIZE_BYTES >= 128U &&
                   I915_STAGE_PROFILE_SIZE_BYTES <= I915_MAX_FIRMWARE_BYTES,
               "stage profile firmware size is outside the bounded format");
_Static_assert(I915_STAGE_PROFILE_PAGES ==
                   (I915_STAGE_PROFILE_SIZE_BYTES + I915_PAGE_SIZE - 1U) /
                       I915_PAGE_SIZE,
               "stage profile page count does not cover the exact blob");
#endif

static const u8 expected_sha256[32] = I915_STAGE_PROFILE_SHA256_BYTES;
static u64 staged_capability = UINT64_MAX;
static int source_mapped;
static int stage_write_mapped;
static int stage_read_mapped;

typedef struct {
    u32 header_size_dwords;
    u32 image_size_dwords;
    u32 key_size_dwords;
    u32 modulus_size_dwords;
    u32 exponent_size_dwords;
    u32 firmware_version;
    u32 submission_version;
    u64 ucode_bytes;
    u64 upload_bytes;
    u64 rsa_offset;
    u64 rsa_bytes;
} i915_css_info_t;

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

static void copy_bytes(u8 *destination, const u8 *source, u64 count) {
    for (u64 index = 0U; index < count; ++index)
        destination[index] = source[index];
}

static void zero_bytes(u8 *destination, u64 count) {
    for (u64 index = 0U; index < count; ++index)
        destination[index] = 0U;
}

static int profile_capabilities_match(void) {
    kernel_device_info_t device = {0};
    kernel_firmware_blob_info_t firmware = {0};

    if (syscall3(SYS_DEVICE_INFO, I915_PCI_CAP,
                 (u64)(uintptr_t)&device, sizeof(device)) != sizeof(device) ||
        device.size < sizeof(device) ||
        device.vendor_id != I915_EXPECTED_VENDOR_ID ||
        device.device_id != I915_EXPECTED_DEVICE_ID ||
        device.class_code != I915_EXPECTED_DISPLAY_CLASS ||
        device.reserved != 0U || device.reserved1 != 0U) {
        log_value("intel-guc-stage: exact 8086:A7A8 device capability rejected",
                  1U);
        return 0;
    }

    if (syscall3(SYS_FIRMWARE_BLOB_INFO, I915_FIRMWARE_CAP,
                 (u64)(uintptr_t)&firmware, sizeof(firmware)) !=
            sizeof(firmware) ||
        firmware.size != sizeof(firmware) || firmware.version != 1U ||
        firmware.reserved != 0U || firmware.reserved1 != 0U ||
        firmware.firmware_id != I915_STAGE_PROFILE_FIRMWARE_ID ||
        firmware.byte_size != I915_STAGE_PROFILE_SIZE_BYTES ||
        !bytes_equal(firmware.sha256, expected_sha256,
                     sizeof(firmware.sha256))) {
        log_value("intel-guc-stage: firmware ID/size/kernel hash mismatch",
                  1U);
        return 0;
    }
    return 1;
}

/* Validate the 128-byte uc_css_header and the source-derived spans consumed
 * by upstream i915: CSS header + uKernel for DMA, then 64 RSA dwords for MMIO.
 * This computes the plan only; this component does neither transfer. */
static int validate_css(const u8 *firmware, u64 firmware_bytes,
                        i915_css_info_t *info) {
    if (!firmware || !info || firmware_bytes < 128U ||
        firmware_bytes > I915_MAX_FIRMWARE_BYTES)
        return -1;

    u32 header_dwords = read_le32(firmware + 4U);
    u32 image_dwords = read_le32(firmware + 24U);
    u32 key_dwords = read_le32(firmware + 28U);
    u32 modulus_dwords = read_le32(firmware + 32U);
    u32 exponent_dwords = read_le32(firmware + 36U);
    u64 rsa_header_dwords = (u64)key_dwords + modulus_dwords +
                            exponent_dwords;
    if (rsa_header_dwords > header_dwords ||
        header_dwords - rsa_header_dwords != I915_CSS_HEADER_DWORDS ||
        image_dwords < header_dwords ||
        key_dwords != I915_RSA_SCRATCH_DWORDS)
        return -1;

    u64 ucode_bytes = (u64)(image_dwords - header_dwords) * 4U;
    u64 rsa_bytes = (u64)key_dwords * 4U;
    u64 upload_bytes = 128U + ucode_bytes;
    if (!ucode_bytes || upload_bytes > firmware_bytes ||
        rsa_bytes > firmware_bytes - upload_bytes ||
        upload_bytes + rsa_bytes != firmware_bytes)
        return -1;

    u32 version = read_le32(firmware + 64U);
    if (((version >> 16) & 0xFFU) != I915_EXPECTED_GUC_MAJOR)
        return -1;

    info->header_size_dwords = header_dwords;
    info->image_size_dwords = image_dwords;
    info->key_size_dwords = key_dwords;
    info->modulus_size_dwords = modulus_dwords;
    info->exponent_size_dwords = exponent_dwords;
    info->firmware_version = version;
    info->submission_version = read_le32(firmware + 68U);
    info->ucode_bytes = ucode_bytes;
    info->upload_bytes = upload_bytes;
    info->rsa_offset = upload_bytes;
    info->rsa_bytes = rsa_bytes;
    return 0;
}

static void release_partial_stage(void) {
    if (stage_read_mapped) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                       I915_STAGE_READ_VA);
        stage_read_mapped = 0;
    }
    if (stage_write_mapped) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                       I915_STAGE_WRITE_VA);
        stage_write_mapped = 0;
    }
    if (source_mapped) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, I915_FIRMWARE_CAP,
                       I915_SOURCE_VA);
        source_mapped = 0;
    }
    if (staged_capability != UINT64_MAX) {
        (void)syscall2(SYS_CAP_REVOKE, staged_capability,
                       CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT);
        staged_capability = UINT64_MAX;
    }
}

static int prepare_read_only_image(i915_css_info_t *css) {
    if (!I915_STAGE_PROFILE_SIZE_BYTES || !I915_STAGE_PROFILE_PAGES ||
        !profile_capabilities_match())
        return -1;

    u64 source_pages = syscall1(SYS_MEMOBJ_GET_PAGES, I915_FIRMWARE_CAP);
    if (source_pages != I915_STAGE_PROFILE_PAGES ||
        syscall3(SYS_MEMOBJ_MAP, I915_FIRMWARE_CAP, I915_SOURCE_VA, 0U) != 0) {
        log_value("intel-guc-stage: firmware page check or source map failed",
                  source_pages);
        return -1;
    }
    source_mapped = 1;

    const u8 *source = (const u8 *)(uintptr_t)I915_SOURCE_VA;
    if (validate_css(source, I915_STAGE_PROFILE_SIZE_BYTES, css) != 0) {
        log_value("intel-guc-stage: CSS version/transfer spans invalid", 1U);
        release_partial_stage();
        return -1;
    }

    staged_capability = syscall2(SYS_MEMOBJ_CREATE,
        I915_MEMORY_BROKER_CAP, I915_STAGE_PROFILE_PAGES);
    if (staged_capability == UINT64_MAX ||
        staged_capability >= CAP_HANDLE_LIMIT) {
        staged_capability = UINT64_MAX;
        log_value("intel-guc-stage: broker-backed staging object allocation failed",
                  I915_STAGE_PROFILE_PAGES);
        release_partial_stage();
        return -1;
    }
    if (syscall1(SYS_MEMOBJ_GET_PAGES, staged_capability) !=
        I915_STAGE_PROFILE_PAGES) {
        /* Preserve the valid handle so the common cleanup path can revoke the
         * partially allocated broker object before returning. */
        log_value("intel-guc-stage: broker object page count mismatch",
                  I915_STAGE_PROFILE_PAGES);
        release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability, I915_STAGE_WRITE_VA,
                 MEMOBJ_MAP_WRITE) != 0) {
        log_value("intel-guc-stage: writable staging map failed", 1U);
        release_partial_stage();
        return -1;
    }
    stage_write_mapped = 1;

    u8 *destination = (u8 *)(uintptr_t)I915_STAGE_WRITE_VA;
    u64 allocated_bytes = I915_STAGE_PROFILE_PAGES * I915_PAGE_SIZE;
    zero_bytes(destination, allocated_bytes);
    copy_bytes(destination, source, I915_STAGE_PROFILE_SIZE_BYTES);
    if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                 I915_STAGE_WRITE_VA) != 0) {
        log_value("intel-guc-stage: writable staging unmap failed", 1U);
        release_partial_stage();
        return -1;
    }
    stage_write_mapped = 0;

    /* No DMA lease exists here. The generic write seal requires one, so this
     * CPU-only staging object drops CAP_WRITE at its root before any export. */
    if (syscall2(SYS_CAP_REVOKE, staged_capability, CAP_WRITE) != 0) {
        log_value("intel-guc-stage: write authority revoke failed", 1U);
        release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability, I915_STAGE_WRITE_VA,
                 MEMOBJ_MAP_WRITE) == 0) {
        (void)syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                       I915_STAGE_WRITE_VA);
        log_value("intel-guc-stage: writable map remained possible after revoke",
                  1U);
        release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_capability, I915_STAGE_READ_VA, 0U) !=
        0) {
        log_value("intel-guc-stage: read-only staged-image map failed", 1U);
        release_partial_stage();
        return -1;
    }
    stage_read_mapped = 1;

    const u8 *staged = (const u8 *)(uintptr_t)I915_STAGE_READ_VA;
    if (!bytes_equal(source, staged, I915_STAGE_PROFILE_SIZE_BYTES) ||
        validate_css(staged, I915_STAGE_PROFILE_SIZE_BYTES, css) != 0) {
        log_value("intel-guc-stage: staged CSS image differs from verified source",
                  1U);
        release_partial_stage();
        return -1;
    }
    for (u64 index = I915_STAGE_PROFILE_SIZE_BYTES;
         index < allocated_bytes; ++index) {
        if (staged[index] != 0U) {
            log_value("intel-guc-stage: nonzero data found after exact firmware size",
                      index);
            release_partial_stage();
            return -1;
        }
    }

    if (syscall2(SYS_MEMOBJ_UNMAP, staged_capability,
                 I915_STAGE_READ_VA) != 0) {
        log_value("intel-guc-stage: staged-image read map cleanup failed", 1U);
        stage_read_mapped = 0;
        release_partial_stage();
        return -1;
    }
    stage_read_mapped = 0;
    if (syscall2(SYS_MEMOBJ_UNMAP, I915_FIRMWARE_CAP,
                 I915_SOURCE_VA) != 0) {
        log_value("intel-guc-stage: firmware source unmap failed", 1U);
        source_mapped = 0;
        release_partial_stage();
        return -1;
    }
    source_mapped = 0;
    return 0;
}

/* Ask the kernel to re-hash the immutable stage and decode read-only ADLP
 * GGTT geometry. The ABI returns blockers and never starts the upload. */
static int report_kernel_upload_plan(void) {
    const u32 expected_blockers =
        OS_INTEL_I915_GUC_BLOCK_GT_OWNERSHIP_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GGTT_RESERVED_RANGE_MISSING |
        OS_INTEL_I915_GUC_BLOCK_IOMMU_DMA_IOVA_MISSING |
        OS_INTEL_I915_GUC_BLOCK_HARDWARE_WRITER_DISABLED |
        OS_INTEL_I915_GUC_BLOCK_WOPCM_HARDWARE_STATE_UNKNOWN |
        OS_INTEL_I915_GUC_BLOCK_GUC_RESET_PATH_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GUC_INTERRUPT_PATH_MISSING;
    kernel_intel_i915_guc_plan_t plan = {0};
    uint64_t copied = syscall4(SYS_I915_GUC_PLAN, I915_PCI_CAP,
        staged_capability, (u64)(uintptr_t)&plan, sizeof(plan));
    if (copied != sizeof(plan) || plan.size != sizeof(plan) ||
        plan.version != 1U ||
        plan.status != OS_INTEL_I915_GUC_PLAN_STATUS_VALIDATED_BLOCKED ||
        plan.blocker_flags != expected_blockers ||
        plan.hardware_action_flags != 0U || plan.reserved != 0U ||
        plan.firmware_size_bytes != I915_STAGE_PROFILE_SIZE_BYTES ||
        plan.css_ucode_dma_bytes != 341440U ||
        plan.rsa_offset_bytes != 341440U || plan.rsa_bytes != 256U ||
        plan.wopcm_base_bytes != 16384U ||
        plan.wopcm_size_bytes != 2043904U ||
        !plan.ggtt_gsm_phys || !plan.ggtt_pte_table_bytes ||
        !plan.ggtt_aperture_bytes ||
        plan.ggtt_offset_bytes != UINT64_MAX || plan.dma_iova != UINT64_MAX ||
        (plan.flags & (OS_INTEL_I915_GUC_PLAN_DEVICE_EXACT |
                       OS_INTEL_I915_GUC_PLAN_FIRMWARE_HASH_VALID |
                       OS_INTEL_I915_GUC_PLAN_CSS_VALID |
                       OS_INTEL_I915_GUC_PLAN_WOPCM_VALID |
                       OS_INTEL_I915_GUC_PLAN_GGTT_GEOMETRY_VALID)) !=
            (OS_INTEL_I915_GUC_PLAN_DEVICE_EXACT |
             OS_INTEL_I915_GUC_PLAN_FIRMWARE_HASH_VALID |
             OS_INTEL_I915_GUC_PLAN_CSS_VALID |
             OS_INTEL_I915_GUC_PLAN_WOPCM_VALID |
             OS_INTEL_I915_GUC_PLAN_GGTT_GEOMETRY_VALID))
        return -1;

    log_value("intel-guc-plan: GGTT PTE table geometry bytes",
              plan.ggtt_pte_table_bytes);
    log_value("intel-guc-plan: GGTT address aperture geometry bytes",
              plan.ggtt_aperture_bytes);
    log_value("intel-guc-plan: upload/start blockers (GT, GGTT, DMA, WOPCM, reset, IRQ)",
              plan.blocker_flags);
    log_value("intel-guc-plan: hardware write/start action flags (must be zero)",
              plan.hardware_action_flags);
    return 0;
}

static int valid_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == I915_STAGE_REQUEST_LABEL &&
        message->data[0] == I915_STAGE_PROTOCOL_VERSION &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void fill_reply(ipc_msg_t *message, u32 status,
                       const i915_css_info_t *css) {
    message->label = I915_STAGE_REPLY_LABEL;
    message->data[0] = ((u64)I915_STAGE_PROTOCOL_VERSION << 32) | status;
    message->data[1] = I915_STAGE_PROFILE_SIZE_BYTES;
    message->data[2] = ((u64)css->upload_bytes << 32) | css->rsa_bytes;
    message->cap_handle = status == 0U ? (int32_t)staged_capability : -1;
    message->cap_rights = status == 0U ? CAP_READ : 0U;
    message->cap_flags = status == 0U ? IPC_CAP_PRESENT : 0U;
    message->reserved = 0U;
}

static void serve_staged_image(const i915_css_info_t *css) {
    for (;;) {
        ipc_msg_t message = {0};
        message.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, I915_STAGE_ENDPOINT_CAP,
                     (u64)(uintptr_t)&message) != 0) {
            (void)syscall1(SYS_YIELD, 0U);
            continue;
        }
        if (message.cap_handle >= 0) {
            (void)syscall2(SYS_CAP_REVOKE, (u32)message.cap_handle,
                CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT);
        }
        u32 status = valid_request(&message) ? 0U : 1U;
        fill_reply(&message, status, css);
        if (syscall2(SYS_EP_REPLY, I915_STAGE_ENDPOINT_CAP,
                     (u64)(uintptr_t)&message) != 0)
            log_value("intel-guc-stage: upload-preparation capability reply failed",
                      1U);
    }
}

void _start(void) {
    i915_css_info_t css = {0};
    if (prepare_read_only_image(&css) != 0 ||
        report_kernel_upload_plan() != 0) {
        release_partial_stage();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    log_value("intel-guc-stage: verified read-only CSS image prepared",
              I915_STAGE_PROFILE_FIRMWARE_ID);
    log_value("intel-guc-stage: upstream CSS-plus-uKernel DMA span bytes",
              css.upload_bytes);
    log_value("intel-guc-stage: upstream RSA scratch span bytes",
              css.rsa_bytes);
    log_value("intel-guc-stage: profile and GGTT geometry plan validated; upload blocked",
              1U);
    serve_staged_image(&css);
}
