/*
 * Opt-in, read-only DMA Navi 31 PSP SOS staging service.
 *
 * The service binds the exact PCI profile 1002:744C to the kernel-installed
 * psp_13_0_0_sos.bin capability, verifies the profile metadata and container,
 * copies the v2.0 SysDrv and SOS components into separate 1 MiB-aligned slots,
 * removes writable CPU aliases, installs an AMD-Vi-limited DMA_DEVICE_READ
 * mapping, seals the MemoryObject against CPU/device writes, and offers only a
 * CAP_READ derivative through a manifest-private endpoint.
 *
 * It does not enable PCI Bus Master, map GPU MMIO, write a device register,
 * send a PSP mailbox command, upload firmware, or start the PSP. The mapping
 * is a preparation lease only; hardware consumption has not been validated.
 */

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "amd_navi31_psp_dma_stage_profile.h"

#define AMD_NAVI31_PCI_CAP 0U
#define AMD_NAVI31_BROKER_CAP 1U
#define AMD_NAVI31_FIRMWARE_CAP 2U
#define AMD_NAVI31_ENDPOINT_CAP 3U

#define AMD_NAVI31_SOURCE_VA 0x50000000ULL
#define AMD_NAVI31_STAGE_WRITE_VA 0x51000000ULL
#define AMD_NAVI31_STAGE_READ_VA 0x52000000ULL
/* Navi 31's pinned GFX11 GMC path requires a 44-bit DMA mask. */
#define AMD_NAVI31_DMA_ADDRESS_BITS 44U
#define AMD_NAVI31_PAGE_SIZE 4096U
#define AMD_NAVI31_MAX_FIRMWARE_BYTES AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES
#define AMD_NAVI31_PSP_SLOT_BYTES (1ULL << 20)
#define AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES AMD_NAVI31_PSP_SLOT_BYTES
#define AMD_NAVI31_DMA_BUFFER_PAGES \
    AMD_NAVI31_DMA_STAGE_PROFILE_BUFFER_PAGE_COUNT
#define AMD_NAVI31_DMA_ALIGNMENT_PAGES 256U

#define AMD_NAVI31_DMA_STAGE_REQUEST_LABEL 0x4F53414D44505330ULL
#define AMD_NAVI31_DMA_STAGE_REPLY_LABEL   0x4F53414D44505331ULL
#define AMD_NAVI31_DMA_STAGE_PROTOCOL_VERSION 3U

typedef unsigned char amd_u8;
typedef unsigned short amd_u16;
typedef unsigned int amd_u32;
typedef unsigned long long amd_u64;

#include "amd_navi31_psp_layout.h"

_Static_assert(AMD_NAVI31_DMA_BUFFER_PAGES ==
                   (2U * AMD_NAVI31_PSP_SLOT_BYTES / AMD_NAVI31_PAGE_SIZE),
               "Navi 31 PSP stage buffer must contain two 1 MiB slots");
_Static_assert(AMD_NAVI31_DMA_ALIGNMENT_PAGES ==
                   (AMD_NAVI31_PSP_SLOT_BYTES / AMD_NAVI31_PAGE_SIZE),
               "Navi 31 PSP IOVA alignment must be 1 MiB");
_Static_assert(AMD_NAVI31_PSP_SLOT_BYTES <= 0xFFFFFFFFULL,
               "Navi 31 PSP reply sizes must fit uint32 fields");

#if AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES == 0U
_Static_assert(AMD_NAVI31_DMA_STAGE_PROFILE_PAGE_COUNT == 0U,
               "compile-only profile must not claim firmware pages");
#else
_Static_assert(AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES >=
                   AMD_NAVI31_PSP_V2_HEADER_BYTES &&
                   AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES <=
                       AMD_NAVI31_MAX_FIRMWARE_BYTES,
               "Navi 31 PSP stage profile has an unsupported size");
_Static_assert(AMD_NAVI31_DMA_STAGE_PROFILE_PAGE_COUNT ==
                   (AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES +
                    AMD_NAVI31_PAGE_SIZE - 1U) / AMD_NAVI31_PAGE_SIZE,
               "Navi 31 PSP stage page count does not match exact size");
_Static_assert(AMD_NAVI31_DMA_STAGE_PROFILE_FIRMWARE_ID >= 0x4A000000U &&
                   AMD_NAVI31_DMA_STAGE_PROFILE_FIRMWARE_ID <= 0x4AFFFFFFU,
               "Navi 31 PSP firmware ID is outside the AMD profile range");
#endif

static const amd_u8 expected_sha256[32] =
    AMD_NAVI31_DMA_STAGE_PROFILE_SHA256_BYTES;

static int source_mapped;
static int stage_write_mapped;
static driver_dma_buffer_t staged_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static amd_u32 staged_sysdrv_size;
static amd_u32 staged_sos_size;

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
        log_value("amd-navi31-psp-dma-stage: exact 1002:744C PCI capability rejected",
                  1U);
        return 0;
    }

    if (syscall3(SYS_FIRMWARE_BLOB_INFO, AMD_NAVI31_FIRMWARE_CAP,
                 (amd_u64)(uintptr_t)&firmware, sizeof(firmware)) !=
            sizeof(firmware) ||
        firmware.size != sizeof(firmware) || firmware.version != 1U ||
        firmware.reserved != 0U || firmware.reserved1 != 0U ||
        firmware.firmware_id != AMD_NAVI31_DMA_STAGE_PROFILE_FIRMWARE_ID ||
        firmware.byte_size != AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !bytes_equal(firmware.sha256, expected_sha256,
                     sizeof(firmware.sha256))) {
        log_value("amd-navi31-psp-dma-stage: firmware ID/size/SHA256 mismatch",
                  1U);
        return 0;
    }
    return 1;
}

static int bus_master_is_off(void) {
    amd_u32 command = 0U;
    return driver_pci_config_read(AMD_NAVI31_PCI_CAP, 0x04U, 16U,
                                  &command) == 0 &&
           (command & (1U << 2)) == 0U;
}

static int sync_dma_for_device(const driver_dma_buffer_t *buffer,
                               amd_u64 bytes) {
    if (!buffer || !buffer->dma_mapped || !bytes ||
        bytes > buffer->dma_pages * AMD_NAVI31_PAGE_SIZE)
        return -1;
    amd_u64 offset = 0U;
    while (offset < bytes) {
        amd_u64 chunk = bytes - offset;
        if (chunk > KERNEL_DMA_SYNC_MAX_BYTES)
            chunk = KERNEL_DMA_SYNC_MAX_BYTES;
        if (syscall5(SYS_DMA_SYNC, AMD_NAVI31_PCI_CAP, buffer->iova,
                     offset, chunk, DMA_SYNC_FOR_DEVICE) != 0)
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
    if (staged_dma.object_cap != UINT64_MAX &&
        driver_dma_buffer_destroy(AMD_NAVI31_PCI_CAP, &staged_dma) != 0) {
        failed = 1;
    }
    return failed ? -1 : 0;
}

static int prepare_dma_staging(amd_psp_sos_info_t *info) {
    if (!AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_DMA_STAGE_PROFILE_PAGE_COUNT ||
        !profile_capabilities_match() || !bus_master_is_off())
        return -1;

    amd_u64 source_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                    AMD_NAVI31_FIRMWARE_CAP);
    if (source_pages != AMD_NAVI31_DMA_STAGE_PROFILE_PAGE_COUNT ||
        syscall3(SYS_MEMOBJ_MAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA, 0U) != 0) {
        log_value("amd-navi31-psp-dma-stage: source page check or RO map failed",
                  source_pages);
        return -1;
    }
    source_mapped = 1;

    const amd_u8 *source =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_SOURCE_VA;
    if (amd_psp_parse_v2_0(source,
                           AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES,
                           info) != 0) {
        log_value("amd-navi31-psp-dma-stage: source PSP SOS profile invalid", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (!info->sysdrv.size_bytes || !info->sos.size_bytes ||
        (amd_u64)info->sysdrv.size_bytes > AMD_NAVI31_PSP_SLOT_BYTES ||
        (amd_u64)info->sos.size_bytes > AMD_NAVI31_PSP_SLOT_BYTES ||
        (amd_u64)info->sysdrv.size_bytes > 0xFFFFFFFFULL ||
        (amd_u64)info->sos.size_bytes > 0xFFFFFFFFULL) {
        log_value("amd-navi31-psp-dma-stage: component size cannot be encoded",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    driver_dma_buffer_init(&staged_dma);
    if (driver_dma_buffer_create_cpu_ex(
            AMD_NAVI31_BROKER_CAP, AMD_NAVI31_PCI_CAP,
            AMD_NAVI31_STAGE_READ_VA,
            AMD_NAVI31_DMA_BUFFER_PAGES,
            AMD_NAVI31_DMA_ALIGNMENT_PAGES, 0U,
            AMD_NAVI31_DMA_BUFFER_PAGES, 0U,
            &staged_dma) != 0 ||
        staged_dma.object_cap >= CAP_HANDLE_LIMIT ||
        syscall1(SYS_MEMOBJ_GET_PAGES, staged_dma.object_cap) !=
            AMD_NAVI31_DMA_BUFFER_PAGES) {
        log_value("amd-navi31-psp-dma-stage: broker object page count mismatch",
                  AMD_NAVI31_DMA_BUFFER_PAGES);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) != 0) {
        log_value("amd-navi31-psp-dma-stage: writable staging map failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 1;

    amd_u8 *destination =
        (amd_u8 *)(uintptr_t)AMD_NAVI31_STAGE_WRITE_VA;
    const amd_u64 allocation_bytes =
        AMD_NAVI31_DMA_BUFFER_PAGES * AMD_NAVI31_PAGE_SIZE;
    zero_bytes(destination, allocation_bytes);
    copy_bytes(destination,
               source + info->sysdrv.absolute_offset_bytes,
               info->sysdrv.size_bytes);
    copy_bytes(destination + AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES,
               source + info->sos.absolute_offset_bytes,
               info->sos.size_bytes);
    if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                 AMD_NAVI31_STAGE_WRITE_VA) != 0) {
        log_value("amd-navi31-psp-dma-stage: writable alias removal failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    stage_write_mapped = 0;

    /* alignment_pages=256 makes driver_dma.h use
     * SYS_DMA_MAP_AUTO_ALIGNED with a 1 MiB IOVA alignment. */
    if (driver_dma_buffer_map_direction_ex(
            &staged_dma, AMD_NAVI31_PCI_CAP, DRIVER_DMA_TO_DEVICE,
            AMD_NAVI31_DMA_ADDRESS_BITS) != 0 || !bus_master_is_off() ||
        (staged_dma.iova & (AMD_NAVI31_PSP_SLOT_BYTES - 1U)) != 0U ||
        staged_dma.iova > ((1ULL << AMD_NAVI31_DMA_ADDRESS_BITS) -
                           allocation_bytes)) {
        log_value("amd-navi31-psp-dma-stage: read-only IOMMU map or BME check failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }
    if (driver_dma_buffer_seal_writes(&staged_dma) != 0) {
        log_value("amd-navi31-psp-dma-stage: object write seal failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) == 0) {
        stage_write_mapped = 1;
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                     AMD_NAVI31_STAGE_WRITE_VA) == 0)
            stage_write_mapped = 0;
        log_value("amd-navi31-psp-dma-stage: write map succeeded after object seal",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    const amd_u8 *staged =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_STAGE_READ_VA;
    if (!bytes_equal(source + info->sysdrv.absolute_offset_bytes, staged,
                     info->sysdrv.size_bytes) ||
        !bytes_equal(source + info->sos.absolute_offset_bytes,
                     staged + AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES,
                     info->sos.size_bytes)) {
        log_value("amd-navi31-psp-dma-stage: staged PSP SOS copy mismatch", 1U);
        (void)release_partial_stage();
        return -1;
    }
    for (amd_u64 index = info->sysdrv.size_bytes;
         index < AMD_NAVI31_PSP_SLOT_BYTES; ++index) {
        if (staged[index] != 0U) {
            log_value("amd-navi31-psp-dma-stage: nonzero SysDrv slot padding",
                      index);
            (void)release_partial_stage();
            return -1;
        }
    }
    for (amd_u64 index = AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES +
                             info->sos.size_bytes;
         index < allocation_bytes; ++index) {
        if (staged[index] != 0U) {
            log_value("amd-navi31-psp-dma-stage: nonzero SOS slot padding",
                      index);
            (void)release_partial_stage();
            return -1;
        }
    }

    if (sync_dma_for_device(
            &staged_dma, allocation_bytes) != 0 || !bus_master_is_off()) {
        log_value("amd-navi31-psp-dma-stage: DMA sync or final BME check failed",
                  1U);
        (void)release_partial_stage();
        return -1;
    }

    if (syscall2(SYS_MEMOBJ_UNMAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA) != 0) {
        log_value("amd-navi31-psp-dma-stage: source firmware unmap failed", 1U);
        (void)release_partial_stage();
        return -1;
    }
    source_mapped = 0;

    return 0;
}

static int valid_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == AMD_NAVI31_DMA_STAGE_REQUEST_LABEL &&
        message->data[0] == AMD_NAVI31_DMA_STAGE_PROTOCOL_VERSION &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void fill_reply(ipc_msg_t *message, amd_u32 status) {
    message->label = AMD_NAVI31_DMA_STAGE_REPLY_LABEL;
    message->data[0] =
        ((amd_u64)AMD_NAVI31_DMA_STAGE_PROTOCOL_VERSION << 32) | status;
    /* data[1] is the aligned slot-0 base; slot 1 is base + 1 MiB.
     * data[2] packs SysDrv size in low32 and SOS size in high32. */
    message->data[1] = status == 0U ? staged_dma.iova : 0U;
    message->data[2] = status == 0U
        ? ((amd_u64)staged_sos_size << 32) | staged_sysdrv_size : 0U;
    /* The root retains a sealed DMA lease; the recipient receives CAP_READ. */
    message->cap_handle = status == 0U
        ? (int32_t)staged_dma.object_cap : -1;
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
            log_value("amd-navi31-psp-dma-stage: private endpoint reply failed",
                      1U);
    }
}

void _start(void) {
    if (!AMD_NAVI31_DMA_STAGE_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_DMA_STAGE_PROFILE_PAGE_COUNT) {
        log_value("amd-navi31-psp-dma-stage: compile-only profile refuses runtime",
                  1U);
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    amd_psp_sos_info_t info = {0};
    if (prepare_dma_staging(&info) != 0) {
        (void)release_partial_stage();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    log_value("amd-navi31-psp-dma-stage: sealed read-only DMA lease prepared",
              AMD_NAVI31_DMA_STAGE_PROFILE_FIRMWARE_ID);
    log_value("amd-navi31-psp-dma-stage: recipient capability rights",
              CAP_READ);
    staged_sysdrv_size = info.sysdrv.size_bytes;
    staged_sos_size = info.sos.size_bytes;
    log_value("amd-navi31-psp-dma-stage: SysDrv slot IOVA",
              staged_dma.iova);
    log_value("amd-navi31-psp-dma-stage: SysDrv slot offset/bytes",
              ((amd_u64)0U << 32) | info.sysdrv.size_bytes);
    log_value("amd-navi31-psp-dma-stage: SysDrv version",
              info.sysdrv.version);
    log_value("amd-navi31-psp-dma-stage: SOS slot IOVA",
              staged_dma.iova + AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES);
    log_value("amd-navi31-psp-dma-stage: SOS slot offset/bytes",
              ((amd_u64)AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES << 32) |
                  info.sos.size_bytes);
    log_value("amd-navi31-psp-dma-stage: SOS version", info.sos.version);
    log_value("amd-navi31-psp-dma-stage: PSP v2 descriptor count",
              info.descriptor_count);
    log_value("amd-navi31-psp-dma-stage: no MMIO/BME/PSP command/start", 1U);
    serve_staged_firmware();
}
