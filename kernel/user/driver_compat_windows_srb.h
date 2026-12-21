#ifndef OS_USER_DRIVER_COMPAT_WINDOWS_SRB_H
#define OS_USER_DRIVER_COMPAT_WINDOWS_SRB_H

#include "driver_compat_dbt.h"

/* AMD64 wire offsets from the Windows SDK shared/srb.h and shared/scsi.h.
 * The runner currently issues EXECUTE_SCSI with one BTL8 address and CDB16
 * extension. Other SRBEX commands need their own validated request path. */
#define OS_WINDOWS_SRB_LEGACY_SIZE 0x58U
#define OS_WINDOWS_SRB_EXT_HEADER_SIZE 0x80U
#define OS_WINDOWS_SRB_EXT_PACKET_SIZE 0xB8U
#define OS_WINDOWS_SRB_PACKET_MAX 4096U
#define OS_WINDOWS_SRB_FLAGS_DATA_IN 0x40U
#define OS_WINDOWS_SRB_FLAGS_DATA_OUT 0x80U
#define OS_WINDOWS_SRB_FLAGS_DATA_MASK \
    (OS_WINDOWS_SRB_FLAGS_DATA_IN | OS_WINDOWS_SRB_FLAGS_DATA_OUT)

typedef struct {
    uint32_t packet_size;
    uint32_t transfer_length;
    uint64_t data_buffer;
    uint64_t miniport_context;
    uint32_t flags;
    uint8_t extended;
    uint8_t srb_status;
    uint8_t scsi_status;
    uint8_t cdb_length;
    uint8_t cdb[16];
} os_windows_srb_view_t;

static inline int os_windows_srb_is_read_write(const uint8_t cdb[16]) {
    return cdb && (cdb[0] == 0x08U || cdb[0] == 0x0AU ||
                   cdb[0] == 0x28U || cdb[0] == 0x2AU ||
                   cdb[0] == 0x88U || cdb[0] == 0x8AU ||
                   cdb[0] == 0xA8U || cdb[0] == 0xAAU);
}

/* The runner currently issues EXECUTE_SCSI requests. IO_CONTROL and WMI
 * have separate mapping rules and are outside this request path. */
static inline int os_windows_srb_scsi_buffer_mapped(
    uint8_t map_buffers, const uint8_t cdb[16]) {
    if (!cdb) return 0;
    return (map_buffers == 1U || map_buffers == 2U) &&
           !os_windows_srb_is_read_write(cdb);
}

/* The Storport CPU view of a DATA_IN buffer is read-only while the device
 * owns its DMA_WRITE lease. DATA_OUT buffers remain read/write for the
 * existing serialized guest path. Reject ambiguous/missing direction flags. */
static inline uint32_t os_windows_srb_data_guest_access(uint32_t flags) {
    uint32_t direction = flags & OS_WINDOWS_SRB_FLAGS_DATA_MASK;
    if (direction == OS_WINDOWS_SRB_FLAGS_DATA_IN)
        return DRIVER_COMPAT_X64_MEMORY_READ;
    if (direction == OS_WINDOWS_SRB_FLAGS_DATA_OUT)
        return DRIVER_COMPAT_X64_MEMORY_READ |
               DRIVER_COMPAT_X64_MEMORY_WRITE;
    return 0U;
}

static inline uint32_t os_windows_srb_u32(const uint8_t *b) {
    return (uint32_t)b[0] | (uint32_t)b[1] << 8U |
           (uint32_t)b[2] << 16U | (uint32_t)b[3] << 24U;
}

static inline uint64_t os_windows_srb_u64(const uint8_t *b) {
    return os_windows_srb_u32(b) |
           (uint64_t)os_windows_srb_u32(b + 4U) << 32U;
}

static inline void os_windows_srb_put32(uint8_t *b, uint32_t v) {
    for (uint32_t i = 0; i < 4U; ++i) b[i] = (uint8_t)(v >> (8U * i));
}

static inline void os_windows_srb_put64(uint8_t *b, uint64_t v) {
    for (uint32_t i = 0; i < 8U; ++i) b[i] = (uint8_t)(v >> (8U * i));
}

static inline int os_windows_srb_read(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    os_windows_srb_view_t *out, int require_write) {
    uint8_t header[OS_WINDOWS_SRB_EXT_HEADER_SIZE] = {0};
    os_windows_srb_view_t view = {0};
    uint32_t length;
    if (!out || !address || (address & 7U) ||
        driver_compat_x64_guest_copy_from(guest, address, header, 4U) != 0)
        return -1;
    length = (uint32_t)header[0] | (uint32_t)header[1] << 8U;
    view.srb_status = header[3];
    /* SCSI_REQUEST_BLOCK begins with Length and Function; SrbStatus is a
     * completion field and must never be used to identify the packet type. */
    if (header[1] == 0U && length == OS_WINDOWS_SRB_LEGACY_SIZE) {
        if (driver_compat_x64_guest_copy_from(
                guest, address, header, OS_WINDOWS_SRB_LEGACY_SIZE) != 0)
            return -1;
        view.packet_size = OS_WINDOWS_SRB_LEGACY_SIZE;
        view.srb_status = header[2];
        view.scsi_status = header[3];
        view.cdb_length = header[10];
        view.flags = os_windows_srb_u32(header + 0xCU);
        view.transfer_length = os_windows_srb_u32(header + 0x10U);
        view.data_buffer = os_windows_srb_u64(header + 0x18U);
        view.miniport_context = os_windows_srb_u64(header + 0x38U);
        for (uint32_t i = 0; i < 16U; ++i) view.cdb[i] = header[0x48U + i];
    } else if (header[2] == 0x28U && length == 8U) {
        uint32_t address_offset, cdb_offset;
        uint8_t btl[16], cdb[40];
        if (driver_compat_x64_guest_copy_from(
                guest, address, header, sizeof(header)) != 0 ||
            os_windows_srb_u32(header + 4U) ||
            os_windows_srb_u32(header + 8U) != 0x53524258U ||
            os_windows_srb_u32(header + 0xCU) != 1U ||
            os_windows_srb_u32(header + 0x14U) != 0U ||
            os_windows_srb_u32(header + 0x1CU) ||
            os_windows_srb_u32(header + 0x30U) ||
            os_windows_srb_u64(header + 0x48U) ||
            os_windows_srb_u32(header + 0x38U) != 1U)
            return -1;
        view.extended = 1U;
        view.packet_size = os_windows_srb_u32(header + 0x10U);
        address_offset = os_windows_srb_u32(header + 0x34U);
        cdb_offset = os_windows_srb_u32(header + 0x78U);
        if (view.packet_size < OS_WINDOWS_SRB_EXT_PACKET_SIZE ||
            view.packet_size > OS_WINDOWS_SRB_PACKET_MAX ||
            address > UINT64_MAX - view.packet_size ||
            (address_offset & 7U) || (cdb_offset & 7U) ||
            address_offset < OS_WINDOWS_SRB_EXT_HEADER_SIZE ||
            address_offset > view.packet_size - sizeof(btl) ||
            cdb_offset < OS_WINDOWS_SRB_EXT_HEADER_SIZE ||
            cdb_offset > view.packet_size - sizeof(cdb) ||
            (address_offset < cdb_offset + sizeof(cdb) &&
             cdb_offset < address_offset + sizeof(btl)) ||
            driver_compat_x64_guest_copy_from(
                guest, address + address_offset, btl, sizeof(btl)) != 0 ||
            driver_compat_x64_guest_copy_from(
                guest, address + cdb_offset, cdb, sizeof(cdb)) != 0 ||
            btl[0] != 1U || btl[1] || btl[2] || btl[3] ||
            os_windows_srb_u32(btl + 4U) != 4U || btl[11] ||
            os_windows_srb_u32(cdb) != 0x40U ||
            os_windows_srb_u32(cdb + 4U) != 32U || cdb[11] ||
            os_windows_srb_u32(cdb + 12U))
            return -1;
        view.scsi_status = cdb[8];
        view.cdb_length = cdb[10];
        view.flags = os_windows_srb_u32(header + 0x18U);
        view.transfer_length = os_windows_srb_u32(header + 0x3CU);
        view.data_buffer = os_windows_srb_u64(header + 0x40U);
        view.miniport_context = os_windows_srb_u64(header + 0x68U);
        for (uint32_t i = 0; i < 16U; ++i) view.cdb[i] = cdb[24U + i];
    } else {
        return -1;
    }
    if (view.cdb_length < 6U || view.cdb_length > 16U ||
        !driver_compat_x64_guest_range_accessible(
            guest, address, view.packet_size, DRIVER_COMPAT_X64_MEMORY_READ) ||
        (require_write && !driver_compat_x64_guest_range_accessible(
            guest, address, view.packet_size, DRIVER_COMPAT_X64_MEMORY_WRITE)))
        return -1;
    *out = view;
    return 0;
}

static inline int os_windows_srb_build_scsi(
    uint8_t *buffer, uint32_t capacity, int extended,
    const uint8_t cdb[16], uint8_t cdb_length, uint32_t data_length,
    uint64_t data_buffer, uint32_t flags, uint64_t miniport_context) {
    uint32_t size = extended ? OS_WINDOWS_SRB_EXT_PACKET_SIZE
                             : OS_WINDOWS_SRB_LEGACY_SIZE;
    if (!buffer || !cdb || capacity < size ||
        cdb_length < 6U || cdb_length > 16U) return -1;
    for (uint32_t i = 0; i < size; ++i) buffer[i] = 0;
    if (!extended) {
        buffer[0] = OS_WINDOWS_SRB_LEGACY_SIZE;
        buffer[8] = 0xFFU; /* SP_UNTAGGED */
        buffer[10] = cdb_length;
        os_windows_srb_put32(buffer + 0xCU, flags);
        os_windows_srb_put32(buffer + 0x10U, data_length);
        os_windows_srb_put32(buffer + 0x14U, 10U);
        os_windows_srb_put64(buffer + 0x18U, data_buffer);
        os_windows_srb_put64(buffer + 0x38U, miniport_context);
        for (uint32_t i = 0; i < 16U; ++i) buffer[0x48U + i] = cdb[i];
    } else {
        buffer[0] = 8U; /* FIELD_OFFSET(STORAGE_REQUEST_BLOCK, Signature) */
        buffer[2] = 0x28U;
        os_windows_srb_put32(buffer + 8U, 0x53524258U);
        os_windows_srb_put32(buffer + 0xCU, 1U);
        os_windows_srb_put32(buffer + 0x10U, size);
        os_windows_srb_put32(buffer + 0x18U, flags);
        os_windows_srb_put32(buffer + 0x20U, UINT32_MAX);
        os_windows_srb_put32(buffer + 0x28U, 10U);
        os_windows_srb_put32(buffer + 0x34U, 0x80U);
        os_windows_srb_put32(buffer + 0x38U, 1U);
        os_windows_srb_put32(buffer + 0x3CU, data_length);
        os_windows_srb_put64(buffer + 0x40U, data_buffer);
        os_windows_srb_put64(buffer + 0x68U, miniport_context);
        os_windows_srb_put32(buffer + 0x78U, 0x90U);
        buffer[0x80U] = 1U; /* STOR_ADDRESS_TYPE_BTL8 */
        os_windows_srb_put32(buffer + 0x84U, 4U);
        os_windows_srb_put32(buffer + 0x90U, 0x40U); /* CDB16 */
        os_windows_srb_put32(buffer + 0x94U, 32U); /* payload length */
        buffer[0x9AU] = cdb_length;
        for (uint32_t i = 0; i < 16U; ++i) buffer[0xA8U + i] = cdb[i];
    }
    return (int)size;
}

#endif
