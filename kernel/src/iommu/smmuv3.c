#include "smmuv3.h"

#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/mmio.h"
#include "../mm/kmalloc.h"
#include "../string.h"
#include "../sync.h"
#include "../arch/aarch64/platform_irq.h"

#define SMMUV3_PROBE_REGISTER_SIZE 0x48ULL
#define SMMUV3_IDR0 0x00U
#define SMMUV3_IDR1 0x04U
#define SMMUV3_IDR2 0x08U
#define SMMUV3_IDR3 0x0CU
#define SMMUV3_IDR5 0x14U
#define SMMUV3_IIDR 0x18U
#define SMMUV3_CR0 0x20U
#define SMMUV3_CR0ACK 0x24U
#define SMMUV3_CR1 0x28U
#define SMMUV3_GBPA 0x44U
#define SMMUV3_IRQ_CTRL 0x50U
#define SMMUV3_IRQ_CTRLACK 0x54U
#define SMMUV3_GERROR 0x60U
#define SMMUV3_GERRORN 0x64U
#define SMMUV3_STRTAB_BASE 0x80U
#define SMMUV3_STRTAB_BASE_CFG 0x88U
#define SMMUV3_CMDQ_BASE 0x90U
#define SMMUV3_CMDQ_PROD 0x98U
#define SMMUV3_CMDQ_CONS 0x9CU
#define SMMUV3_EVTQ_BASE 0xA0U
#define SMMUV3_PAGE1_OFFSET 0x10000U
#define SMMUV3_EVTQ_PROD 0xA8U
#define SMMUV3_EVTQ_CONS 0xACU

#define SMMUV3_IDR0_ST_LEVEL_MASK (3U << 27)
#define SMMUV3_IDR0_ST_LEVEL_2LEVEL (1U << 27)
#define SMMUV3_IDR0_TTENDIAN_MASK (3U << 21)
#define SMMUV3_IDR0_TTENDIAN_LE (2U << 21)
#define SMMUV3_IDR0_TTF_MASK (3U << 2)
#define SMMUV3_IDR0_TTF_AARCH64 (2U << 2)
#define SMMUV3_IDR0_COHACC (1U << 4)
#define SMMUV3_IDR0_S1P (1U << 1)
#define SMMUV3_IDR0_S2P (1U << 0)
#define SMMUV3_IDR1_SIDSIZE_MASK 0x3FU
#define SMMUV3_IDR1_PRIQS_MASK (0x1FU << 11)
#define SMMUV3_IDR1_EVTQS_MASK (0x1FU << 16)
#define SMMUV3_IDR1_CMDQS_MASK (0x1FU << 21)
#define SMMUV3_IDR1_REL (1U << 28)
#define SMMUV3_IDR1_TABLES_PRESET (1U << 30)
#define SMMUV3_IDR1_QUEUES_PRESET (1U << 29)
#define SMMUV3_IDR5_GRAN4K (1U << 4)
#define SMMUV3_IDR5_OAS_MASK 0x7U
#define SMMUV3_CR0_SMMU_ENABLE (1U << 0)
#define SMMUV3_CR0_EVTQ_ENABLE (1U << 2)
#define SMMUV3_CR0_CMDQ_ENABLE (1U << 3)
#define SMMUV3_IRQ_CTRL_GERROR_ENABLE (1U << 0)
#define SMMUV3_IRQ_CTRL_EVTQ_ENABLE (1U << 2)
#define SMMUV3_GERROR_SFM (1U << 8)
#define SMMUV3_GERROR_EVTQ_ABORT (1U << 2)
#define SMMUV3_GERROR_CMDQ (1U << 0)
#define SMMUV3_GERROR_MASK 0x1FDU
#define SMMUV3_GBPA_UPDATE (1U << 31)
#define SMMUV3_GBPA_ABORT (1U << 20)
#define SMMUV3_GBPA_UPDATE_SPINS 1000000U
#define SMMUV3_CMDQ_ENTRIES 256U
#define SMMUV3_CMDQ_LOG2SIZE 8U
#define SMMUV3_CMDQ_ENTRY_BYTES 16U
#define SMMUV3_CMDQ_INDEX_MASK (SMMUV3_CMDQ_ENTRIES - 1U)
#define SMMUV3_CMDQ_POSITION_MASK (SMMUV3_CMDQ_ENTRIES * 2U - 1U)
#define SMMUV3_CMDQ_WRAP (1U << SMMUV3_CMDQ_LOG2SIZE)
#define SMMUV3_CMDQ_OVERFLOW (1U << 31)
#define SMMUV3_CMDQ_ERROR_MASK (0x7FU << 24)
#define SMMUV3_CMDQ_POLL_SPINS 1000000U
#define SMMUV3_STRTAB_SPLIT 8U
#define SMMUV3_STRTAB_MAX_SID_BITS 17U
#define SMMUV3_STRTAB_L1_MAX_ENTRIES (1U << (SMMUV3_STRTAB_MAX_SID_BITS - SMMUV3_STRTAB_SPLIT))
#define SMMUV3_STRTAB_L2_ENTRIES (1U << SMMUV3_STRTAB_SPLIT)
#define SMMUV3_STRTAB_STE_BYTES 64U
#define SMMUV3_STRTAB_L2_BYTES (SMMUV3_STRTAB_L2_ENTRIES * SMMUV3_STRTAB_STE_BYTES)
#define SMMUV3_STRTAB_L2_ALLOC_PAGES 7U
#define SMMUV3_STRTAB_L1_DESC_SPAN (SMMUV3_STRTAB_SPLIT + 1U)
#define SMMUV3_STRTAB_L1_DESC_ADDR_MASK 0x000FFFFFFFFFFFC0ULL
#define SMMUV3_STRTAB_FMT_2LEVEL (1ULL << 16)
#define SMMUV3_STRTAB_BASE_RA (1ULL << 62)
#define SMMUV3_STRTAB_BASE_ADDR_MASK 0x000FFFFFFFFFFFC0ULL
#define SMMUV3_Q_BASE_RWA (1ULL << 62)
#define SMMUV3_Q_BASE_ADDR_MASK 0x000FFFFFFFFFFFE0ULL
#define SMMUV3_CR1_TABLE_SH_INNER (3U << 10)
#define SMMUV3_CR1_TABLE_OC_WB (1U << 8)
#define SMMUV3_CR1_TABLE_IC_WB (1U << 6)
#define SMMUV3_CR1_QUEUE_SH_INNER (3U << 4)
#define SMMUV3_CR1_QUEUE_OC_WB (1U << 2)
#define SMMUV3_CR1_QUEUE_IC_WB (1U << 0)
#define SMMUV3_CMDQ_OP_CFGI_ALL 0x4ULL
#define SMMUV3_CMDQ_OP_TLBI_NSNH_ALL 0x30ULL
#define SMMUV3_CMDQ_OP_CMD_SYNC 0x46ULL
#define SMMUV3_CMDQ_CFGI_RANGE_ALL 31ULL
#define SMMUV3_CMD_SYNC_MSH_INNER (3ULL << 22)
#define SMMUV3_CMD_SYNC_MEMATTR_WB (0xFULL << 24)
#define SMMUV3_EVTQ_ENTRIES 128U
#define SMMUV3_EVTQ_LOG2SIZE 7U
#define SMMUV3_EVTQ_INDEX_MASK (SMMUV3_EVTQ_ENTRIES - 1U)
#define SMMUV3_EVTQ_POSITION_MASK (SMMUV3_EVTQ_ENTRIES * 2U - 1U)
#define SMMUV3_EVTQ_WRAP (1U << SMMUV3_EVTQ_LOG2SIZE)
#define SMMUV3_EVTQ_OVERFLOW (1U << 31)
#define SMMUV3_EVENT_LOG_ENTRIES 32U
#define SMMUV3_STE_CFG_S2_TRANS 6ULL
#define SMMUV3_STE_V (1ULL << 0)
#define SMMUV3_STE_S2VMID_SHIFT 0U
#define SMMUV3_STE_S2T0SZ_SHIFT 32U
#define SMMUV3_STE_S2SL0_SHIFT 38U
#define SMMUV3_STE_S2IR0_SHIFT 40U
#define SMMUV3_STE_S2OR0_SHIFT 42U
#define SMMUV3_STE_S2SH0_SHIFT 44U
#define SMMUV3_STE_S2TG_SHIFT 46U
#define SMMUV3_STE_S2PS_SHIFT 48U
#define SMMUV3_STE_S2AA64 (1ULL << 51)
#define SMMUV3_STE_S2PTW (1ULL << 54)
#define SMMUV3_STE_S2R (1ULL << 58)
#define SMMUV3_STE_S2TTB_ADDR_MASK 0x000FFFFFFFFFF000ULL
#define SMMUV3_PAGE_TABLE_ENTRIES 512U
#define SMMUV3_S2_INPUT_BITS SMMUV3_DMA_INPUT_BITS
#define SMMUV3_S2_T0SZ (64U - SMMUV3_S2_INPUT_BITS)
#define SMMUV3_S2_START_LEVEL 1U
#define SMMUV3_S2_PAGE_TABLE_MAX_PAGES 256U
#define SMMUV3_PTE_VALID (1ULL << 0)
#define SMMUV3_PTE_TABLE (1ULL << 1)
#define SMMUV3_PTE_ADDR_MASK 0x0000FFFFFFFFF000ULL
#define SMMUV3_PTE_AF (1ULL << 10)
#define SMMUV3_PTE_SH_INNER (3ULL << 8)
#define SMMUV3_PTE_MEMATTR_NORMAL_WB (0xFULL << 2)
#define SMMUV3_PTE_HAP_READ (1ULL << 6)
#define SMMUV3_PTE_HAP_WRITE (2ULL << 6)
#define SMMUV3_PTE_XN (3ULL << 53)
#define SMMUV3_PTE_PERMISSIONS_MASK (3ULL << 6)
#define SMMUV3_CMDQ_OP_CFGI_STE 0x3ULL
#define SMMUV3_CMDQ_OP_TLBI_S12_VMALL 0x28ULL
#define SMMUV3_CMDQ_CFGI_LEAF (1ULL << 0)
#define SMMUV3_DMA_DOMAIN_SIGNATURE 0x534D4D55U
#define SMMUV3_DMA_VMID_COUNT 256U

static uint64_t smmuv3_cmdq_phys;
static uint32_t smmuv3_cmdq_producer;
static uint64_t smmuv3_prepared_base;
static int smmuv3_prepare_state;
static volatile uint8_t *smmuv3_registers;
static uint64_t smmuv3_register_window_size;
static uint64_t smmuv3_evtq_phys;
static uint32_t smmuv3_evtq_consumer;
static uint32_t smmuv3_evtq_last_producer;
static uint32_t smmuv3_event_irq_line;
static uint32_t smmuv3_gerror_irq_line;
static uint8_t smmuv3_event_irq_installed;
static uint8_t smmuv3_gerror_irq_installed;
static int smmuv3_fault_reporting_state;
static spinlock_t smmuv3_fault_lock = SPINLOCK_INIT;
static uint64_t smmuv3_event_count;
static uint64_t smmuv3_event_overflows;
static uint64_t smmuv3_last_event[4];
static uint32_t smmuv3_gerror_bits;
static uint8_t smmuv3_fail_closed_state;
typedef struct {
    uint64_t allocation_phys;
    uint64_t table_phys;
    uint32_t references;
} smmuv3_strtab_l2_group_t;

struct smmuv3_dma_domain {
    uint32_t signature;
    uint32_t stream_id;
    uint32_t page_table_pages;
    uint32_t mapped_pages;
    uint8_t vmid;
    uint8_t live;
    uint8_t attached;
    uint64_t root_phys;
    uint64_t page_table_phys[SMMUV3_S2_PAGE_TABLE_MAX_PAGES];
    smmuv3_strtab_l2_group_t *stream_group;
    struct smmuv3_dma_domain *next;
};

static uint64_t smmuv3_strtab_l1_phys;
static uint32_t smmuv3_strtab_l1_entries;
static uint8_t smmuv3_stream_id_bits;
static uint8_t smmuv3_output_address_bits;
static uint32_t smmuv3_dma_mapped_pages_total;
static uint32_t smmuv3_dma_page_table_pages_total;
static smmuv3_strtab_l2_group_t
    smmuv3_strtab_l2_groups[SMMUV3_STRTAB_L1_MAX_ENTRIES];
static smmuv3_dma_domain_t *smmuv3_dma_domains;
static uint8_t smmuv3_vmid_used[SMMUV3_DMA_VMID_COUNT] = {1U};

static void smmuv3_fail_closed_locked(void);

static uint32_t smmuv3_read32(volatile uint8_t *registers, uint32_t offset) {
    return *(volatile uint32_t *)(registers + offset);
}

static void smmuv3_write32(volatile uint8_t *registers, uint32_t offset,
                           uint32_t value) {
    *(volatile uint32_t *)(registers + offset) = value;
}

static void smmuv3_write64(volatile uint8_t *registers, uint32_t offset,
                           uint64_t value) {
    *(volatile uint64_t *)(registers + offset) = value;
}

static uint64_t smmuv3_read64(volatile uint8_t *registers, uint32_t offset) {
    return *(volatile uint64_t *)(registers + offset);
}

static uint8_t smmuv3_decode_output_address_bits(uint32_t idr5) {
    switch (idr5 & SMMUV3_IDR5_OAS_MASK) {
    case 0U: return 32U;
    case 1U: return 36U;
    case 2U: return 40U;
    case 3U: return 42U;
    case 4U: return 44U;
    case 5U: return 48U;
    case 6U: return 52U;
    default: return 0U;
    }
}

static uint64_t smmuv3_map_registers(uint64_t physical_base,
                                    uint64_t register_window_size,
                                    int *failure) {
    if (failure) *failure = SMMUV3_PROBE_ERROR_INVALID_ARGUMENT;
    if (!physical_base ||
        register_window_size < SMMUV3_PROBE_REGISTER_SIZE ||
        (physical_base & (PAGE_SIZE - 1ULL)) ||
        register_window_size > UINT64_MAX - (PAGE_SIZE - 1ULL))
        return 0;
    uint64_t register_pages =
        (register_window_size + PAGE_SIZE - 1ULL) / PAGE_SIZE;
    if (!pmm_phys_range_is_device_mmio(physical_base, register_pages)) {
        if (failure) *failure = SMMUV3_PROBE_ERROR_MEMMAP_REJECTED;
        return 0;
    }
    if (mmio_protect_phys_range(physical_base, register_pages) != 0) {
        if (failure) *failure = SMMUV3_PROBE_ERROR_MMIO_CONFLICT;
        return 0;
    }
    uint64_t mapping = vmm_map_mmio_try(
        physical_base, register_pages * PAGE_SIZE);
    if (!mapping) {
        if (failure) *failure = SMMUV3_PROBE_ERROR_VIRTUAL_MAP;
        return 0;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (failure) *failure = 0;
    return mapping;
}

int smmuv3_probe(uint64_t physical_base, uint64_t register_window_size,
                 smmuv3_caps_t *caps) {
    if (!caps) return -1;
    *caps = (smmuv3_caps_t){.physical_base = physical_base};
    int mapping_failure;
    uint64_t mapping = smmuv3_map_registers(
        physical_base, register_window_size, &mapping_failure);
    if (!mapping) return mapping_failure;

    volatile uint8_t *registers = (volatile uint8_t *)mapping;
    smmuv3_caps_t result = {0};
    result.physical_base = physical_base;
    result.idr0 = smmuv3_read32(registers, SMMUV3_IDR0);
    result.idr1 = smmuv3_read32(registers, SMMUV3_IDR1);
    result.idr2 = smmuv3_read32(registers, SMMUV3_IDR2);
    result.idr3 = smmuv3_read32(registers, SMMUV3_IDR3);
    result.idr5 = smmuv3_read32(registers, SMMUV3_IDR5);
    result.iidr = smmuv3_read32(registers, SMMUV3_IIDR);
    result.cr0 = smmuv3_read32(registers, SMMUV3_CR0);
    result.cr0ack = smmuv3_read32(registers, SMMUV3_CR0ACK);
    result.gbpa = smmuv3_read32(registers, SMMUV3_GBPA);

    result.stream_id_bits = (uint8_t)(result.idr1 &
                                      SMMUV3_IDR1_SIDSIZE_MASK);
    result.command_queue_log2 =
        (uint8_t)((result.idr1 & SMMUV3_IDR1_CMDQS_MASK) >> 21);
    result.event_queue_log2 =
        (uint8_t)((result.idr1 & SMMUV3_IDR1_EVTQS_MASK) >> 16);
    result.pri_queue_log2 =
        (uint8_t)((result.idr1 & SMMUV3_IDR1_PRIQS_MASK) >> 11);
    result.stage1_supported = !!(result.idr0 & SMMUV3_IDR0_S1P);
    result.stage2_supported = !!(result.idr0 & SMMUV3_IDR0_S2P);
    result.two_level_stream_table_supported =
        (result.idr0 & SMMUV3_IDR0_ST_LEVEL_MASK) ==
        SMMUV3_IDR0_ST_LEVEL_2LEVEL;
    result.aarch64_walk_supported =
        (result.idr0 & SMMUV3_IDR0_TTF_MASK) ==
        SMMUV3_IDR0_TTF_AARCH64;
    result.little_endian_walk_supported =
        (result.idr0 & SMMUV3_IDR0_TTENDIAN_MASK) ==
        SMMUV3_IDR0_TTENDIAN_LE;
    result.coherent_walk_supported = !!(result.idr0 & SMMUV3_IDR0_COHACC);
    result.granule_4k_supported = !!(result.idr5 & SMMUV3_IDR5_GRAN4K);
    result.output_address_bits =
        smmuv3_decode_output_address_bits(result.idr5);
    result.tables_preset = !!(result.idr1 & SMMUV3_IDR1_TABLES_PRESET);
    result.queues_preset = !!(result.idr1 & SMMUV3_IDR1_QUEUES_PRESET);
    result.relaxed_ordering_supported = !!(result.idr1 & SMMUV3_IDR1_REL);
    result.control_idle_at_probe = !result.cr0 && !result.cr0ack;
    result.gbpa_update_at_probe = !!(result.gbpa & SMMUV3_GBPA_UPDATE);
    result.smmu_enabled_at_probe =
        !!(result.cr0 & SMMUV3_CR0_SMMU_ENABLE);

    /* The first DMA-domain implementation will use a 4 KiB, little-endian
     * AArch64 stage-2 walk and a two-level stream table for 16-bit PCI RIDs.
     * Leave any other implementation disabled until its page-table and queue
     * coherency rules have an explicit implementation. */
    result.default_deny_candidate =
        result.stage2_supported && result.stream_id_bits >= 16U &&
        result.two_level_stream_table_supported &&
        result.aarch64_walk_supported &&
        result.little_endian_walk_supported &&
        result.coherent_walk_supported && result.granule_4k_supported &&
        result.output_address_bits >= 32U &&
        result.output_address_bits <= 48U &&
        !result.tables_preset && !result.queues_preset &&
        !result.relaxed_ordering_supported &&
        result.control_idle_at_probe && !result.gbpa_update_at_probe &&
        !result.smmu_enabled_at_probe;

    *caps = result;
    if (result.idr0 == 0U || result.idr0 == UINT32_MAX ||
        result.idr1 == 0U || result.idr1 == UINT32_MAX)
        return SMMUV3_PROBE_ERROR_INVALID_ID;
    return 0;
}

int smmuv3_enable_global_abort(uint64_t physical_base,
                               uint64_t register_window_size,
                               uint32_t *gbpa_after) {
    uint64_t mapping =
        smmuv3_map_registers(physical_base, register_window_size, 0);
    if (!mapping) return -1;

    volatile uint8_t *registers = (volatile uint8_t *)mapping;
    uint32_t idr0 = smmuv3_read32(registers, SMMUV3_IDR0);
    uint32_t idr1 = smmuv3_read32(registers, SMMUV3_IDR1);
    uint32_t cr0 = smmuv3_read32(registers, SMMUV3_CR0);
    uint32_t cr0ack = smmuv3_read32(registers, SMMUV3_CR0ACK);
    uint32_t gbpa = smmuv3_read32(registers, SMMUV3_GBPA);
    if (gbpa_after) *gbpa_after = gbpa;
    if (!idr0 || idr0 == UINT32_MAX || !idr1 || idr1 == UINT32_MAX ||
        cr0 || cr0ack || (gbpa & SMMUV3_GBPA_UPDATE))
        return -1;

    if (!(gbpa & SMMUV3_GBPA_ABORT)) {
        /* Preserve the bypass attributes and request the architectural GBPA
         * update. CR0 stays zero, so the SMMU does not walk tables or queues. */
        __asm__ volatile("dsb sy" ::: "memory");
        gbpa |= SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT;
        smmuv3_write32(registers, SMMUV3_GBPA, gbpa);
        if (gbpa_after) *gbpa_after = gbpa;
        __asm__ volatile("dsb sy" ::: "memory");

        uint32_t remaining = SMMUV3_GBPA_UPDATE_SPINS;
        do {
            gbpa = smmuv3_read32(registers, SMMUV3_GBPA);
            if (gbpa_after) *gbpa_after = gbpa;
            if (!(gbpa & SMMUV3_GBPA_UPDATE)) break;
        } while (--remaining);
        if (gbpa & SMMUV3_GBPA_UPDATE) return -1;
    }

    __asm__ volatile("dsb sy" ::: "memory");
    gbpa = smmuv3_read32(registers, SMMUV3_GBPA);
    if ((gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
        SMMUV3_GBPA_ABORT)
        return -1;
    /* Do not report bypass abort as active if a concurrent firmware or
     * platform agent enabled translation while the update was in flight. */
    if (smmuv3_read32(registers, SMMUV3_CR0) ||
        smmuv3_read32(registers, SMMUV3_CR0ACK))
        return -1;
    if (gbpa_after) *gbpa_after = gbpa;
    return 0;
}

static int smmuv3_sync_register32(volatile uint8_t *registers,
                                  uint32_t register_offset,
                                  uint32_t acknowledgement_offset,
                                  uint32_t value) {
    smmuv3_write32(registers, register_offset, value);
    __asm__ volatile("dsb sy" ::: "memory");
    for (uint32_t spin = 0; spin < SMMUV3_GBPA_UPDATE_SPINS; ++spin) {
        if (smmuv3_read32(registers, acknowledgement_offset) == value)
            return 0;
    }
    return -1;
}

static int smmuv3_cmdq_wait(volatile uint8_t *registers,
                            uint32_t target_position) {
    for (uint32_t spin = 0; spin < SMMUV3_CMDQ_POLL_SPINS; ++spin) {
        uint32_t consumer = smmuv3_read32(registers, SMMUV3_CMDQ_CONS);
        if (consumer & (SMMUV3_CMDQ_OVERFLOW | SMMUV3_CMDQ_ERROR_MASK))
            return -1;
        if ((consumer & SMMUV3_CMDQ_POSITION_MASK) == target_position)
            return 0;
    }
    return -1;
}

static int smmuv3_cmdq_submit(volatile uint8_t *registers,
                              uint64_t command0, uint64_t command1) {
    if (!smmuv3_cmdq_phys) return -1;
    uint32_t consumer = smmuv3_read32(registers, SMMUV3_CMDQ_CONS);
    if (consumer & (SMMUV3_CMDQ_OVERFLOW | SMMUV3_CMDQ_ERROR_MASK))
        return -1;
    uint32_t producer = smmuv3_cmdq_producer & SMMUV3_CMDQ_POSITION_MASK;
    uint32_t consumer_position = consumer & SMMUV3_CMDQ_POSITION_MASK;
    if ((producer & SMMUV3_CMDQ_INDEX_MASK) ==
            (consumer_position & SMMUV3_CMDQ_INDEX_MASK) &&
        ((producer ^ consumer_position) & SMMUV3_CMDQ_WRAP))
        return -1;

    uint64_t *queue = (uint64_t *)pmm_phys_to_virt(smmuv3_cmdq_phys);
    uint32_t index = producer & SMMUV3_CMDQ_INDEX_MASK;
    queue[index * 2U] = command0;
    queue[index * 2U + 1U] = command1;
    uint32_t next = (producer + 1U) & SMMUV3_CMDQ_POSITION_MASK;
    __asm__ volatile("dsb oshst" ::: "memory");
    smmuv3_write32(registers, SMMUV3_CMDQ_PROD, next);
    __asm__ volatile("dsb sy" ::: "memory");
    if (smmuv3_cmdq_wait(registers, next) != 0) return -1;
    smmuv3_cmdq_producer = next;
    return 0;
}

static int smmuv3_cmdq_invalidate_all(volatile uint8_t *registers) {
    if (smmuv3_cmdq_submit(registers, SMMUV3_CMDQ_OP_CFGI_ALL,
                           SMMUV3_CMDQ_CFGI_RANGE_ALL) != 0)
        return -1;
    /* CMD_SYNC with CS=NONE fences all preceding configuration invalidation
     * before the queue is handed to later domain-management code. */
    uint64_t sync = SMMUV3_CMDQ_OP_CMD_SYNC |
                    SMMUV3_CMD_SYNC_MSH_INNER |
                    SMMUV3_CMD_SYNC_MEMATTR_WB;
    return smmuv3_cmdq_submit(registers, sync, 0);
}

static int smmuv3_cmdq_invalidate_all_translations(
    volatile uint8_t *registers) {
    if (smmuv3_cmdq_submit(registers,
                           SMMUV3_CMDQ_OP_TLBI_NSNH_ALL, 0) != 0)
        return -1;
    uint64_t sync = SMMUV3_CMDQ_OP_CMD_SYNC |
                    SMMUV3_CMD_SYNC_MSH_INNER |
                    SMMUV3_CMD_SYNC_MEMATTR_WB;
    return smmuv3_cmdq_submit(registers, sync, 0);
}

int smmuv3_prepare_isolated_mode(uint64_t physical_base,
                                 uint64_t register_window_size,
                                 const smmuv3_caps_t *caps) {
    if (!caps || !physical_base ||
        register_window_size < SMMUV3_PROBE_REGISTER_SIZE ||
        !caps->default_deny_candidate ||
        caps->stream_id_bits < 16U ||
        caps->stream_id_bits > SMMUV3_STRTAB_MAX_SID_BITS ||
        caps->command_queue_log2 < SMMUV3_CMDQ_LOG2SIZE ||
        caps->output_address_bits < 32U ||
        caps->output_address_bits > 52U)
        return SMMUV3_PREPARE_ERROR_UNSUPPORTED;
    if (smmuv3_prepare_state != 0)
        return smmuv3_prepare_state > 0 &&
                       smmuv3_prepared_base == physical_base
                   ? 0
                   : SMMUV3_PREPARE_ERROR_ALREADY_ACTIVE;

    uint64_t mapping = smmuv3_map_registers(
        physical_base, register_window_size, 0);
    if (!mapping) return SMMUV3_PREPARE_ERROR_MAPPING;
    volatile uint8_t *registers = (volatile uint8_t *)mapping;
    uint32_t cr0 = smmuv3_read32(registers, SMMUV3_CR0);
    uint32_t cr0ack = smmuv3_read32(registers, SMMUV3_CR0ACK);
    uint32_t gbpa = smmuv3_read32(registers, SMMUV3_GBPA);
    if (cr0 || cr0ack ||
        (gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT)
        return SMMUV3_PREPARE_ERROR_REGISTER_STATE;
    if (smmuv3_sync_register32(registers, SMMUV3_IRQ_CTRL,
                               SMMUV3_IRQ_CTRLACK, 0) != 0)
        return SMMUV3_PREPARE_ERROR_REGISTER_STATE;

    uint32_t sid_bits = caps->stream_id_bits;
    uint32_t l1_entries = 1U << (sid_bits - SMMUV3_STRTAB_SPLIT);
    uint64_t l1_bytes = (uint64_t)l1_entries * sizeof(uint64_t);
    uint32_t l1_pages = (uint32_t)((l1_bytes + PAGE_SIZE - 1U) / PAGE_SIZE);
    uint64_t cmdq_phys = pmm_alloc_frames(1);
    uint64_t strtab_phys = pmm_alloc_frames(l1_pages);
    if (!cmdq_phys || !strtab_phys) {
        if (cmdq_phys) pmm_free_frames(cmdq_phys, 1);
        if (strtab_phys) pmm_free_frames(strtab_phys, l1_pages);
        return SMMUV3_PREPARE_ERROR_ALLOCATION;
    }

    uint64_t address_limit = 1ULL << caps->output_address_bits;
    if (cmdq_phys >= address_limit ||
        strtab_phys >= address_limit ||
        l1_pages > (address_limit - strtab_phys) / PAGE_SIZE) {
        pmm_free_frames(cmdq_phys, 1);
        pmm_free_frames(strtab_phys, l1_pages);
        return SMMUV3_PREPARE_ERROR_ADDRESS_RANGE;
    }
    memset((void *)pmm_phys_to_virt(cmdq_phys), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(strtab_phys), 0,
           (size_t)l1_pages * PAGE_SIZE);

    uint64_t strtab_base = (strtab_phys & SMMUV3_STRTAB_BASE_ADDR_MASK) |
                           SMMUV3_STRTAB_BASE_RA;
    uint32_t strtab_config = (uint32_t)SMMUV3_STRTAB_FMT_2LEVEL |
                             (SMMUV3_STRTAB_SPLIT << 6) | sid_bits;
    uint64_t cmdq_base = (cmdq_phys & SMMUV3_Q_BASE_ADDR_MASK) |
                         SMMUV3_Q_BASE_RWA | SMMUV3_CMDQ_LOG2SIZE;
    uint32_t cr1 = SMMUV3_CR1_TABLE_SH_INNER |
                   SMMUV3_CR1_TABLE_OC_WB |
                   SMMUV3_CR1_TABLE_IC_WB |
                   SMMUV3_CR1_QUEUE_SH_INNER |
                   SMMUV3_CR1_QUEUE_OC_WB |
                   SMMUV3_CR1_QUEUE_IC_WB;

    smmuv3_cmdq_phys = cmdq_phys;
    smmuv3_cmdq_producer = 0;
    smmuv3_prepare_state = -1;
    smmuv3_write32(registers, SMMUV3_CR1, cr1);
    smmuv3_write64(registers, SMMUV3_STRTAB_BASE, strtab_base);
    smmuv3_write32(registers, SMMUV3_STRTAB_BASE_CFG, strtab_config);
    smmuv3_write64(registers, SMMUV3_CMDQ_BASE, cmdq_base);
    smmuv3_write32(registers, SMMUV3_CMDQ_PROD, 0);
    smmuv3_write32(registers, SMMUV3_CMDQ_CONS, 0);
    __asm__ volatile("dsb sy" ::: "memory");

    if (smmuv3_sync_register32(registers, SMMUV3_CR0,
                               SMMUV3_CR0ACK,
                               SMMUV3_CR0_CMDQ_ENABLE) != 0 ||
        smmuv3_cmdq_invalidate_all(registers) != 0 ||
        (smmuv3_read32(registers, SMMUV3_CR0) &
         SMMUV3_CR0_SMMU_ENABLE) != 0U ||
        (smmuv3_read32(registers, SMMUV3_GBPA) &
         (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT) {
        (void)smmuv3_sync_register32(registers, SMMUV3_CR0,
                                     SMMUV3_CR0ACK, 0);
        return SMMUV3_PREPARE_ERROR_QUEUE;
    }

    smmuv3_prepared_base = physical_base;
    smmuv3_prepare_state = 1;
    smmuv3_registers = registers;
    smmuv3_register_window_size = register_window_size;
    smmuv3_strtab_l1_phys = strtab_phys;
    smmuv3_strtab_l1_entries = l1_entries;
    smmuv3_stream_id_bits = (uint8_t)sid_bits;
    smmuv3_output_address_bits = caps->output_address_bits;
    return 0;
}

static uint64_t *smmuv3_strtab_l1(void) {
    return (uint64_t *)pmm_phys_to_virt(smmuv3_strtab_l1_phys);
}

static int smmuv3_dma_hardware_ready_locked(void) {
    if (smmuv3_prepare_state != 1 || !smmuv3_registers ||
        smmuv3_fault_reporting_state != 1 || smmuv3_fail_closed_state ||
        !smmuv3_strtab_l1_phys || !smmuv3_strtab_l1_entries ||
        smmuv3_output_address_bits < 32U ||
        smmuv3_output_address_bits > 48U)
        return 0;
    uint32_t cr0 = smmuv3_read32(smmuv3_registers, SMMUV3_CR0);
    uint32_t cr0ack = smmuv3_read32(smmuv3_registers, SMMUV3_CR0ACK);
    uint32_t gbpa = smmuv3_read32(smmuv3_registers, SMMUV3_GBPA);
    uint32_t required_cr0 = SMMUV3_CR0_SMMU_ENABLE |
                            SMMUV3_CR0_EVTQ_ENABLE |
                            SMMUV3_CR0_CMDQ_ENABLE;
    return cr0 == required_cr0 && cr0ack == required_cr0 &&
           (gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) ==
               SMMUV3_GBPA_ABORT;
}

static uint64_t smmuv3_output_limit(void) {
    return 1ULL << smmuv3_output_address_bits;
}

static uint64_t smmuv3_encode_output_size(uint8_t bits) {
    switch (bits) {
    case 32U: return 0U;
    case 36U: return 1U;
    case 40U: return 2U;
    case 42U: return 3U;
    case 44U: return 4U;
    case 48U: return 5U;
    default: return UINT64_MAX;
    }
}

static int smmuv3_allocate_page_table_page(uint64_t *physical_out) {
    if (!physical_out) return -1;
    uint64_t physical = pmm_alloc_frame();
    if (!physical) return -1;
    uint64_t limit = smmuv3_output_limit();
    if (physical >= limit || PAGE_SIZE > limit - physical) {
        pmm_free_frames(physical, 1);
        return -1;
    }
    memset((void *)pmm_phys_to_virt(physical), 0, PAGE_SIZE);
    *physical_out = physical;
    return 0;
}

static int smmuv3_allocate_strtab_l2(uint64_t *allocation_out,
                                     uint64_t *table_out) {
    if (!allocation_out || !table_out) return -1;
    uint64_t allocation = pmm_alloc_frames(SMMUV3_STRTAB_L2_ALLOC_PAGES);
    if (!allocation) return -1;
    uint64_t limit = smmuv3_output_limit();
    uint64_t allocation_bytes =
        (uint64_t)SMMUV3_STRTAB_L2_ALLOC_PAGES * PAGE_SIZE;
    if (allocation > UINT64_MAX - allocation_bytes ||
        allocation >= limit || allocation_bytes > limit - allocation) {
        pmm_free_frames(allocation, SMMUV3_STRTAB_L2_ALLOC_PAGES);
        return -1;
    }
    uint64_t aligned = (allocation + SMMUV3_STRTAB_L2_BYTES - 1U) &
                       ~((uint64_t)SMMUV3_STRTAB_L2_BYTES - 1U);
    if (aligned < allocation || aligned > allocation + allocation_bytes -
                                             SMMUV3_STRTAB_L2_BYTES) {
        pmm_free_frames(allocation, SMMUV3_STRTAB_L2_ALLOC_PAGES);
        return -1;
    }
    memset((void *)pmm_phys_to_virt(aligned), 0,
           SMMUV3_STRTAB_L2_BYTES);
    *allocation_out = allocation;
    *table_out = aligned;
    return 0;
}

static smmuv3_strtab_l2_group_t *smmuv3_group_for_sid(uint32_t stream_id) {
    uint32_t l1_index = stream_id >> SMMUV3_STRTAB_SPLIT;
    if (l1_index >= smmuv3_strtab_l1_entries ||
        l1_index >= SMMUV3_STRTAB_L1_MAX_ENTRIES)
        return 0;
    return &smmuv3_strtab_l2_groups[l1_index];
}

static int smmuv3_invalidate_ste_locked(uint32_t stream_id) {
    uint64_t command0 = SMMUV3_CMDQ_OP_CFGI_STE |
                        ((uint64_t)stream_id << 32);
    if (smmuv3_cmdq_submit(smmuv3_registers, command0,
                           SMMUV3_CMDQ_CFGI_LEAF) != 0)
        return -1;
    uint64_t sync = SMMUV3_CMDQ_OP_CMD_SYNC |
                    SMMUV3_CMD_SYNC_MSH_INNER |
                    SMMUV3_CMD_SYNC_MEMATTR_WB;
    return smmuv3_cmdq_submit(smmuv3_registers, sync, 0);
}

static int smmuv3_invalidate_vmid_locked(uint8_t vmid) {
    uint64_t command0 = SMMUV3_CMDQ_OP_TLBI_S12_VMALL |
                        ((uint64_t)vmid << 32);
    if (smmuv3_cmdq_submit(smmuv3_registers, command0, 0) != 0)
        return -1;
    uint64_t sync = SMMUV3_CMDQ_OP_CMD_SYNC |
                    SMMUV3_CMD_SYNC_MSH_INNER |
                    SMMUV3_CMD_SYNC_MEMATTR_WB;
    return smmuv3_cmdq_submit(smmuv3_registers, sync, 0);
}

static int smmuv3_ensure_stream_group_locked(
    uint32_t stream_id, smmuv3_strtab_l2_group_t **group_out) {
    smmuv3_strtab_l2_group_t *group = smmuv3_group_for_sid(stream_id);
    if (!group || !group_out) return -1;
    if (!group->table_phys) {
        uint64_t allocation;
        uint64_t table;
        if (smmuv3_allocate_strtab_l2(&allocation, &table) != 0)
            return -1;
        group->allocation_phys = allocation;
        group->table_phys = table;
        uint32_t l1_index = stream_id >> SMMUV3_STRTAB_SPLIT;
        smmuv3_strtab_l1()[l1_index] =
            (table & SMMUV3_STRTAB_L1_DESC_ADDR_MASK) |
            SMMUV3_STRTAB_L1_DESC_SPAN;
        __asm__ volatile("dsb oshst" ::: "memory");
        if (smmuv3_cmdq_invalidate_all(smmuv3_registers) != 0) {
            smmuv3_fail_closed_locked();
            return -1;
        }
    }
    *group_out = group;
    return 0;
}

static uint64_t *smmuv3_ste_for_sid(uint32_t stream_id,
                                   smmuv3_strtab_l2_group_t *group) {
    if (!group || !group->table_phys) return 0;
    uint64_t *table = (uint64_t *)pmm_phys_to_virt(group->table_phys);
    if (!table) return 0;
    uint32_t index = stream_id & (SMMUV3_STRTAB_L2_ENTRIES - 1U);
    return table + (uint64_t)index * 8U;
}

static uint64_t smmuv3_build_ste_vtcr(uint8_t vmid) {
    uint64_t pa_size = smmuv3_encode_output_size(
        smmuv3_output_address_bits);
    if (pa_size == UINT64_MAX) return 0;
    return ((uint64_t)vmid << SMMUV3_STE_S2VMID_SHIFT) |
           ((uint64_t)SMMUV3_S2_T0SZ << SMMUV3_STE_S2T0SZ_SHIFT) |
           ((uint64_t)SMMUV3_S2_START_LEVEL << SMMUV3_STE_S2SL0_SHIFT) |
           (1ULL << SMMUV3_STE_S2IR0_SHIFT) |
           (1ULL << SMMUV3_STE_S2OR0_SHIFT) |
           (3ULL << SMMUV3_STE_S2SH0_SHIFT) |
           (0ULL << SMMUV3_STE_S2TG_SHIFT) |
           (pa_size << SMMUV3_STE_S2PS_SHIFT) |
           SMMUV3_STE_S2AA64 | SMMUV3_STE_S2PTW | SMMUV3_STE_S2R;
}

static uint64_t *smmuv3_domain_root(smmuv3_dma_domain_t *domain) {
    return (uint64_t *)pmm_phys_to_virt(domain->root_phys);
}

static int smmuv3_domain_next_table_locked(smmuv3_dma_domain_t *domain,
                                           uint64_t *descriptor,
                                           int create,
                                           uint64_t **table_out) {
    uint64_t entry = *descriptor;
    if (entry & SMMUV3_PTE_VALID) {
        if ((entry & 3ULL) != (SMMUV3_PTE_VALID | SMMUV3_PTE_TABLE))
            return -1;
        uint64_t table_phys = entry & SMMUV3_PTE_ADDR_MASK;
        *table_out = (uint64_t *)pmm_phys_to_virt(table_phys);
        return *table_out ? 0 : -1;
    }
    if (!create || domain->page_table_pages >=
                       SMMUV3_S2_PAGE_TABLE_MAX_PAGES ||
        smmuv3_dma_page_table_pages_total >=
            SMMUV3_DMA_MAX_PAGE_TABLE_PAGES_TOTAL)
        return -1;
    uint64_t table_phys;
    if (smmuv3_allocate_page_table_page(&table_phys) != 0) return -1;
    uint64_t *table = (uint64_t *)pmm_phys_to_virt(table_phys);
    if (!table) {
        pmm_free_frames(table_phys, 1);
        return -1;
    }
    uint32_t table_index = domain->page_table_pages;
    domain->page_table_phys[table_index] = table_phys;
    __asm__ volatile("dsb oshst" ::: "memory");
    *descriptor = (table_phys & SMMUV3_PTE_ADDR_MASK) |
                  SMMUV3_PTE_VALID | SMMUV3_PTE_TABLE;
    domain->page_table_pages++;
    smmuv3_dma_page_table_pages_total++;
    __asm__ volatile("dsb oshst" ::: "memory");
    *table_out = table;
    return 0;
}

static int smmuv3_domain_leaf_locked(smmuv3_dma_domain_t *domain,
                                     uint64_t iova, int create,
                                     uint64_t **leaf_out) {
    uint64_t *table = smmuv3_domain_root(domain);
    const uint32_t shifts[2] = {30U, 21U};
    for (uint32_t level = 0; level < 2U; ++level) {
        uint32_t index = (uint32_t)((iova >> shifts[level]) & 0x1FFU);
        uint64_t *next;
        if (smmuv3_domain_next_table_locked(domain, table + index,
                                             create, &next) != 0)
            return -1;
        table = next;
    }
    uint32_t leaf_index = (uint32_t)((iova >> 12) & 0x1FFU);
    *leaf_out = table + leaf_index;
    return 0;
}

static int smmuv3_validate_domain_table_tree(
    const smmuv3_dma_domain_t *domain, uint64_t table_phys, uint32_t level,
    uint64_t *table_pages, uint32_t *table_page_count,
    uint32_t *mapped_page_count) {
    if (!domain || !table_pages || !table_page_count ||
        !mapped_page_count || !domain->page_table_pages ||
        domain->page_table_pages > SMMUV3_S2_PAGE_TABLE_MAX_PAGES ||
        level < SMMUV3_S2_START_LEVEL || level > 3U ||
        (table_phys & (PAGE_SIZE - 1ULL)) ||
        (table_phys & ~SMMUV3_PTE_ADDR_MASK) ||
        table_phys >= smmuv3_output_limit() ||
        PAGE_SIZE > smmuv3_output_limit() - table_phys ||
        *table_page_count >= SMMUV3_S2_PAGE_TABLE_MAX_PAGES)
        return -1;
    int domain_owns_table = 0;
    for (uint32_t i = 0; i < domain->page_table_pages; ++i)
        if (domain->page_table_phys[i] == table_phys)
            domain_owns_table = 1;
    if (!domain_owns_table) return -1;
    for (uint32_t i = 0; i < *table_page_count; ++i)
        if (table_pages[i] == table_phys) return -1;

    uint64_t *table = (uint64_t *)pmm_phys_to_virt(table_phys);
    if (!table) return -1;
    table_pages[(*table_page_count)++] = table_phys;

    for (uint32_t i = 0; i < SMMUV3_PAGE_TABLE_ENTRIES; ++i) {
        uint64_t entry = table[i];
        if (!(entry & SMMUV3_PTE_VALID)) {
            if (entry) return -1;
            continue;
        }
        if ((entry & 3ULL) != (SMMUV3_PTE_VALID | SMMUV3_PTE_TABLE))
            return -1;
        if (level < 3U) {
            uint64_t child_phys = entry & SMMUV3_PTE_ADDR_MASK;
            if (smmuv3_validate_domain_table_tree(
                    domain, child_phys, level + 1U, table_pages,
                    table_page_count, mapped_page_count) != 0)
                return -1;
        } else {
            if (*mapped_page_count >= SMMUV3_DMA_MAX_PAGES) return -1;
            uint64_t physical = entry & SMMUV3_PTE_ADDR_MASK;
            if (physical >= smmuv3_output_limit() ||
                PAGE_SIZE > smmuv3_output_limit() - physical)
                return -1;
            (*mapped_page_count)++;
        }
    }
    return 0;
}

smmuv3_dma_domain_t *smmuv3_dma_domain_create(uint32_t stream_id) {
    if (smmuv3_prepare_state != 1 ||
        stream_id >= (1U << smmuv3_stream_id_bits))
        return 0;
    smmuv3_dma_domain_t *domain = kmalloc(sizeof(*domain));
    if (!domain) return 0;
    memset(domain, 0, sizeof(*domain));
    uint64_t root_phys;
    /* The output size is immutable after prepare; this check occurs before
     * the shared lock to avoid a slow frame allocation with IRQs disabled. */
    if (smmuv3_allocate_page_table_page(&root_phys) != 0) {
        kfree(domain);
        return 0;
    }

    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (!smmuv3_dma_hardware_ready_locked() ||
        smmuv3_dma_page_table_pages_total >=
            SMMUV3_DMA_MAX_PAGE_TABLE_PAGES_TOTAL)
        goto create_fail;
    for (smmuv3_dma_domain_t *it = smmuv3_dma_domains; it; it = it->next)
        if (it->live && it->stream_id == stream_id) goto create_fail;

    uint32_t vmid = 1U;
    while (vmid < SMMUV3_DMA_VMID_COUNT && smmuv3_vmid_used[vmid])
        vmid++;
    if (vmid >= SMMUV3_DMA_VMID_COUNT) goto create_fail;

    smmuv3_strtab_l2_group_t *group;
    if (smmuv3_ensure_stream_group_locked(stream_id, &group) != 0)
        goto create_fail;
    uint64_t *ste = smmuv3_ste_for_sid(stream_id, group);
    uint64_t vtcr = smmuv3_build_ste_vtcr((uint8_t)vmid);
    if (!ste || !vtcr || ste[0] != 0U ||
        (root_phys & ~SMMUV3_STE_S2TTB_ADDR_MASK))
        goto create_fail;

    domain->signature = SMMUV3_DMA_DOMAIN_SIGNATURE;
    domain->stream_id = stream_id;
    domain->page_table_pages = 1U;
    domain->page_table_phys[0] = root_phys;
    smmuv3_dma_page_table_pages_total++;
    domain->vmid = (uint8_t)vmid;
    domain->root_phys = root_phys;
    domain->stream_group = group;
    domain->live = 1U;
    domain->attached = 1U;
    smmuv3_vmid_used[vmid] = 1U;
    group->references++;
    domain->next = smmuv3_dma_domains;
    smmuv3_dma_domains = domain;

    ste[1] = 0;
    ste[2] = vtcr;
    ste[3] = root_phys & SMMUV3_STE_S2TTB_ADDR_MASK;
    for (uint32_t word = 4U; word < 8U; ++word) ste[word] = 0;
    __asm__ volatile("dsb oshst" ::: "memory");
    ste[0] = SMMUV3_STE_V | (SMMUV3_STE_CFG_S2_TRANS << 1);
    __asm__ volatile("dsb oshst" ::: "memory");
    if (smmuv3_invalidate_ste_locked(stream_id) != 0) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return domain;

create_fail:
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    pmm_free_frames(root_phys, 1);
    kfree(domain);
    return 0;
}

int smmuv3_dma_domain_map(smmuv3_dma_domain_t *domain, uint64_t iova,
                          uint64_t physical, uint32_t page_count,
                          uint32_t permissions) {
    uint64_t bytes = (uint64_t)page_count * PAGE_SIZE;
    if (!domain || domain->signature != SMMUV3_DMA_DOMAIN_SIGNATURE ||
        !page_count || page_count > SMMUV3_DMA_MAX_PAGES ||
        (permissions & ~(SMMUV3_DMA_READ | SMMUV3_DMA_WRITE)) ||
        !permissions || (iova & (PAGE_SIZE - 1ULL)) ||
        (physical & (PAGE_SIZE - 1ULL)) ||
        iova >= (1ULL << SMMUV3_S2_INPUT_BITS) ||
        bytes > (1ULL << SMMUV3_S2_INPUT_BITS) - iova ||
        physical >= smmuv3_output_limit() ||
        bytes > smmuv3_output_limit() - physical)
        return -1;

    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (!smmuv3_dma_hardware_ready_locked() || !domain->live ||
        !domain->attached ||
        domain->page_table_pages > SMMUV3_S2_PAGE_TABLE_MAX_PAGES ||
        domain->mapped_pages > SMMUV3_DMA_MAX_PAGES ||
        page_count > SMMUV3_DMA_MAX_PAGES - domain->mapped_pages ||
        smmuv3_dma_mapped_pages_total >
            SMMUV3_DMA_MAX_MAPPED_PAGES_TOTAL ||
        page_count > SMMUV3_DMA_MAX_MAPPED_PAGES_TOTAL -
                         smmuv3_dma_mapped_pages_total) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }

    for (uint32_t i = 0; i < page_count; ++i) {
        uint64_t *leaf;
        if (smmuv3_domain_leaf_locked(domain,
                iova + (uint64_t)i * PAGE_SIZE, 1, &leaf) != 0 ||
            (*leaf & SMMUV3_PTE_VALID)) {
            spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
            return -1;
        }
    }

    uint64_t access = 0;
    if (permissions & SMMUV3_DMA_READ) access |= SMMUV3_PTE_HAP_READ;
    if (permissions & SMMUV3_DMA_WRITE) access |= SMMUV3_PTE_HAP_WRITE;
    for (uint32_t i = 0; i < page_count; ++i) {
        uint64_t *leaf;
        if (smmuv3_domain_leaf_locked(domain,
                iova + (uint64_t)i * PAGE_SIZE, 0, &leaf) != 0) {
            smmuv3_fail_closed_locked();
            spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
            return SMMUV3_DMA_ERROR_FAIL_CLOSED;
        }
        *leaf = ((physical + (uint64_t)i * PAGE_SIZE) &
                 SMMUV3_PTE_ADDR_MASK) |
                SMMUV3_PTE_VALID | SMMUV3_PTE_TABLE | access |
                SMMUV3_PTE_AF | SMMUV3_PTE_SH_INNER |
                SMMUV3_PTE_MEMATTR_NORMAL_WB | SMMUV3_PTE_XN;
    }
    domain->mapped_pages += page_count;
    smmuv3_dma_mapped_pages_total += page_count;
    __asm__ volatile("dsb oshst" ::: "memory");
    if (smmuv3_invalidate_vmid_locked(domain->vmid) != 0) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return SMMUV3_DMA_ERROR_FAIL_CLOSED;
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

int smmuv3_dma_domain_unmap(smmuv3_dma_domain_t *domain, uint64_t iova,
                            uint32_t page_count) {
    uint64_t bytes = (uint64_t)page_count * PAGE_SIZE;
    if (!domain || domain->signature != SMMUV3_DMA_DOMAIN_SIGNATURE ||
        !page_count || page_count > SMMUV3_DMA_MAX_PAGES ||
        (iova & (PAGE_SIZE - 1ULL)) ||
        iova >= (1ULL << SMMUV3_S2_INPUT_BITS) ||
        bytes > (1ULL << SMMUV3_S2_INPUT_BITS) - iova)
        return -1;

    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (!smmuv3_dma_hardware_ready_locked() || !domain->live ||
        !domain->attached ||
        page_count > domain->mapped_pages) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }
    for (uint32_t i = 0; i < page_count; ++i) {
        uint64_t *leaf;
        if (smmuv3_domain_leaf_locked(domain,
                iova + (uint64_t)i * PAGE_SIZE, 0, &leaf) != 0 ||
            !(*leaf & SMMUV3_PTE_VALID)) {
            spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
            return -1;
        }
    }
    for (uint32_t i = 0; i < page_count; ++i) {
        uint64_t *leaf;
        if (smmuv3_domain_leaf_locked(domain,
                iova + (uint64_t)i * PAGE_SIZE, 0, &leaf) != 0) {
            smmuv3_fail_closed_locked();
            spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
            return SMMUV3_DMA_ERROR_FAIL_CLOSED;
        }
        *leaf = 0;
    }
    __asm__ volatile("dsb oshst" ::: "memory");
    if (smmuv3_invalidate_vmid_locked(domain->vmid) != 0) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return SMMUV3_DMA_ERROR_FAIL_CLOSED;
    }
    if (smmuv3_dma_mapped_pages_total < page_count) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return SMMUV3_DMA_ERROR_FAIL_CLOSED;
    }
    domain->mapped_pages -= page_count;
    smmuv3_dma_mapped_pages_total -= page_count;
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

static int smmuv3_dma_domain_detach_locked(
    smmuv3_dma_domain_t *domain) {
    uint64_t *ste = smmuv3_ste_for_sid(domain->stream_id,
                                       domain->stream_group);
    if (!ste || !(ste[0] & SMMUV3_STE_V)) return -1;
    ste[0] = 0;
    __asm__ volatile("dsb oshst" ::: "memory");
    if (smmuv3_invalidate_ste_locked(domain->stream_id) != 0 ||
        smmuv3_invalidate_vmid_locked(domain->vmid) != 0) {
        smmuv3_fail_closed_locked();
        return SMMUV3_DMA_ERROR_FAIL_CLOSED;
    }
    for (uint32_t word = 1U; word < 8U; ++word) ste[word] = 0;
    __asm__ volatile("dsb oshst" ::: "memory");
    domain->attached = 0U;
    return 0;
}

int smmuv3_dma_domain_disable(smmuv3_dma_domain_t *domain) {
    if (!domain || domain->signature != SMMUV3_DMA_DOMAIN_SIGNATURE)
        return -1;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (!domain->live) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }
    if (!domain->attached) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return 0;
    }
    if (!smmuv3_dma_hardware_ready_locked()) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }
    if (smmuv3_dma_domain_detach_locked(domain) != 0) {
        int error = smmuv3_fail_closed_state
                        ? SMMUV3_DMA_ERROR_FAIL_CLOSED
                        : SMMUV3_DMA_ERROR;
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return error;
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

int smmuv3_dma_domain_ready(smmuv3_dma_domain_t *domain) {
    if (!domain || domain->signature != SMMUV3_DMA_DOMAIN_SIGNATURE)
        return 0;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    int ready = domain->live && domain->attached &&
                smmuv3_dma_hardware_ready_locked();
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return ready;
}

int smmuv3_dma_domain_destroy(smmuv3_dma_domain_t *domain) {
    if (!domain || domain->signature != SMMUV3_DMA_DOMAIN_SIGNATURE)
        return -1;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (!domain->live ||
        domain->mapped_pages > smmuv3_dma_mapped_pages_total ||
        domain->page_table_pages > smmuv3_dma_page_table_pages_total ||
        !domain->vmid || !smmuv3_vmid_used[domain->vmid] ||
        (domain->attached &&
         (!smmuv3_dma_hardware_ready_locked() || domain->mapped_pages)))
        goto destroy_fail;
    smmuv3_dma_domain_t **link = &smmuv3_dma_domains;
    uint32_t group_live_references = 0U;
    for (smmuv3_dma_domain_t **it = &smmuv3_dma_domains; *it;
         it = &(*it)->next) {
        if (*it == domain) link = it;
        if ((*it)->live && (*it)->stream_group == domain->stream_group)
            group_live_references++;
    }
    if (*link != domain) goto destroy_fail;

    smmuv3_strtab_l2_group_t *group = domain->stream_group;
    uint32_t l1_index = domain->stream_id >> SMMUV3_STRTAB_SPLIT;
    uint64_t *strtab_l1 = smmuv3_strtab_l1();
    uint64_t group_allocation_bytes =
        (uint64_t)SMMUV3_STRTAB_L2_ALLOC_PAGES * PAGE_SIZE;
    uint64_t group_table_bytes = SMMUV3_STRTAB_L2_BYTES;
    uint64_t group_allocation_end = 0U;
    int group_allocation_overflow =
        group && group->allocation_phys > UINT64_MAX -
                                           group_allocation_bytes;
    if (group && !group_allocation_overflow)
        group_allocation_end = group->allocation_phys +
                               group_allocation_bytes;
    if (!group || group != smmuv3_group_for_sid(domain->stream_id) ||
        !group->references || !group->table_phys ||
        group_live_references != group->references ||
        group_allocation_overflow ||
        group->table_phys < group->allocation_phys ||
        group->table_phys > group_allocation_end ||
        group_table_bytes > group_allocation_end - group->table_phys ||
        (group->table_phys & (group_table_bytes - 1U)) ||
        !strtab_l1 || l1_index >= smmuv3_strtab_l1_entries ||
        strtab_l1[l1_index] !=
            ((group->table_phys & SMMUV3_STRTAB_L1_DESC_ADDR_MASK) |
             SMMUV3_STRTAB_L1_DESC_SPAN) ||
        !group->allocation_phys || !smmuv3_ste_for_sid(domain->stream_id,
                                                       group))
        goto destroy_corrupt;

    uint64_t table_pages[SMMUV3_S2_PAGE_TABLE_MAX_PAGES];
    uint32_t table_page_count = 0U;
    uint32_t mapped_page_count = 0U;
    if (domain->page_table_pages > SMMUV3_S2_PAGE_TABLE_MAX_PAGES ||
        smmuv3_validate_domain_table_tree(
            domain, domain->root_phys, SMMUV3_S2_START_LEVEL, table_pages,
            &table_page_count, &mapped_page_count) != 0 ||
        table_page_count != domain->page_table_pages ||
        mapped_page_count != domain->mapped_pages)
        goto destroy_corrupt;

    if (domain->attached && smmuv3_dma_domain_detach_locked(domain) != 0) {
        int error = smmuv3_fail_closed_state
                        ? SMMUV3_DMA_ERROR_FAIL_CLOSED
                        : SMMUV3_DMA_ERROR;
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return error;
    }

    int last_group_reference = group->references == 1U;
    if (last_group_reference) {
        strtab_l1[l1_index] = 0;
        __asm__ volatile("dsb oshst" ::: "memory");
        if (smmuv3_cmdq_invalidate_all(smmuv3_registers) != 0) {
            smmuv3_fail_closed_locked();
            spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
            return SMMUV3_DMA_ERROR_FAIL_CLOSED;
        }
    }

    for (uint32_t i = table_page_count; i > 0U; --i)
        pmm_free_frames(table_pages[i - 1U], 1U);
    if (last_group_reference) {
        pmm_free_frames(group->allocation_phys,
                        SMMUV3_STRTAB_L2_ALLOC_PAGES);
        memset(group, 0, sizeof(*group));
    } else {
        group->references--;
    }

    *link = domain->next;
    domain->live = 0U;
    smmuv3_vmid_used[domain->vmid] = 0U;
    smmuv3_dma_mapped_pages_total -= domain->mapped_pages;
    smmuv3_dma_page_table_pages_total -= domain->page_table_pages;
    domain->mapped_pages = 0U;
    domain->page_table_pages = 0U;
    domain->signature = 0;
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    kfree(domain);
    return 0;

destroy_fail:
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return -1;

destroy_corrupt:
    smmuv3_fail_closed_locked();
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return SMMUV3_DMA_ERROR_FAIL_CLOSED;
}

static void smmuv3_fail_closed_locked(void) {
    if (smmuv3_registers) {
        (void)smmuv3_sync_register32(smmuv3_registers, SMMUV3_IRQ_CTRL,
                                     SMMUV3_IRQ_CTRLACK, 0);
        (void)smmuv3_sync_register32(smmuv3_registers, SMMUV3_CR0,
                                     SMMUV3_CR0ACK, 0);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    smmuv3_fail_closed_state = 1;
}

static int smmuv3_drain_event_queue_locked(void) {
    if (!smmuv3_registers || !smmuv3_evtq_phys) return -1;
    volatile uint8_t *page1 = smmuv3_registers + SMMUV3_PAGE1_OFFSET;
    volatile uint64_t *queue = (volatile uint64_t *)
        pmm_phys_to_virt(smmuv3_evtq_phys);
    uint32_t total_drained = 0;

    for (uint32_t pass = 0; pass < 4U; ++pass) {
        uint32_t producer = smmuv3_read32(page1, SMMUV3_EVTQ_PROD);
        __asm__ volatile("dsb sy" ::: "memory");
        if ((producer & SMMUV3_EVTQ_OVERFLOW) !=
            (smmuv3_evtq_last_producer & SMMUV3_EVTQ_OVERFLOW)) {
            smmuv3_event_overflows++;
            smmuv3_evtq_last_producer = producer;
            smmuv3_fail_closed_locked();
            return -1;
        }
        smmuv3_evtq_last_producer = producer;
        uint32_t producer_position =
            producer & SMMUV3_EVTQ_POSITION_MASK;
        uint32_t consumer_position =
            smmuv3_evtq_consumer & SMMUV3_EVTQ_POSITION_MASK;
        uint32_t pass_drained = 0;

        while (consumer_position != producer_position &&
               pass_drained < SMMUV3_EVTQ_ENTRIES) {
            uint32_t index = consumer_position & SMMUV3_EVTQ_INDEX_MASK;
            volatile uint64_t *entry = queue + index * 4U;
            __asm__ volatile("dsb sy" ::: "memory");
            for (uint32_t word = 0; word < 4U; ++word)
                smmuv3_last_event[word] = entry[word];
            smmuv3_event_count++;
            consumer_position = (consumer_position + 1U) &
                                SMMUV3_EVTQ_POSITION_MASK;
            pass_drained++;
            total_drained++;
        }

        smmuv3_evtq_consumer = consumer_position |
            (producer & SMMUV3_EVTQ_OVERFLOW);
        __asm__ volatile("dsb oshst" ::: "memory");
        smmuv3_write32(page1, SMMUV3_EVTQ_CONS,
                       smmuv3_evtq_consumer);
        __asm__ volatile("dsb sy" ::: "memory");

        if (consumer_position != producer_position ||
            total_drained >= SMMUV3_EVTQ_ENTRIES * 4U) {
            smmuv3_fail_closed_locked();
            return -1;
        }
        if (total_drained) {
            /* The current DMA lifecycle cannot yet quarantine one SID and
             * notify its owner as a deferred operation. Stop all SMMU
             * translation while GBPA remains in abort mode; callers retain
             * every DMA backing pin until explicit teardown is possible. */
            smmuv3_fail_closed_locked();
            return -1;
        }
        if (!pass_drained) return 0;
    }

    uint32_t producer = smmuv3_read32(page1, SMMUV3_EVTQ_PROD);
    if ((producer & SMMUV3_EVTQ_POSITION_MASK) !=
        (smmuv3_evtq_consumer & SMMUV3_EVTQ_POSITION_MASK)) {
        smmuv3_fail_closed_locked();
        return -1;
    }
    return 0;
}

static void smmuv3_handle_gerror_locked(void) {
    if (!smmuv3_registers) return;
    uint32_t gerror = smmuv3_read32(smmuv3_registers, SMMUV3_GERROR);
    uint32_t gerrorn = smmuv3_read32(smmuv3_registers, SMMUV3_GERRORN);
    uint32_t active = (gerror ^ gerrorn) & SMMUV3_GERROR_MASK;
    if (!active) return;

    smmuv3_gerror_bits |= active;
    /* Acknowledge the sampled error state through the inverted GERRORN view. */
    smmuv3_write32(smmuv3_registers, SMMUV3_GERRORN, gerror);
    __asm__ volatile("dsb sy" ::: "memory");
    /* Without a complete recovery path, every global error leaves the SMMU
     * in fail-closed mode. GBPA.ABORT remains asserted throughout. */
    smmuv3_fail_closed_locked();
}

static uint32_t smmuv3_event_irq_handler(void *context) {
    (void)context;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (smmuv3_fault_reporting_state == 1 && !smmuv3_fail_closed_state) {
        /* An event from an active DMA-capable system is unexpected. Until we
         * can quarantine one SID and notify its owner asynchronously, stop
         * all translations and retain backing pins. */
        (void)smmuv3_drain_event_queue_locked();
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

static uint32_t smmuv3_gerror_irq_handler(void *context) {
    (void)context;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (smmuv3_fault_reporting_state == 1 && !smmuv3_fail_closed_state) {
        smmuv3_handle_gerror_locked();
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

static uint32_t smmuv3_combined_irq_handler(void *context) {
    (void)context;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    if (smmuv3_fault_reporting_state == 1 &&
        !smmuv3_fail_closed_state) {
        (void)smmuv3_drain_event_queue_locked();
        smmuv3_handle_gerror_locked();
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

int smmuv3_enable_fault_reporting(const fdt_smmuv3_irqs_t *irqs) {
    const uint32_t event_and_error =
        FDT_SMMUV3_IRQ_EVENTQ | FDT_SMMUV3_IRQ_GERROR;
    if (!irqs || smmuv3_prepare_state != 1 || !smmuv3_registers ||
        smmuv3_register_window_size <
            SMMUV3_PAGE1_OFFSET + SMMUV3_EVTQ_CONS + sizeof(uint32_t) ||
        smmuv3_fault_reporting_state != 0)
        return -1;

    uint32_t combined =
        (irqs->present_mask & FDT_SMMUV3_IRQ_COMBINED) != 0;
    if (combined) {
        if (irqs->present_mask != FDT_SMMUV3_IRQ_COMBINED ||
            irqs->combined_line < 32U || irqs->combined_line >= 1020U)
            return -1;
    } else if ((irqs->present_mask & event_and_error) != event_and_error ||
               irqs->eventq_line < 32U || irqs->eventq_line >= 1020U ||
               irqs->gerror_line < 32U || irqs->gerror_line >= 1020U ||
               irqs->eventq_line == irqs->gerror_line) {
        return -1;
    }

    uint32_t cr0 = smmuv3_read32(smmuv3_registers, SMMUV3_CR0);
    uint32_t cr0ack = smmuv3_read32(smmuv3_registers, SMMUV3_CR0ACK);
    uint32_t gbpa = smmuv3_read32(smmuv3_registers, SMMUV3_GBPA);
    uint32_t idr1 = smmuv3_read32(smmuv3_registers, SMMUV3_IDR1);
    uint32_t evtq_log2 = (idr1 & SMMUV3_IDR1_EVTQS_MASK) >> 16;
    if (cr0 != SMMUV3_CR0_CMDQ_ENABLE || cr0ack != cr0 ||
        (gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT || evtq_log2 < SMMUV3_EVTQ_LOG2SIZE ||
        smmuv3_read32(smmuv3_registers, SMMUV3_IRQ_CTRLACK) != 0)
        return -1;

    uint64_t evtq_phys = pmm_alloc_frames(1);
    if (!evtq_phys) return -1;
    uint8_t output_bits = smmuv3_decode_output_address_bits(
        smmuv3_read32(smmuv3_registers, SMMUV3_IDR5));
    if (output_bits < 32U || output_bits > 52U ||
        evtq_phys >= (1ULL << output_bits)) {
        pmm_free_frames(evtq_phys, 1);
        return -1;
    }
    memset((void *)pmm_phys_to_virt(evtq_phys), 0, PAGE_SIZE);

    volatile uint8_t *page1 = smmuv3_registers + SMMUV3_PAGE1_OFFSET;
    uint32_t initial_producer = smmuv3_read32(page1, SMMUV3_EVTQ_PROD);
    if (initial_producer != 0U ||
        smmuv3_sync_register32(smmuv3_registers, SMMUV3_IRQ_CTRL,
                               SMMUV3_IRQ_CTRLACK, 0) != 0) {
        pmm_free_frames(evtq_phys, 1);
        return -1;
    }

    smmuv3_evtq_phys = evtq_phys;
    smmuv3_evtq_consumer = 0;
    smmuv3_evtq_last_producer = 0;
    smmuv3_event_irq_line = combined ? irqs->combined_line : irqs->eventq_line;
    smmuv3_gerror_irq_line = combined ? irqs->combined_line : irqs->gerror_line;
    uint64_t evtq_base = (evtq_phys & SMMUV3_Q_BASE_ADDR_MASK) |
                         SMMUV3_Q_BASE_RWA | SMMUV3_EVTQ_LOG2SIZE;
    smmuv3_write64(smmuv3_registers, SMMUV3_EVTQ_BASE, evtq_base);
    smmuv3_write32(page1, SMMUV3_EVTQ_CONS, 0);
    __asm__ volatile("dsb sy" ::: "memory");
    if (smmuv3_read64(smmuv3_registers, SMMUV3_EVTQ_BASE) != evtq_base ||
        smmuv3_read32(page1, SMMUV3_EVTQ_CONS) != 0U) {
        smmuv3_write32(smmuv3_registers, SMMUV3_CR0, 0);
        __asm__ volatile("dsb sy" ::: "memory");
        smmuv3_fault_reporting_state = -1;
        smmuv3_fail_closed_state = 1;
        return -1;
    }

    int event_edge = combined
        ? !!(irqs->edge_mask & FDT_SMMUV3_IRQ_COMBINED)
        : !!(irqs->edge_mask & FDT_SMMUV3_IRQ_EVENTQ);
    int gerror_edge = !!(irqs->edge_mask & FDT_SMMUV3_IRQ_GERROR);
    int install_failed = 0;
    if (combined) {
        if (aarch64_platform_irq_handler_install_ex(
                smmuv3_event_irq_line, smmuv3_combined_irq_handler, 0,
                event_edge) != 0) {
            install_failed = 1;
        } else {
            smmuv3_event_irq_installed = 1;
            smmuv3_gerror_irq_installed = 1;
        }
    } else {
        if (aarch64_platform_irq_handler_install_ex(
                smmuv3_event_irq_line, smmuv3_event_irq_handler, 0,
                event_edge) != 0) {
            install_failed = 1;
        } else {
            smmuv3_event_irq_installed = 1;
        }
        if (!install_failed &&
            aarch64_platform_irq_handler_install_ex(
                smmuv3_gerror_irq_line, smmuv3_gerror_irq_handler, 0,
                gerror_edge) != 0) {
            install_failed = 1;
        } else if (!install_failed) {
            smmuv3_gerror_irq_installed = 1;
        }
    }
    if (install_failed) goto fail_closed;

    uint64_t enable_flags = spin_lock_irqsave(&smmuv3_fault_lock);
    smmuv3_fault_reporting_state = 1;
    int enable_failed = smmuv3_sync_register32(
            smmuv3_registers, SMMUV3_IRQ_CTRL, SMMUV3_IRQ_CTRLACK,
            SMMUV3_IRQ_CTRL_EVTQ_ENABLE |
                SMMUV3_IRQ_CTRL_GERROR_ENABLE) != 0 ||
        smmuv3_sync_register32(
            smmuv3_registers, SMMUV3_CR0, SMMUV3_CR0ACK,
            SMMUV3_CR0_CMDQ_ENABLE | SMMUV3_CR0_EVTQ_ENABLE) != 0 ||
        (smmuv3_read32(smmuv3_registers, SMMUV3_CR0) &
         SMMUV3_CR0_SMMU_ENABLE) != 0U ||
        (smmuv3_read32(smmuv3_registers, SMMUV3_GBPA) &
         (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT;
    if (enable_failed) {
        smmuv3_write32(smmuv3_registers, SMMUV3_IRQ_CTRL, 0);
        smmuv3_write32(smmuv3_registers, SMMUV3_CR0, 0);
        __asm__ volatile("dsb sy" ::: "memory");
        smmuv3_fault_reporting_state = -1;
        smmuv3_fail_closed_state = 1;
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, enable_flags);
    if (enable_failed) goto fail_closed;

    return 0;

fail_closed:
    smmuv3_write32(smmuv3_registers, SMMUV3_IRQ_CTRL, 0);
    smmuv3_write32(smmuv3_registers, SMMUV3_CR0, 0);
    __asm__ volatile("dsb sy" ::: "memory");
    if (smmuv3_event_irq_installed) {
        (void)aarch64_platform_irq_handler_remove(
            smmuv3_event_irq_line,
            combined ? smmuv3_combined_irq_handler :
                       smmuv3_event_irq_handler);
        smmuv3_event_irq_installed = 0;
    }
    if (combined) smmuv3_gerror_irq_installed = 0;
    if (smmuv3_gerror_irq_installed && !combined) {
        (void)aarch64_platform_irq_handler_remove(
            smmuv3_gerror_irq_line, smmuv3_gerror_irq_handler);
        smmuv3_gerror_irq_installed = 0;
    }
    smmuv3_fault_reporting_state = -1;
    smmuv3_fail_closed_state = 1;
    return -1;
}

int smmuv3_enable_isolated_translation(void) {
    const uint32_t queues_enabled = SMMUV3_CR0_CMDQ_ENABLE |
                                    SMMUV3_CR0_EVTQ_ENABLE;
    if (smmuv3_prepare_state != 1 || !smmuv3_registers ||
        smmuv3_fault_reporting_state != 1 || smmuv3_fail_closed_state)
        return -1;

    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    uint32_t cr0 = smmuv3_read32(smmuv3_registers, SMMUV3_CR0);
    uint32_t cr0ack = smmuv3_read32(smmuv3_registers, SMMUV3_CR0ACK);
    uint32_t irq_ctrl = smmuv3_read32(smmuv3_registers,
                                      SMMUV3_IRQ_CTRLACK);
    uint32_t gbpa = smmuv3_read32(smmuv3_registers, SMMUV3_GBPA);
    if (smmuv3_fail_closed_state || smmuv3_dma_domains ||
        cr0 != queues_enabled || cr0ack != queues_enabled ||
        (irq_ctrl & (SMMUV3_IRQ_CTRL_EVTQ_ENABLE |
                     SMMUV3_IRQ_CTRL_GERROR_ENABLE)) !=
            (SMMUV3_IRQ_CTRL_EVTQ_ENABLE |
             SMMUV3_IRQ_CTRL_GERROR_ENABLE) ||
        (gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT) {
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }

    /* Reset may leave implementation-specific cached state. Arm requires
     * configuration and translation caches to be invalidated before SMMUEN. */
    if (smmuv3_cmdq_invalidate_all(smmuv3_registers) != 0 ||
        smmuv3_cmdq_invalidate_all_translations(smmuv3_registers) != 0 ||
        smmuv3_sync_register32(smmuv3_registers, SMMUV3_CR0,
                               SMMUV3_CR0ACK,
                               queues_enabled |
                                   SMMUV3_CR0_SMMU_ENABLE) != 0) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }

    cr0 = smmuv3_read32(smmuv3_registers, SMMUV3_CR0);
    cr0ack = smmuv3_read32(smmuv3_registers, SMMUV3_CR0ACK);
    gbpa = smmuv3_read32(smmuv3_registers, SMMUV3_GBPA);
    if (cr0 != (queues_enabled | SMMUV3_CR0_SMMU_ENABLE) ||
        cr0ack != cr0 ||
        (gbpa & (SMMUV3_GBPA_UPDATE | SMMUV3_GBPA_ABORT)) !=
            SMMUV3_GBPA_ABORT) {
        smmuv3_fail_closed_locked();
        spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
        return -1;
    }
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}

int smmuv3_get_fault_status(smmuv3_fault_status_t *status) {
    if (!status) return -1;
    uint64_t flags = spin_lock_irqsave(&smmuv3_fault_lock);
    uint8_t translation_enabled = smmuv3_registers &&
        !!(smmuv3_read32(smmuv3_registers, SMMUV3_CR0) &
           SMMUV3_CR0_SMMU_ENABLE);
    *status = (smmuv3_fault_status_t){
        .event_count = smmuv3_event_count,
        .event_overflows = smmuv3_event_overflows,
        .last_event = {
            smmuv3_last_event[0], smmuv3_last_event[1],
            smmuv3_last_event[2], smmuv3_last_event[3],
        },
        .gerror_bits = smmuv3_gerror_bits,
        .fault_reporting_ready =
            smmuv3_fault_reporting_state == 1 &&
            !smmuv3_fail_closed_state,
        .translation_enabled = translation_enabled,
        .fail_closed = smmuv3_fail_closed_state,
    };
    spin_unlock_irqrestore(&smmuv3_fault_lock, flags);
    return 0;
}
