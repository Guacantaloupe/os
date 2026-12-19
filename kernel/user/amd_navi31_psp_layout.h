#ifndef AMD_NAVI31_PSP_LAYOUT_H
#define AMD_NAVI31_PSP_LAYOUT_H

/* Bounded parser for the PSP v2.0 packed firmware table used by
 * amdgpu/psp_13_0_0_sos.bin. Descriptor offsets are relative to the common
 * header's ucode_array_offset_bytes. Keep this parser shared between the
 * preflight and DMA-staging services so they cannot disagree on components. */

#define AMD_NAVI31_PSP_V2_HEADER_BYTES 36U
#define AMD_NAVI31_PSP_V2_DESCRIPTOR_BYTES 16U
#define AMD_NAVI31_PSP_V2_MAX_KNOWN_COMPONENTS 12U
#define AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES (16U * 1024U * 1024U)
#define AMD_NAVI31_PSP_EXPECTED_IP_MAJOR 13U
#define AMD_NAVI31_PSP_EXPECTED_IP_MINOR 0U

enum {
    AMD_PSP_FW_TYPE_SOS = 1U,
    AMD_PSP_FW_TYPE_SYS_DRV = 2U,
    AMD_PSP_FW_TYPE_KDB = 3U,
    AMD_PSP_FW_TYPE_TOC = 4U,
    AMD_PSP_FW_TYPE_SPL = 5U,
    AMD_PSP_FW_TYPE_RL = 6U,
    AMD_PSP_FW_TYPE_SOC_DRV = 7U,
    AMD_PSP_FW_TYPE_INTF_DRV = 8U,
    AMD_PSP_FW_TYPE_DBG_DRV = 9U,
    AMD_PSP_FW_TYPE_RAS_DRV = 10U,
    AMD_PSP_FW_TYPE_IPKEYMGR_DRV = 11U,
    AMD_PSP_FW_TYPE_SPDM_DRV = 12U,
    AMD_PSP_FW_TYPE_MAX_INDEX = 13U,
};

typedef struct {
    amd_u32 type;
    amd_u32 version;
    amd_u32 offset_bytes;
    amd_u32 size_bytes;
    amd_u32 absolute_offset_bytes;
} amd_psp_component_t;

typedef struct {
    amd_u32 container_size;
    amd_u32 header_size;
    amd_u32 header_major;
    amd_u32 header_minor;
    amd_u32 ip_major;
    amd_u32 ip_minor;
    amd_u32 ucode_version;
    amd_u32 ucode_size;
    amd_u32 ucode_array_offset;
    amd_u32 descriptor_count;
    amd_psp_component_t sysdrv;
    amd_psp_component_t sos;
} amd_psp_sos_info_t;

static inline amd_u32 amd_psp_read_le32(const amd_u8 *bytes) {
    return (amd_u32)bytes[0] | ((amd_u32)bytes[1] << 8) |
           ((amd_u32)bytes[2] << 16) | ((amd_u32)bytes[3] << 24);
}

static inline amd_u16 amd_psp_read_le16(const amd_u8 *bytes) {
    return (amd_u16)((amd_u16)bytes[0] | ((amd_u16)bytes[1] << 8));
}

static inline int amd_psp_span_inside(amd_u64 offset, amd_u64 length,
                                      amd_u64 limit) {
    return offset <= limit && length <= limit - offset;
}

/* Validate common_firmware_header + psp_firmware_header_v2_0 descriptor
 * table. Known enum values are accepted; unknown/duplicate types, empty
 * components, overlapping component spans, or missing SysDrv/SOS fail
 * closed. The fixed common-header size is 32 bytes; v2.0 adds the count at
 * byte 32 and descriptors at byte 36, while ucode_array_offset may include
 * padding after the table (0x100 in the pinned Navi 31 image). */
static inline int amd_psp_parse_v2_0(const amd_u8 *firmware,
                                     amd_u64 firmware_bytes,
                                     amd_psp_sos_info_t *out) {
    if (!firmware || !out || firmware_bytes < AMD_NAVI31_PSP_V2_HEADER_BYTES ||
        firmware_bytes > AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES)
        return -1;

    const amd_u32 total_size = amd_psp_read_le32(firmware + 0U);
    const amd_u32 header_size = amd_psp_read_le32(firmware + 4U);
    const amd_u16 header_major = amd_psp_read_le16(firmware + 8U);
    const amd_u16 header_minor = amd_psp_read_le16(firmware + 10U);
    const amd_u16 ip_major = amd_psp_read_le16(firmware + 12U);
    const amd_u16 ip_minor = amd_psp_read_le16(firmware + 14U);
    const amd_u32 ucode_version = amd_psp_read_le32(firmware + 16U);
    const amd_u32 ucode_size = amd_psp_read_le32(firmware + 20U);
    const amd_u32 array_offset = amd_psp_read_le32(firmware + 24U);
    const amd_u32 count = amd_psp_read_le32(firmware + 32U);

    if (total_size != firmware_bytes || header_major != 2U ||
        header_minor != 0U || ip_major != AMD_NAVI31_PSP_EXPECTED_IP_MAJOR ||
        ip_minor != AMD_NAVI31_PSP_EXPECTED_IP_MINOR ||
        header_size < AMD_NAVI31_PSP_V2_HEADER_BYTES ||
        header_size > firmware_bytes || !ucode_size ||
        array_offset < header_size || array_offset > firmware_bytes ||
        ucode_size > firmware_bytes - array_offset || !count ||
        count > AMD_NAVI31_PSP_V2_MAX_KNOWN_COMPONENTS)
        return -1;

    const amd_u64 table_bytes =
        AMD_NAVI31_PSP_V2_HEADER_BYTES +
        (amd_u64)count * AMD_NAVI31_PSP_V2_DESCRIPTOR_BYTES;
    if (table_bytes > array_offset || table_bytes > firmware_bytes)
        return -1;

    amd_psp_component_t components[AMD_NAVI31_PSP_V2_MAX_KNOWN_COMPONENTS] =
        {{0}};
    amd_psp_component_t sysdrv = {0};
    amd_psp_component_t sos = {0};
    amd_u32 seen_types = 0U;

    for (amd_u32 index = 0U; index < count; ++index) {
        const amd_u64 descriptor_offset =
            AMD_NAVI31_PSP_V2_HEADER_BYTES +
            (amd_u64)index * AMD_NAVI31_PSP_V2_DESCRIPTOR_BYTES;
        const amd_u8 *descriptor = firmware + descriptor_offset;
        amd_psp_component_t component = {
            .type = amd_psp_read_le32(descriptor + 0U),
            .version = amd_psp_read_le32(descriptor + 4U),
            .offset_bytes = amd_psp_read_le32(descriptor + 8U),
            .size_bytes = amd_psp_read_le32(descriptor + 12U),
        };
        if (component.type == 0U ||
            component.type >= AMD_PSP_FW_TYPE_MAX_INDEX ||
            !component.size_bytes ||
            !amd_psp_span_inside(component.offset_bytes,
                                 component.size_bytes, ucode_size))
            return -1;

        const amd_u32 type_bit = 1U << component.type;
        if (seen_types & type_bit) return -1;
        seen_types |= type_bit;

        const amd_u64 absolute_offset =
            (amd_u64)array_offset + component.offset_bytes;
        if (!amd_psp_span_inside(absolute_offset, component.size_bytes,
                                 firmware_bytes))
            return -1;
        component.absolute_offset_bytes = (amd_u32)absolute_offset;

        for (amd_u32 previous = 0U; previous < index; ++previous) {
            const amd_psp_component_t *other = &components[previous];
            const amd_u64 component_end =
                (amd_u64)component.offset_bytes + component.size_bytes;
            const amd_u64 other_end =
                (amd_u64)other->offset_bytes + other->size_bytes;
            if (component.offset_bytes < other_end &&
                other->offset_bytes < component_end)
                return -1;
        }
        components[index] = component;
        if (component.type == AMD_PSP_FW_TYPE_SYS_DRV) sysdrv = component;
        if (component.type == AMD_PSP_FW_TYPE_SOS) sos = component;
    }

    if (!sysdrv.size_bytes || !sos.size_bytes) return -1;

    *out = (amd_psp_sos_info_t){
        .container_size = total_size,
        .header_size = header_size,
        .header_major = header_major,
        .header_minor = header_minor,
        .ip_major = ip_major,
        .ip_minor = ip_minor,
        .ucode_version = ucode_version,
        .ucode_size = ucode_size,
        .ucode_array_offset = array_offset,
        .descriptor_count = count,
        .sysdrv = sysdrv,
        .sos = sos,
    };
    return 0;
}

#endif
