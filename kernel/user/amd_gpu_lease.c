/* AMD-specific device-lease baseline for a future native amdgpu port.
 *
 * This is deliberately not a GPU driver. It establishes the smallest
 * end-to-end, capability-scoped path that native AMDGPU initialization needs:
 * exact PCI identity, the architectural MMIO BAR (BAR5), a broker-backed DMA
 * object in the device's IOMMU domain, and an exact restore of the PCI command
 * bits it temporarily changes. It never enables PCI Bus Master, writes an
 * MMIO register directly, loads firmware, programs a ring, or submits a
 * command. It makes bounded BAR5 observations and asks the kernel to read the
 * fixed IP Discovery TMR through kernel-owned MM_INDEX selector writes. For
 * the exact Navi 31 profile it then decodes the validated IP Discovery v4
 * topology in userspace: IP/GC table headers and checksums, dies, bounded IP
 * records, GC/MMHUB blocks, and a derived GMC view. Parsed bases are never
 * programmed into hardware.
 *
 * Upstream amdgpu takes the register MMIO aperture from PCI BAR5 on Bonaire
 * and newer ASICs (including both profiles below). ROCm's mm* register
 * constants are dword indices and RREG32 addresses rmmio + reg*4.
 */

#include "../include/abi/syscall.h"
#include "driver_dma.h"
#include "driver_mmio.h"
#include "driver_pci.h"

#ifndef AMD_GPU_EXPECTED_DEVICE
#error AMD_GPU_EXPECTED_DEVICE must be supplied by the AMD build
#endif

#define AMD_GPU_VENDOR_ID 0x1002U
#define AMD_GPU_DISPLAY_CLASS 0x030000U
#define AMD_GPU_DEVICE_CAP 0U
#define AMD_GPU_MMIO_CAP 1U
#define AMD_GPU_RCC_MMIO_CAP 2U
#define AMD_GPU_BROKER_CAP 3U

/* BAR5 is amdgpu's rmmio aperture for these profiles. Grant only individual
 * read-only pages containing the two registers used by this stage. */
#define AMD_GPU_MMIO_BAR 5U
#define AMD_GPU_IP_DISCOVERY_REGISTER_INDEX 0x16A00ULL
#define AMD_GPU_IP_DISCOVERY_REGISTER_OFFSET \
    (AMD_GPU_IP_DISCOVERY_REGISTER_INDEX * sizeof(uint32_t))
#define AMD_GPU_IP_DISCOVERY_PAGE_OFFSET 0x5A000ULL
#define AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_INDEX 0xDE3ULL
#define AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_OFFSET \
    (AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_INDEX * sizeof(uint32_t))
#define AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET 0x3000ULL
#define AMD_GPU_MMIO_PAGES 1U
#define AMD_GPU_MMIO_VIRT 0x40000000ULL
#define AMD_GPU_RCC_MMIO_VIRT 0x41000000ULL
#define AMD_GPU_DMA_VIRT 0x30000000ULL
#define AMD_GPU_DMA_PAGES 1U
#define AMD_GPU_DMA_ADDRESS_BITS 48U
#define AMD_GPU_DMA_MAGIC 0x414D444750554C45ULL

#define AMD_GPU_PCI_COMMAND_MEMORY (1U << 1)
#define AMD_GPU_PCI_COMMAND_BUS_MASTER (1U << 2)
#define AMD_GPU_PCI_COMMAND_INTX_DISABLE (1U << 10)
#define AMD_GPU_PCI_COMMAND_MASK \
    (AMD_GPU_PCI_COMMAND_MEMORY | AMD_GPU_PCI_COMMAND_INTX_DISABLE)
#define AMD_GPU_PAGE_SIZE DRIVER_MMIO_PAGE_SIZE
#define AMD_GPU_IP_DISCOVERY_PAGE_INDEX \
    (AMD_GPU_IP_DISCOVERY_PAGE_OFFSET / AMD_GPU_PAGE_SIZE)
#define AMD_GPU_IP_DISCOVERY_REGISTER_IN_PAGE \
    (AMD_GPU_IP_DISCOVERY_REGISTER_OFFSET - AMD_GPU_IP_DISCOVERY_PAGE_OFFSET)
#define AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_INDEX \
    (AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET / AMD_GPU_PAGE_SIZE)
#define AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_IN_PAGE \
    (AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_OFFSET - \
     AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET)
#define AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION 4U

/* Pinned ROCm/amdgpu source: commit
 * f818e1c3fa05eb652ece8680f63a5eae22daadba,
 * drivers/gpu/drm/amd/include/discovery.h and
 * drivers/gpu/drm/amd/amdgpu/amdgpu_discovery.c.
 *
 * The on-disk discovery format is little-endian and packed. These constants
 * mirror only the fields this bounded parser decodes. The IP discovery table
 * (index 0) and GC table (index 1) are the only tables read here. */
#define AMD_GPU_IP_DISCOVERY_TABLE_ID 0U
#define AMD_GPU_GC_TABLE_ID 1U
#define AMD_GPU_IP_DISCOVERY_TOTAL_TABLES 7U
#define AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES 8U
#define AMD_GPU_IP_DISCOVERY_HEADER_BYTES 80U
#define AMD_GPU_IP_DISCOVERY_MAX_DIES 16U
#define AMD_GPU_IP_DISCOVERY_MAX_BLOCKS 64U
#define AMD_GPU_IP_BLOCK_MAX_ADDRESSES 16U
#define AMD_GPU_IP_RECORD_HEADER_BYTES 8U
#define AMD_GPU_IP_DISCOVERY_SIGNATURE 0x53445049U
#define AMD_GPU_GC_TABLE_SIGNATURE 0x4347U
#define AMD_GPU_GC_HWID 11U
#define AMD_GPU_MMHUB_HWID 34U
/* HW_ID_MAX and HWIP_MAX_INSTANCE are from amdgpu_ip.h at the same pinned
 * commit; upstream uses them to skip malformed IP records. */
#define AMD_GPU_HW_ID_MAX 300U
#define AMD_GPU_HWIP_MAX_INSTANCE 48U
#define AMD_GPU_IP_DISCOVERY_V4 4U
#define AMD_GPU_GMC_SELECTION_NONE 0U
#define AMD_GPU_GMC_SELECTION_GMC_V11_0 1U

typedef struct {
    uint16_t device_id;
    uint8_t gfx_major;
    uint8_t gfx_minor;
    uint8_t gfx_revision;
    uint32_t expected_ip_discovery_version;
    uint8_t rmmio_bar;
} amd_gpu_profile_t;

/* Deliberately exact and small. Unknown PCI IDs are rejected even when they
 * share AMD's display class. GFX IP is profile metadata. Both profiles require
 * IP discovery protocol version 4 for this bounded bring-up path; upstream
 * does not define this as a per-device PCI-ID mapping. */
static const amd_gpu_profile_t amd_gpu_profiles[] = {
    {0x73BFU, 10U, 3U, 0U, AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION,
     AMD_GPU_MMIO_BAR},
    {0x744CU, 11U, 0U, 0U, AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION,
     AMD_GPU_MMIO_BAR},
};

static const amd_gpu_profile_t *find_profile(uint16_t device_id) {
    for (size_t i = 0; i < sizeof(amd_gpu_profiles) /
                                sizeof(amd_gpu_profiles[0]); ++i) {
        if (amd_gpu_profiles[i].device_id == device_id)
            return &amd_gpu_profiles[i];
    }
    return 0;
}

/* Decoded directory view of the already checksum-validated binary header.
 * Fields are byte offsets/lengths into the fixed 10 KiB TMR copy. */
typedef struct {
    uint16_t version_major;
    uint16_t version_minor;
    uint32_t binary_size;
    uint32_t directory_offset;
    uint32_t table_count;
    uint32_t directory_end;
} amd_gpu_ip_discovery_binary_view_t;

/* One v4 IP record. Base addresses are kept exactly as upstream publishes
 * them: 32-bit dword addresses, or the low 32 bits of a 64-bit address masked
 * with 0x3FFFFFFF. The high 64-bit address bits are not used by upstream's
 * register-offset tables. */
typedef struct {
    uint16_t hw_id;
    uint8_t instance;
    uint8_t major;
    uint8_t minor;
    uint8_t revision;
    uint8_t variant;
    uint8_t sub_revision;
    uint8_t base_address_64_bit;
    uint8_t num_base_addresses;
    uint8_t reserved[2];
    uint32_t base_address[AMD_GPU_IP_BLOCK_MAX_ADDRESSES];
} amd_gpu_ip_block_t;

/* GMC is not a discovery hardware ID. This is a derived view: upstream selects
 * gmc_v11_0 from GC instance 0 and uses MMHUB instance 0 register bases. */
typedef struct {
    uint8_t present;
    uint8_t selection;
    uint8_t instance;
    uint8_t major;
    uint8_t minor;
    uint8_t revision;
    uint8_t source_gc_instance;
    uint8_t source_mmhub_instance;
    uint8_t num_base_addresses;
    uint8_t reserved[3];
    uint32_t base_address[AMD_GPU_IP_BLOCK_MAX_ADDRESSES];
} amd_gpu_gmc_block_t;

typedef struct {
    uint32_t binary_size;
    uint16_t binary_version_major;
    uint16_t binary_version_minor;
    uint16_t table_version;
    uint16_t table_size;
    uint32_t table_id;
    uint16_t num_dies;
    uint8_t base_address_64_bit;
    uint8_t reserved0;
    uint16_t ip_table_offset;
    uint16_t ip_table_size;
    uint16_t ip_table_checksum;
    uint16_t ip_table_checksum_calculated;
    uint16_t gc_table_offset;
    uint16_t gc_table_size;
    uint16_t gc_table_checksum;
    uint16_t gc_table_checksum_calculated;
    uint16_t gc_table_version_major;
    uint16_t gc_table_version_minor;
    uint32_t gc_table_declared_size;
    uint16_t die_ids[AMD_GPU_IP_DISCOVERY_MAX_DIES];
    uint32_t die_count;
    uint32_t total_records;
    uint32_t skipped_records;
    uint32_t block_count;
    uint32_t gc_count;
    uint32_t mmhub_count;
    int32_t gc_instance_zero;
    int32_t mmhub_instance_zero;
    uint32_t gmc_source_ip_version;
    uint8_t gmc_selection;
    uint8_t reserved1[3];
    amd_gpu_gmc_block_t gmc;
    amd_gpu_ip_block_t blocks[AMD_GPU_IP_DISCOVERY_MAX_BLOCKS];
} amd_gpu_ip_topology_t;

_Static_assert(AMD_GPU_IP_DISCOVERY_HEADER_BYTES == 80U &&
                   AMD_GPU_IP_DISCOVERY_MAX_DIES == 16U &&
                   AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES == 8U &&
                   AMD_GPU_IP_RECORD_HEADER_BYTES == 8U,
               "pinned AMD IP discovery header layout changed");
_Static_assert(AMD_GPU_IP_DISCOVERY_MAX_DIES * 4U + 14U <=
                   AMD_GPU_IP_DISCOVERY_HEADER_BYTES,
               "die_info entries must fit the v4 IP discovery header");
_Static_assert(AMD_GPU_IP_BLOCK_MAX_ADDRESSES <= 255U &&
                   AMD_GPU_IP_DISCOVERY_MAX_BLOCKS > 0U,
               "AMD IP topology bounds must fit the record fields");

_Static_assert(AMD_GPU_EXPECTED_DEVICE > 0 &&
                   AMD_GPU_EXPECTED_DEVICE <= 0xFFFF,
               "AMD GPU device ID must fit the PCI device field");
_Static_assert(AMD_GPU_EXPECTED_DEVICE == 0x73BFU ||
                   AMD_GPU_EXPECTED_DEVICE == 0x744CU,
               "AMD GPU device ID must select an explicitly supported profile");
_Static_assert(AMD_GPU_MMIO_BAR < 6U,
               "AMD GPU rmmio BAR index exceeds the PCI ABI");
_Static_assert((AMD_GPU_IP_DISCOVERY_PAGE_OFFSET % AMD_GPU_PAGE_SIZE) == 0 &&
                   AMD_GPU_IP_DISCOVERY_REGISTER_OFFSET >=
                       AMD_GPU_IP_DISCOVERY_PAGE_OFFSET &&
                   AMD_GPU_IP_DISCOVERY_REGISTER_IN_PAGE + sizeof(uint32_t) <=
                       AMD_GPU_PAGE_SIZE,
               "IP discovery register must fit in the granted BAR5 page");
_Static_assert((AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET %
                    AMD_GPU_PAGE_SIZE) == 0 &&
                   AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_OFFSET >=
                       AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET &&
                   AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_IN_PAGE +
                           sizeof(uint32_t) <= AMD_GPU_PAGE_SIZE,
               "RCC memory-size register must fit in its granted BAR5 page");
_Static_assert(AMD_GPU_IP_DISCOVERY_REGISTER_OFFSET == 0x5A800ULL &&
                   AMD_GPU_IP_DISCOVERY_PAGE_OFFSET == 0x5A000ULL &&
                   AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_OFFSET == 0x378CULL &&
                   AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET == 0x3000ULL,
               "AMD register BAR offsets must match upstream dword indexing");
_Static_assert(AMD_GPU_IP_DISCOVERY_PAGE_INDEX <= UINT32_MAX,
               "IP discovery BAR5 page index exceeds the MMIO ABI");
_Static_assert(AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_INDEX <= UINT32_MAX,
               "RCC BAR5 page index exceeds the MMIO ABI");
_Static_assert(AMD_GPU_MMIO_PAGES > 0 &&
                   AMD_GPU_MMIO_PAGES <= 4096U,
               "AMD GPU BAR5 lease must be a bounded nonzero page count");
_Static_assert(AMD_GPU_DMA_PAGES > 0 &&
                   AMD_GPU_DMA_PAGES <= 16384U,
               "AMD GPU DMA lease must be a bounded nonzero page count");
_Static_assert(AMD_GPU_DMA_ADDRESS_BITS >= 32U &&
                   AMD_GPU_DMA_ADDRESS_BITS <= 48U,
               "AMD GPU DMA address width is outside the IOMMU ABI range");
_Static_assert((AMD_GPU_MMIO_VIRT % AMD_GPU_PAGE_SIZE) == 0 &&
                   AMD_GPU_MMIO_VIRT >= AMD_GPU_PAGE_SIZE,
               "AMD GPU MMIO virtual base must be page aligned");
_Static_assert((AMD_GPU_RCC_MMIO_VIRT % AMD_GPU_PAGE_SIZE) == 0 &&
                   AMD_GPU_RCC_MMIO_VIRT >= AMD_GPU_PAGE_SIZE &&
                   AMD_GPU_RCC_MMIO_VIRT != AMD_GPU_MMIO_VIRT,
               "AMD GPU RCC MMIO virtual base must be distinct and aligned");
_Static_assert((AMD_GPU_DMA_VIRT +
                    (uint64_t)AMD_GPU_DMA_PAGES * AMD_GPU_PAGE_SIZE <=
                AMD_GPU_MMIO_VIRT) ||
                   (AMD_GPU_MMIO_VIRT + AMD_GPU_PAGE_SIZE <=
                    AMD_GPU_DMA_VIRT),
               "AMD GPU DMA and IP discovery virtual ranges must not overlap");
_Static_assert((AMD_GPU_MMIO_VIRT + AMD_GPU_PAGE_SIZE <=
                    AMD_GPU_RCC_MMIO_VIRT) ||
                   (AMD_GPU_RCC_MMIO_VIRT + AMD_GPU_PAGE_SIZE <=
                    AMD_GPU_MMIO_VIRT),
               "AMD GPU MMIO virtual ranges must not overlap");
_Static_assert((AMD_GPU_DMA_VIRT +
                    (uint64_t)AMD_GPU_DMA_PAGES * AMD_GPU_PAGE_SIZE <=
                AMD_GPU_RCC_MMIO_VIRT) ||
                   (AMD_GPU_RCC_MMIO_VIRT + AMD_GPU_PAGE_SIZE <=
                    AMD_GPU_DMA_VIRT),
               "AMD GPU DMA and RCC virtual ranges must not overlap");
_Static_assert((AMD_GPU_DMA_VIRT % AMD_GPU_PAGE_SIZE) == 0 &&
                   AMD_GPU_DMA_VIRT >= AMD_GPU_PAGE_SIZE,
               "AMD GPU DMA virtual base must be page aligned");

static driver_mmio_mapping_t mmio_mapping = DRIVER_MMIO_MAPPING_INITIALIZER;
static driver_mmio_mapping_t rcc_mmio_mapping =
    DRIVER_MMIO_MAPPING_INITIALIZER;
static driver_dma_buffer_t dma_buffer = DRIVER_DMA_BUFFER_INITIALIZER;
static kernel_amd_ip_discovery_tmr_v1_t ip_discovery_tmr;
static amd_gpu_ip_topology_t ip_topology;
static uint16_t pci_command_original;
static int device_claimed;
static int pci_command_saved;
static int dma_object_live;
static int bus_master_anomaly;
static int ip_discovery_validated;

static void log_u64(const char *label, uint64_t value) {
    (void)syscall2(SYS_DEBUG_U64, (uint64_t)(uintptr_t)label, value);
}

static void stop_driver(int status) {
    (void)syscall1(SYS_THREAD_EXIT, (uint64_t)(int64_t)status);
    for (;;) { }
}

static int read_pci_command(uint32_t *command_out) {
    if (!command_out) return -1;
    return driver_pci_config_read(AMD_GPU_DEVICE_CAP, 0x04U, 16U,
                                  command_out);
}

static int mmio_mapping_live(void) {
    return mmio_mapping.object_cap != UINT64_MAX && mmio_mapping.mapped;
}

static int rcc_mmio_mapping_live(void) {
    return rcc_mmio_mapping.object_cap != UINT64_MAX &&
           rcc_mmio_mapping.mapped;
}

static int bus_master_is_off(void) {
    uint32_t command = 0;
    if (read_pci_command(&command) != 0) return 0;
    return (command & AMD_GPU_PCI_COMMAND_BUS_MASTER) == 0;
}

/* The driver never enables Bus Master. If it later observes the bit set, stop
 * the engine and report an anomaly so teardown cannot be reported as clean. */
static int ensure_bus_master_off(void) {
    uint32_t command = 0;
    if (read_pci_command(&command) != 0) return -1;
    if (!(command & AMD_GPU_PCI_COMMAND_BUS_MASTER)) return 0;
    bus_master_anomaly = 1;
    log_u64("amd-gpu-lease: unexpected Bus Master observed", command);
    if (syscall2(SYS_DEVICE_BUS_MASTER, AMD_GPU_DEVICE_CAP, 0U) != 0)
        return -1;
    if (read_pci_command(&command) != 0) return -1;
    if (command & AMD_GPU_PCI_COMMAND_BUS_MASTER) return -1;
    log_u64("amd-gpu-lease: unexpected Bus Master disabled", 1);
    return 0;
}

/* Restore exactly the Memory Space Enable and INTx Disable bits that existed
 * before this driver claimed the function. Only those two bits are writable
 * through SYS_DEVICE_PCI_COMMAND_UPDATE; every other command bit is preserved. */
static int restore_pci_command(void) {
    if (!pci_command_saved) return 0;
    uint32_t current = 0;
    if (read_pci_command(&current) != 0) return -1;
    uint16_t original = pci_command_original & AMD_GPU_PCI_COMMAND_MASK;
    uint16_t actual = (uint16_t)(current & AMD_GPU_PCI_COMMAND_MASK);
    uint16_t set = 0;
    uint16_t clear = 0;
    if ((actual & AMD_GPU_PCI_COMMAND_MEMORY) !=
        (original & AMD_GPU_PCI_COMMAND_MEMORY)) {
        if (original & AMD_GPU_PCI_COMMAND_MEMORY)
            set |= AMD_GPU_PCI_COMMAND_MEMORY;
        else
            clear |= AMD_GPU_PCI_COMMAND_MEMORY;
    }
    if ((actual & AMD_GPU_PCI_COMMAND_INTX_DISABLE) !=
        (original & AMD_GPU_PCI_COMMAND_INTX_DISABLE)) {
        if (original & AMD_GPU_PCI_COMMAND_INTX_DISABLE)
            set |= AMD_GPU_PCI_COMMAND_INTX_DISABLE;
        else
            clear |= AMD_GPU_PCI_COMMAND_INTX_DISABLE;
    }
    if ((set | clear) &&
        driver_pci_command_update(AMD_GPU_DEVICE_CAP, set, clear) != 0)
        return -1;
    if (read_pci_command(&current) != 0) return -1;
    return (current & AMD_GPU_PCI_COMMAND_MASK) == original ? 0 : -1;
}

/* Prepare the desired state for MMIO: memory decode on, INTx masked. The
 * original bits are saved first so a failed update is still restorable. */
static int prepare_pci_command(uint32_t command) {
    pci_command_original = (uint16_t)command;
    pci_command_saved = 1;
    uint16_t set = 0;
    if (!(pci_command_original & AMD_GPU_PCI_COMMAND_MEMORY))
        set |= AMD_GPU_PCI_COMMAND_MEMORY;
    if (!(pci_command_original & AMD_GPU_PCI_COMMAND_INTX_DISABLE))
        set |= AMD_GPU_PCI_COMMAND_INTX_DISABLE;
    if (set &&
        driver_pci_command_update(AMD_GPU_DEVICE_CAP, set, 0U) != 0)
        return -1;
    uint32_t current = 0;
    if (read_pci_command(&current) != 0) return -1;
    /* Desired: memory decode on and INTx disabled (the disable bit is set). */
    return (current & AMD_GPU_PCI_COMMAND_MASK) ==
                   (AMD_GPU_PCI_COMMAND_MEMORY |
                    AMD_GPU_PCI_COMMAND_INTX_DISABLE)
               ? 0 : -1;
}

/* Teardown order is part of the safety contract: stop unexpected Bus Master
 * activity, remove device-visible DMA, remove MMIO, then restore the saved PCI
 * command bits. Every live flag is cleared only after its operation succeeds,
 * so a failure leaves enough state for another release attempt. */
static int release_device(void) {
    int failed = 0;
    if (!device_claimed) return 0;

    if (ensure_bus_master_off() != 0) {
        /* Do not remove DMA translations or PCI decode while Bus Master is
         * unconfirmed. Keep every live resource for a retry or kernel
         * capability teardown instead of performing a partial cleanup. */
        log_u64("amd-gpu-lease: Bus Master stop failed; state retained", 1);
        return -1;
    }
    if (dma_object_live) {
        if (driver_dma_buffer_destroy(AMD_GPU_DEVICE_CAP, &dma_buffer) != 0) {
            log_u64("amd-gpu-lease: DMA buffer teardown failed", 1);
            failed = 1;
        } else {
            dma_object_live = 0;
        }
    }
    if (mmio_mapping_live()) {
        if (driver_mmio_mapping_destroy(&mmio_mapping) != 0) {
            log_u64("amd-gpu-lease: BAR5 unmap failed", 1);
            failed = 1;
        }
    }
    if (rcc_mmio_mapping_live()) {
        if (driver_mmio_mapping_destroy(&rcc_mmio_mapping) != 0) {
            log_u64("amd-gpu-lease: RCC BAR5 unmap failed", 1);
            failed = 1;
        }
    }
    if (restore_pci_command() != 0) {
        log_u64("amd-gpu-lease: PCI command restore failed", 1);
        failed = 1;
    }
    if (bus_master_anomaly) {
        log_u64("amd-gpu-lease: teardown observed a Bus Master anomaly", 1);
        failed = 1;
    }
    if (!bus_master_is_off()) {
        log_u64("amd-gpu-lease: Bus Master is not off at teardown", 1);
        failed = 1;
    }
    return failed ? -1 : 0;
}

static int fail(const char *message) {
    log_u64(message, 1);
    (void)release_device();
    return -1;
}

/* The exact PCI profile admits the device, while the bring-up protocol is
 * constrained to IP discovery version 4. ROCm defines mm* values as dword
 * indices, and RREG32 converts them to BAR byte offsets by multiplying by 4.
 * A mismatch fails closed before any DMA object is prepared. */
static int probe_ip_discovery_version(const amd_gpu_profile_t *profile) {
    if (!profile || !mmio_mapping_live() || mmio_mapping.flags != 0U ||
        mmio_mapping.offset_pages != 0U ||
        mmio_mapping.virtual_base != AMD_GPU_MMIO_VIRT ||
        mmio_mapping.pages != AMD_GPU_MMIO_PAGES ||
        profile->expected_ip_discovery_version !=
            AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION)
        return -1;

    const volatile uint32_t *version_register =
        (const volatile uint32_t *)(uintptr_t)(
            AMD_GPU_MMIO_VIRT + AMD_GPU_IP_DISCOVERY_REGISTER_IN_PAGE);
    uint32_t observed = *version_register;
    log_u64("amd-gpu-lease: live IP discovery version", observed);
    if (observed != profile->expected_ip_discovery_version) {
        log_u64("amd-gpu-lease: IP discovery version mismatch",
                ((uint64_t)profile->expected_ip_discovery_version << 32) |
                    observed);
        return -1;
    }
    ip_discovery_validated = 1;
    return 0;
}

/* Read the same RCC_CONFIG_MEMSIZE value used by upstream discovery before
 * parsing VRAM discovery data. This one-register read is allowed only after
 * the exact profile/version gates and isolated IOMMU DMA mapping are ready.
 * It does not require or trigger firmware, rings, commands, or Bus Master. */
static int read_vram_capacity_mb(const amd_gpu_profile_t *profile,
                                 uint32_t *capacity_mb_out) {
    if (!profile || profile->device_id !=
                        (uint16_t)AMD_GPU_EXPECTED_DEVICE ||
        profile->expected_ip_discovery_version !=
            AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION ||
        !ip_discovery_validated || !capacity_mb_out ||
        !rcc_mmio_mapping_live() ||
        rcc_mmio_mapping.flags != 0U ||
        rcc_mmio_mapping.offset_pages != 0U ||
        rcc_mmio_mapping.virtual_base != AMD_GPU_RCC_MMIO_VIRT ||
        rcc_mmio_mapping.pages != AMD_GPU_MMIO_PAGES ||
        !dma_object_live || !dma_buffer.dma_mapped ||
        dma_buffer.device_cap != AMD_GPU_DEVICE_CAP || !bus_master_is_off())
        return -1;

    const volatile uint32_t *memsize_register =
        (const volatile uint32_t *)(uintptr_t)(
            AMD_GPU_RCC_MMIO_VIRT +
            AMD_GPU_RCC_CONFIG_MEMSIZE_REGISTER_IN_PAGE);
    const uint32_t capacity_mb = *memsize_register;
    /* Upstream interprets zero as system memory and U32_MAX as invalid. These
     * exact discrete-GPU profiles require a positive, available VRAM value. */
    if (capacity_mb == 0U || capacity_mb == UINT32_MAX) {
        log_u64("amd-gpu-lease: invalid RCC VRAM capacity MiB", capacity_mb);
        return -1;
    }
    *capacity_mb_out = capacity_mb;
    log_u64("amd-gpu-lease: RCC VRAM capacity MiB", capacity_mb);
    log_u64("amd-gpu-lease: RCC VRAM capacity bytes",
            (uint64_t)capacity_mb * (1ULL << 20));
    return 0;
}

static uint16_t load_le16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] |
                      ((uint16_t)bytes[1] << 8U));
}

static uint32_t load_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] |
           ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) |
           ((uint32_t)bytes[3] << 24U);
}

static uint64_t load_le64(const uint8_t *bytes) {
    return (uint64_t)load_le32(bytes) |
           ((uint64_t)load_le32(bytes + 4U) << 32U);
}

static int ranges_overlap(uint32_t first_start, uint32_t first_end,
                          uint32_t second_start, uint32_t second_end) {
    return first_start < second_end && second_start < first_end;
}

/* Recheck the fixed IP Discovery binary header and checksum in the consumer,
 * even though the kernel already validated them before copying the snapshot.
 * The returned view describes the bounded directory that the topology parser
 * is allowed to read. */
static int validate_ip_discovery_binary(
    const uint8_t *table, uint32_t table_capacity,
    uint32_t expected_binary_size,
    amd_gpu_ip_discovery_binary_view_t *view_out) {
    if (!table || !view_out ||
        table_capacity != KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ||
        expected_binary_size < 12U ||
        expected_binary_size > table_capacity ||
        load_le32(table) != 0x28211407U ||
        load_le16(table + 10U) != expected_binary_size)
        return -1;

    const uint16_t major = load_le16(table + 4U);
    const uint16_t minor = load_le16(table + 6U);
    uint32_t directory_offset = 12U;
    uint32_t count = AMD_GPU_IP_DISCOVERY_TOTAL_TABLES;
    if (major == 2U) {
        if (expected_binary_size < 16U) return -1;
        directory_offset = 16U;
        count = load_le16(table + 12U);
    } else if (major != 0U && major != 1U) {
        return -1;
    }
    if (count < AMD_GPU_IP_DISCOVERY_TOTAL_TABLES ||
        count > (expected_binary_size - directory_offset) /
                    AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES)
        return -1;
    const uint32_t directory_end =
        directory_offset +
        count * AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES;
    for (uint32_t index = 0U; index < count; ++index) {
        const uint8_t *entry =
            table + directory_offset +
            index * AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES;
        const uint16_t offset = load_le16(entry);
        const uint16_t size = load_le16(entry + 4U);
        if ((!offset && size) ||
            (offset && (offset < directory_end ||
                        offset >= expected_binary_size || !size ||
                        size > expected_binary_size - offset)))
            return -1;
    }

    uint16_t checksum = 0U;
    for (uint32_t byte = 10U; byte < expected_binary_size; ++byte)
        checksum = (uint16_t)(checksum + table[byte]);
    if (checksum != load_le16(table + 8U))
        return -1;

    view_out->version_major = major;
    view_out->version_minor = minor;
    view_out->binary_size = expected_binary_size;
    view_out->directory_offset = directory_offset;
    view_out->table_count = count;
    view_out->directory_end = directory_end;
    return 0;
}

static int get_ip_discovery_table_entry(
    const uint8_t *table, const amd_gpu_ip_discovery_binary_view_t *view,
    uint32_t table_id, uint16_t *offset_out, uint16_t *size_out,
    uint16_t *checksum_out) {
    if (!table || !view || !offset_out || !size_out || !checksum_out ||
        table_id >= view->table_count ||
        view->directory_end > view->binary_size)
        return -1;
    const uint8_t *entry =
        table + view->directory_offset +
        table_id * AMD_GPU_IP_DISCOVERY_TABLE_ENTRY_BYTES;
    *offset_out = load_le16(entry);
    *checksum_out = load_le16(entry + 2U);
    *size_out = load_le16(entry + 4U);
    return 0;
}

static int verify_table_checksum(const uint8_t *table, uint32_t binary_size,
                                 uint32_t offset, uint32_t size,
                                 uint16_t expected,
                                 uint16_t *calculated_out) {
    if (!table || !calculated_out || size == 0U ||
        offset > binary_size || size > binary_size - offset)
        return -1;
    uint16_t checksum = 0U;
    for (uint32_t byte = 0U; byte < size; ++byte)
        checksum = (uint16_t)(checksum + table[offset + byte]);
    *calculated_out = checksum;
    return checksum == expected ? 0 : -1;
}

static void log_ip_block(const amd_gpu_ip_block_t *block) {
    if (!block) return;
    log_u64("amd-gpu-lease: GC/MMHUB IP block hw_id/instance",
            ((uint64_t)block->hw_id << 48U) |
                ((uint64_t)block->instance << 40U));
    log_u64("amd-gpu-lease: GC/MMHUB IP version/variant/subrevision",
            ((uint64_t)block->major << 40U) |
                ((uint64_t)block->minor << 32U) |
                ((uint64_t)block->revision << 24U) |
                ((uint64_t)block->variant << 20U) |
                ((uint64_t)block->sub_revision << 16U) |
                block->num_base_addresses);
    for (uint32_t address = 0U;
         address < block->num_base_addresses; ++address) {
        log_u64("amd-gpu-lease: GC/MMHUB IP base address dword/index",
                ((uint64_t)block->hw_id << 48U) |
                    ((uint64_t)block->instance << 40U) |
                    ((uint64_t)address << 32U) |
                    block->base_address[address]);
    }
}

/* Decode the pinned v4 IP_DISCOVERY table and the GC table header inside the
 * bounded TMR copy. Every count, offset, size, checksum extent, die range and
 * IP record is re-bounded here; nothing outside the validated binary or the
 * individual table slot is read. */
static int parse_ip_discovery_topology(
    const uint8_t *table, uint32_t table_capacity,
    const amd_gpu_ip_discovery_binary_view_t *view,
    amd_gpu_ip_topology_t *topology) {
    if (!table || !view || !topology ||
        table_capacity != KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ||
        view->binary_size < 12U || view->binary_size > table_capacity ||
        view->directory_end > view->binary_size)
        return -1;

    for (uint32_t byte = 0U; byte < sizeof(*topology); ++byte)
        ((uint8_t *)topology)[byte] = 0U;
    topology->gc_instance_zero = -1;
    topology->mmhub_instance_zero = -1;
    topology->gmc_selection = AMD_GPU_GMC_SELECTION_NONE;

    uint16_t ip_offset = 0U, ip_size = 0U, ip_checksum = 0U;
    uint16_t gc_offset = 0U, gc_size = 0U, gc_checksum = 0U;
    if (get_ip_discovery_table_entry(
            table, view, AMD_GPU_IP_DISCOVERY_TABLE_ID,
            &ip_offset, &ip_size, &ip_checksum) != 0 ||
        get_ip_discovery_table_entry(
            table, view, AMD_GPU_GC_TABLE_ID,
            &gc_offset, &gc_size, &gc_checksum) != 0)
        return -1;

    if (!ip_offset || ip_offset >= view->binary_size ||
        ip_size < AMD_GPU_IP_DISCOVERY_HEADER_BYTES ||
        ip_size > view->binary_size - ip_offset)
        return -1;
    const uint8_t *ihdr = table + ip_offset;
    const uint16_t table_version = load_le16(ihdr + 4U);
    const uint16_t table_size = load_le16(ihdr + 6U);
    const uint32_t table_id = load_le32(ihdr + 8U);
    const uint16_t num_dies = load_le16(ihdr + 12U);
    if (load_le32(ihdr) != AMD_GPU_IP_DISCOVERY_SIGNATURE) {
        log_u64("amd-gpu-lease: IP Discovery table signature mismatch",
                load_le32(ihdr));
        return -1;
    }
    if (table_version != AMD_GPU_IP_DISCOVERY_V4) {
        log_u64("amd-gpu-lease: unsupported IP Discovery table version",
                table_version);
        return -1;
    }
    if (table_size < AMD_GPU_IP_DISCOVERY_HEADER_BYTES ||
        table_size > ip_size ||
        table_size > view->binary_size - ip_offset) {
        log_u64("amd-gpu-lease: invalid IP Discovery table size", table_size);
        return -1;
    }
    if (num_dies == 0U || num_dies > AMD_GPU_IP_DISCOVERY_MAX_DIES) {
        log_u64("amd-gpu-lease: invalid IP Discovery die count", num_dies);
        return -1;
    }
    /* discovery.h: for version 4, byte 78 is base_addr_64_bit:1 plus seven
     * reserved bits and byte 79 is reserved. Older union padding is not
     * interpreted because this milestone decodes v4 only. */
    if ((ihdr[78] & 0xFEU) != 0U || ihdr[79] != 0U) {
        log_u64("amd-gpu-lease: invalid IP Discovery v4 reserved bits",
                ((uint32_t)ihdr[78] << 8U) | ihdr[79]);
        return -1;
    }
    const uint8_t base_address_64_bit = (uint8_t)(ihdr[78] & 1U);

    uint16_t ip_checksum_calculated = 0U;
    if (verify_table_checksum(
            table, view->binary_size, ip_offset, table_size,
            ip_checksum, &ip_checksum_calculated) != 0) {
        log_u64("amd-gpu-lease: IP Discovery table checksum mismatch",
                ((uint32_t)ip_checksum << 16U) |
                    ip_checksum_calculated);
        return -1;
    }

    topology->binary_size = view->binary_size;
    topology->binary_version_major = view->version_major;
    topology->binary_version_minor = view->version_minor;
    topology->table_version = table_version;
    topology->table_size = table_size;
    topology->table_id = table_id;
    topology->num_dies = num_dies;
    topology->base_address_64_bit = base_address_64_bit;
    topology->ip_table_offset = ip_offset;
    topology->ip_table_size = ip_size;
    topology->ip_table_checksum = ip_checksum;
    topology->ip_table_checksum_calculated = ip_checksum_calculated;

    log_u64("amd-gpu-lease: IP Discovery table version/size",
            ((uint64_t)table_version << 32U) | table_size);
    log_u64("amd-gpu-lease: IP Discovery dies/base64/table id",
            ((uint64_t)num_dies << 48U) |
                ((uint64_t)base_address_64_bit << 32U) | table_id);
    log_u64("amd-gpu-lease: IP Discovery table checksum expected/actual",
            ((uint64_t)ip_checksum << 16U) | ip_checksum_calculated);

    if (gc_offset != 0U) {
        if (gc_offset >= view->binary_size || gc_size < 12U ||
            gc_size > view->binary_size - gc_offset) {
            log_u64("amd-gpu-lease: invalid GC table size", gc_size);
            return -1;
        }
        const uint8_t *ghdr = table + gc_offset;
        const uint32_t gc_table_id = load_le32(ghdr);
        const uint16_t gc_major = load_le16(ghdr + 4U);
        const uint16_t gc_minor = load_le16(ghdr + 6U);
        const uint32_t gc_declared_size = load_le32(ghdr + 8U);
        if (gc_table_id != AMD_GPU_GC_TABLE_SIGNATURE) {
            log_u64("amd-gpu-lease: GC table signature mismatch",
                    gc_table_id);
            return -1;
        }
        /* Pinned amdgpu_discovery_table_check() uses le16_to_cpu() on the
         * 32-bit GC header size for the checksum extent. Preserve that
         * upstream width while also bounding the full declared size by the
         * validated directory range before reporting it. */
        const uint16_t gc_checksum_size = load_le16(ghdr + 8U);
        if (gc_declared_size < 12U || gc_declared_size > gc_size ||
            gc_checksum_size < 12U ||
            gc_checksum_size > gc_declared_size) {
            log_u64("amd-gpu-lease: invalid GC table checksum size",
                    ((uint64_t)gc_declared_size << 32U) |
                        ((uint64_t)gc_size << 16U) | gc_checksum_size);
            return -1;
        }
        uint16_t gc_checksum_calculated = 0U;
        if (verify_table_checksum(
                table, view->binary_size, gc_offset, gc_checksum_size,
                gc_checksum, &gc_checksum_calculated) != 0) {
            log_u64("amd-gpu-lease: GC table checksum mismatch",
                    ((uint32_t)gc_checksum << 16U) |
                        gc_checksum_calculated);
            return -1;
        }
        topology->gc_table_offset = gc_offset;
        topology->gc_table_size = gc_size;
        topology->gc_table_checksum = gc_checksum;
        topology->gc_table_checksum_calculated = gc_checksum_calculated;
        topology->gc_table_version_major = gc_major;
        topology->gc_table_version_minor = gc_minor;
        topology->gc_table_declared_size = gc_declared_size;
        log_u64("amd-gpu-lease: GC table version major/minor/declared size",
                ((uint64_t)gc_major << 48U) |
                    ((uint64_t)gc_minor << 32U) |
                    (uint64_t)gc_declared_size);
        log_u64("amd-gpu-lease: GC table checksum size", gc_checksum_size);
        log_u64("amd-gpu-lease: GC table checksum expected/actual",
                ((uint64_t)gc_checksum << 16U) | gc_checksum_calculated);
        if (ranges_overlap(ip_offset, (uint32_t)ip_offset + ip_size,
                           gc_offset, (uint32_t)gc_offset + gc_size)) {
            log_u64("amd-gpu-lease: overlapping IP Discovery/GC tables", 1);
            return -1;
        }
    } else {
        /* Upstream tolerates a missing GC table; topology still comes from the
         * IP_DISCOVERY table. Retain that behavior and make it visible. */
        log_u64("amd-gpu-lease: GC discovery table absent", 0);
    }

    const uint32_t ip_table_end = (uint32_t)ip_offset + table_size;
    uint32_t die_start[AMD_GPU_IP_DISCOVERY_MAX_DIES];
    uint32_t die_end[AMD_GPU_IP_DISCOVERY_MAX_DIES];
    uint32_t die_range_count = 0U;
    uint32_t total_records = 0U;

    /* First pass: prove every die and its IP records are inside the IP table,
     * and reject overlapping die ranges, before publishing any block. */
    for (uint32_t die = 0U; die < num_dies; ++die) {
        const uint8_t *die_info = ihdr + 14U + die * 4U;
        const uint16_t die_id = load_le16(die_info);
        const uint16_t die_offset = load_le16(die_info + 2U);
        if (die_id != (uint16_t)die) {
            log_u64("amd-gpu-lease: IP die_info id/index mismatch",
                    ((uint32_t)die_id << 16U) | die);
            return -1;
        }
        if (die_offset <
                (uint32_t)ip_offset + AMD_GPU_IP_DISCOVERY_HEADER_BYTES ||
            die_offset > ip_table_end ||
            ip_table_end - die_offset < 4U) {
            log_u64("amd-gpu-lease: invalid IP die offset", die_offset);
            return -1;
        }
        const uint8_t *dhdr = table + die_offset;
        const uint16_t dhdr_die_id = load_le16(dhdr);
        const uint16_t num_ips = load_le16(dhdr + 2U);
        if (dhdr_die_id != (uint16_t)die) {
            log_u64("amd-gpu-lease: IP die_header id mismatch",
                    ((uint32_t)dhdr_die_id << 16U) | die);
            return -1;
        }
        uint32_t cursor = (uint32_t)die_offset + 4U;
        for (uint32_t ip = 0U; ip < num_ips; ++ip) {
            if (cursor > ip_table_end ||
                ip_table_end - cursor <
                    AMD_GPU_IP_RECORD_HEADER_BYTES) {
                log_u64("amd-gpu-lease: IP record exceeds IP table",
                        ((uint64_t)die << 32U) | ip);
                return -1;
            }
            const uint8_t num_base_address = table[cursor + 3U];
            const uint32_t address_bytes =
                base_address_64_bit ? 8U : 4U;
            const uint32_t record_size =
                AMD_GPU_IP_RECORD_HEADER_BYTES +
                address_bytes * (uint32_t)num_base_address;
            if (record_size > ip_table_end - cursor) {
                log_u64("amd-gpu-lease: IP record base addresses exceed table",
                        ((uint64_t)die << 32U) | ip);
                return -1;
            }
            cursor += record_size;
            ++total_records;
        }
        for (uint32_t previous = 0U; previous < die_range_count;
             ++previous) {
            if (ranges_overlap(
                    die_offset, cursor,
                    die_start[previous], die_end[previous])) {
                log_u64("amd-gpu-lease: overlapping IP die records",
                        ((uint64_t)die << 32U) | previous);
                return -1;
            }
        }
        die_start[die_range_count] = die_offset;
        die_end[die_range_count] = cursor;
        ++die_range_count;
        topology->die_ids[die] = die_id;
        log_u64("amd-gpu-lease: IP die id/offset/num_ips",
                ((uint64_t)die_id << 32U) |
                    ((uint64_t)die_offset << 16U) | num_ips);
    }
    topology->die_count = num_dies;
    topology->total_records = total_records;

    /* Second pass: publish typed blocks. Invalid hardware IDs/instances are
     * skipped exactly as upstream amdgpu_discovery_validate_ip() does, but the
     * record advance still follows the bounded v4 layout. */
    uint32_t skipped_records = 0U;
    for (uint32_t die = 0U; die < num_dies; ++die) {
        const uint8_t *die_info = ihdr + 14U + die * 4U;
        const uint16_t die_offset = load_le16(die_info + 2U);
        const uint8_t *dhdr = table + die_offset;
        const uint16_t num_ips = load_le16(dhdr + 2U);
        uint32_t cursor = (uint32_t)die_offset + 4U;
        for (uint32_t ip = 0U; ip < num_ips; ++ip) {
            const uint8_t *record = table + cursor;
            const uint16_t hw_id = load_le16(record);
            const uint8_t instance = record[2U];
            const uint8_t num_base_address = record[3U];
            const uint8_t major = record[4U];
            const uint8_t minor = record[5U];
            const uint8_t revision = record[6U];
            const uint8_t flags = record[7U];
            const uint32_t address_bytes =
                base_address_64_bit ? 8U : 4U;
            const uint32_t record_size =
                AMD_GPU_IP_RECORD_HEADER_BYTES +
                address_bytes * (uint32_t)num_base_address;
            /* Pass one proved record_size fits inside the IP table. */
            if (hw_id >= AMD_GPU_HW_ID_MAX ||
                instance >= AMD_GPU_HWIP_MAX_INSTANCE) {
                ++skipped_records;
                cursor += record_size;
                continue;
            }
            if (num_base_address > AMD_GPU_IP_BLOCK_MAX_ADDRESSES) {
                log_u64("amd-gpu-lease: IP block address count exceeds bound",
                        ((uint32_t)hw_id << 16U) | num_base_address);
                return -1;
            }
            for (uint32_t block = 0U;
                 block < topology->block_count; ++block) {
                if (topology->blocks[block].hw_id == hw_id &&
                    topology->blocks[block].instance == instance) {
                    log_u64("amd-gpu-lease: duplicate IP block record",
                            ((uint32_t)hw_id << 16U) | instance);
                    return -1;
                }
            }
            if (topology->block_count >=
                AMD_GPU_IP_DISCOVERY_MAX_BLOCKS) {
                log_u64("amd-gpu-lease: IP block count exceeds bound",
                        topology->block_count);
                return -1;
            }
            amd_gpu_ip_block_t *block =
                &topology->blocks[topology->block_count];
            block->hw_id = hw_id;
            block->instance = instance;
            block->major = major;
            block->minor = minor;
            block->revision = revision;
            block->variant = (uint8_t)((flags >> 4U) & 0x0FU);
            block->sub_revision = (uint8_t)(flags & 0x0FU);
            block->base_address_64_bit = base_address_64_bit;
            block->num_base_addresses = num_base_address;
            for (uint32_t address = 0U; address < num_base_address;
                 ++address) {
                if (base_address_64_bit) {
                    const uint64_t value =
                        load_le64(record + 8U + address * 8U);
                    block->base_address[address] =
                        (uint32_t)(value & 0x3FFFFFFFULL);
                } else {
                    block->base_address[address] =
                        load_le32(record + 8U + address * 4U);
                }
            }
            if (hw_id == AMD_GPU_GC_HWID) {
                ++topology->gc_count;
                if (instance == 0U)
                    topology->gc_instance_zero =
                        (int32_t)topology->block_count;
            } else if (hw_id == AMD_GPU_MMHUB_HWID) {
                ++topology->mmhub_count;
                if (instance == 0U)
                    topology->mmhub_instance_zero =
                        (int32_t)topology->block_count;
            }
            ++topology->block_count;
            cursor += record_size;
        }
    }
    topology->skipped_records = skipped_records;

    log_u64("amd-gpu-lease: IP topology records/blocks/skipped",
            ((uint64_t)total_records << 32U) |
                ((uint64_t)topology->block_count << 16U) |
                skipped_records);

    if (topology->gc_count == 0U || topology->gc_instance_zero < 0) {
        log_u64("amd-gpu-lease: no GC instance 0 in IP Discovery", 0);
        return -1;
    }
    if (topology->mmhub_count == 0U ||
        topology->mmhub_instance_zero < 0) {
        log_u64("amd-gpu-lease: no MMHUB instance 0 in IP Discovery", 0);
        return -1;
    }

    /* discovery.h has no GMC hardware-ID record. Upstream selects the GMC
     * software block from GC instance 0 (amdgpu_discovery_set_gmc_ip_blocks)
     * and uses MMHUB instance 0 for its register base. Navi 31's GC 11.0.x
     * therefore selects gmc_v11_0; this is a derived view, not a record. */
    const amd_gpu_ip_block_t *gc_zero =
        &topology->blocks[topology->gc_instance_zero];
    const amd_gpu_ip_block_t *mmhub_zero =
        &topology->blocks[topology->mmhub_instance_zero];
    if (gc_zero->num_base_addresses == 0U ||
        mmhub_zero->num_base_addresses == 0U) {
        log_u64("amd-gpu-lease: GC/MMHUB instance 0 has no register base", 0);
        return -1;
    }
    topology->gmc_source_ip_version =
        ((uint32_t)gc_zero->major << 16U) |
        ((uint32_t)gc_zero->minor << 8U) | gc_zero->revision;
    if (gc_zero->major == 11U && gc_zero->minor == 0U &&
        gc_zero->revision <= 4U) {
        topology->gmc_selection = AMD_GPU_GMC_SELECTION_GMC_V11_0;
    } else {
        log_u64("amd-gpu-lease: GMC selection unsupported for GC version",
                topology->gmc_source_ip_version);
        return -1;
    }
    topology->gmc.present = 1U;
    topology->gmc.selection = topology->gmc_selection;
    topology->gmc.instance = 0U;
    topology->gmc.major = gc_zero->major;
    topology->gmc.minor = gc_zero->minor;
    topology->gmc.revision = gc_zero->revision;
    topology->gmc.source_gc_instance = gc_zero->instance;
    topology->gmc.source_mmhub_instance = mmhub_zero->instance;
    topology->gmc.num_base_addresses = mmhub_zero->num_base_addresses;
    for (uint32_t address = 0U;
         address < topology->gmc.num_base_addresses; ++address)
        topology->gmc.base_address[address] =
            mmhub_zero->base_address[address];

    log_u64("amd-gpu-lease: GMC source GC instance 0 version",
            topology->gmc_source_ip_version);
    log_u64("amd-gpu-lease: GMC derived instance/version/base count",
            ((uint64_t)topology->gmc.instance << 56U) |
                ((uint64_t)topology->gmc.major << 48U) |
                ((uint64_t)topology->gmc.minor << 40U) |
                ((uint64_t)topology->gmc.revision << 32U) |
                ((uint64_t)topology->gmc.num_base_addresses << 16U) |
                topology->gmc.selection);
    for (uint32_t address = 0U;
         address < topology->gmc.num_base_addresses; ++address) {
        log_u64("amd-gpu-lease: GMC derived MMHUB base address dword/index",
                ((uint64_t)address << 32U) |
                    topology->gmc.base_address[address]);
    }
    log_u64("amd-gpu-lease: GMC software IP block gmc_v11_0 selected",
            topology->gmc.selection);

    for (uint32_t block = 0U; block < topology->block_count; ++block) {
        const amd_gpu_ip_block_t *entry = &topology->blocks[block];
        if (entry->hw_id == AMD_GPU_GC_HWID ||
            entry->hw_id == AMD_GPU_MMHUB_HWID)
            log_ip_block(entry);
    }

    log_u64("amd-gpu-lease: IP topology blocks/dies/GC/MMHUB",
            ((uint64_t)topology->block_count << 48U) |
                ((uint64_t)num_dies << 32U) |
                ((uint64_t)topology->gc_count << 16U) |
                topology->mmhub_count);
    return 0;
}

/* The kernel accepts only the fixed default 10 KiB TMR range and returns its
 * typed header plus bytes. If PSP/IFWI is still initializing, retry the
 * kernel's status-only response for up to the upstream two-second window. */
static int read_ip_discovery_tmr(uint32_t vram_capacity_mb) {
    kernel_abi_info_t abi = {0};
    amd_gpu_ip_discovery_binary_view_t binary_view = {0};
    const uint64_t abi_bytes = syscall2(
        SYS_ABI_INFO, (uint64_t)(uintptr_t)&abi, sizeof(abi));
    if (abi_bytes != sizeof(abi) || abi.size != sizeof(abi) ||
        abi.abi_major != KERNEL_ABI_MAJOR ||
        abi.architecture != KERNEL_ABI_ARCH_X86_64 || abi.reserved != 0U ||
        (abi.features & KERNEL_ABI_FEATURE_AMD_IP_DISCOVERY_TMR_READ) == 0U) {
        log_u64("amd-gpu-lease: kernel TMR read ABI unavailable",
                KERNEL_ABI_FEATURE_AMD_IP_DISCOVERY_TMR_READ & ~abi.features);
        return -1;
    }

    for (uint32_t attempt = 0U; attempt < 20000U; ++attempt) {
        for (uint32_t clear = 0U;
             clear < KERNEL_AMD_IP_DISCOVERY_TMR_HEADER_SIZE; ++clear)
            ((volatile uint8_t *)&ip_discovery_tmr)[clear] = 0U;
        const uint64_t copied = syscall6(
            SYS_AMD_IP_DISCOVERY_TMR_READ, AMD_GPU_DEVICE_CAP,
            dma_buffer.object_cap, dma_buffer.iova, dma_buffer.dma_pages,
            (uint64_t)(uintptr_t)&ip_discovery_tmr,
            sizeof(ip_discovery_tmr));
        if (copied == KERNEL_AMD_IP_DISCOVERY_TMR_HEADER_SIZE &&
            ip_discovery_tmr.size == sizeof(ip_discovery_tmr) &&
            ip_discovery_tmr.version == 1U &&
            ip_discovery_tmr.status == KERNEL_AMD_IP_DISCOVERY_TMR_RETRY &&
            ip_discovery_tmr.blockers ==
                KERNEL_AMD_IP_DISCOVERY_TMR_BLOCKED_C2PMSG_NOT_READY) {
            if ((attempt & 15U) == 15U)
                (void)syscall1(SYS_YIELD, 0U);
            (void)syscall1(SYS_CLOCK_STALL_US, 100U);
            continue;
        }
        if (copied != sizeof(ip_discovery_tmr) ||
            ip_discovery_tmr.size != sizeof(ip_discovery_tmr) ||
            ip_discovery_tmr.version != 1U ||
            ip_discovery_tmr.status != KERNEL_AMD_IP_DISCOVERY_TMR_READY)
            return -1;

        const uint32_t required_fields =
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_EXACT_DEVICE |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_SEALED_READ_LEASE |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_PCI_COMMAND |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_MSE_ON |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BME_OFF |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_C2PMSG_READY |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_VRAM_CAPACITY |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_DEFAULT_RANGE |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_HEADER |
            KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_CHECKSUM;
        const uint64_t vram_bytes = (uint64_t)vram_capacity_mb << 20U;
        if ((ip_discovery_tmr.valid_fields & required_fields) !=
                required_fields ||
            ip_discovery_tmr.vendor_id != AMD_GPU_VENDOR_ID ||
            ip_discovery_tmr.device_id !=
                (uint16_t)AMD_GPU_EXPECTED_DEVICE ||
            ip_discovery_tmr.protocol_version !=
                AMD_GPU_REQUIRED_IP_DISCOVERY_VERSION ||
            ip_discovery_tmr.rcc_config_memsize_mb != vram_capacity_mb ||
            ip_discovery_tmr.tmr_size_bytes !=
                KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ||
            ip_discovery_tmr.table_bytes !=
                KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ||
            vram_bytes < 64U * 1024U ||
            ip_discovery_tmr.tmr_offset_bytes != vram_bytes - 64U * 1024U ||
            ip_discovery_tmr.binary_size_bytes < 12U ||
            ip_discovery_tmr.binary_size_bytes >
                KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES ||
            validate_ip_discovery_binary(
                ip_discovery_tmr.table, ip_discovery_tmr.table_bytes,
                ip_discovery_tmr.binary_size_bytes,
                &binary_view) != 0)
            return -1;

        log_u64("amd-gpu-lease: IP Discovery TMR offset",
                ip_discovery_tmr.tmr_offset_bytes);
        log_u64("amd-gpu-lease: IP Discovery TMR bytes / binary size",
                ((uint64_t)ip_discovery_tmr.tmr_size_bytes << 32U) |
                    ip_discovery_tmr.binary_size_bytes);
        log_u64("amd-gpu-lease: validated IP Discovery checksum/signature",
                ip_discovery_tmr.table_bytes);
        if (parse_ip_discovery_topology(
                ip_discovery_tmr.table, ip_discovery_tmr.table_bytes,
                &binary_view, &ip_topology) != 0) {
            log_u64("amd-gpu-lease: IP Discovery topology parse failed", 1);
            return -1;
        }
        return 0;
    }

    log_u64("amd-gpu-lease: IP Discovery TMR still blocked; retryable C2PMSG",
            ip_discovery_tmr.c2pmsg_33);
    return 1;
}

static int run_lease(void) {
    kernel_device_info_t info = {0};
    uint32_t vram_capacity_mb = 0;
    const amd_gpu_profile_t *profile =
        find_profile((uint16_t)AMD_GPU_EXPECTED_DEVICE);
    driver_mmio_mapping_init(&mmio_mapping);
    driver_mmio_mapping_init(&rcc_mmio_mapping);
    driver_dma_buffer_init(&dma_buffer);

    if (!profile)
        return fail("amd-gpu-lease: unsupported compiled AMD profile");

    if (driver_pci_get_info(AMD_GPU_DEVICE_CAP, &info) != 0)
        return fail("amd-gpu-lease: Device info query failed");
    if (info.size < sizeof(info) ||
        info.vendor_id != AMD_GPU_VENDOR_ID ||
        info.device_id != (uint16_t)AMD_GPU_EXPECTED_DEVICE ||
        info.class_code != AMD_GPU_DISPLAY_CLASS) {
        log_u64("amd-gpu-lease: unexpected identity",
                ((uint64_t)info.vendor_id << 48) |
                ((uint64_t)info.device_id << 32) | info.class_code);
        return fail("amd-gpu-lease: refusing a non-bound AMD display device");
    }

    log_u64("amd-gpu-lease: vendor/device",
            (uint64_t)info.vendor_id | ((uint64_t)info.device_id << 16));
    log_u64("amd-gpu-lease: subsystem vendor/device",
            (uint64_t)info.subsystem_vendor_id |
                ((uint64_t)info.subsystem_device_id << 16));
    log_u64("amd-gpu-lease: class/revision",
            ((uint64_t)info.class_code << 8) | info.revision);
    log_u64("amd-gpu-lease: exact PCI profile", profile->device_id);
    log_u64("amd-gpu-lease: expected GFX IP version",
            ((uint64_t)profile->gfx_major << 16) |
                ((uint64_t)profile->gfx_minor << 8) |
                profile->gfx_revision);
    log_u64("amd-gpu-lease: expected IP discovery version",
            profile->expected_ip_discovery_version);
    log_u64("amd-gpu-lease: bus/device/function",
            ((uint64_t)info.bus << 16) |
                ((uint64_t)info.device << 8) | info.function);

    uint32_t command = 0;
    if (read_pci_command(&command) != 0)
        return fail("amd-gpu-lease: PCI command read failed");
    log_u64("amd-gpu-lease: initial PCI command", command);
    if (command & AMD_GPU_PCI_COMMAND_BUS_MASTER)
        return fail("amd-gpu-lease: Bus Master unexpectedly enabled at lease entry; refusing");

    const uint64_t window_bytes =
        (uint64_t)AMD_GPU_MMIO_PAGES * AMD_GPU_PAGE_SIZE;
    const uint64_t bar5_ip_offset = AMD_GPU_IP_DISCOVERY_PAGE_OFFSET;
    const uint64_t bar5_rcc_offset = AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_OFFSET;
    const kernel_device_bar_info_t *bar = &info.bars[profile->rmmio_bar];
    if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) ||
        !bar->base || !bar->size ||
        (bar->base & (AMD_GPU_PAGE_SIZE - 1U)) ||
        (bar->size & (AMD_GPU_PAGE_SIZE - 1U)) ||
        bar5_ip_offset > bar->size ||
        window_bytes > bar->size - bar5_ip_offset ||
        bar5_rcc_offset > bar->size ||
        window_bytes > bar->size - bar5_rcc_offset ||
        bar->base > UINT64_MAX - bar->size) {
        log_u64("amd-gpu-lease: BAR5 flags/base/size",
                ((uint64_t)profile->rmmio_bar << 60) |
                    ((uint64_t)bar->flags << 56) |
                    (bar->size & 0x00FFFFFFFFFFFFFFULL));
        return fail("amd-gpu-lease: BAR5 cannot hold the bounded MMIO lease");
    }
    log_u64("amd-gpu-lease: BAR5 base/size",
            (bar->base & 0x0000FFFFFFFFFFFFULL) |
                ((bar->size & 0x0000FFFFFFFFFFFFULL) << 16));

    /* Re-read immediately before claiming so the saved bits describe the
     * command register state that this driver is about to change. */
    if (read_pci_command(&command) != 0)
        return fail("amd-gpu-lease: PCI command reread failed");
    if (command & AMD_GPU_PCI_COMMAND_BUS_MASTER)
        return fail("amd-gpu-lease: Bus Master changed before claim; refusing");

    /* The BAR geometry is valid; only now claim the function and save the
     * exact Memory Enable / INTx Disable state for teardown. */
    device_claimed = 1;
    if (prepare_pci_command(command) != 0)
        return fail("amd-gpu-lease: memory decode/INTx preparation failed");

    if (driver_mmio_mapping_create(
            AMD_GPU_MMIO_CAP, AMD_GPU_MMIO_VIRT,
            0U, AMD_GPU_MMIO_PAGES, 0U,
            &mmio_mapping) != 0)
        return fail("amd-gpu-lease: read-only BAR5 map rejected");
    log_u64("amd-gpu-lease: read-only BAR5 page index",
            AMD_GPU_IP_DISCOVERY_PAGE_INDEX);
    if (probe_ip_discovery_version(profile) != 0)
        return fail("amd-gpu-lease: IP discovery version probe failed");

    /* Build the first device-visible object in the isolated IOMMU domain.
     * The CPU prepares it before the device mapping is installed. */
    int create_rc = driver_dma_buffer_create_cpu_ex(
            AMD_GPU_BROKER_CAP, AMD_GPU_DEVICE_CAP, AMD_GPU_DMA_VIRT,
            AMD_GPU_DMA_PAGES, 1U, 0U, AMD_GPU_DMA_PAGES,
            MEMOBJ_MAP_WRITE, &dma_buffer);
    /* The helper can fail after creating a MemoryObject if its initial CPU
     * map and capability revocation both fail. Track the capability even on
     * an error so release_device() can retry the cleanup path. */
    dma_object_live = dma_buffer.object_cap != UINT64_MAX;
    if (create_rc != 0)
        return fail("amd-gpu-lease: broker-backed DMA object creation failed");
    *(volatile uint64_t *)(uintptr_t)AMD_GPU_DMA_VIRT = AMD_GPU_DMA_MAGIC;
    /* The payload is now immutable. map_ex removes the writable CPU alias
     * before installing a device-read-only lease, then restores a read-only
     * CPU mapping for verification and cache synchronization. */
    dma_buffer.cpu_map_flags = 0U;
    int map_rc = driver_dma_buffer_map_ex(
            &dma_buffer, AMD_GPU_DEVICE_CAP,
            DMA_DEVICE_READ, AMD_GPU_DMA_ADDRESS_BITS);
    /* map_ex() may already revoke and reset its buffer when rollback succeeds. */
    dma_object_live = dma_buffer.object_cap != UINT64_MAX;
    if (map_rc != 0)
        return fail("amd-gpu-lease: IOMMU DMA map rejected");
    if (dma_buffer.object_cap == UINT64_MAX ||
        dma_buffer.device_cap != AMD_GPU_DEVICE_CAP ||
        !dma_buffer.cpu_mapped || !dma_buffer.dma_mapped ||
        dma_buffer.pages != AMD_GPU_DMA_PAGES ||
        dma_buffer.dma_pages != AMD_GPU_DMA_PAGES ||
        (dma_buffer.iova & (AMD_GPU_PAGE_SIZE - 1U)) != 0)
        return fail("amd-gpu-lease: IOMMU DMA lease geometry is invalid");
    if (*(volatile const uint64_t *)(uintptr_t)AMD_GPU_DMA_VIRT !=
        AMD_GPU_DMA_MAGIC)
        return fail("amd-gpu-lease: DMA object changed across map");
    if (syscall5(SYS_DMA_SYNC, AMD_GPU_DEVICE_CAP, dma_buffer.iova, 0U,
                 AMD_GPU_PAGE_SIZE, DMA_SYNC_FOR_DEVICE) != 0)
        return fail("amd-gpu-lease: DMA sync-for-device rejected");
    if (driver_dma_buffer_seal_writes(&dma_buffer) != 0)
        return fail("amd-gpu-lease: read-only DMA object seal rejected");
    log_u64("amd-gpu-lease: DMA IOVA/pages",
            (dma_buffer.iova & 0x0000FFFFFFFFFFFFULL) |
                ((uint64_t)AMD_GPU_DMA_PAGES << 48));

    if (!bus_master_is_off())
        return fail("amd-gpu-lease: Bus Master became enabled unexpectedly");

    /* Do not even map the VRAM-capacity page until profile/version checks and
     * the isolated IOMMU DMA-map prerequisite are complete. */
    if (driver_mmio_mapping_create(
            AMD_GPU_RCC_MMIO_CAP, AMD_GPU_RCC_MMIO_VIRT,
            0U, AMD_GPU_MMIO_PAGES, 0U,
            &rcc_mmio_mapping) != 0)
        return fail("amd-gpu-lease: read-only RCC BAR5 map rejected");
    log_u64("amd-gpu-lease: read-only RCC BAR5 page index",
            AMD_GPU_RCC_CONFIG_MEMSIZE_PAGE_INDEX);
    if (read_vram_capacity_mb(profile, &vram_capacity_mb) != 0)
        return fail("amd-gpu-lease: RCC VRAM capacity read failed");

    if (profile->device_id == 0x744CU) {
        const int tmr_rc = read_ip_discovery_tmr(vram_capacity_mb);
        if (tmr_rc != 0)
            return fail(tmr_rc > 0
                ? "amd-gpu-lease: PSP discovery TMR remained not ready"
                : "amd-gpu-lease: kernel IP Discovery TMR read rejected");

        log_u64("amd-gpu-lease: parsed Navi 31 IP topology; VRAM MiB",
                ((uint64_t)ip_topology.block_count << 48U) |
                    ((uint64_t)ip_topology.gc_count << 40U) |
                    ((uint64_t)ip_topology.mmhub_count << 32U) |
                    vram_capacity_mb);
        log_u64("amd-gpu-lease: Navi 31 IP topology TMR validated read-only",
                1);
    } else {
        log_u64("amd-gpu-lease: Navi 31 TMR read is not part of this profile",
                profile->device_id);
    }
    if (release_device() != 0) {
        log_u64("amd-gpu-lease: teardown failed; live state retained", 1);
        return -1;
    }
    log_u64("amd-gpu-lease: teardown complete; no GPU command was submitted", 1);
    return 0;
}

void _start(void) {
    int rc = run_lease();
    stop_driver(rc == 0 ? 0 : 1);
}
