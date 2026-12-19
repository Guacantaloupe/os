/*
 * Opt-in Navi 31 PSP 13.0.0 SOS boot-stage planner.
 *
 * This service extends the existing read-only DMA staging slice with exact
 * kernel observations and the exact upstream boot sequence:
 *
 *  - SYS_DEVICE_DMA_VERIFY proves that the aligned IOVA belongs to a live,
 *    exact-device, read-only mapping of this sealed MemoryObject.
 *  - SYS_AMD_PSP_MAILBOX_READ observes only the four pinned MP0 SMN C2PMSG
 *    status/command dwords through the kernel's BAR5 allowlist.
 *  - SYS_AMD_GART_GEOMETRY revalidates that lease and may read two fixed BAR5
 *    identity/VRAM dwords. Its GART geometry remains blocked and diagnostic.
 *
 * It then computes the upstream SysDrv-then-SOS sequence, command values,
 * register offsets, address units, and bounded wait budget. It deliberately
 * does not execute that sequence: the IOVA is an IOMMU DMA address, not a
 * proven PSP-visible GPU MC firmware-primary address, and this kernel has no
 * Navi 31 GPU ownership/reset or Bus Master transition authority. No PCI
 * write, MMIO write, Bus Master enable, reset, PSP command, or PSP start is
 * performed. A successful run proves preparation only; it must never be
 * reported as a PSP or GPU boot.
 */

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_pci.h"
#include "amd_navi31_psp_boot.h"
#include "amd_navi31_psp_boot_profile.h"

#define AMD_NAVI31_PCI_CAP 0U
#define AMD_NAVI31_BROKER_CAP 1U
#define AMD_NAVI31_FIRMWARE_CAP 2U
#define AMD_NAVI31_ENDPOINT_CAP 3U

#define AMD_NAVI31_SOURCE_VA 0x50000000ULL
#define AMD_NAVI31_STAGE_WRITE_VA 0x51000000ULL
#define AMD_NAVI31_STAGE_READ_VA 0x52000000ULL
/* Navi 31's pinned GFX11 GMC path requires a 44-bit DMA mask. The GART PTE
 * address field is wider, but that does not widen the GPU DMA aperture. */
#define AMD_NAVI31_DMA_ADDRESS_BITS 44U
#define AMD_NAVI31_PAGE_SIZE 4096U
#define AMD_NAVI31_MAX_FIRMWARE_BYTES AMD_NAVI31_PSP_MAX_FIRMWARE_BYTES
#define AMD_NAVI31_PSP_SLOT_BYTES (1ULL << 20)
#define AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES AMD_NAVI31_PSP_SLOT_BYTES
#define AMD_NAVI31_DMA_BUFFER_PAGES \
    AMD_NAVI31_BOOT_PROFILE_BUFFER_PAGE_COUNT
#define AMD_NAVI31_DMA_ALIGNMENT_PAGES 256U

#define AMD_NAVI31_BOOT_REQUEST_LABEL 0x4F53414D50534230ULL
#define AMD_NAVI31_BOOT_REPLY_LABEL   0x4F53414D50534231ULL
#define AMD_NAVI31_BOOT_PROTOCOL_VERSION 1U

typedef unsigned char amd_u8;
typedef unsigned short amd_u16;
typedef unsigned int amd_u32;
typedef unsigned long long amd_u64;

#include "amd_navi31_psp_layout.h"

_Static_assert(AMD_NAVI31_DMA_BUFFER_PAGES ==
                   (2U * AMD_NAVI31_PSP_SLOT_BYTES / AMD_NAVI31_PAGE_SIZE),
               "Navi 31 PSP boot buffer must contain two 1 MiB slots");
_Static_assert(AMD_NAVI31_DMA_ALIGNMENT_PAGES ==
                   (AMD_NAVI31_PSP_SLOT_BYTES / AMD_NAVI31_PAGE_SIZE),
               "Navi 31 PSP boot IOVA alignment must be 1 MiB");
_Static_assert(AMD_NAVI31_PSP_SLOT_BYTES <= 0xFFFFFFFFULL,
               "Navi 31 PSP reply sizes must fit uint32 fields");
_Static_assert(AMD_NAVI31_PSP_BOOTLOADER_TOTAL_WAIT_US <= 1000000U,
               "PSP bootloader observation must stay under one second");
_Static_assert(AMD_NAVI31_PSP_SOS_HANDSHAKE_DELAY_US +
                       AMD_NAVI31_PSP_SOS_ALIVE_WAIT_US <= 1000000U,
               "PSP SOS observation must stay under one second");

#if AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES == 0U
_Static_assert(AMD_NAVI31_BOOT_PROFILE_PAGE_COUNT == 0U,
               "compile-only profile must not claim firmware pages");
#else
_Static_assert(AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES >=
                   AMD_NAVI31_PSP_V2_HEADER_BYTES &&
                   AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES <=
                       AMD_NAVI31_MAX_FIRMWARE_BYTES,
               "Navi 31 PSP boot profile has an unsupported size");
_Static_assert(AMD_NAVI31_BOOT_PROFILE_PAGE_COUNT ==
                   (AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES +
                    AMD_NAVI31_PAGE_SIZE - 1U) / AMD_NAVI31_PAGE_SIZE,
               "Navi 31 PSP boot page count does not match exact size");
_Static_assert(AMD_NAVI31_BOOT_PROFILE_FIRMWARE_ID >= 0x4A000000U &&
                   AMD_NAVI31_BOOT_PROFILE_FIRMWARE_ID <= 0x4AFFFFFFU,
               "Navi 31 PSP boot firmware ID is outside the AMD profile range");
#endif

static const amd_u8 expected_sha256[32] =
    AMD_NAVI31_BOOT_PROFILE_SHA256_BYTES;

static int source_mapped;
static int stage_write_mapped;
static driver_dma_buffer_t staged_dma = DRIVER_DMA_BUFFER_INITIALIZER;
static amd_u32 staged_sysdrv_size;
static amd_u32 staged_sos_size;
static amd_u32 observed_c2pmsg_35;
static amd_u32 observed_c2pmsg_36;
static amd_u32 observed_c2pmsg_58;
static amd_u32 observed_c2pmsg_81;
/* 0=unknown, 1=running SOS matches the pinned descriptor, 2=mismatch. */
static amd_u32 sos_version_match_status;
static amd_u32 boot_blockers =
    AMD_NAVI31_PSP_BOOT_BLOCKED_REQUIRED;
static int mailbox_observed;
/* 0=ready, 1=timed out, 2=read failure, 3=not observed. */
static amd_u32 bootloader_wait_status = 3U;
static amd_u32 sos_alive;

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
        log_value("amd-navi31-psp-boot: exact 1002:744C PCI capability rejected",
                  1U);
        return 0;
    }

    if (syscall3(SYS_FIRMWARE_BLOB_INFO, AMD_NAVI31_FIRMWARE_CAP,
                 (amd_u64)(uintptr_t)&firmware, sizeof(firmware)) !=
            sizeof(firmware) ||
        firmware.size != sizeof(firmware) || firmware.version != 1U ||
        firmware.reserved != 0U || firmware.reserved1 != 0U ||
        firmware.firmware_id != AMD_NAVI31_BOOT_PROFILE_FIRMWARE_ID ||
        firmware.byte_size != AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES ||
        !bytes_equal(firmware.sha256, expected_sha256,
                     sizeof(firmware.sha256))) {
        log_value("amd-navi31-psp-boot: firmware ID/size/SHA256 mismatch", 1U);
        return 0;
    }
    return 1;
}

static int read_pci_command(amd_u32 *command_out) {
    if (!command_out) return -1;
    return driver_pci_config_read(AMD_NAVI31_PCI_CAP, 0x04U, 16U,
                                  command_out);
}

static int bus_master_is_off(void) {
    amd_u32 command = 0U;
    return read_pci_command(&command) == 0 && (command & (1U << 2)) == 0U;
}

static int memory_decode_is_on(void) {
    amd_u32 command = 0U;
    return read_pci_command(&command) == 0 && (command & (1U << 1)) != 0U;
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

static int read_psp_mailbox(amd_u32 selector, amd_u32 *value_out) {
    if (!value_out) return -1;
    amd_u32 value = 0U;
    if (syscall3(SYS_AMD_PSP_MAILBOX_READ, AMD_NAVI31_PCI_CAP, selector,
                 (amd_u64)(uintptr_t)&value) != 0)
        return -1;
    *value_out = value;
    return 0;
}

/* Query the kernel-owned Navi 31 observation path after the exact sealed DMA
 * lease has been verified. This is diagnostic only: an older kernel, MSE-off,
 * or unavailable GMC/GART fields never changes the PSP staging result and
 * this caller never enables PCI decode or Bus Master. */
static void observe_amd_gart_geometry(void) {
    kernel_abi_info_t abi = {0};
    const amd_u64 copied = syscall2(
        SYS_ABI_INFO, (amd_u64)(uintptr_t)&abi, sizeof(abi));
    if (copied != sizeof(abi) || abi.size != sizeof(abi) ||
        abi.abi_major != KERNEL_ABI_MAJOR ||
        abi.architecture != KERNEL_ABI_ARCH_X86_64 || abi.reserved != 0U ||
        (abi.features & KERNEL_ABI_FEATURE_AMD_GART_GEOMETRY) == 0U) {
        log_value("amd-navi31-psp-boot: GART query ABI feature unavailable",
                  KERNEL_ABI_FEATURE_AMD_GART_GEOMETRY & ~abi.features);
        return;
    }

    kernel_amd_gart_geometry_v1_t query = {0};
    const amd_u64 query_bytes = syscall6(
        SYS_AMD_GART_GEOMETRY, AMD_NAVI31_PCI_CAP,
        staged_dma.object_cap, staged_dma.iova,
        AMD_NAVI31_DMA_BUFFER_PAGES,
        (amd_u64)(uintptr_t)&query, sizeof(query));
    if (query_bytes != sizeof(query) || query.size != sizeof(query) ||
        query.version != 1U) {
        log_value("amd-navi31-psp-boot: GART observation unavailable",
                  query_bytes);
        return;
    }

    log_value("amd-navi31-psp-boot: GART query status", query.status);
    log_value("amd-navi31-psp-boot: GART query blockers", query.blockers);
    log_value("amd-navi31-psp-boot: GART query valid fields",
              query.valid_fields);
    log_value("amd-navi31-psp-boot: GART PCI command", query.pci_command);
    log_value("amd-navi31-psp-boot: BAR5 reads", query.bar_mmio_reads);
    log_value("amd-navi31-psp-boot: IP discovery version",
              query.ip_discovery_version);
    log_value("amd-navi31-psp-boot: RCC VRAM capacity MiB",
              query.rcc_config_memsize);
}

/* Hard cap: 10 retries x 20 ms = 200 ms, matching the MP0 13.0.0
 * psp_v13_0_wait_for_bootloader() retry count and the v13 psp_wait_for()
 * 20000 us timeout. Each retry is observed as bounded 100 us slices. */
static int wait_bootloader_ready(amd_u32 *last_value_out) {
    if (!last_value_out) return -1;
    amd_u32 value = 0U;
    for (amd_u32 retry = 0U;
         retry < AMD_NAVI31_PSP_BOOTLOADER_RETRY_COUNT; ++retry) {
        for (amd_u32 poll = 0U;
             poll < AMD_NAVI31_PSP_POLLS_PER_RETRY; ++poll) {
            if (read_psp_mailbox(KERNEL_AMD_PSP_MAILBOX_C2PMSG_35,
                                 &value) != 0)
                return -1;
            if (value == AMD_NAVI31_PSP_BOOTLOADER_READY_MASK) {
                *last_value_out = value;
                return 0;
            }
            if (syscall1(SYS_CLOCK_STALL_US,
                         AMD_NAVI31_PSP_POLL_STALL_US) != 0)
                return -1;
        }
    }
    *last_value_out = value;
    return 1;
}

/* Read-only observation. It never writes C2PMSG_36/35, never enables Bus
 * Master, and never resets the PSP. A read failure leaves the execution gate
 * closed and records the exact blocker. */
static void observe_psp_mailbox(amd_u32 expected_sos_version) {
    if (!bus_master_is_off() || !memory_decode_is_on()) {
        boot_blockers |= AMD_NAVI31_PSP_BOOT_BLOCKED_MAILBOX_OBSERVATION;
        return;
    }
    if (read_psp_mailbox(KERNEL_AMD_PSP_MAILBOX_C2PMSG_81,
                         &observed_c2pmsg_81) != 0 ||
        read_psp_mailbox(KERNEL_AMD_PSP_MAILBOX_C2PMSG_58,
                         &observed_c2pmsg_58) != 0 ||
        read_psp_mailbox(KERNEL_AMD_PSP_MAILBOX_C2PMSG_36,
                         &observed_c2pmsg_36) != 0) {
        boot_blockers |= AMD_NAVI31_PSP_BOOT_BLOCKED_MAILBOX_OBSERVATION;
        return;
    }
    sos_alive = observed_c2pmsg_81 != 0U ? 1U : 0U;
    if (sos_alive) {
        /* Upstream skips the load path when SOS is already alive. In that
         * state C2PMSG_35 readiness is irrelevant; compare the live version
         * against the parsed PSP v2 SOS descriptor and report observation
         * only. This does not authorize or imply that this service started it. */
        sos_version_match_status =
            observed_c2pmsg_58 == expected_sos_version ? 1U : 2U;
        bootloader_wait_status = 4U; /* skipped: SOS already alive */
        if (sos_version_match_status == 2U)
            boot_blockers |=
                AMD_NAVI31_PSP_BOOT_BLOCKED_RUNNING_SOS_VERSION_MISMATCH;
        mailbox_observed = 1;
        return;
    }

    const int wait_status = wait_bootloader_ready(&observed_c2pmsg_35);
    bootloader_wait_status =
        wait_status == 0 ? 0U : (wait_status < 0 ? 2U : 1U);
    if (wait_status != 0) {
        boot_blockers |= AMD_NAVI31_PSP_BOOT_BLOCKED_BOOTLOADER_NOT_READY;
        if (wait_status < 0)
            boot_blockers |= AMD_NAVI31_PSP_BOOT_BLOCKED_MAILBOX_OBSERVATION;
    }
    mailbox_observed = 1;
}

/* Remove the temporary writable alias, explicit DMA lease, CPU alias, source
 * map, and object authority. The kernel keeps pages pinned if an unmap or
 * revocation cannot prove the requester is quiesced. */
static int release_partial_boot(void) {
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

static int prepare_boot_stage(amd_psp_sos_info_t *info) {
    if (!info || !AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_BOOT_PROFILE_PAGE_COUNT ||
        !profile_capabilities_match() || !bus_master_is_off())
        return -1;

    amd_u64 source_pages = syscall1(SYS_MEMOBJ_GET_PAGES,
                                    AMD_NAVI31_FIRMWARE_CAP);
    if (source_pages != AMD_NAVI31_BOOT_PROFILE_PAGE_COUNT ||
        syscall3(SYS_MEMOBJ_MAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA, 0U) != 0) {
        log_value("amd-navi31-psp-boot: source page check or RO map failed",
                  source_pages);
        return -1;
    }
    source_mapped = 1;

    const amd_u8 *source =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_SOURCE_VA;
    if (amd_psp_parse_v2_0(source,
                           AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES,
                           info) != 0) {
        log_value("amd-navi31-psp-boot: source PSP SOS profile invalid", 1U);
        (void)release_partial_boot();
        return -1;
    }
    if (!info->sysdrv.size_bytes || !info->sos.size_bytes ||
        (amd_u64)info->sysdrv.size_bytes > AMD_NAVI31_PSP_SLOT_BYTES ||
        (amd_u64)info->sos.size_bytes > AMD_NAVI31_PSP_SLOT_BYTES ||
        (amd_u64)info->sysdrv.size_bytes > 0xFFFFFFFFULL ||
        (amd_u64)info->sos.size_bytes > 0xFFFFFFFFULL) {
        log_value("amd-navi31-psp-boot: component size cannot be encoded", 1U);
        (void)release_partial_boot();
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
        log_value("amd-navi31-psp-boot: broker object page count mismatch",
                  AMD_NAVI31_DMA_BUFFER_PAGES);
        (void)release_partial_boot();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) != 0) {
        log_value("amd-navi31-psp-boot: writable staging map failed", 1U);
        (void)release_partial_boot();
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
        log_value("amd-navi31-psp-boot: writable alias removal failed", 1U);
        (void)release_partial_boot();
        return -1;
    }
    stage_write_mapped = 0;

    /* alignment_pages=256 makes driver_dma.h use SYS_DMA_MAP_AUTO_ALIGNED
     * with a 1 MiB IOVA alignment. */
    if (driver_dma_buffer_map_direction_ex(
            &staged_dma, AMD_NAVI31_PCI_CAP, DRIVER_DMA_TO_DEVICE,
            AMD_NAVI31_DMA_ADDRESS_BITS) != 0 || !bus_master_is_off() ||
        (staged_dma.iova & (AMD_NAVI31_PSP_SLOT_BYTES - 1U)) != 0U ||
        staged_dma.iova > ((1ULL << AMD_NAVI31_DMA_ADDRESS_BITS) -
                           allocation_bytes)) {
        log_value("amd-navi31-psp-boot: read-only IOMMU map or BME check failed",
                  1U);
        (void)release_partial_boot();
        return -1;
    }
    if (driver_dma_buffer_seal_writes(&staged_dma) != 0) {
        log_value("amd-navi31-psp-boot: object write seal failed", 1U);
        (void)release_partial_boot();
        return -1;
    }
    if (syscall3(SYS_MEMOBJ_MAP, staged_dma.object_cap,
                 AMD_NAVI31_STAGE_WRITE_VA, MEMOBJ_MAP_WRITE) == 0) {
        stage_write_mapped = 1;
        if (syscall2(SYS_MEMOBJ_UNMAP, staged_dma.object_cap,
                     AMD_NAVI31_STAGE_WRITE_VA) == 0)
            stage_write_mapped = 0;
        log_value("amd-navi31-psp-boot: write map succeeded after object seal",
                  1U);
        (void)release_partial_boot();
        return -1;
    }

    const amd_u8 *staged =
        (const amd_u8 *)(uintptr_t)AMD_NAVI31_STAGE_READ_VA;
    if (!bytes_equal(source + info->sysdrv.absolute_offset_bytes, staged,
                     info->sysdrv.size_bytes) ||
        !bytes_equal(source + info->sos.absolute_offset_bytes,
                     staged + AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES,
                     info->sos.size_bytes)) {
        log_value("amd-navi31-psp-boot: staged PSP SOS copy mismatch", 1U);
        (void)release_partial_boot();
        return -1;
    }
    for (amd_u64 index = info->sysdrv.size_bytes;
         index < AMD_NAVI31_PSP_SLOT_BYTES; ++index) {
        if (staged[index] != 0U) {
            log_value("amd-navi31-psp-boot: nonzero SysDrv slot padding",
                      index);
            (void)release_partial_boot();
            return -1;
        }
    }
    for (amd_u64 index = AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES +
                             info->sos.size_bytes;
         index < allocation_bytes; ++index) {
        if (staged[index] != 0U) {
            log_value("amd-navi31-psp-boot: nonzero SOS slot padding", index);
            (void)release_partial_boot();
            return -1;
        }
    }

    if (sync_dma_for_device(
            &staged_dma, allocation_bytes) != 0 || !bus_master_is_off()) {
        log_value("amd-navi31-psp-boot: DMA sync or final BME check failed",
                  1U);
        (void)release_partial_boot();
        return -1;
    }
    /* This is the kernel-side proof that the aligned IOVA is a live,
     * exact-device, read-only lease of the sealed object. It is necessary
     * but not sufficient for a PSP firmware-primary address. */
    if (syscall5(SYS_DEVICE_DMA_VERIFY, AMD_NAVI31_PCI_CAP,
                 staged_dma.object_cap, staged_dma.iova,
                 AMD_NAVI31_DMA_BUFFER_PAGES, DMA_DEVICE_READ) != 0) {
        log_value("amd-navi31-psp-boot: live read-only DMA lease not proven", 1U);
        (void)release_partial_boot();
        return -1;
    }
    observe_amd_gart_geometry();

    if (syscall2(SYS_MEMOBJ_UNMAP, AMD_NAVI31_FIRMWARE_CAP,
                 AMD_NAVI31_SOURCE_VA) != 0) {
        log_value("amd-navi31-psp-boot: source firmware unmap failed", 1U);
        (void)release_partial_boot();
        return -1;
    }
    source_mapped = 0;

    return 0;
}

static int valid_request(const ipc_msg_t *message) {
    return message->sender_group_id != 0U &&
        message->label == AMD_NAVI31_BOOT_REQUEST_LABEL &&
        message->data[0] == AMD_NAVI31_BOOT_PROTOCOL_VERSION &&
        !message->data[1] && !message->data[2] &&
        message->cap_handle == -1 && !message->cap_rights &&
        !message->cap_flags && !message->reserved;
}

static void fill_reply(ipc_msg_t *message, amd_u32 status) {
    message->label = AMD_NAVI31_BOOT_REPLY_LABEL;
    message->data[0] =
        ((amd_u64)AMD_NAVI31_BOOT_PROTOCOL_VERSION << 32) | status;
    /* data[1] is the aligned slot-0 IOVA; slot 1 is base + 1 MiB.
     * data[2] packs SysDrv size in low32 and SOS size in high32. The reply
     * reports preparation only, never a completed PSP boot. */
    message->data[1] = status ==
        AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED ? staged_dma.iova : 0U;
    message->data[2] = status ==
        AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED
        ? ((amd_u64)staged_sos_size << 32) | staged_sysdrv_size : 0U;
    message->cap_handle = status ==
        AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED
        ? (int32_t)staged_dma.object_cap : -1;
    message->cap_rights = status ==
        AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED ? CAP_READ : 0U;
    message->cap_flags = status ==
        AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED
        ? IPC_CAP_PRESENT : 0U;
    message->reserved = 0U;
}

static void serve_boot_plan(void) {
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

        amd_u32 status = valid_request(&message)
            ? AMD_NAVI31_PSP_BOOT_STATUS_VALIDATED_BLOCKED : 0U;
        fill_reply(&message, status);
        if (syscall2(SYS_EP_REPLY, AMD_NAVI31_ENDPOINT_CAP,
                     (amd_u64)(uintptr_t)&message) != 0)
            log_value("amd-navi31-psp-boot: private endpoint reply failed", 1U);
    }
}

void _start(void) {
    if (!AMD_NAVI31_BOOT_PROFILE_SIZE_BYTES ||
        !AMD_NAVI31_BOOT_PROFILE_PAGE_COUNT) {
        log_value("amd-navi31-psp-boot: compile-only profile refuses runtime",
                  1U);
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    amd_psp_sos_info_t info = {0};
    if (prepare_boot_stage(&info) != 0) {
        (void)release_partial_boot();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    observe_psp_mailbox(info.sos.version);
    if (!bus_master_is_off()) {
        log_value("amd-navi31-psp-boot: Bus Master changed during observation",
                  1U);
        (void)release_partial_boot();
        (void)syscall1(SYS_THREAD_EXIT, 1U);
        for (;;) { }
    }

    staged_sysdrv_size = info.sysdrv.size_bytes;
    staged_sos_size = info.sos.size_bytes;

    log_value("amd-navi31-psp-boot: staged sealed SysDrv/SOS read-only lease",
              AMD_NAVI31_BOOT_PROFILE_FIRMWARE_ID);
    log_value("amd-navi31-psp-boot: SysDrv slot IOVA", staged_dma.iova);
    log_value("amd-navi31-psp-boot: SysDrv command",
              AMD_NAVI31_PSP_BL_LOAD_SYSDRV);
    log_value("amd-navi31-psp-boot: SOS slot IOVA",
              staged_dma.iova + AMD_NAVI31_PSP_SLOT1_OFFSET_BYTES);
    log_value("amd-navi31-psp-boot: SOS command",
              AMD_NAVI31_PSP_BL_LOAD_SOSDRV);
    log_value("amd-navi31-psp-boot: C2PMSG_36 address shift",
              AMD_NAVI31_PSP_MAILBOX_ADDRESS_SHIFT);
    log_value("amd-navi31-psp-boot: C2PMSG_35 byte offset",
              AMD_NAVI31_PSP_C2PMSG_35_BYTE);
    log_value("amd-navi31-psp-boot: C2PMSG_36 byte offset",
              AMD_NAVI31_PSP_C2PMSG_36_BYTE);
    log_value("amd-navi31-psp-boot: C2PMSG_58 byte offset",
              AMD_NAVI31_PSP_C2PMSG_58_BYTE);
    log_value("amd-navi31-psp-boot: C2PMSG_81 byte offset",
              AMD_NAVI31_PSP_C2PMSG_81_BYTE);
    log_value("amd-navi31-psp-boot: bootloader retries/total usec",
              ((amd_u64)AMD_NAVI31_PSP_BOOTLOADER_RETRY_COUNT << 32) |
                  AMD_NAVI31_PSP_BOOTLOADER_TOTAL_WAIT_US);
    log_value("amd-navi31-psp-boot: mailbox observed",
              mailbox_observed ? 1U : 0U);
    /* 0=ready, 1=timed out, 2=read failure, 3=not observed,
     * 4=skipped because SOS was already alive. */
    log_value("amd-navi31-psp-boot: bootloader wait status",
              bootloader_wait_status);
    log_value("amd-navi31-psp-boot: observed C2PMSG_35", observed_c2pmsg_35);
    log_value("amd-navi31-psp-boot: observed C2PMSG_36", observed_c2pmsg_36);
    log_value("amd-navi31-psp-boot: observed C2PMSG_58", observed_c2pmsg_58);
    log_value("amd-navi31-psp-boot: observed C2PMSG_81", observed_c2pmsg_81);
    log_value("amd-navi31-psp-boot: SOS alive at observation", sos_alive);
    log_value("amd-navi31-psp-boot: expected SOS descriptor version",
              info.sos.version);
    log_value("amd-navi31-psp-boot: SOS version match status",
              sos_version_match_status);
    log_value("amd-navi31-psp-boot: blockers", boot_blockers);
    log_value("amd-navi31-psp-boot: hardware action flags", 0U);
    log_value("amd-navi31-psp-boot: execution gate closed; PSP not started",
              1U);
    serve_boot_plan();
}
