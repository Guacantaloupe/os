#ifndef NVIDIA_GSP_BOOT_PREPARE_H
#define NVIDIA_GSP_BOOT_PREPARE_H

/* CPU-only, bounded builders for the NVIDIA Ada GSP handoff.
 *
 * The Radix3 layout below follows Nouveau's R535 GSP implementation, which
 * explicitly documents 4 KiB GSP pages, 512 64-bit entries per page, and a
 * three-level table. The WPR metadata serializer follows NVIDIA's public
 * GspFwWprMetaV1 ABI (Turing through Ada). Neither helper touches MMIO or
 * starts the GSP. */

#include <stddef.h>
#include <stdint.h>

#define NVIDIA_GSP_RADIX3_PAGE_BYTES 4096ULL
#define NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE 512ULL
#define NVIDIA_GSP_RADIX3_MAX_TABLE_PAGES (2ULL + \
    NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE)
#define NVIDIA_GSP_RADIX3_MAX_TABLE_BYTES \
    (NVIDIA_GSP_RADIX3_PAGE_BYTES * NVIDIA_GSP_RADIX3_MAX_TABLE_PAGES)
#define NVIDIA_GSP_RADIX3_MAX_IMAGE_BYTES \
    (NVIDIA_GSP_RADIX3_PAGE_BYTES * \
     NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE * \
     NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE)
#define NVIDIA_GSP_WPR_META_V1_BYTES 256U
#define NVIDIA_GSP_WPR_META_V1_MAGIC 0xDC3AAE21371A60B3ULL
#define NVIDIA_GSP_WPR_META_V1_REVISION 1ULL
#define NVIDIA_GSP_WPR_ALIGNMENT 0x20000ULL
#define NVIDIA_GSP_WPR_HEAP_ALIGNMENT 0x100000ULL
#define NVIDIA_GSP_WPR_META_V1_KNOWN_FLAGS \
    ((1U << 0U) | (1U << 2U) | (1U << 3U))
#define NVIDIA_GSP_WPR_META_V1_FLAG_CLOCK_BOOST (1U << 0U)
#define NVIDIA_GSP_WPR_META_V1_PAGING_CONFIG_MASK 0x00FFU
#define NVIDIA_GSP_NON_WPR_CARVEOUT_ALIGNMENT 0x10000ULL
#define NVIDIA_GSP_NON_WPR_HEAP_ALIGNMENT NVIDIA_GSP_WPR_HEAP_ALIGNMENT
#define NVIDIA_GSP_BOOTER_IMAGE_MAX_BYTES (64ULL * 1024ULL * 1024ULL)
#define NVIDIA_GSP_BOOTER_BIN_HEADER_BYTES 24U
#define NVIDIA_GSP_BOOTER_HS_HEADER_BYTES 36U
#define NVIDIA_GSP_BOOTER_SIGNATURE_BYTES 384U
#define NVIDIA_GSP_BOOTER_MAX_SIGNATURES 15U
#define NVIDIA_GSP_BOOTER_MAX_APPS 16U

typedef struct {
    uint64_t image_pages;
    uint64_t level2_pages;
    uint64_t table_pages;
    uint64_t table_bytes;
} nvidia_gsp_radix3_layout_t;

static inline int nvidia_gsp_radix3_layout(uint64_t image_bytes,
                                           nvidia_gsp_radix3_layout_t *out) {
    if (!out || !image_bytes ||
        image_bytes > NVIDIA_GSP_RADIX3_MAX_IMAGE_BYTES)
        return -1;
    uint64_t image_pages = image_bytes / NVIDIA_GSP_RADIX3_PAGE_BYTES +
        (image_bytes % NVIDIA_GSP_RADIX3_PAGE_BYTES != 0U);
    uint64_t level2_pages = image_pages /
        NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE +
        (image_pages % NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE != 0U);
    if (!image_pages || !level2_pages || level2_pages > 512U ||
        level2_pages > UINT64_MAX - 2U)
        return -1;
    uint64_t table_pages = 2U + level2_pages;
    if (table_pages > UINT64_MAX / NVIDIA_GSP_RADIX3_PAGE_BYTES)
        return -1;
    out->image_pages = image_pages;
    out->level2_pages = level2_pages;
    out->table_pages = table_pages;
    out->table_bytes = table_pages * NVIDIA_GSP_RADIX3_PAGE_BYTES;
    return 0;
}

static inline void nvidia_gsp_store_le64(uint8_t *where, uint64_t value) {
    for (uint32_t i = 0U; i < 8U; ++i)
        where[i] = (uint8_t)(value >> (i * 8U));
}

static inline uint32_t nvidia_gsp_load_le32(const uint8_t *where) {
    return (uint32_t)where[0] | ((uint32_t)where[1] << 8U) |
        ((uint32_t)where[2] << 16U) | ((uint32_t)where[3] << 24U);
}

typedef struct {
    uint32_t offset;
    uint32_t bytes;
} nvidia_gsp_booter_span_t;

typedef struct {
    uint32_t image_offset;
    uint32_t image_bytes;
    uint32_t signature_offset;
    uint32_t signature_bytes;
    uint32_t signature_bytes_each;
    uint32_t patch_location;
    uint32_t fuse_version;
    uint32_t engine_id;
    uint32_t ucode_id;
    uint32_t signature_count;
    uint32_t os_code_offset;
    uint32_t os_code_bytes;
    uint32_t os_data_offset;
    uint32_t os_data_bytes;
    uint32_t app_code_offset;
    uint32_t app_code_bytes;
    uint32_t app_data_offset;
    uint32_t app_data_bytes;
    uint32_t app_count;
} nvidia_gsp_booter_layout_t;

static inline int nvidia_gsp_booter_span_ok(uint64_t limit,
                                             uint64_t offset,
                                             uint64_t bytes) {
    return offset <= limit && bytes <= limit - offset;
}

static inline int nvidia_gsp_booter_spans_overlap(
    uint64_t left_offset, uint64_t left_bytes,
    uint64_t right_offset, uint64_t right_bytes) {
    return left_bytes && right_bytes &&
        left_offset < right_offset + right_bytes &&
        right_offset < left_offset + left_bytes;
}

/* Parse the NVIDIA nvfw_bin_hdr + nvfw_hs_header_v2 + load descriptor used
 * by the AD102-family booter_load/booter_unload selected for AD107 by the
 * upstream nvidia/ad107 -> ad102 alias. The exact file SHA/release binding
 * remains the caller's responsibility; this validates the layout consumed by
 * Nouveau's ga102_gsp_booter_ctor() and NVIDIA's
 * s_allocateUcodeFromBinArchive(). engine_id is the value NVIDIA writes to
 * NV_PFALCON2_FALCON_BROM_ENGIDMASK, not Nouveau's r535/r570 fwsec 0x400
 * selector; the 620.85.02 booters carry engine_id=1 and ucode_id=3. This does
 * not authenticate or execute signatures, inspect fuse registers, or touch
 * Falcon/MMIO. */
static inline int nvidia_gsp_booter_parse(
    const uint8_t *data, uint64_t bytes,
    nvidia_gsp_booter_layout_t *layout_out) {
    nvidia_gsp_booter_layout_t result = {0};
    uint64_t padded_bytes;
    uint32_t padded_size, hs_offset, image_offset, image_size;
    uint32_t signature_offset, signature_size, patch_loc_offset;
    uint32_t patch_sig_offset, metadata_offset, metadata_size;
    uint32_t signature_count_offset, descriptor_offset, descriptor_size;
    uint32_t patch_location, patch_signature, fuse_version, engine_id;
    uint32_t ucode_id, stored_signature_count, app_count;
    uint32_t os_code_offset, os_code_bytes, os_data_offset, os_data_bytes;
    uint32_t first_app_code_offset = 0U, first_app_code_bytes = 0U;
    uint32_t first_app_data_offset = 0U, first_app_data_bytes = 0U;
    uint32_t signature_bytes_each;
    nvidia_gsp_booter_span_t payload_spans[2U +
        2U * NVIDIA_GSP_BOOTER_MAX_APPS];
    uint32_t payload_span_count = 0U;

    if (!data || !layout_out ||
        bytes < NVIDIA_GSP_BOOTER_BIN_HEADER_BYTES +
                    NVIDIA_GSP_BOOTER_HS_HEADER_BYTES ||
        bytes > NVIDIA_GSP_BOOTER_IMAGE_MAX_BYTES)
        return -1;

    if (nvidia_gsp_load_le32(data) != 0x10DEU ||
        nvidia_gsp_load_le32(data + 4U) != 1U)
        return -1;
    padded_size = nvidia_gsp_load_le32(data + 8U);
    hs_offset = nvidia_gsp_load_le32(data + 12U);
    image_offset = nvidia_gsp_load_le32(data + 16U);
    image_size = nvidia_gsp_load_le32(data + 20U);
    padded_bytes = bytes + ((256U - (bytes & 255U)) & 255U);
    if (padded_size != padded_bytes ||
        hs_offset != NVIDIA_GSP_BOOTER_BIN_HEADER_BYTES ||
        !nvidia_gsp_booter_span_ok(bytes, hs_offset,
                                   NVIDIA_GSP_BOOTER_HS_HEADER_BYTES))
        return -1;

    const uint8_t *hs = data + hs_offset;
    signature_offset = nvidia_gsp_load_le32(hs + 0U);
    signature_size = nvidia_gsp_load_le32(hs + 4U);
    patch_loc_offset = nvidia_gsp_load_le32(hs + 8U);
    patch_sig_offset = nvidia_gsp_load_le32(hs + 12U);
    metadata_offset = nvidia_gsp_load_le32(hs + 16U);
    metadata_size = nvidia_gsp_load_le32(hs + 20U);
    signature_count_offset = nvidia_gsp_load_le32(hs + 24U);
    descriptor_offset = nvidia_gsp_load_le32(hs + 28U);
    descriptor_size = nvidia_gsp_load_le32(hs + 32U);

    if (descriptor_size < 20U + 16U ||
        descriptor_size > 20U + 16U * NVIDIA_GSP_BOOTER_MAX_APPS ||
        (descriptor_size & 3U) ||
        !nvidia_gsp_booter_span_ok(bytes, signature_offset,
                                   signature_size) ||
        !nvidia_gsp_booter_span_ok(bytes, patch_loc_offset, 4U) ||
        !nvidia_gsp_booter_span_ok(bytes, patch_sig_offset, 4U) ||
        !nvidia_gsp_booter_span_ok(bytes, metadata_offset, metadata_size) ||
        !nvidia_gsp_booter_span_ok(bytes, signature_count_offset, 4U) ||
        !nvidia_gsp_booter_span_ok(bytes, descriptor_offset,
                                   descriptor_size) ||
        !nvidia_gsp_booter_span_ok(bytes, image_offset, image_size) ||
        !image_size || (image_offset & 3U) ||
        (signature_offset & 3U) || (patch_loc_offset & 3U) ||
        (patch_sig_offset & 3U) || (metadata_offset & 3U) ||
        (signature_count_offset & 3U) || (descriptor_offset & 3U) ||
        (uint64_t)image_offset + image_size != bytes ||
        signature_offset != NVIDIA_GSP_BOOTER_BIN_HEADER_BYTES +
                                NVIDIA_GSP_BOOTER_HS_HEADER_BYTES ||
        !signature_size ||
        (signature_size % NVIDIA_GSP_BOOTER_SIGNATURE_BYTES) ||
        (uint64_t)signature_offset + signature_size != patch_loc_offset ||
        (uint64_t)patch_loc_offset + 4U != patch_sig_offset ||
        (uint64_t)patch_sig_offset + 4U != metadata_offset ||
        metadata_size != 12U ||
        (uint64_t)metadata_offset + metadata_size != signature_count_offset ||
        (uint64_t)signature_count_offset + 4U != descriptor_offset ||
        (uint64_t)descriptor_offset + descriptor_size != image_offset)
        return -1;

    uint32_t signature_count = signature_size /
        NVIDIA_GSP_BOOTER_SIGNATURE_BYTES;
    if (!signature_count || signature_count >
            NVIDIA_GSP_BOOTER_MAX_SIGNATURES ||
        signature_size % signature_count)
        return -1;
    signature_bytes_each = signature_size / signature_count;

    patch_location = nvidia_gsp_load_le32(data + patch_loc_offset);
    patch_signature = nvidia_gsp_load_le32(data + patch_sig_offset);
    fuse_version = nvidia_gsp_load_le32(data + metadata_offset);
    engine_id = nvidia_gsp_load_le32(data + metadata_offset + 4U);
    ucode_id = nvidia_gsp_load_le32(data + metadata_offset + 8U);
    stored_signature_count = nvidia_gsp_load_le32(
        data + signature_count_offset);
    /* NVIDIA's kernel_gsp_booter.c passes engine_id to BROM_ENGIDMASK and
     * uses the 1-based ucode_id to index the 16-entry SEC2 fuse table.
     * s_patchBooterUcodeSignature() also requires the fuse version to select
     * one of the supplied signatures when more than one is present. */
    if (patch_signature != 0U ||
        stored_signature_count != signature_count ||
        !engine_id || !ucode_id || ucode_id > 16U ||
        (signature_count > 1U && fuse_version >= signature_count) ||
        !nvidia_gsp_booter_span_ok(image_size, patch_location, 4U))
        return -1;

    const uint8_t *descriptor = data + descriptor_offset;
    os_code_offset = nvidia_gsp_load_le32(descriptor + 0U);
    os_code_bytes = nvidia_gsp_load_le32(descriptor + 4U);
    os_data_offset = nvidia_gsp_load_le32(descriptor + 8U);
    os_data_bytes = nvidia_gsp_load_le32(descriptor + 12U);
    app_count = nvidia_gsp_load_le32(descriptor + 16U);
    /* s_allocateUcodeFromBinArchive() rejects any numApps value other than 1. */
    if (app_count != 1U ||
        descriptor_size != 20U + app_count * 16U)
        return -1;
    first_app_code_offset = nvidia_gsp_load_le32(descriptor + 20U);
    first_app_code_bytes = nvidia_gsp_load_le32(descriptor + 24U);
    first_app_data_offset = nvidia_gsp_load_le32(descriptor + 28U);
    first_app_data_bytes = nvidia_gsp_load_le32(descriptor + 32U);
    if (os_code_bytes != first_app_code_offset)
        return -1;
    /* NVIDIA patches the selected signature into
     * hsSigDmemAddr = patch_location - os_data_offset and copies one full
     * signature there, so the complete destination must fit in DMEM. */
    if (os_data_bytes < signature_bytes_each || patch_location < os_data_offset ||
        (uint64_t)(patch_location - os_data_offset) +
            signature_bytes_each > os_data_bytes)
        return -1;

    payload_spans[payload_span_count++] =
        (nvidia_gsp_booter_span_t){os_code_offset, os_code_bytes};
    payload_spans[payload_span_count++] =
        (nvidia_gsp_booter_span_t){os_data_offset, os_data_bytes};
    if (!nvidia_gsp_booter_span_ok(image_size, os_code_offset,
                                   os_code_bytes) ||
        !nvidia_gsp_booter_span_ok(image_size, os_data_offset,
                                   os_data_bytes) ||
        !nvidia_gsp_booter_span_ok(image_size, patch_location,
                                   signature_bytes_each))
        return -1;

    for (uint32_t app = 0U; app < app_count; ++app) {
        const uint8_t *record = descriptor + 20U + app * 16U;
        uint32_t code_offset = nvidia_gsp_load_le32(record + 0U);
        uint32_t code_bytes = nvidia_gsp_load_le32(record + 4U);
        uint32_t data_offset = nvidia_gsp_load_le32(record + 8U);
        uint32_t data_bytes = nvidia_gsp_load_le32(record + 12U);
        if (!nvidia_gsp_booter_span_ok(image_size, code_offset,
                                       code_bytes) ||
            !nvidia_gsp_booter_span_ok(image_size, data_offset,
                                       data_bytes))
            return -1;
        if (app == 0U) {
            first_app_code_offset = code_offset;
            first_app_code_bytes = code_bytes;
            first_app_data_offset = data_offset;
            first_app_data_bytes = data_bytes;
        }
        payload_spans[payload_span_count++] =
            (nvidia_gsp_booter_span_t){code_offset, code_bytes};
        payload_spans[payload_span_count++] =
            (nvidia_gsp_booter_span_t){data_offset, data_bytes};
    }

    for (uint32_t i = 0U; i < payload_span_count; ++i) {
        for (uint32_t j = i + 1U; j < payload_span_count; ++j) {
            if (nvidia_gsp_booter_spans_overlap(
                    payload_spans[i].offset, payload_spans[i].bytes,
                    payload_spans[j].offset, payload_spans[j].bytes))
                return -1;
        }
    }

    result.image_offset = image_offset;
    result.image_bytes = image_size;
    result.signature_offset = signature_offset;
    result.signature_bytes = signature_size;
    result.signature_bytes_each = signature_bytes_each;
    result.patch_location = patch_location;
    result.fuse_version = fuse_version;
    result.engine_id = engine_id;
    result.ucode_id = ucode_id;
    result.signature_count = signature_count;
    result.os_code_offset = os_code_offset;
    result.os_code_bytes = os_code_bytes;
    result.os_data_offset = os_data_offset;
    result.os_data_bytes = os_data_bytes;
    result.app_code_offset = first_app_code_offset;
    result.app_code_bytes = first_app_code_bytes;
    result.app_data_offset = first_app_data_offset;
    result.app_data_bytes = first_app_data_bytes;
    result.app_count = app_count;
    *layout_out = result;
    return 0;
}

static inline int nvidia_gsp_radix3_build(uint8_t *table,
                                          uint64_t table_capacity,
                                          uint64_t table_iova,
                                          uint64_t image_iova,
                                          uint64_t image_bytes,
                                          nvidia_gsp_radix3_layout_t *layout_out) {
    nvidia_gsp_radix3_layout_t layout = {0};
    if (!table || nvidia_gsp_radix3_layout(image_bytes, &layout) != 0 ||
        table_capacity < layout.table_bytes ||
        (table_iova & (NVIDIA_GSP_RADIX3_PAGE_BYTES - 1U)) ||
        (image_iova & (NVIDIA_GSP_RADIX3_PAGE_BYTES - 1U)) ||
        table_iova >= (1ULL << 48) || image_iova >= (1ULL << 48) ||
        layout.table_bytes > (1ULL << 48) - table_iova ||
        layout.image_pages * NVIDIA_GSP_RADIX3_PAGE_BYTES >
            (1ULL << 48) - image_iova)
        return -1;
    uint64_t table_end = table_iova + layout.table_bytes;
    uint64_t image_end = image_iova +
        layout.image_pages * NVIDIA_GSP_RADIX3_PAGE_BYTES;
    if (table_iova < image_end && image_iova < table_end)
        return -1;

    for (uint64_t i = 0U; i < layout.table_bytes; ++i)
        table[i] = 0U;

    /* Level 0 has one pointer to Level 1. Level 1 has one pointer for each
     * allocated Level 2 page; each Level 2 page maps at most 512 image pages. */
    nvidia_gsp_store_le64(table, table_iova + NVIDIA_GSP_RADIX3_PAGE_BYTES);
    uint64_t level1_offset = NVIDIA_GSP_RADIX3_PAGE_BYTES;
    uint64_t level2_offset = 2U * NVIDIA_GSP_RADIX3_PAGE_BYTES;
    for (uint64_t page = 0U; page < layout.level2_pages; ++page)
        nvidia_gsp_store_le64(table + level1_offset + page * 8U,
            table_iova + level2_offset +
                page * NVIDIA_GSP_RADIX3_PAGE_BYTES);

    for (uint64_t page = 0U; page < layout.image_pages; ++page) {
        uint64_t level2_page = page / NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE;
        uint64_t entry = page % NVIDIA_GSP_RADIX3_ENTRIES_PER_PAGE;
        nvidia_gsp_store_le64(table + level2_offset +
                level2_page * NVIDIA_GSP_RADIX3_PAGE_BYTES + entry * 8U,
            image_iova + page * NVIDIA_GSP_RADIX3_PAGE_BYTES);
    }
    if (layout_out) *layout_out = layout;
    return 0;
}

typedef struct {
    uint64_t radix3_iova;
    uint64_t gsp_image_bytes;
    uint64_t bootloader_iova;
    uint64_t bootloader_bytes;
    uint64_t bootloader_code_offset;
    uint64_t bootloader_code_bytes;
    uint64_t bootloader_data_offset;
    uint64_t bootloader_data_bytes;
    uint64_t bootloader_manifest_offset;
    uint64_t bootloader_manifest_bytes;
    uint64_t signature_iova;
    uint64_t signature_bytes;
    uint64_t non_wpr_heap_offset;
    uint64_t non_wpr_heap_bytes;
    uint64_t wpr_start;
    uint64_t wpr_heap_offset;
    uint64_t wpr_heap_bytes;
    uint64_t gsp_image_fb_offset;
    uint64_t boot_image_fb_offset;
    uint64_t boot_image_fb_bytes;
    uint64_t frts_offset;
    uint64_t frts_bytes;
    uint64_t wpr_end;
    uint64_t fb_bytes;
    uint64_t vga_workspace_offset;
    uint64_t vga_workspace_bytes;
    uint8_t vf_partition_count;
    uint8_t flags;
    uint16_t paging_config;
    uint8_t boot_mode_policy_valid;
    uint8_t crashcat_queue_absent;
} nvidia_gsp_wpr_meta_v1_input_t;

typedef struct {
    uint64_t magic;
    uint64_t revision;
    uint64_t sysmem_addr_of_radix3_elf;
    uint64_t size_of_radix3_elf;
    uint64_t sysmem_addr_of_bootloader;
    uint64_t size_of_bootloader;
    uint64_t bootloader_code_offset;
    uint64_t bootloader_data_offset;
    uint64_t bootloader_manifest_offset;
    uint64_t sysmem_addr_of_signature;
    uint64_t size_of_signature;
    uint64_t gsp_fw_rsvd_start;
    uint64_t non_wpr_heap_offset;
    uint64_t non_wpr_heap_size;
    uint64_t gsp_fw_wpr_start;
    uint64_t gsp_fw_heap_offset;
    uint64_t gsp_fw_heap_size;
    uint64_t gsp_fw_offset;
    uint64_t boot_bin_offset;
    uint64_t frts_offset;
    uint64_t frts_size;
    uint64_t gsp_fw_wpr_end;
    uint64_t fb_size;
    uint64_t vga_workspace_offset;
    uint64_t vga_workspace_size;
    uint64_t boot_count;
    uint8_t reserved1[16];
    uint64_t crash_report_queue;
    uint32_t crash_report_queue_size;
    uint32_t reserved2;
    uint8_t vf_partition_count;
    uint8_t flags;
    uint16_t paging_config;
    uint32_t reserved3;
    uint64_t verified;
} nvidia_gsp_wpr_meta_v1_layout_t;

_Static_assert(sizeof(nvidia_gsp_wpr_meta_v1_layout_t) ==
                   NVIDIA_GSP_WPR_META_V1_BYTES,
               "NVIDIA GspFwWprMetaV1 must be exactly 256 bytes");
_Static_assert(offsetof(nvidia_gsp_wpr_meta_v1_layout_t,
                        sysmem_addr_of_radix3_elf) == 16U &&
                   offsetof(nvidia_gsp_wpr_meta_v1_layout_t,
                            sysmem_addr_of_signature) == 72U &&
                   offsetof(nvidia_gsp_wpr_meta_v1_layout_t,
                            gsp_fw_rsvd_start) == 88U &&
                   offsetof(nvidia_gsp_wpr_meta_v1_layout_t,
                            crash_report_queue) == 224U &&
                   offsetof(nvidia_gsp_wpr_meta_v1_layout_t, verified) == 248U,
               "NVIDIA GspFwWprMetaV1 field offsets changed");

static inline int nvidia_gsp_wpr_span_ok(uint64_t limit, uint64_t offset,
                                         uint64_t bytes) {
    return offset <= limit && bytes <= limit - offset;
}

static inline int nvidia_gsp_wpr_sysmem_span_aligned(uint64_t address,
                                                     uint64_t bytes,
                                                     uint64_t alignment) {
    return address && bytes && alignment &&
        !(alignment & (alignment - 1U)) && !(address & (alignment - 1U)) &&
        address < (1ULL << 48) && bytes <= (1ULL << 48) - address;
}

static inline int nvidia_gsp_wpr_sysmem_span_ok(uint64_t address,
                                                uint64_t bytes) {
    return nvidia_gsp_wpr_sysmem_span_aligned(address, bytes, 0x1000U);
}

static inline int nvidia_gsp_wpr_spans_overlap(uint64_t left,
                                               uint64_t left_bytes,
                                               uint64_t right,
                                               uint64_t right_bytes) {
    return left < right + right_bytes && right < left + left_bytes;
}

/* The caller must supply kernel-observed FB state, validated boot image
 * descriptor offsets, the explicit initial boot-mode result, and proof that
 * no CrashCat queue was allocated. */
static inline int nvidia_gsp_wpr_meta_v1_build(
    uint8_t output[NVIDIA_GSP_WPR_META_V1_BYTES],
    const nvidia_gsp_wpr_meta_v1_input_t *in) {
    nvidia_gsp_radix3_layout_t radix3 = {0};
    if (!output || !in || !in->radix3_iova || !in->gsp_image_bytes ||
        in->gsp_image_bytes > NVIDIA_GSP_RADIX3_MAX_IMAGE_BYTES ||
        !in->bootloader_iova || !in->bootloader_bytes ||
        !in->boot_image_fb_bytes ||
        in->bootloader_bytes != in->boot_image_fb_bytes ||
        !in->signature_iova || !in->signature_bytes ||
        nvidia_gsp_radix3_layout(in->gsp_image_bytes, &radix3) != 0 ||
        !nvidia_gsp_wpr_sysmem_span_ok(in->radix3_iova,
                                       radix3.table_bytes) ||
        !nvidia_gsp_wpr_sysmem_span_ok(in->bootloader_iova,
                                       in->bootloader_bytes) ||
        !nvidia_gsp_wpr_sysmem_span_aligned(in->signature_iova,
                                            in->signature_bytes, 256U) ||
        nvidia_gsp_wpr_spans_overlap(in->radix3_iova, radix3.table_bytes,
                                     in->bootloader_iova,
                                     in->bootloader_bytes) ||
        nvidia_gsp_wpr_spans_overlap(in->radix3_iova, radix3.table_bytes,
                                     in->signature_iova,
                                     in->signature_bytes) ||
        nvidia_gsp_wpr_spans_overlap(in->bootloader_iova,
                                     in->bootloader_bytes,
                                     in->signature_iova,
                                     in->signature_bytes) ||
        !nvidia_gsp_wpr_span_ok(in->bootloader_bytes,
            in->bootloader_code_offset, in->bootloader_code_bytes) ||
        !nvidia_gsp_wpr_span_ok(in->bootloader_bytes,
            in->bootloader_data_offset, in->bootloader_data_bytes) ||
        !nvidia_gsp_wpr_span_ok(in->bootloader_bytes,
            in->bootloader_manifest_offset,
            in->bootloader_manifest_bytes) ||
        !in->fb_bytes || in->wpr_start >= in->wpr_end ||
        in->boot_mode_policy_valid != 1U ||
        in->crashcat_queue_absent != 1U ||
        in->wpr_end > in->fb_bytes ||
        !nvidia_gsp_wpr_span_ok(in->wpr_end, in->wpr_start,
                                NVIDIA_GSP_WPR_HEAP_ALIGNMENT) ||
        (in->bootloader_code_offset & 0xFFU) ||
        (in->bootloader_data_offset & 0xFFU) ||
        (in->bootloader_manifest_offset & 0xFFU) ||
        (in->wpr_start & (NVIDIA_GSP_WPR_ALIGNMENT - 1U)) ||
        (in->wpr_end & (NVIDIA_GSP_WPR_ALIGNMENT - 1U)) ||
        (in->non_wpr_heap_offset &
            (NVIDIA_GSP_NON_WPR_HEAP_ALIGNMENT - 1U)) ||
        (in->non_wpr_heap_bytes &
            (NVIDIA_GSP_NON_WPR_HEAP_ALIGNMENT - 1U)) ||
        (in->wpr_heap_offset & (NVIDIA_GSP_WPR_HEAP_ALIGNMENT - 1U)) ||
        (in->wpr_heap_bytes & (NVIDIA_GSP_WPR_HEAP_ALIGNMENT - 1U)) ||
        (in->gsp_image_fb_offset & 0xFFFFU) ||
        (in->boot_image_fb_offset & 0xFFFU) ||
        !nvidia_gsp_wpr_span_ok(in->fb_bytes, in->non_wpr_heap_offset,
                                in->non_wpr_heap_bytes) ||
        in->non_wpr_heap_offset + in->non_wpr_heap_bytes != in->wpr_start ||
        in->wpr_heap_offset !=
            in->wpr_start + NVIDIA_GSP_WPR_HEAP_ALIGNMENT ||
        !nvidia_gsp_wpr_span_ok(in->wpr_end, in->wpr_heap_offset,
                                in->wpr_heap_bytes) ||
        in->wpr_heap_offset + in->wpr_heap_bytes >
            in->gsp_image_fb_offset ||
        in->gsp_image_fb_offset -
            (in->wpr_heap_offset + in->wpr_heap_bytes) >=
                NVIDIA_GSP_WPR_HEAP_ALIGNMENT ||
        !nvidia_gsp_wpr_span_ok(in->boot_image_fb_offset,
            in->gsp_image_fb_offset, in->gsp_image_bytes) ||
        !nvidia_gsp_wpr_span_ok(in->frts_offset,
            in->boot_image_fb_offset, in->boot_image_fb_bytes) ||
        in->boot_image_fb_offset + in->boot_image_fb_bytes > in->frts_offset ||
        !nvidia_gsp_wpr_span_ok(in->wpr_end, in->frts_offset,
                                in->frts_bytes) ||
        in->frts_offset + in->frts_bytes != in->wpr_end ||
        !nvidia_gsp_wpr_span_ok(in->fb_bytes, in->vga_workspace_offset,
                                in->vga_workspace_bytes) ||
        in->vga_workspace_offset + in->vga_workspace_bytes != in->fb_bytes ||
        in->wpr_end > in->vga_workspace_offset ||
        in->vf_partition_count != 0U ||
        (in->paging_config & (uint16_t)~
            NVIDIA_GSP_WPR_META_V1_PAGING_CONFIG_MASK) ||
        (in->flags & (uint8_t)~NVIDIA_GSP_WPR_META_V1_KNOWN_FLAGS))
        return -1;

    for (uint32_t i = 0U; i < NVIDIA_GSP_WPR_META_V1_BYTES; ++i)
        output[i] = 0U;
    nvidia_gsp_store_le64(output + 0U, NVIDIA_GSP_WPR_META_V1_MAGIC);
    nvidia_gsp_store_le64(output + 8U, NVIDIA_GSP_WPR_META_V1_REVISION);
    nvidia_gsp_store_le64(output + 16U, in->radix3_iova);
    nvidia_gsp_store_le64(output + 24U, in->gsp_image_bytes);
    nvidia_gsp_store_le64(output + 32U, in->bootloader_iova);
    nvidia_gsp_store_le64(output + 40U, in->bootloader_bytes);
    nvidia_gsp_store_le64(output + 48U, in->bootloader_code_offset);
    nvidia_gsp_store_le64(output + 56U, in->bootloader_data_offset);
    nvidia_gsp_store_le64(output + 64U, in->bootloader_manifest_offset);
    nvidia_gsp_store_le64(output + 72U, in->signature_iova);
    nvidia_gsp_store_le64(output + 80U, in->signature_bytes);
    nvidia_gsp_store_le64(output + 88U, in->non_wpr_heap_offset);
    nvidia_gsp_store_le64(output + 96U, in->non_wpr_heap_offset);
    nvidia_gsp_store_le64(output + 104U, in->non_wpr_heap_bytes);
    nvidia_gsp_store_le64(output + 112U, in->wpr_start);
    nvidia_gsp_store_le64(output + 120U, in->wpr_heap_offset);
    nvidia_gsp_store_le64(output + 128U, in->wpr_heap_bytes);
    nvidia_gsp_store_le64(output + 136U, in->gsp_image_fb_offset);
    nvidia_gsp_store_le64(output + 144U, in->boot_image_fb_offset);
    nvidia_gsp_store_le64(output + 152U, in->frts_offset);
    nvidia_gsp_store_le64(output + 160U, in->frts_bytes);
    nvidia_gsp_store_le64(output + 168U, in->wpr_end);
    nvidia_gsp_store_le64(output + 176U, in->fb_bytes);
    nvidia_gsp_store_le64(output + 184U, in->vga_workspace_offset);
    nvidia_gsp_store_le64(output + 192U, in->vga_workspace_bytes);
    output[240U] = in->vf_partition_count;
    output[241U] = in->flags;
    output[242U] = (uint8_t)in->paging_config;
    output[243U] = (uint8_t)(in->paging_config >> 8U);
    /* BootCount, reserved bytes, the explicitly absent CrashCat queue, and
     * verified remain zero, matching the NVIDIA initial-boot path. */
    return 0;
}

#define NVIDIA_GSP_WPR_LAYOUT_SNAPSHOT_VERSION 1U
#define NVIDIA_GSP_WPR_SNAPSHOT_FB_SIZE_VALID (1U << 0U)
#define NVIDIA_GSP_WPR_SNAPSHOT_VGA_OFFSET_VALID (1U << 1U)
#define NVIDIA_GSP_WPR_SNAPSHOT_MMU_LOCK_VALID (1U << 2U)
#define NVIDIA_GSP_WPR_SNAPSHOT_FRTS_SIZE_VALID (1U << 3U)
#define NVIDIA_GSP_WPR_SNAPSHOT_MARGIN_VALID (1U << 4U)
#define NVIDIA_GSP_WPR_SNAPSHOT_NON_WPR_HEAP_VALID (1U << 5U)
#define NVIDIA_GSP_WPR_SNAPSHOT_WPR_HEAP_VALID (1U << 6U)
#define NVIDIA_GSP_WPR_SNAPSHOT_BOOT_MODE_VALID (1U << 7U)
#define NVIDIA_GSP_WPR_SNAPSHOT_CRASHCAT_STATE_VALID (1U << 8U)
#define NVIDIA_GSP_WPR_SNAPSHOT_RM_POLICY_VALID (1U << 9U)
#define NVIDIA_GSP_WPR_SNAPSHOT_REQUIRED \
    ((1U << 10U) - 1U)

typedef struct {
    /* `assets` contains validated sysmem IOVAs, image sizes, bootloader
     * descriptor offsets, and the in-tree source-profile service policy.
     * Its FB layout fields are replaced with the values calculated below. */
    nvidia_gsp_wpr_meta_v1_input_t assets;
    uint32_t version;
    uint32_t present_fields;
    uint8_t mmu_lock_range_valid;
    uint8_t crashcat_queue_absent;
    uint8_t reserved[6];
    uint64_t usable_fb_bytes;
    /* Final HAL-derived workspace base after TU102's VGA relocation/fallback
     * logic; this calculator cannot query display hardware. */
    uint64_t vga_workspace_offset;
    uint64_t mmu_lock_low;
    uint64_t frts_bytes;
    /* Effective TU102 margin after registry, previous-WPR, and boot-attempt
     * policy has been resolved by a trusted collector. */
    uint64_t effective_wpr_end_margin_bytes;
    uint64_t gsp_non_wpr_heap_portion_bytes;
    uint64_t pmu_reserved_non_wpr_bytes;
    /* The service derives these exact kgspGetFwHeapSize(anterior, posterior)
     * arguments from the pinned layout formula and computes the request from
     * the exact AD107 no-override source profile. */
    uint64_t heap_anterior_fb_bytes;
    uint64_t heap_posterior_fb_bytes;
    uint64_t wpr_heap_request_bytes;
} nvidia_gsp_wpr_layout_snapshot_v1_t;

static inline int nvidia_gsp_wpr_align_up(uint64_t value,
                                           uint64_t alignment,
                                           uint64_t *result) {
    if (!result || !alignment || (alignment & (alignment - 1U)))
        return -1;
    uint64_t remainder = value & (alignment - 1U);
    uint64_t increment = remainder ? alignment - remainder : 0U;
    if (value > UINT64_MAX - increment) return -1;
    *result = value + increment;
    return 0;
}

/* Derive TU102/Ada framebuffer offsets from exact hardware observations and
 * the pinned AD107 initial-boot profile, then validate the finished layout
 * with the WPR V1 serializer's checks. */
static inline int nvidia_gsp_wpr_layout_calculate_v1(
    const nvidia_gsp_wpr_layout_snapshot_v1_t *snapshot,
    nvidia_gsp_wpr_meta_v1_input_t *layout_out) {
    nvidia_gsp_radix3_layout_t radix3 = {0};
    if (!snapshot || !layout_out ||
        snapshot->version != NVIDIA_GSP_WPR_LAYOUT_SNAPSHOT_VERSION ||
        snapshot->present_fields != NVIDIA_GSP_WPR_SNAPSHOT_REQUIRED ||
        snapshot->mmu_lock_range_valid > 1U ||
        snapshot->crashcat_queue_absent != 1U)
        return -1;
    for (uint32_t i = 0U; i < sizeof(snapshot->reserved); ++i)
        if (snapshot->reserved[i]) return -1;

    const nvidia_gsp_wpr_meta_v1_input_t *assets = &snapshot->assets;
    if (!snapshot->usable_fb_bytes ||
        snapshot->vga_workspace_offset >= snapshot->usable_fb_bytes ||
        !snapshot->wpr_heap_request_bytes ||
        !assets->gsp_image_bytes || !assets->bootloader_bytes ||
        !assets->radix3_iova || !assets->bootloader_iova ||
        !assets->signature_iova || !assets->signature_bytes ||
        nvidia_gsp_radix3_layout(assets->gsp_image_bytes, &radix3) != 0)
        return -1;

    uint64_t non_wpr_heap_unaligned;
    uint64_t non_wpr_heap_carveout_bytes;
    uint64_t non_wpr_heap_bytes;
    if (snapshot->gsp_non_wpr_heap_portion_bytes >
            UINT64_MAX - snapshot->pmu_reserved_non_wpr_bytes)
        return -1;
    non_wpr_heap_unaligned = snapshot->gsp_non_wpr_heap_portion_bytes +
        snapshot->pmu_reserved_non_wpr_bytes;
    /* kgspGetNonWprHeapSize_IMPL first aligns to the 64-KiB carveout
     * granularity; kgspPopulateWprMeta_TU102 then aligns that result again
     * to MB (1 MiB) for the final framebuffer heap interval. */
    if (nvidia_gsp_wpr_align_up(non_wpr_heap_unaligned,
            NVIDIA_GSP_NON_WPR_CARVEOUT_ALIGNMENT,
            &non_wpr_heap_carveout_bytes) != 0 ||
        nvidia_gsp_wpr_align_up(non_wpr_heap_carveout_bytes,
            NVIDIA_GSP_NON_WPR_HEAP_ALIGNMENT,
            &non_wpr_heap_bytes) != 0)
        return -1;

    uint64_t reserved_offset = snapshot->vga_workspace_offset;
    if (snapshot->mmu_lock_range_valid) {
        if (snapshot->mmu_lock_low >= snapshot->usable_fb_bytes) return -1;
        if (snapshot->mmu_lock_low < reserved_offset)
            reserved_offset = snapshot->mmu_lock_low;
    }
    if (snapshot->effective_wpr_end_margin_bytes >= reserved_offset)
        return -1;
    uint64_t wpr_end_unaligned = reserved_offset -
        snapshot->effective_wpr_end_margin_bytes;
    uint64_t wpr_end = wpr_end_unaligned &
        ~(NVIDIA_GSP_WPR_ALIGNMENT - 1U);
    if (snapshot->frts_bytes > wpr_end) return -1;
    uint64_t frts_offset = wpr_end - snapshot->frts_bytes;
    if (assets->bootloader_bytes > frts_offset) return -1;
    uint64_t boot_image_offset = (frts_offset - assets->bootloader_bytes) &
        ~0xFFFULL;
    if (assets->gsp_image_bytes > boot_image_offset) return -1;
    uint64_t gsp_image_offset = (boot_image_offset - assets->gsp_image_bytes) &
        ~0xFFFFULL;

    uint64_t metadata_reserved_bytes = NVIDIA_GSP_WPR_HEAP_ALIGNMENT;
    if (non_wpr_heap_bytes > UINT64_MAX - metadata_reserved_bytes)
        return -1;
    uint64_t heap_anterior = metadata_reserved_bytes + non_wpr_heap_bytes;
    if (gsp_image_offset > snapshot->usable_fb_bytes) return -1;
    uint64_t heap_posterior_unaligned = snapshot->usable_fb_bytes -
        gsp_image_offset;
    uint64_t heap_posterior;
    if (nvidia_gsp_wpr_align_up(heap_posterior_unaligned,
            NVIDIA_GSP_WPR_HEAP_ALIGNMENT, &heap_posterior) != 0 ||
        snapshot->heap_anterior_fb_bytes != heap_anterior ||
        snapshot->heap_posterior_fb_bytes != heap_posterior)
        return -1;

    if (snapshot->wpr_heap_request_bytes > gsp_image_offset) return -1;
    uint64_t wpr_heap_offset =
        (gsp_image_offset - snapshot->wpr_heap_request_bytes) &
        ~(NVIDIA_GSP_WPR_HEAP_ALIGNMENT - 1U);
    uint64_t wpr_heap_bytes = (gsp_image_offset - wpr_heap_offset) &
        ~(NVIDIA_GSP_WPR_HEAP_ALIGNMENT - 1U);
    if (!wpr_heap_bytes || wpr_heap_offset < metadata_reserved_bytes)
        return -1;
    uint64_t wpr_start = wpr_heap_offset - metadata_reserved_bytes;
    if (non_wpr_heap_bytes > wpr_start) return -1;
    uint64_t non_wpr_heap_offset = wpr_start - non_wpr_heap_bytes;

    nvidia_gsp_wpr_meta_v1_input_t layout = *assets;
    layout.non_wpr_heap_offset = non_wpr_heap_offset;
    layout.non_wpr_heap_bytes = non_wpr_heap_bytes;
    layout.wpr_start = wpr_start;
    layout.wpr_heap_offset = wpr_heap_offset;
    layout.wpr_heap_bytes = wpr_heap_bytes;
    layout.gsp_image_fb_offset = gsp_image_offset;
    layout.boot_image_fb_offset = boot_image_offset;
    layout.boot_image_fb_bytes = assets->bootloader_bytes;
    layout.frts_offset = frts_offset;
    layout.frts_bytes = snapshot->frts_bytes;
    layout.wpr_end = wpr_end;
    layout.fb_bytes = snapshot->usable_fb_bytes;
    layout.vga_workspace_offset = snapshot->vga_workspace_offset;
    layout.vga_workspace_bytes = snapshot->usable_fb_bytes -
        snapshot->vga_workspace_offset;
    layout.boot_mode_policy_valid = 1U;
    layout.crashcat_queue_absent = snapshot->crashcat_queue_absent;

    uint8_t validated[NVIDIA_GSP_WPR_META_V1_BYTES];
    if (nvidia_gsp_wpr_meta_v1_build(validated, &layout) != 0)
        return -1;
    *layout_out = layout;
    return 0;
}

static inline int nvidia_gsp_wpr_meta_v1_build_from_snapshot(
    uint8_t output[NVIDIA_GSP_WPR_META_V1_BYTES],
    const nvidia_gsp_wpr_layout_snapshot_v1_t *snapshot,
    nvidia_gsp_wpr_meta_v1_input_t *layout_out) {
    nvidia_gsp_wpr_meta_v1_input_t layout = {0};
    if (!output ||
        nvidia_gsp_wpr_layout_calculate_v1(snapshot, &layout) != 0 ||
        nvidia_gsp_wpr_meta_v1_build(output, &layout) != 0)
        return -1;
    if (layout_out) *layout_out = layout;
    return 0;
}

/* CPU-only framebuffer placement request. All intervals are offsets from the
 * device's usable framebuffer base; this descriptor deliberately contains no
 * physical/GPU base and proves no kernel reservation or device visibility. */
#define NVIDIA_GSP_WPR_FB_PLAN_V1 1U
#define NVIDIA_GSP_WPR_FB_TOP_REGION_COUNT 3U
#define NVIDIA_GSP_WPR_FB_DETAIL_REGION_COUNT 4U

enum {
    NVIDIA_GSP_WPR_FB_REGION_NON_WPR_HEAP = 1U,
    NVIDIA_GSP_WPR_FB_REGION_WPR = 2U,
    NVIDIA_GSP_WPR_FB_REGION_VGA_WORKSPACE = 3U,
    NVIDIA_GSP_WPR_FB_REGION_WPR_HEAP = 4U,
    NVIDIA_GSP_WPR_FB_REGION_GSP_IMAGE = 5U,
    NVIDIA_GSP_WPR_FB_REGION_BOOT_IMAGE = 6U,
    NVIDIA_GSP_WPR_FB_REGION_FRTS = 7U
};

typedef struct {
    uint32_t kind;
    uint32_t reserved;
    uint64_t offset;
    uint64_t bytes;
} nvidia_gsp_wpr_fb_region_v1_t;

typedef struct {
    uint32_t version;
    uint32_t size;
    uint64_t usable_fb_bytes;
    uint64_t framebuffer_base;
    uint32_t candidate_valid;
    uint32_t framebuffer_base_valid;
    uint32_t reservation_proven;
    uint32_t device_visible;
    uint32_t top_region_count;
    uint32_t detail_region_count;
    uint32_t reserved[2];
    nvidia_gsp_wpr_fb_region_v1_t top_regions[
        NVIDIA_GSP_WPR_FB_TOP_REGION_COUNT];
    nvidia_gsp_wpr_fb_region_v1_t detail_regions[
        NVIDIA_GSP_WPR_FB_DETAIL_REGION_COUNT];
} nvidia_gsp_wpr_fb_plan_v1_t;

_Static_assert(sizeof(nvidia_gsp_wpr_fb_region_v1_t) == 24U,
               "NVIDIA WPR framebuffer region layout changed");
_Static_assert(sizeof(nvidia_gsp_wpr_fb_plan_v1_t) == 224U,
               "NVIDIA WPR framebuffer plan layout changed");

static inline int nvidia_gsp_wpr_fb_plan_v1_build(
    const nvidia_gsp_wpr_meta_v1_input_t *layout,
    nvidia_gsp_wpr_fb_plan_v1_t *plan_out) {
    uint8_t checked[NVIDIA_GSP_WPR_META_V1_BYTES];
    if (!layout || !plan_out ||
        nvidia_gsp_wpr_meta_v1_build(checked, layout) != 0)
        return -1;

    nvidia_gsp_wpr_fb_plan_v1_t plan = {0};
    plan.version = NVIDIA_GSP_WPR_FB_PLAN_V1;
    plan.size = sizeof(plan);
    plan.usable_fb_bytes = layout->fb_bytes;
    plan.candidate_valid = 1U;
    /* No trusted allocator or framebuffer-base provider is wired to this
     * service yet. Keep these proof fields zero regardless of geometry. */
    plan.framebuffer_base = 0U;
    plan.framebuffer_base_valid = 0U;
    plan.reservation_proven = 0U;
    plan.device_visible = 0U;
    plan.top_region_count = NVIDIA_GSP_WPR_FB_TOP_REGION_COUNT;
    plan.detail_region_count = NVIDIA_GSP_WPR_FB_DETAIL_REGION_COUNT;

    plan.top_regions[0] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_NON_WPR_HEAP, 0U,
        layout->non_wpr_heap_offset, layout->non_wpr_heap_bytes};
    plan.top_regions[1] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_WPR, 0U,
        layout->wpr_start, layout->wpr_end - layout->wpr_start};
    plan.top_regions[2] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_VGA_WORKSPACE, 0U,
        layout->vga_workspace_offset, layout->vga_workspace_bytes};

    plan.detail_regions[0] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_WPR_HEAP, 0U,
        layout->wpr_heap_offset, layout->wpr_heap_bytes};
    plan.detail_regions[1] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_GSP_IMAGE, 0U,
        layout->gsp_image_fb_offset, layout->gsp_image_bytes};
    plan.detail_regions[2] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_BOOT_IMAGE, 0U,
        layout->boot_image_fb_offset, layout->boot_image_fb_bytes};
    plan.detail_regions[3] = (nvidia_gsp_wpr_fb_region_v1_t){
        NVIDIA_GSP_WPR_FB_REGION_FRTS, 0U,
        layout->frts_offset, layout->frts_bytes};

    /* Validate the top-level extents are ordered and the detailed WPR
     * payload sequence is nested in WPR with only the source-defined gaps. */
    const nvidia_gsp_wpr_fb_region_v1_t *non_wpr = &plan.top_regions[0];
    const nvidia_gsp_wpr_fb_region_v1_t *wpr = &plan.top_regions[1];
    const nvidia_gsp_wpr_fb_region_v1_t *vga = &plan.top_regions[2];
    if (non_wpr->offset + non_wpr->bytes != wpr->offset ||
        wpr->offset + wpr->bytes > vga->offset ||
        vga->offset + vga->bytes != layout->fb_bytes ||
        plan.detail_regions[0].offset < wpr->offset ||
        plan.detail_regions[0].offset + plan.detail_regions[0].bytes >
            plan.detail_regions[1].offset ||
        plan.detail_regions[1].offset + plan.detail_regions[1].bytes >
            plan.detail_regions[2].offset ||
        plan.detail_regions[2].offset + plan.detail_regions[2].bytes >
            plan.detail_regions[3].offset ||
        plan.detail_regions[3].offset + plan.detail_regions[3].bytes !=
            wpr->offset + wpr->bytes)
        return -1;

    *plan_out = plan;
    return 0;
}

static inline int nvidia_gsp_wpr_fb_plan_v1_reserved(
    const nvidia_gsp_wpr_fb_plan_v1_t *plan) {
    return plan && plan->version == NVIDIA_GSP_WPR_FB_PLAN_V1 &&
        plan->size == sizeof(*plan) && plan->candidate_valid == 1U &&
        plan->framebuffer_base_valid == 1U && plan->framebuffer_base != 0U &&
        plan->reservation_proven == 1U && plan->device_visible == 1U;
}

#endif
