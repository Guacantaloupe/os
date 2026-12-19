/*
 * Opt-in Intel ADLP GuC read-only DMA-staging service for PCI 8086:A7A8.
 *
 * The service verifies the kernel-installed ADLP GuC 70.44.1 firmware
 * capability, re-hashes the exact CSS image, validates the CSS/uKernel/RSA
 * spans, copies it into a broker-backed MemoryObject, removes the writable CPU
 * alias, installs a DMA_DEVICE_READ-only IOMMU lease, seals the object against
 * writes, synchronizes it for the device, and proves the exact live lease with
 * SYS_DEVICE_DMA_VERIFY. It exports only CAP_READ through a private endpoint.
 *
 * It never maps a BAR into Ring 3, writes arbitrary GPU MMIO, programs WOPCM,
 * enables PCI Bus Master, uploads or starts GuC, submits commands, touches
 * display state, or enters the default image. After the kernel reserves the
 * exact live zero GGTT range, the service asks the kernel to install then
 * immediately remove only those 84 PTEs; the kernel writes the Gen12 GuC TLB
 * invalidation register for each step. This proves the reversible PTE path but
 * leaves no PTE behind. The reported IOMMU IOVA is not a GGTT/WOPCM address
 * and is not evidence that GuC can consume the payload.
 */

#include "../include/abi/syscall.h"
#include "../include/abi/intel_i915_guc.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "intel_guc_dma_stage.h"
#include "intel_guc_dma_stage_profile.h"

#define I915_PCI_CAP 0U
#define I915_MEMORY_BROKER_CAP 1U
#define I915_FIRMWARE_CAP 2U
#define I915_STAGE_ENDPOINT_CAP 3U

#define I915_SOURCE_VA 0x50000000ULL
#define I915_STAGE_WRITE_VA 0x51000000ULL
#define I915_STAGE_READ_VA 0x52000000ULL

typedef unsigned char i915_u8;
typedef unsigned int i915_u32;
typedef unsigned long long i915_u64;

#if INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES == 0U
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_PAGES == 0ULL,
               "compile-only profile must not advertise firmware pages");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_UPLOAD_BYTES == 0ULL,
               "compile-only profile must not advertise a DMA span");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_RSA_BYTES == 0ULL,
               "compile-only profile must not advertise an RSA span");
#else
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES >=
                   INTEL_GUC_DMA_STAGE_CSS_HEADER_BYTES &&
               INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES <=
                   INTEL_GUC_DMA_STAGE_MAX_FIRMWARE_BYTES,
               "stage profile firmware size is outside the bounded format");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_PAGES ==
                   (INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES +
                    INTEL_GUC_DMA_STAGE_PAGE_SIZE - 1ULL) /
                       INTEL_GUC_DMA_STAGE_PAGE_SIZE,
               "stage profile page count does not cover the exact blob");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_UPLOAD_BYTES >
                   INTEL_GUC_DMA_STAGE_CSS_HEADER_BYTES &&
               INTEL_GUC_DMA_STAGE_PROFILE_UPLOAD_BYTES <=
                   INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
               "stage profile CSS/uKernel span is invalid");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_RSA_BYTES ==
                   INTEL_GUC_DMA_STAGE_RSA_SCRATCH_DWORDS * 4ULL,
               "stage profile RSA span is not the upstream 64-dword scratch");
_Static_assert(INTEL_GUC_DMA_STAGE_PROFILE_UPLOAD_BYTES +
                       INTEL_GUC_DMA_STAGE_PROFILE_RSA_BYTES ==
                   INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
               "stage profile upload and RSA spans do not cover the blob");
#endif

static const i915_u8 expected_sha256[32] =
    INTEL_GUC_DMA_STAGE_PROFILE_SHA256_BYTES;
static driver_dma_buffer_t staged_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static int source_mapped;
static int stage_write_mapped;

static void log_value(const char *label, i915_u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (i915_u64)(uintptr_t)label, value);
}

static int bytes_equal(const i915_u8 *left, const i915_u8 *right,
                       i915_u64 size) {
    if (!left || !right) return 0;
    i915_u8 difference = 0U;
    for (i915_u64 index = 0U; index < size; ++index)
        difference |= (i915_u8)(left[index] ^ right[index]);
    return difference == 0U;
}

static void copy_bytes(i915_u8 *destination, const i915_u8 *source,
                       i915_u64 size) {
    for (i915_u64 index = 0U; index < size; ++index)
        destination[index] = source[index];
}

static void zero_bytes(i915_u8 *destination, i915_u64 size) {
    for (i915_u64 index = 0U; index < size; ++index)
        destination[index] = 0U;
}

static i915_u32 read_le32(const i915_u8 *bytes) {
    return (i915_u32)bytes[0] | ((i915_u32)bytes[1] << 8) |
           ((i915_u32)bytes[2] << 16) | ((i915_u32)bytes[3] << 24);
}

/* Small freestanding SHA-256 so the service can re-hash both the mapped
 * firmware source and the staged object instead of trusting a byte compare
 * alone. The profile header is generated only after the builder verifies the
 * pinned file hash. */
typedef struct {
    i915_u32 state[8];
    i915_u64 length;
    i915_u8 block[64];
    i915_u32 used;
} i915_sha256_t;

static i915_u32 rotr32(i915_u32 value, i915_u32 amount) {
    return (value >> amount) | (value << (32U - amount));
}

static const i915_u32 sha256_round_constants[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U,
    0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U,
    0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU,
    0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U,
    0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U,
    0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U,
    0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U,
    0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U,
    0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U,
};

static void sha256_transform(i915_sha256_t *context) {
    i915_u32 words[64];
    for (i915_u32 index = 0U; index < 16U; ++index) {
        const i915_u8 *bytes = context->block + index * 4U;
        words[index] = ((i915_u32)bytes[0] << 24) |
                       ((i915_u32)bytes[1] << 16) |
                       ((i915_u32)bytes[2] << 8) |
                       (i915_u32)bytes[3];
    }
    for (i915_u32 index = 16U; index < 64U; ++index) {
        i915_u32 s0 = rotr32(words[index - 15U], 7U) ^
                      rotr32(words[index - 15U], 18U) ^
                      (words[index - 15U] >> 3);
        i915_u32 s1 = rotr32(words[index - 2U], 17U) ^
                      rotr32(words[index - 2U], 19U) ^
                      (words[index - 2U] >> 10);
        words[index] = words[index - 16U] + s0 + words[index - 7U] + s1;
    }

    i915_u32 a = context->state[0];
    i915_u32 b = context->state[1];
    i915_u32 c = context->state[2];
    i915_u32 d = context->state[3];
    i915_u32 e = context->state[4];
    i915_u32 f = context->state[5];
    i915_u32 g = context->state[6];
    i915_u32 h = context->state[7];
    for (i915_u32 index = 0U; index < 64U; ++index) {
        i915_u32 s1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
        i915_u32 choose = (e & f) ^ (~e & g);
        i915_u32 temp1 = h + s1 + choose + sha256_round_constants[index] +
                         words[index];
        i915_u32 s0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
        i915_u32 majority = (a & b) ^ (a & c) ^ (b & c);
        i915_u32 temp2 = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    context->state[0] += a;
    context->state[1] += b;
    context->state[2] += c;
    context->state[3] += d;
    context->state[4] += e;
    context->state[5] += f;
    context->state[6] += g;
    context->state[7] += h;
}

static void sha256_init(i915_sha256_t *context) {
    context->state[0] = 0x6A09E667U;
    context->state[1] = 0xBB67AE85U;
    context->state[2] = 0x3C6EF372U;
    context->state[3] = 0xA54FF53AU;
    context->state[4] = 0x510E527FU;
    context->state[5] = 0x9B05688CU;
    context->state[6] = 0x1F83D9ABU;
    context->state[7] = 0x5BE0CD19U;
    context->length = 0U;
    context->used = 0U;
}

static void sha256_update(i915_sha256_t *context, const i915_u8 *data,
                          i915_u64 size) {
    for (i915_u64 index = 0U; index < size; ++index) {
        context->block[context->used++] = data[index];
        context->length++;
        if (context->used == sizeof(context->block)) {
            sha256_transform(context);
            context->used = 0U;
        }
    }
}

static void sha256_final(i915_sha256_t *context, i915_u8 digest[32]) {
    const i915_u64 bit_length = context->length * 8U;
    context->block[context->used++] = 0x80U;
    if (context->used > 56U) {
        while (context->used < sizeof(context->block))
            context->block[context->used++] = 0U;
        sha256_transform(context);
        context->used = 0U;
    }
    while (context->used < 56U)
        context->block[context->used++] = 0U;
    for (i915_u32 index = 0U; index < 8U; ++index)
        context->block[63U - index] =
            (i915_u8)(bit_length >> (index * 8U));
    sha256_transform(context);
    for (i915_u32 index = 0U; index < 8U; ++index) {
        digest[index * 4U] = (i915_u8)(context->state[index] >> 24);
        digest[index * 4U + 1U] = (i915_u8)(context->state[index] >> 16);
        digest[index * 4U + 2U] = (i915_u8)(context->state[index] >> 8);
        digest[index * 4U + 3U] = (i915_u8)context->state[index];
    }
}

static int hash_matches(const i915_u8 *data, i915_u64 size,
                        const i915_u8 expected[32]) {
    if (!data || !expected) return 0;
    i915_sha256_t context;
    i915_u8 digest[32];
    sha256_init(&context);
    sha256_update(&context, data, size);
    sha256_final(&context, digest);
    return bytes_equal(digest, expected, sizeof(digest));
}

static int bus_master_is_off(void) {
    i915_u32 command = 0U;
    return driver_pci_config_read(I915_PCI_CAP, 0x04U, 16U, &command) == 0 &&
           (command & (1U << 2)) == 0U;
}

static int required_abi_present(void) {
    const i915_u64 required =
        KERNEL_ABI_FEATURE_CAPABILITIES |
        KERNEL_ABI_FEATURE_DRIVER_MANIFESTS |
        KERNEL_ABI_FEATURE_PCI_DEVICE_INFO |
        KERNEL_ABI_FEATURE_PCI_CONFIG_READ |
        KERNEL_ABI_FEATURE_DMA_IOVA_ALLOCATOR |
        KERNEL_ABI_FEATURE_DMA_IOVA_ALIGNMENT |
        KERNEL_ABI_FEATURE_FIRMWARE_BLOB_METADATA |
        KERNEL_ABI_FEATURE_MEMOBJ_GET_PAGES |
        KERNEL_ABI_FEATURE_MEMOBJ_WRITE_SEAL |
        KERNEL_ABI_FEATURE_READ_ONLY_DEVICE_DMA |
        KERNEL_ABI_FEATURE_DEVICE_DMA_VERIFY |
        KERNEL_ABI_FEATURE_I915_GUC_PLAN |
        KERNEL_ABI_FEATURE_I915_GUC_HW_STATE |
        KERNEL_ABI_FEATURE_I915_GUC_GGTT_SCAN_RESERVE |
        KERNEL_ABI_FEATURE_I915_GUC_GGTT_PTE_UPDATE |
        KERNEL_ABI_FEATURE_IPC_SENDER_GROUP;
    kernel_abi_info_t abi = {0};
    i915_u64 copied = syscall2(SYS_ABI_INFO, (i915_u64)(uintptr_t)&abi,
                               sizeof(abi));
    if (copied != sizeof(abi) || abi.size != sizeof(abi) ||
        abi.abi_major != KERNEL_ABI_MAJOR ||
        abi.architecture != KERNEL_ABI_ARCH_X86_64 || abi.reserved != 0U ||
        (abi.features & required) != required) {
        log_value("intel-guc-dma-stage: required ABI features missing",
                  required & ~abi.features);
        return 0;
    }
    return 1;
}

static int profile_capabilities_match(void) {
    kernel_device_info_t device = {0};
    kernel_firmware_blob_info_t firmware = {0};

    if (driver_pci_get_info(I915_PCI_CAP, &device) != 0 ||
        device.size != sizeof(device) ||
        device.vendor_id != INTEL_GUC_DMA_STAGE_PCI_VENDOR_ID ||
        device.device_id != INTEL_GUC_DMA_STAGE_PCI_DEVICE_ID ||
        device.class_code != INTEL_GUC_DMA_STAGE_PCI_CLASS_CODE ||
        device.reserved != 0U || device.reserved1 != 0U) {
        log_value("intel-guc-dma-stage: exact 8086:A7A8 device capability rejected",
                  1U);
        return 0;
    }

    if (syscall3(SYS_FIRMWARE_BLOB_INFO, I915_FIRMWARE_CAP,
                 (i915_u64)(uintptr_t)&firmware, sizeof(firmware)) !=
            sizeof(firmware) ||
        firmware.size != sizeof(firmware) || firmware.version != 1U ||
        firmware.reserved != 0U || firmware.reserved1 != 0U ||
        firmware.firmware_id != INTEL_GUC_DMA_STAGE_PROFILE_FIRMWARE_ID ||
        firmware.byte_size != INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !bytes_equal(firmware.sha256, expected_sha256,
                     sizeof(firmware.sha256))) {
        log_value("intel-guc-dma-stage: firmware ID/size/kernel hash mismatch",
                  1U);
        return 0;
    }
    return 1;
}

/* Validate the 128-byte uc_css_header and the source-derived spans consumed
 * by upstream i915: CSS header + uKernel for DMA, then 64 RSA dwords for the
 * MMIO scratch transfer. This service reports the spans but performs only the
 * DMA-side staging lease. */
static int validate_css(const i915_u8 *firmware, i915_u64 firmware_bytes,
                        intel_guc_dma_css_info_t *info) {
    if (!firmware || !info ||
        firmware_bytes < INTEL_GUC_DMA_STAGE_CSS_HEADER_BYTES ||
        firmware_bytes > INTEL_GUC_DMA_STAGE_MAX_FIRMWARE_BYTES)
        return -1;

    i915_u32 header_dwords = read_le32(firmware + 4U);
    i915_u32 image_dwords = read_le32(firmware + 24U);
    i915_u32 key_dwords = read_le32(firmware + 28U);
    i915_u32 modulus_dwords = read_le32(firmware + 32U);
    i915_u32 exponent_dwords = read_le32(firmware + 36U);
    i915_u64 rsa_header_dwords = (i915_u64)key_dwords + modulus_dwords +
                                 exponent_dwords;
    if (rsa_header_dwords > header_dwords ||
        header_dwords - rsa_header_dwords !=
            INTEL_GUC_DMA_STAGE_CSS_HEADER_DWORDS ||
        image_dwords < header_dwords ||
        key_dwords != INTEL_GUC_DMA_STAGE_RSA_SCRATCH_DWORDS)
        return -1;

    i915_u64 ucode_bytes = (i915_u64)(image_dwords - header_dwords) * 4U;
    i915_u64 rsa_bytes = (i915_u64)key_dwords * 4U;
    i915_u64 upload_bytes = INTEL_GUC_DMA_STAGE_CSS_HEADER_BYTES + ucode_bytes;
    if (!ucode_bytes || upload_bytes > firmware_bytes ||
        rsa_bytes > firmware_bytes - upload_bytes ||
        upload_bytes + rsa_bytes != firmware_bytes)
        return -1;

    i915_u32 version = read_le32(firmware + 64U);
    i915_u32 submission = read_le32(firmware + 68U);
    if (((version >> 16) & 0xFFU) != INTEL_GUC_DMA_STAGE_EXPECTED_GUC_MAJOR ||
        version != INTEL_GUC_DMA_STAGE_PROFILE_VERSION ||
        submission != INTEL_GUC_DMA_STAGE_PROFILE_SUBMISSION_ABI)
        return -1;
    if (upload_bytes != INTEL_GUC_DMA_STAGE_PROFILE_UPLOAD_BYTES ||
        rsa_bytes != INTEL_GUC_DMA_STAGE_PROFILE_RSA_BYTES)
        return -1;

    info->header_size_dwords = header_dwords;
    info->image_size_dwords = image_dwords;
    info->key_size_dwords = key_dwords;
    info->modulus_size_dwords = modulus_dwords;
    info->exponent_size_dwords = exponent_dwords;
    info->firmware_version = version;
    info->submission_version = submission;
    info->ucode_bytes = ucode_bytes;
    info->upload_bytes = upload_bytes;
    info->rsa_offset = upload_bytes;
    info->rsa_bytes = rsa_bytes;
    return 0;
}

static int verify_exact_lease(const driver_dma_buffer_t *buffer) {
    if (!buffer || buffer->object_cap == UINT64_MAX ||
        !buffer->dma_mapped || !buffer->dma_pages ||
        buffer->iova >= (1ULL << INTEL_GUC_DMA_STAGE_DMA_ADDRESS_BITS) ||
        buffer->iova >
            (1ULL << INTEL_GUC_DMA_STAGE_DMA_ADDRESS_BITS) -
                INTEL_GUC_DMA_STAGE_PAGE_SIZE)
        return -1;
    if (syscall5(SYS_DEVICE_DMA_VERIFY, I915_PCI_CAP, buffer->object_cap,
                 buffer->iova, buffer->dma_pages, DMA_DEVICE_READ) != 0)
        return -1;
    /* Prove the query is exact rather than a range oracle: a shifted start,
     * a shorter page count, and a writable permission must all be rejected. */
    if (syscall5(SYS_DEVICE_DMA_VERIFY, I915_PCI_CAP, buffer->object_cap,
                 buffer->iova + INTEL_GUC_DMA_STAGE_PAGE_SIZE,
                 buffer->dma_pages - 1U, DMA_DEVICE_READ) == 0)
        return -1;
    if (buffer->dma_pages > 1U &&
        syscall5(SYS_DEVICE_DMA_VERIFY, I915_PCI_CAP, buffer->object_cap,
                 buffer->iova, buffer->dma_pages - 1U,
                 DMA_DEVICE_READ) == 0)
        return -1;
    if (syscall5(SYS_DEVICE_DMA_VERIFY, I915_PCI_CAP, buffer->object_cap,
                 buffer->iova, buffer->dma_pages,
                 DMA_DEVICE_READ | DMA_DEVICE_WRITE) == 0)
        return -1;
    return 0;
}

/* Let the kernel derive the IOVA from its own live DMA ledger and bind that
 * exact lease to the validated GuC CSS object. This remains a blocked plan:
 * the IOMMU IOVA is not a GGTT offset and no upload action is authorized. */
static int ggtt_pte_update(i915_u64 cookie, i915_u32 action,
                           kernel_intel_i915_guc_ggtt_pte_v1_t *out) {
    if (!cookie || !out) return -1;
    zero_bytes((i915_u8 *)out, sizeof(*out));
    const i915_u64 copied = syscall6(
        SYS_I915_GUC_GGTT_PTE_UPDATE, I915_PCI_CAP,
        staged_dma.object_cap, cookie, action,
        (i915_u64)(uintptr_t)out, sizeof(*out));
    return copied == sizeof(*out) && out->size == sizeof(*out) &&
           out->version == 1U ? 0 : -1;
}

static int report_kernel_upload_plan(
    const intel_guc_dma_css_info_t *css) {
    const i915_u32 expected_blockers =
        OS_INTEL_I915_GUC_BLOCK_GT_OWNERSHIP_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GGTT_RESERVED_RANGE_MISSING |
        OS_INTEL_I915_GUC_BLOCK_HARDWARE_WRITER_DISABLED |
        OS_INTEL_I915_GUC_BLOCK_WOPCM_HARDWARE_STATE_UNKNOWN |
        OS_INTEL_I915_GUC_BLOCK_GUC_RESET_PATH_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GUC_INTERRUPT_PATH_MISSING;
    const i915_u32 expected_flags =
        OS_INTEL_I915_GUC_PLAN_DEVICE_EXACT |
        OS_INTEL_I915_GUC_PLAN_FIRMWARE_HASH_VALID |
        OS_INTEL_I915_GUC_PLAN_CSS_VALID |
        OS_INTEL_I915_GUC_PLAN_WOPCM_VALID |
        OS_INTEL_I915_GUC_PLAN_GGTT_GEOMETRY_VALID |
        OS_INTEL_I915_GUC_PLAN_DMA_LEASE_VALID;
    if (!css || staged_dma.object_cap >= CAP_HANDLE_LIMIT ||
        !staged_dma.iova) return -1;

    kernel_intel_i915_guc_plan_t plan = {0};
    i915_u64 copied = syscall4(
        SYS_I915_GUC_PLAN, I915_PCI_CAP, staged_dma.object_cap,
        (i915_u64)(uintptr_t)&plan, sizeof(plan));
    if (copied != sizeof(plan) || plan.size != sizeof(plan) ||
        plan.version != 1U ||
        plan.status != OS_INTEL_I915_GUC_PLAN_STATUS_VALIDATED_BLOCKED ||
        plan.flags != expected_flags ||
        plan.blocker_flags != expected_blockers ||
        plan.hardware_action_flags != 0U || plan.reserved != 0U ||
        plan.firmware_size_bytes != INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES ||
        plan.css_ucode_dma_bytes != css->upload_bytes ||
        plan.rsa_offset_bytes != css->rsa_offset ||
        plan.rsa_bytes != css->rsa_bytes ||
        plan.wopcm_base_bytes != 16384U ||
        plan.wopcm_size_bytes != 2043904U ||
        !plan.ggtt_gsm_phys || !plan.ggtt_pte_table_bytes ||
        !plan.ggtt_aperture_bytes ||
        plan.ggtt_offset_bytes != UINT64_MAX ||
        plan.dma_iova != staged_dma.iova)
        return -1;

    log_value("intel-guc-dma-stage: kernel verified live DMA IOVA",
              plan.dma_iova);
    log_value("intel-guc-dma-stage: remaining GT/GGTT/WOPCM/reset/IRQ blockers",
              plan.blocker_flags);

    kernel_intel_i915_guc_hw_state_v1_t state = {0};
    copied = syscall4(SYS_I915_GUC_HW_STATE, I915_PCI_CAP,
                      staged_dma.object_cap,
                      (i915_u64)(uintptr_t)&state, sizeof(state));
    const i915_u32 expected_valid = OS_INTEL_I915_GUC_HW_VALID_DEVICE |
        OS_INTEL_I915_GUC_HW_VALID_PCI_COMMAND |
        OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS |
        OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL |
        OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE |
        OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET |
        OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2;
    const i915_u32 expected_hw_blockers =
        OS_INTEL_I915_GUC_HW_BLOCK_GT_OWNERSHIP_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_GGTT_RESERVED_RANGE_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_HARDWARE_WRITER_DISABLED |
        OS_INTEL_I915_GUC_HW_BLOCK_GUC_RESET_PATH_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_GUC_INTERRUPT_PATH_MISSING;
    if (copied != sizeof(state) || state.size != sizeof(state) ||
        state.version != 1U ||
        state.status != OS_INTEL_I915_GUC_HW_STATE_STATUS_OBSERVED_BLOCKED ||
        state.valid_fields != expected_valid ||
        state.blocker_flags != expected_hw_blockers ||
        state.pci_command & ((1U << 2) | (1U << 31)) ||
        !(state.pci_command & (1U << 1)) ||
        state.forcewake_flags != (OS_INTEL_I915_GUC_HW_FORCEWAKE_ACQUIRED |
            OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASED |
            OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASE_VERIFIED) ||
        state.reserved != 0U || state.dma_active > 1U ||
        state.wopcm_size_locked > 1U ||
        state.guc_wopcm_offset_valid > 1U ||
        state.huc_loading_agent > 1U || state.guc_is_privileged > 1U ||
        state.guc_mia_reset > 1U || state.guc_bootrom_status > 0x7FU ||
        state.guc_ukernel_status > 0xFFU || state.guc_mia_status > 7U ||
        state.guc_auth_status > 3U ||
        (state.wopcm_size_bytes & 0xFFFU) ||
        (state.guc_wopcm_base_bytes & 0x3FFFU))
        return -1;
    log_value("intel-guc-dma-stage: observed WOPCM size bytes",
              state.wopcm_size_bytes);
    log_value("intel-guc-dma-stage: observed GuC WOPCM base bytes",
              state.guc_wopcm_base_bytes);
    log_value("intel-guc-dma-stage: GuC auth/uKernel status",
              ((i915_u64)state.guc_auth_status << 32) |
                  state.guc_ukernel_status);

    kernel_intel_i915_guc_ggtt_scan_v1_t scan = {0};
    copied = syscall4(SYS_I915_GUC_GGTT_SCAN_RESERVE, I915_PCI_CAP,
                      staged_dma.object_cap,
                      (i915_u64)(uintptr_t)&scan, sizeof(scan));
    const i915_u32 expected_scan_valid =
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DEVICE |
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DMA_LEASE |
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_PCI_COMMAND |
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_GEOMETRY |
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_LIVE_ZERO_RANGE |
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_RESERVATION;
    if (copied != sizeof(scan) || scan.size != sizeof(scan) ||
        scan.version != 1U ||
        scan.status != OS_INTEL_I915_GUC_GGTT_SCAN_STATUS_RESERVED ||
        scan.valid_fields != expected_scan_valid || scan.blocker_flags != 0U ||
        scan.dma_iova != staged_dma.iova ||
        scan.page_count != INTEL_GUC_DMA_STAGE_PROFILE_PAGES ||
        !scan.ggtt_gsm_phys || !scan.ggtt_pte_table_bytes ||
        !scan.ggtt_aperture_bytes || scan.ggtt_offset_bytes == UINT64_MAX ||
        !scan.reservation_cookie ||
        scan.ggtt_offset_bytes > scan.ggtt_aperture_bytes ||
        scan.page_count >
            (scan.ggtt_aperture_bytes - scan.ggtt_offset_bytes) /
                INTEL_GUC_DMA_STAGE_PAGE_SIZE)
        return -1;
    log_value("intel-guc-dma-stage: live zero GGTT reservation offset",
              scan.ggtt_offset_bytes);
    log_value("intel-guc-dma-stage: software reservation cookie",
              scan.reservation_cookie);

    /* Exercise the reversible hardware path only after the kernel proved the
     * exact reservation. Install and remove immediately: no PTE is left behind
     * while this service serves the read-only staged image. If remove is not
     * verified, return failure; the kernel retains the reservation, DMA pin,
     * and ownership rather than freeing entries that may remain. */
    const i915_u32 pte_valid = OS_INTEL_I915_GUC_GGTT_PTE_VALID_DEVICE |
        OS_INTEL_I915_GUC_GGTT_PTE_VALID_DMA_LEASE |
        OS_INTEL_I915_GUC_GGTT_PTE_VALID_PCI_COMMAND |
        OS_INTEL_I915_GUC_GGTT_PTE_VALID_GEOMETRY |
        OS_INTEL_I915_GUC_GGTT_PTE_VALID_RESERVATION;
    const i915_u32 pte_actions =
        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_TLB_INVALIDATED |
        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_ACQUIRED |
        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_RELEASED;
    kernel_intel_i915_guc_ggtt_pte_v1_t pte = {0};
    if (ggtt_pte_update(scan.reservation_cookie,
                        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL,
                        &pte) != 0 ||
        pte.status != OS_INTEL_I915_GUC_GGTT_PTE_STATUS_INSTALLED ||
        pte.valid_fields != (pte_valid |
            OS_INTEL_I915_GUC_GGTT_PTE_VALID_INSTALLED) ||
        pte.blocker_flags != 0U ||
        pte.action_flags != (pte_actions |
            OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_WRITTEN) ||
        pte.ggtt_gsm_phys != scan.ggtt_gsm_phys ||
        pte.ggtt_pte_table_bytes != scan.ggtt_pte_table_bytes ||
        pte.ggtt_aperture_bytes != scan.ggtt_aperture_bytes ||
        pte.ggtt_offset_bytes != scan.ggtt_offset_bytes ||
        pte.dma_iova != staged_dma.iova ||
        pte.page_count != INTEL_GUC_DMA_STAGE_PROFILE_PAGES ||
        pte.reservation_cookie != scan.reservation_cookie) {
        log_value("intel-guc-dma-stage: reversible PTE install proof failed",
                  pte.blocker_flags);
        kernel_intel_i915_guc_ggtt_pte_v1_t cleanup = {0};
        (void)ggtt_pte_update(scan.reservation_cookie,
                             OS_INTEL_I915_GUC_GGTT_PTE_ACTION_REMOVE,
                             &cleanup);
        return -1;
    }
    log_value("intel-guc-dma-stage: installed exact GGTT PTEs",
              pte.ggtt_offset_bytes);
    log_value("intel-guc-dma-stage: install action flags",
              pte.action_flags);

    kernel_intel_i915_guc_ggtt_pte_v1_t removed = {0};
    if (ggtt_pte_update(scan.reservation_cookie,
                        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_REMOVE,
                        &removed) != 0 ||
        removed.status != OS_INTEL_I915_GUC_GGTT_PTE_STATUS_REMOVED ||
        removed.valid_fields != (pte_valid |
            OS_INTEL_I915_GUC_GGTT_PTE_VALID_REMOVED) ||
        removed.blocker_flags != 0U ||
        removed.action_flags != (pte_actions |
            OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_ZEROED) ||
        removed.ggtt_offset_bytes != scan.ggtt_offset_bytes ||
        removed.dma_iova != staged_dma.iova ||
        removed.page_count != INTEL_GUC_DMA_STAGE_PROFILE_PAGES ||
        removed.reservation_cookie != scan.reservation_cookie) {
        log_value("intel-guc-dma-stage: reversible PTE remove proof failed",
                  removed.blocker_flags);
        return -1;
    }
    log_value("intel-guc-dma-stage: zeroed exact GGTT PTEs",
              removed.ggtt_offset_bytes);
    return 0;
}

static int sync_dma_for_device(const driver_dma_buffer_t *buffer,
                               i915_u64 bytes) {
    if (!buffer || !buffer->dma_mapped || !bytes ||
        bytes > buffer->dma_pages * INTEL_GUC_DMA_STAGE_PAGE_SIZE)
        return -1;
    i915_u64 offset = 0U;
    while (offset < bytes) {
        i915_u64 chunk = bytes - offset;
        if (chunk > KERNEL_DMA_SYNC_MAX_BYTES)
            chunk = KERNEL_DMA_SYNC_MAX_BYTES;
        if (syscall5(SYS_DMA_SYNC, I915_PCI_CAP, buffer->iova, offset,
                     chunk, DMA_SYNC_FOR_DEVICE) != 0)
            return -1;
        offset += chunk;
    }
    return 0;
}

/* Remove the temporary writable alias, explicit IOMMU lease, CPU alias,
 * source map, and object authority. The kernel keeps pages pinned if an
 * unmap/revocation cannot prove the requester is quiesced. */
static int release_partial_stage(void) {
    int failed = 0;
    if (stage_write_mapped && staged_dma.object_cap != UINT64_MAX) {
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                     I915_STAGE_WRITE_VA) == 0)
            stage_write_mapped = 0;
        else
            failed = 1;
    }
    if (source_mapped) {
        if (syscall2(SYS_MEMOBJ_UNMAP, I915_FIRMWARE_CAP,
                     I915_SOURCE_VA) == 0)
            source_mapped = 0;
        else if (syscall2(SYS_CAP_REVOKE, I915_FIRMWARE_CAP,
                          CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
            source_mapped = 0;
        else
            failed = 1;
    }
    if (staged_dma.object_cap != UINT64_MAX &&
        driver_dma_buffer_destroy(I915_PCI_CAP, &staged_dma) != 0)
        failed = 1;
    return failed ? -1 : 0;
}

static int prepare_dma_staging(intel_guc_dma_css_info_t *css) {
    if (!INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !INTEL_GUC_DMA_STAGE_PROFILE_PAGES || !css ||
        !required_abi_present() || !profile_capabilities_match() ||
        !bus_master_is_off())
        return -1;

    i915_u64 source_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                     I915_FIRMWARE_CAP);
    if (source_pages != INTEL_GUC_DMA_STAGE_PROFILE_PAGES ||
        syscall3(SYS_MEMOBJ_MAP, I915_FIRMWARE_CAP, I915_SOURCE_VA, 0U) !=
            0) {
        log_value("intel-guc-dma-stage: firmware page check or read-only map failed",
                  source_pages);
        return -1;
    }
    source_mapped = 1;

    const i915_u8 *source = (const i915_u8 *)(uintptr_t)I915_SOURCE_VA;
    if (!hash_matches(source, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
                      expected_sha256)) {
        log_value("intel-guc-dma-stage: mapped source SHA-256 mismatch", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (validate_css(source, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES, css) !=
        0) {
        log_value("intel-guc-dma-stage: CSS version/transfer spans invalid",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    driver_dma_buffer_init(&staged_dma);
    if (driver_dma_buffer_create_cpu_ex(
            I915_MEMORY_BROKER_CAP, I915_PCI_CAP, I915_STAGE_READ_VA,
            INTEL_GUC_DMA_STAGE_PROFILE_PAGES,
            INTEL_GUC_DMA_STAGE_IOVA_ALIGNMENT_PAGES, 0U,
            INTEL_GUC_DMA_STAGE_PROFILE_PAGES, 0U, &staged_dma) != 0 ||
        staged_dma.object_cap >= CAP_HANDLE_LIMIT ||
        syscall1(SYS_MEMOBJ_GET_PAGES, staged_dma.object_cap) !=
            INTEL_GUC_DMA_STAGE_PROFILE_PAGES) {
        log_value("intel-guc-dma-stage: broker-backed staging object failed",
                  INTEL_GUC_DMA_STAGE_PROFILE_PAGES);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap, I915_STAGE_WRITE_VA,
                 MEMOBJ_MAP_WRITE) != 0) {
        log_value("intel-guc-dma-stage: writable staging map failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 1;

    i915_u8 *destination = (i915_u8 *)(uintptr_t)I915_STAGE_WRITE_VA;
    const i915_u64 allocation_bytes =
        INTEL_GUC_DMA_STAGE_PROFILE_PAGES * INTEL_GUC_DMA_STAGE_PAGE_SIZE;
    zero_bytes(destination, allocation_bytes);
    copy_bytes(destination, source,
               INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES);
    if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                 I915_STAGE_WRITE_VA) != 0) {
        log_value("intel-guc-dma-stage: writable alias removal failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 0;

    const i915_u8 *staged = (const i915_u8 *)(uintptr_t)I915_STAGE_READ_VA;
    if (!hash_matches(staged, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
                      expected_sha256) ||
        !hash_matches(source, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
                      expected_sha256) ||
        !bytes_equal(source, staged,
                     INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES) ||
        validate_css(staged, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES, css) !=
            0) {
        log_value("intel-guc-dma-stage: staged CSS hash/copy mismatch", 1U);
        (void)release_partial_stage();
        return -1;
    }
    for (i915_u64 index = INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES;
         index < allocation_bytes; ++index) {
        if (staged[index] != 0U) {
            log_value("intel-guc-dma-stage: nonzero data after exact firmware size",
                      index);
            (void)release_partial_stage();
            return -1;
        }
    }

    if (driver_dma_buffer_map_direction_ex(
            &staged_dma, I915_PCI_CAP, DRIVER_DMA_TO_DEVICE,
            INTEL_GUC_DMA_STAGE_DMA_ADDRESS_BITS) != 0 ||
        !staged_dma.iova ||
        (staged_dma.iova & (INTEL_GUC_DMA_STAGE_PAGE_SIZE - 1U)) != 0U ||
        staged_dma.dma_pages != INTEL_GUC_DMA_STAGE_PROFILE_PAGES ||
        !bus_master_is_off()) {
        log_value("intel-guc-dma-stage: read-only IOMMU map or BME check failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }
    if (driver_dma_buffer_seal_writes(&staged_dma) != 0) {
        log_value("intel-guc-dma-stage: object write seal failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap, I915_STAGE_WRITE_VA,
                 MEMOBJ_MAP_WRITE) == 0) {
        stage_write_mapped = 1;
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                     I915_STAGE_WRITE_VA) == 0)
            stage_write_mapped = 0;
        log_value("intel-guc-dma-stage: write map succeeded after object seal",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    if (!hash_matches(staged, INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES,
                      expected_sha256) ||
        !bytes_equal(source, staged,
                     INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES)) {
        log_value("intel-guc-dma-stage: sealed image verification failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (sync_dma_for_device(&staged_dma, allocation_bytes) != 0 ||
        !bus_master_is_off()) {
        log_value("intel-guc-dma-stage: DMA sync or BME check failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (verify_exact_lease(&staged_dma) != 0) {
        log_value("intel-guc-dma-stage: exact read-only DMA lease proof failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    /* The seal already blocks writes. Dropping these root rights narrows the
     * authority further while the read-only DMA lease stays attached to the
     * same object. Re-verify afterward so a kernel that dropped the lease
     * instead of the rights would fail closed. */
    if (syscall2(SYS_CAP_REVOKE, staged_dma.object_cap,
                 CAP_WRITE | CAP_GRANT) != 0 ||
        verify_exact_lease(&staged_dma) != 0 || !bus_master_is_off()) {
        log_value("intel-guc-dma-stage: post-revoke lease or BME check failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    if (report_kernel_upload_plan(css) != 0) {
        log_value("intel-guc-dma-stage: kernel rejected live GuC plan", 1U);
        (void)release_partial_stage();
        return -1;
    }

    if (syscall2(SYS_MEMOBJ_UNMAP, I915_FIRMWARE_CAP, I915_SOURCE_VA) != 0) {
        log_value("intel-guc-dma-stage: firmware source unmap failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    source_mapped = 0;
    return 0;
}

static int valid_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == INTEL_GUC_DMA_STAGE_REQUEST_LABEL &&
        message->data[0] == INTEL_GUC_DMA_STAGE_PROTOCOL_VERSION &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void fill_reply(ipc_msg_t *message, i915_u32 status,
                       const intel_guc_dma_css_info_t *css) {
    message->label = INTEL_GUC_DMA_STAGE_REPLY_LABEL;
    message->data[0] =
        ((i915_u64)INTEL_GUC_DMA_STAGE_PROTOCOL_VERSION << 32) | status;
    /* data[1] is the kernel-assigned, page-aligned IOVA. data[2] packs the
     * upstream CSS-plus-uKernel DMA span in high32 and the RSA scratch span
     * in low32, matching the existing Intel upload-preparation profile. */
    message->data[1] = status == INTEL_GUC_DMA_STAGE_STATUS_OK
        ? staged_dma.iova : 0U;
    message->data[2] = status == INTEL_GUC_DMA_STAGE_STATUS_OK
        ? ((i915_u64)css->upload_bytes << 32) | css->rsa_bytes : 0U;
    message->cap_handle = status == INTEL_GUC_DMA_STAGE_STATUS_OK
        ? (int32_t)staged_dma.object_cap : -1;
    message->cap_rights = status == INTEL_GUC_DMA_STAGE_STATUS_OK
        ? CAP_READ : 0U;
    message->cap_flags = status == INTEL_GUC_DMA_STAGE_STATUS_OK
        ? IPC_CAP_PRESENT : 0U;
    message->reserved = 0U;
}

static void serve_staged_image(const intel_guc_dma_css_info_t *css) {
    for (;;) {
        ipc_msg_t message = {0};
        message.cap_handle = -1;
        if (syscall2(SYS_EP_RECV, I915_STAGE_ENDPOINT_CAP,
                     (i915_u64)(uintptr_t)&message) != 0) {
            (void)syscall1(SYS_YIELD, 0U);
            continue;
        }
        /* Drop any unexpected incoming capability before parsing the request
         * so malformed IPC cannot leak a handle in this service. */
        if (message.cap_handle >= 0) {
            (void)syscall2(SYS_CAP_REVOKE, (i915_u32)message.cap_handle,
                           CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                               CAP_INPUT);
        }
        const i915_u32 status = valid_request(&message)
            ? INTEL_GUC_DMA_STAGE_STATUS_OK
            : INTEL_GUC_DMA_STAGE_STATUS_BAD_REQUEST;
        fill_reply(&message, status, css);
        if (syscall2(SYS_EP_REPLY, I915_STAGE_ENDPOINT_CAP,
                     (i915_u64)(uintptr_t)&message) != 0)
            log_value("intel-guc-dma-stage: private endpoint reply failed", 1U);
    }
}

void _start(void) {
    if (!INTEL_GUC_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !INTEL_GUC_DMA_STAGE_PROFILE_PAGES) {
        log_value("intel-guc-dma-stage: compile-only profile refuses runtime",
                  1U);
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    intel_guc_dma_css_info_t css = {0};
    if (prepare_dma_staging(&css) != 0) {
        (void)release_partial_stage();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    log_value("intel-guc-dma-stage: sealed device-read-only DMA lease prepared",
              INTEL_GUC_DMA_STAGE_PROFILE_FIRMWARE_ID);
    log_value("intel-guc-dma-stage: CSS-plus-uKernel DMA span bytes",
              css.upload_bytes);
    log_value("intel-guc-dma-stage: RSA scratch span bytes", css.rsa_bytes);
    log_value("intel-guc-dma-stage: kernel-assigned read-only IOVA",
              staged_dma.iova);
    log_value("intel-guc-dma-stage: DMA-mapped pages", staged_dma.dma_pages);
    log_value("intel-guc-dma-stage: no BME/WOPCM/upload/start/reset; exact PTEs zeroed",
              1U);
    serve_staged_image(&css);
}
