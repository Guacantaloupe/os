#include "amdvi.h"

#include "../arch/x86_64/acpi.h"
#include "../arch/x86_64/pci.h"
#include "../io.h"
#include "../kprintf.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/mmio.h"
#include "../string.h"
#include "../sync.h"

#define IVRS_FIXED_HEADER_SIZE 48U
#define IVRS_SUBTABLE_HEADER_SIZE 4U
#define IVHD10_FIXED_SIZE 24U
#define IVHD11_FIXED_SIZE 40U
#define IVMD_FIXED_SIZE 32U
#define AMDVI_PCI_VENDOR_ID 0x1022U
#define AMDVI_PCI_CAP_ID 0x0FU
/* AMD IOMMU Base Address Low uses bits 31:14 for address, bits 13:1 as
 * reserved, and bit 0 as Enable. */
#define AMDVI_PCI_BASE_RESERVED_MASK 0x00003FFEU
#define AMDVI_PCI_BASE_ADDRESS_MASK 0xFFFFC000U
#define AMDVI_QEMU_IVHD10_FLAGS 0xD1U
#define AMDVI_QEMU_IVHD11_FLAGS 0x11U
#define AMDVI_QEMU_IOAPIC_DEVID 0x00A0U
#define AMDVI_QEMU_SCOPE_SPECIAL_IOAPIC 0x48U
#define AMDVI_QEMU_EFR_PREFETCH (1ULL << 0)
#define AMDVI_QEMU_EFR_PPR (1ULL << 1)
#define AMDVI_QEMU_EFR_XT (1ULL << 2)
#define AMDVI_QEMU_EFR_GT (1ULL << 4)
#define AMDVI_QEMU_EFR_IA (1ULL << 6)
#define AMDVI_QEMU_EFR_GA (1ULL << 7)
#define AMDVI_QEMU_EFR_HE (1ULL << 8)
#define AMDVI_QEMU_EFR_HATS (2ULL << 10)
#define AMDVI_QEMU_EFR_GATS (2ULL << 12)
#define AMDVI_IVINFO_EFRSUP (1U << 0)
#define AMDVI_PCI_CAP_EFR (1U << 27)
#define AMDVI_MMIO_DEV_TABLE 0x0000U
#define AMDVI_MMIO_CMD_BASE 0x0008U
#define AMDVI_MMIO_EVT_BASE 0x0010U
#define AMDVI_MMIO_CONTROL 0x0018U
#define AMDVI_MMIO_EFR 0x0030U
#define AMDVI_MMIO_EFR2 0x01A0U
#define AMDVI_CONTROL_IOMMU_ENABLE (1ULL << 0)
#define AMDVI_MMIO_CMD_HEAD 0x2000U
#define AMDVI_MMIO_CMD_TAIL 0x2008U
#define AMDVI_MMIO_EVT_HEAD 0x2010U
#define AMDVI_MMIO_EVT_TAIL 0x2018U
#define AMDVI_MMIO_STATUS 0x2020U
#define AMDVI_MMIO_STANDARD_WINDOW 0x4000U
#define AMDVI_RING_BYTES 8192U
#define AMDVI_CONTROL_EVENT_LOG (1ULL << 2)
#define AMDVI_CONTROL_COMWAIT (1ULL << 4)
#define AMDVI_CONTROL_CMD_BUFFER (1ULL << 12)
#define AMDVI_CONTROL_COHERENT (1ULL << 10)
#define AMDVI_STATUS_EVENT_OVERFLOW (1U << 0)
#define AMDVI_STATUS_EVENT_INT (1U << 1)
#define AMDVI_STATUS_COMWAIT_INT (1U << 2)
#define AMDVI_STATUS_EVENT_RUN (1U << 3)
#define AMDVI_CONTROL_ACTIVE_MASK ((1ULL << 0) | (1ULL << 2) | \
                                   (1ULL << 3) | (1ULL << 4) | \
                                   (1ULL << 12))
#define AMDVI_STATUS_ACTIVE_MASK (AMDVI_STATUS_EVENT_OVERFLOW | \
                                  AMDVI_STATUS_EVENT_INT | \
                                  AMDVI_STATUS_COMWAIT_INT | \
                                  AMDVI_STATUS_EVENT_RUN)
#define AMDVI_DTE_COUNT 65536U
#define AMDVI_DTE_SIZE 32U
#define AMDVI_DTE_TABLE_BYTES (AMDVI_DTE_COUNT * AMDVI_DTE_SIZE)
#define AMDVI_DTE_TABLE_PAGES (AMDVI_DTE_TABLE_BYTES / PAGE_SIZE)
#define AMDVI_QUEUE_ENTRIES 512U
#define AMDVI_RING_SIZE_ENCODING (9ULL << 56)
#define AMDVI_MAX_DOMAIN_ID 65536U
#define AMDVI_MAX_TABLE_PAGES_TOTAL 4096U
#define AMDVI_DOMAIN_MAX_TABLE_PAGES 256U /* 128 MiB needs ~67 */
#define AMDVI_MAX_MAPPED_PAGES_TOTAL 65536U

_Static_assert(AMDVI_DOMAIN_MAX_MAPPED_PAGES <=
                   AMDVI_MAX_MAPPED_PAGES_TOTAL,
               "AMD-Vi domain page cap exceeds its global mapped-page budget");
_Static_assert(AMDVI_DOMAIN_MAX_TABLE_PAGES <= AMDVI_MAX_TABLE_PAGES_TOTAL,
               "AMD-Vi domain table-page cap exceeds its global table budget");

#define AMDVI_AUTO_IOVA_BASE 0x10000000ULL
#define AMDVI_AUTO_IOVA_LIMIT 0x100000000ULL
#define AMDVI_ADDR_MASK 0x000FFFFFFFFFF000ULL
#define AMDVI_ADDR_LIMIT (1ULL << 52)
#define AMDVI_CMD_TYPE_SHIFT 28U
#define AMDVI_CMD_COMPLETION_WAIT 0x01U
#define AMDVI_CMD_INV_DEV_ENTRY 0x02U
#define AMDVI_CMD_INV_IOMMU_PAGES 0x03U
#define AMDVI_CMD_INV_ALL 0x08U
#define AMDVI_CMD_CWAIT_STORE 0x01U
#define AMDVI_INV_PAGES_SIZE 0x01U
#define AMDVI_INV_PAGES_PDE 0x02U
#define AMDVI_INV_ALL_ADDRESS 0x7FFFFFFFFFFFF000ULL
#define AMDVI_DTE_VALID (1ULL << 0)
#define AMDVI_DTE_TRANSLATION_VALID (1ULL << 1)
#define AMDVI_DTE_MODE4 (4ULL << 9)
#define AMDVI_DTE_READ (1ULL << 61)
#define AMDVI_DTE_WRITE (1ULL << 62)
#define AMDVI_PTE_PRESENT (1ULL << 0)
#define AMDVI_PTE_NEXT_LEVEL_SHIFT 9U
#define AMDVI_PTE_READ (1ULL << 61)
#define AMDVI_PTE_WRITE (1ULL << 62)
#define AMDVI_EVT_IO_FAULT 0x02U
#define AMDVI_EVT_FATAL_MIN 0x03U
#define AMDVI_EVT_FATAL_MAX 0x08U
#define AMDVI_IOMMU_TIMEOUT 1000000U
#define AMDVI_MAX_DOMAINS 1024U
#define AMDVI_IOMMU_EFR_IA (1ULL << 6)
#define AMDVI_IOMMU_EFR_HATS_MASK (3ULL << 10)
#define AMDVI_REQUESTER_SCOPE_BYTES (AMDVI_DTE_COUNT / 8U)

typedef struct {
    uint32_t ivhd10_scope_offset;
    uint32_t ivhd10_scope_length;
    uint32_t ivhd10_feature_report;
    uint32_t ivhd10_select_count;
    uint32_t ivhd10_all_count;
    uint32_t ivhd10_special_count;
    uint64_t ivhd10_mmio_base;
    uint16_t ivhd10_device_id;
    uint16_t ivhd10_capability_pointer;
    uint16_t ivhd10_segment;
    uint16_t ivhd10_info;
    uint8_t ivhd10_flags;
    uint32_t ivhd11_scope_offset;
    uint32_t ivhd11_scope_length;
    uint32_t ivhd11_attributes;
    uint32_t ivhd11_select_count;
    uint32_t ivhd11_all_count;
    uint32_t ivhd11_special_count;
    uint8_t ivhd11_flags;
    uint32_t ivhd10_count;
    uint32_t ivhd11_count;
} amdvi_ivhd_pair_state_t;

typedef struct { uint64_t data[4]; } amdvi_dte_t;
typedef struct { uint32_t data[4]; } amdvi_command_t;

static volatile uint8_t *amdvi_mmio;
static uint64_t amdvi_dte_phys;
static uint64_t amdvi_command_phys;
static uint64_t amdvi_event_phys;
static uint64_t amdvi_sem_phys;
static volatile uint64_t *amdvi_completion_sem;
static uint32_t amdvi_command_tail;
static uint32_t amdvi_event_head;
static uint64_t amdvi_completion_sequence;
static uint32_t amdvi_domain_count;
static uint32_t amdvi_table_pages_total;
static uint32_t amdvi_mapped_pages_total;
static uint64_t amdvi_did_bitmap[AMDVI_MAX_DOMAIN_ID / 64U];
static amdvi_domain_t *amdvi_requester_domains[AMDVI_DTE_COUNT];
static uint8_t amdvi_candidate_scope[AMDVI_REQUESTER_SCOPE_BYTES];
static uint8_t amdvi_active_scope[AMDVI_REQUESTER_SCOPE_BYTES];
static uint32_t amdvi_candidate_scope_select_count;
static uint8_t amdvi_candidate_scope_all;
static uint8_t amdvi_active_scope_all;
static spinlock_t amdvi_lock = SPINLOCK_INIT;
static int amdvi_ready;
static int amdvi_dma_blocked;
static int amdvi_quarantined;
static int amdvi_hardware_touched;
static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static int u32_add_checked(uint32_t a, uint32_t b, uint32_t *out) {
    if (a > UINT32_MAX - b) return -1;
    *out = a + b;
    return 0;
}

static void saturating_increment(uint32_t *value) {
    if (*value != UINT32_MAX) ++*value;
}

static int amdvi_candidate_scope_add(uint16_t devid) {
    uint32_t byte_index = (uint32_t)devid >> 3;
    uint8_t bit = (uint8_t)(1U << (devid & 7U));
    if (byte_index >= sizeof(amdvi_candidate_scope) ||
        (amdvi_candidate_scope[byte_index] & bit))
        return -1;
    amdvi_candidate_scope[byte_index] |= bit;
    saturating_increment(&amdvi_candidate_scope_select_count);
    return 0;
}

static int amdvi_active_scope_allows(uint16_t devid) {
    if (amdvi_active_scope_all) return 1;
    uint32_t byte_index = (uint32_t)devid >> 3;
    uint8_t bit = (uint8_t)(1U << (devid & 7U));
    return byte_index < sizeof(amdvi_active_scope) &&
           (amdvi_active_scope[byte_index] & bit) != 0U;
}

static int parse_ivhd(const uint8_t *table, uint32_t subtable_offset,
                      uint16_t subtable_length, uint8_t type,
                      amdvi_ivrs_info_t *info,
                      amdvi_ivhd_pair_state_t *pair) {
    const uint8_t *subtable = table + subtable_offset;
    uint32_t fixed_size = type == 0x10U
                              ? IVHD10_FIXED_SIZE : IVHD11_FIXED_SIZE;
    if (!pair || subtable_length < fixed_size) return -1;

    uint16_t segment = read_le16(subtable + 16U);
    uint64_t mmio_base = read_le64(subtable + 8U);
    if (!mmio_base || (mmio_base & 0xFFFU) != 0)
        info->dma_topology_reasons |= AMDVI_DMA_TOPOLOGY_MMIO_BASE;
    if (type == 0x10U) {
        saturating_increment(&pair->ivhd10_count);
        if (pair->ivhd10_count == 1U) {
            pair->ivhd10_scope_offset = subtable_offset + fixed_size;
            pair->ivhd10_scope_length = subtable_length - fixed_size;
            pair->ivhd10_device_id = read_le16(subtable + 4U);
            pair->ivhd10_capability_pointer = read_le16(subtable + 6U);
            pair->ivhd10_mmio_base = mmio_base;
            pair->ivhd10_segment = segment;
            pair->ivhd10_info = read_le16(subtable + 18U);
            pair->ivhd10_flags = subtable[1];
            pair->ivhd10_feature_report = read_le32(subtable + 20U);
        }
        if (segment != 0U) {
            saturating_increment(&info->nonzero_segment_unit_count);
            info->unsupported_reasons |=
                AMDVI_IVRS_UNSUPPORTED_NONZERO_SEGMENT;
            info->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_NONZERO_SEGMENT;
        }
    } else {
        saturating_increment(&pair->ivhd11_count);
        saturating_increment(&info->iommu_unit_count);
        if (segment == 0U) {
            saturating_increment(&info->segment0_unit_count);
        } else {
            saturating_increment(&info->nonzero_segment_unit_count);
            info->unsupported_reasons |=
                AMDVI_IVRS_UNSUPPORTED_NONZERO_SEGMENT;
            info->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_NONZERO_SEGMENT;
        }
        if (pair->ivhd11_count == 1U) {
            pair->ivhd11_scope_offset = subtable_offset + fixed_size;
            pair->ivhd11_scope_length = subtable_length - fixed_size;
            pair->ivhd11_flags = subtable[1];
            pair->ivhd11_attributes = read_le32(subtable + 20U);
            info->first_unit_type = type;
            info->first_unit_flags = subtable[1];
            info->first_unit_device_id = read_le16(subtable + 4U);
            info->first_unit_capability_pointer = read_le16(subtable + 6U);
            info->first_unit_mmio_base = mmio_base;
            info->first_unit_segment = segment;
            info->first_unit_info = read_le16(subtable + 18U);
            info->first_unit_efr = read_le64(subtable + 24U);
            info->first_unit_efr2 = read_le64(subtable + 32U);
        }
        if (read_le64(subtable + 32U) != 0U)
            info->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_EFR2_UNSUPPORTED;
    }

    uint32_t offset;
    if (u32_add_checked(subtable_offset, fixed_size, &offset) != 0)
        return -1;
    uint32_t end;
    if (u32_add_checked(subtable_offset, subtable_length, &end) != 0)
        return -1;
    uint32_t scope_select_count = 0U;
    uint32_t scope_all_count = 0U;
    uint32_t scope_special_count = 0U;

    while (offset < end) {
        uint32_t remaining = end - offset;
        if (remaining < 4U) return -1;

        const uint8_t *entry = table + offset;
        uint8_t entry_type = entry[0];
        uint32_t entry_length = 0;
        if (entry_type == 0xF0U) {
            /* HID device entries have a 22-byte fixed portion plus UID data. */
            if (remaining < 22U) return -1;
            uint8_t uid_type = entry[20];
            uint8_t uid_length = entry[21];
            if (uid_type > 2U || (uid_type == 0U && uid_length != 0U) ||
                uid_length > remaining - 22U)
                return -1;
            entry_length = 22U + uid_length;
            saturating_increment(&info->hid_scope_count);
            info->unsupported_reasons |= AMDVI_IVRS_UNSUPPORTED_HID_SCOPE;
        } else {
            uint8_t size_class = entry_type >> 6;
            if (size_class == 0U) {
                entry_length = 4U;
                if (entry_type > 4U) {
                    saturating_increment(&info->unknown_device_entry_count);
                    info->unsupported_reasons |=
                        AMDVI_IVRS_UNSUPPORTED_UNKNOWN_DEVICE_ENTRY;
                }
            } else if (size_class == 1U) {
                entry_length = 8U;
                if (entry_type != 64U && entry_type != 65U &&
                    entry_type != 66U && entry_type != 67U &&
                    entry_type != 70U && entry_type != 71U &&
                    entry_type != 72U) {
                    saturating_increment(&info->unknown_device_entry_count);
                    info->unsupported_reasons |=
                        AMDVI_IVRS_UNSUPPORTED_UNKNOWN_DEVICE_ENTRY;
                }
            } else {
                /* Reserved 16/32-byte classes are variable/opaque in IVRS.
                 * The enclosing IVHD length is still trusted only as a bound;
                 * stop parsing its entries rather than guessing a stride. */
                saturating_increment(&info->unknown_device_entry_count);
                saturating_increment(
                    &info->opaque_device_entry_subtable_count);
                info->unsupported_reasons |=
                    AMDVI_IVRS_UNSUPPORTED_OPAQUE_DEVICE_ENTRIES |
                    AMDVI_IVRS_UNSUPPORTED_UNKNOWN_DEVICE_ENTRY;
                info->fully_parsed = 0;
                break;
            }
        }
        if (entry_length > remaining) return -1;

        /* The existing single-IVHD path supports only DEV_ALL. A matching
         * QEMU IVHD10/11 pair may instead use explicit SELECT entries, which
         * are collected from IVHD11 and checked against the exact IVHD10
         * scope bytes before the hardware probe can run. */
        if (entry_type == 1U) {
            uint16_t device_id = read_le16(entry + 1U);
            uint8_t flags = entry[3];
            ++scope_all_count;
            if (device_id != 0U || flags != 0U)
                info->dma_topology_reasons |=
                    AMDVI_DMA_TOPOLOGY_DEVICE_ENTRY_FLAGS;
            if (type == 0x11U) {
                saturating_increment(&info->all_requester_entry_count);
                if (amdvi_candidate_scope_all ||
                    amdvi_candidate_scope_select_count != 0U)
                    info->dma_topology_reasons |=
                        AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE;
                amdvi_candidate_scope_all = 1U;
            }
        } else if (entry_type == 2U) {
            uint16_t device_id = read_le16(entry + 1U);
            uint8_t flags = entry[3];
            ++scope_select_count;
            if (flags != 0U)
                info->dma_topology_reasons |=
                    AMDVI_DMA_TOPOLOGY_DEVICE_ENTRY_FLAGS;
            if (type == 0x11U &&
                (amdvi_candidate_scope_all ||
                 amdvi_candidate_scope_add(device_id) != 0))
                info->dma_topology_reasons |=
                    AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE;
        } else if (entry_type == 0U) {
            if (entry[1] != 0U || entry[2] != 0U || entry[3] != 0U)
                info->dma_topology_reasons |=
                    AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE;
        } else if (entry_type == AMDVI_QEMU_SCOPE_SPECIAL_IOAPIC) {
            ++scope_special_count;
            /* QEMU's 8-byte IOAPIC pseudo-device entry is metadata, not a PCI
             * DMA requester. Accept only the exact zero-flag IOAPIC form. */
            if (entry[1] != 0U || entry[2] != 0U || entry[3] != 0U ||
                entry[4] != 0U ||
                read_le16(entry + 5U) != AMDVI_QEMU_IOAPIC_DEVID ||
                entry[7] != 1U || scope_special_count > 1U)
                info->dma_topology_reasons |=
                    AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE;
        } else {
            info->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_NOT_ALL_REQUESTERS;
        }

        if (entry_type == 66U || entry_type == 67U) {
            saturating_increment(&info->alias_scope_count);
            info->unsupported_reasons |= AMDVI_IVRS_UNSUPPORTED_ALIAS_SCOPE;
        }
        saturating_increment(&info->device_entry_count);
        offset += entry_length;
    }

    if (type == 0x10U) {
        pair->ivhd10_select_count = scope_select_count;
        pair->ivhd10_all_count = scope_all_count;
        pair->ivhd10_special_count = scope_special_count;
    } else {
        pair->ivhd11_select_count = scope_select_count;
        pair->ivhd11_all_count = scope_all_count;
        pair->ivhd11_special_count = scope_special_count;
    }

    return 0;
}

static void validate_ivhd_pair(const uint8_t *table,
                               amdvi_ivrs_info_t *info,
                               const amdvi_ivhd_pair_state_t *pair) {
    if (pair->ivhd10_count > 1U || pair->ivhd11_count != 1U) {
        info->dma_topology_reasons |= AMDVI_DMA_TOPOLOGY_IVHD_PAIR;
        return;
    }

    if (pair->ivhd10_count == 0U) {
        /* Preserve the original narrow real-firmware profile: one 0x11 with
         * zero IVHD flags and exactly one DEV_ALL, no aliases or extensions. */
        if (info->first_unit_flags != 0U)
            info->dma_topology_reasons |= AMDVI_DMA_TOPOLOGY_IVHD_FLAGS;
        if (pair->ivhd11_all_count != 1U ||
            pair->ivhd11_select_count != 0U ||
            pair->ivhd11_special_count != 0U ||
            !amdvi_candidate_scope_all ||
            amdvi_candidate_scope_select_count != 0U)
            info->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_NOT_ALL_REQUESTERS;
        return;
    }

    uint64_t efr = info->first_unit_efr;
    int xtsup = (efr & AMDVI_QEMU_EFR_XT) != 0U;
    uint64_t expected_efr = AMDVI_QEMU_EFR_PREFETCH |
                            AMDVI_QEMU_EFR_PPR |
                            AMDVI_QEMU_EFR_GT |
                            AMDVI_QEMU_EFR_IA |
                            AMDVI_QEMU_EFR_GA |
                            AMDVI_QEMU_EFR_HE |
                            AMDVI_QEMU_EFR_HATS |
                            AMDVI_QEMU_EFR_GATS;
    if (xtsup) expected_efr |= AMDVI_QEMU_EFR_XT;
    uint64_t expected_feature_report_full =
        (48ULL << 30) | (48ULL << 28) | (1ULL << 2) | (1ULL << 6) |
        (xtsup ? 1ULL : 0ULL);
    uint32_t expected_feature_report =
        (uint32_t)expected_feature_report_full;

    if (pair->ivhd10_device_id != info->first_unit_device_id ||
        pair->ivhd10_capability_pointer !=
            info->first_unit_capability_pointer ||
        pair->ivhd10_mmio_base != info->first_unit_mmio_base ||
        pair->ivhd10_segment != info->first_unit_segment ||
        pair->ivhd10_info != info->first_unit_info ||
        pair->ivhd10_flags != AMDVI_QEMU_IVHD10_FLAGS ||
        pair->ivhd11_flags != AMDVI_QEMU_IVHD11_FLAGS ||
        pair->ivhd11_attributes != 0U ||
        pair->ivhd10_feature_report != expected_feature_report ||
        efr != expected_efr || info->first_unit_efr2 != 0U ||
        !(info->ivinfo & AMDVI_IVINFO_EFRSUP) ||
        pair->ivhd10_scope_length != pair->ivhd11_scope_length ||
        memcmp(table + pair->ivhd10_scope_offset,
               table + pair->ivhd11_scope_offset,
               pair->ivhd10_scope_length) != 0 ||
        pair->ivhd10_select_count != pair->ivhd11_select_count ||
        pair->ivhd10_all_count != pair->ivhd11_all_count ||
        pair->ivhd10_special_count != pair->ivhd11_special_count) {
        info->dma_topology_reasons |= AMDVI_DMA_TOPOLOGY_IVHD_PAIR;
    }

    if (pair->ivhd11_all_count > 1U ||
        (pair->ivhd11_all_count &&
         (pair->ivhd11_select_count ||
          amdvi_candidate_scope_select_count != 0U)) ||
        (!pair->ivhd11_all_count &&
         (!pair->ivhd11_select_count ||
          amdvi_candidate_scope_select_count !=
              pair->ivhd11_select_count)) ||
        pair->ivhd11_special_count > 1U) {
        info->dma_topology_reasons |=
            AMDVI_DMA_TOPOLOGY_REQUESTER_SCOPE;
    }
}

static int parse_ivmd(const uint8_t *table, uint32_t offset,
                      uint16_t length, amdvi_ivrs_info_t *info) {
    if (length != IVMD_FIXED_SIZE) return -1;
    const uint8_t *subtable = table + offset;
    uint16_t segment = read_le16(subtable + 8U);
    for (uint32_t reserved_offset = 10U; reserved_offset < 16U;
         ++reserved_offset) {
        if (subtable[reserved_offset] != 0) return -1;
    }

    uint64_t start = read_le64(subtable + 16U);
    uint64_t span = read_le64(subtable + 24U);
    if (!span || start > UINT64_MAX - span) return -1;

    saturating_increment(&info->ivmd_block_count);
    info->has_ivmd = 1;
    info->unsupported_reasons |= AMDVI_IVRS_UNSUPPORTED_IVMD;
    info->dma_topology_reasons |= AMDVI_DMA_TOPOLOGY_IVMD_PRESENT;
    if (segment != 0)
        info->unsupported_reasons |=
            AMDVI_IVRS_UNSUPPORTED_NONZERO_SEGMENT;
    return 0;
}

int amdvi_ivrs_discover(uint64_t hhdm, amdvi_ivrs_info_t *out) {
    if (!out) return AMDVI_DISCOVERY_MALFORMED;
    memset(out, 0, sizeof(*out));

    const uint8_t *table = acpi_find_table("IVRS", hhdm);
    if (!table) return AMDVI_DISCOVERY_NO_TABLE;
    if (memcmp(table, "IVRS", 4U) != 0) return AMDVI_DISCOVERY_MALFORMED;

    uint32_t table_length = read_le32(table + 4U);
    if (table_length < IVRS_FIXED_HEADER_SIZE ||
        table_length > 1024U * 1024U || read_le64(table + 40U) != 0)
        return AMDVI_DISCOVERY_MALFORMED;
    out->table_length = table_length;
    out->ivinfo = read_le32(table + 36U);
    out->fully_parsed = 1;
    amdvi_ivhd_pair_state_t pair = {0};
    memset(amdvi_candidate_scope, 0, sizeof(amdvi_candidate_scope));
    amdvi_candidate_scope_select_count = 0U;
    amdvi_candidate_scope_all = 0U;

    uint32_t offset = IVRS_FIXED_HEADER_SIZE;
    while (offset < table_length) {
        if (table_length - offset < IVRS_SUBTABLE_HEADER_SIZE)
            return AMDVI_DISCOVERY_MALFORMED;
        const uint8_t *subtable = table + offset;
        uint8_t type = subtable[0];
        uint16_t length = read_le16(subtable + 2U);
        if (length < IVRS_SUBTABLE_HEADER_SIZE ||
            length > table_length - offset)
            return AMDVI_DISCOVERY_MALFORMED;
        saturating_increment(&out->subtable_count);

        if (type == 0x10U || type == 0x11U) {
            if (parse_ivhd(table, offset, length, type, out, &pair) != 0)
                return AMDVI_DISCOVERY_MALFORMED;
        } else if (type == 0x20U || type == 0x21U || type == 0x22U) {
            if (parse_ivmd(table, offset, length, out) != 0)
                return AMDVI_DISCOVERY_MALFORMED;
        } else {
            saturating_increment(&out->unknown_subtable_count);
            out->fully_parsed = 0;
            out->dma_topology_reasons |=
                AMDVI_DMA_TOPOLOGY_UNSUPPORTED_SUBTABLE;
            if (type == 0x40U) {
                out->unsupported_reasons |= AMDVI_IVRS_UNSUPPORTED_IVHD_40;
            } else {
                out->unsupported_reasons |=
                    AMDVI_IVRS_UNSUPPORTED_UNKNOWN_SUBTABLE;
            }
        }

        offset += length;
    }

    validate_ivhd_pair(table, out, &pair);
    if (out->iommu_unit_count != 1U)
        out->dma_topology_reasons |=
            AMDVI_DMA_TOPOLOGY_NOT_ONE_IVHD11;
    out->dma_topology_candidate =
        (uint8_t)(out->dma_topology_reasons == 0U &&
                  out->iommu_unit_count == 1U &&
                  out->first_unit_type == 0x11U &&
                  out->segment0_unit_count == 1U &&
                  !out->has_ivmd && out->fully_parsed);

    return out->unsupported_reasons
               ? AMDVI_DISCOVERY_PARSED_WITH_UNSUPPORTED
               : AMDVI_DISCOVERY_PARSED;
}

static uint64_t mmio_read64(const volatile uint8_t *base, uint32_t offset) {
    return *(const volatile uint64_t *)(base + offset);
}

static uint32_t mmio_read32(const volatile uint8_t *base, uint32_t offset) {
    return *(const volatile uint32_t *)(base + offset);
}

int amdvi_hardware_probe(const amdvi_ivrs_info_t *ivrs,
                         amdvi_hardware_info_t *out) {
    if (!ivrs || !out) return -1;
    memset(out, 0, sizeof(*out));
    if (!ivrs->dma_topology_candidate ||
        ivrs->iommu_unit_count != 1U ||
        ivrs->first_unit_type != 0x11U ||
        ivrs->first_unit_segment != 0U ||
        ivrs->first_unit_mmio_base < 0x100000ULL ||
        (ivrs->first_unit_mmio_base & 0xFFFU) != 0U ||
        ivrs->first_unit_capability_pointer < 0x40U ||
        ivrs->first_unit_capability_pointer > 0xF4U ||
        (ivrs->first_unit_capability_pointer & 3U) != 0U)
        return -1;

    /* IVHD device IDs are segment-local BDF values. Require the IOMMU
     * function to be on the validated PCI topology before touching its MMIO. */
    uint8_t bus = (uint8_t)(ivrs->first_unit_device_id >> 8);
    uint8_t device = (uint8_t)((ivrs->first_unit_device_id >> 3) & 0x1FU);
    uint8_t function = (uint8_t)(ivrs->first_unit_device_id & 7U);
    if (!pci_function_reachable(bus, device, function) ||
        pci_read16(bus, device, function, 0x00U) != AMDVI_PCI_VENDOR_ID ||
        pci_read16(bus, device, function, 0x02U) == 0xFFFFU ||
        ((pci_read32(bus, device, function, 0x0CU) >> 16) & 0x7FU) != 0U)
        return -1;

    /* The IVHD capability pointer must identify the unique AMD IOMMU entry
     * in this function's conventional PCI capability list. Do not trust a
     * firmware-supplied offset that merely happens to read a plausible dword. */
    uint16_t pci_status = pci_read16(bus, device, function, 0x06U);
    if (!(pci_status & (1U << 4))) return -1;
    uint8_t cap_ptr = (uint8_t)(pci_read16(bus, device, function, 0x34U) &
                                0xFCU);
    uint8_t visited[256] = {0};
    uint32_t amd_cap_count = 0;
    int ivhd_cap_found = 0;
    for (uint32_t step = 0; cap_ptr; ++step) {
        if (step >= 48U || cap_ptr < 0x40U || cap_ptr > 0xFCU ||
            (cap_ptr & 3U) || visited[cap_ptr])
            return -1;
        visited[cap_ptr] = 1;
        uint32_t header = pci_read32(bus, device, function, cap_ptr);
        if (header == UINT32_MAX) return -1;
        if ((header & 0xFFU) == AMDVI_PCI_CAP_ID) {
            ++amd_cap_count;
            if (cap_ptr == ivrs->first_unit_capability_pointer)
                ivhd_cap_found = 1;
        }
        cap_ptr = (uint8_t)((header >> 8) & 0xFCU);
    }
    if (!ivhd_cap_found || amd_cap_count != 1U) return -1;

    uint8_t cap = (uint8_t)ivrs->first_unit_capability_pointer;
    uint32_t capability = pci_read32(bus, device, function, cap);
    uint32_t base_low = pci_read32(bus, device, function,
                                   (uint8_t)(cap + 4U));
    uint32_t base_high = pci_read32(bus, device, function,
                                    (uint8_t)(cap + 8U));
    if (capability == UINT32_MAX || base_low == UINT32_MAX ||
        base_high == UINT32_MAX ||
        (capability & 0xFFU) != AMDVI_PCI_CAP_ID ||
        (base_low & AMDVI_PCI_BASE_RESERVED_MASK) != 0U ||
        (base_high & 0xFFF00000U) != 0U)
        return -1;
    uint64_t programmed_base = ((uint64_t)base_high << 32) |
                               (uint64_t)(base_low &
                                          AMDVI_PCI_BASE_ADDRESS_MASK);
    if (programmed_base != ivrs->first_unit_mmio_base) return -1;

    uint64_t mmio_phys = ivrs->first_unit_mmio_base;
    const uint64_t mmio_pages = AMDVI_MMIO_STANDARD_WINDOW / PAGE_SIZE;
    if (mmio_phys > ((1ULL << 52) - AMDVI_MMIO_STANDARD_WINDOW) ||
        !pmm_phys_range_is_device_mmio(mmio_phys, mmio_pages) ||
        mmio_protect_phys_range(mmio_phys, mmio_pages) != 0)
        return -1;
    uint64_t mmio_virt = vmm_map_mmio_try(mmio_phys,
                                         AMDVI_MMIO_STANDARD_WINDOW);
    if (!mmio_virt) return -1;

    out->pci_capability = capability;
    out->pci_mmio_base = programmed_base;
    out->mmio_virtual = mmio_virt;

    uint64_t control = mmio_read64((const volatile uint8_t *)mmio_virt,
                                   AMDVI_MMIO_CONTROL);
    out->translation_was_enabled =
        (uint8_t)((control & AMDVI_CONTROL_IOMMU_ENABLE) != 0U);

    /* Command/event head and tail registers contain byte offsets into their
     * 8-KiB rings. Validate that the standard register window is live and its
     * current cursors are aligned/in-range before any future backend writes.
     * This remains read-only and does not authorize DMA. */
    const volatile uint8_t *mmio = (const volatile uint8_t *)mmio_virt;
    uint32_t command_head = mmio_read32(mmio, AMDVI_MMIO_CMD_HEAD);
    uint32_t command_tail = mmio_read32(mmio, AMDVI_MMIO_CMD_TAIL);
    uint32_t event_head = mmio_read32(mmio, AMDVI_MMIO_EVT_HEAD);
    uint32_t event_tail = mmio_read32(mmio, AMDVI_MMIO_EVT_TAIL);
    uint32_t status = mmio_read32(mmio, AMDVI_MMIO_STATUS);
    uint64_t dte_base = mmio_read64(mmio, AMDVI_MMIO_DEV_TABLE);
    uint64_t cmd_base = mmio_read64(mmio, AMDVI_MMIO_CMD_BASE);
    uint64_t event_base = mmio_read64(mmio, AMDVI_MMIO_EVT_BASE);
    if (command_head == UINT32_MAX || command_tail == UINT32_MAX ||
        event_head == UINT32_MAX || event_tail == UINT32_MAX ||
        status == UINT32_MAX || command_head >= AMDVI_RING_BYTES ||
        command_tail >= AMDVI_RING_BYTES || event_head >= AMDVI_RING_BYTES ||
        event_tail >= AMDVI_RING_BYTES || (command_head & 15U) ||
        (command_tail & 15U) || (event_head & 15U) || (event_tail & 15U))
        return -1;

    /* This backend only takes ownership from a reset-like state. If firmware
     * left any table/queue programmed or running, it may still have cached
     * requester translations even though IOMMU_EN itself is clear. */
    out->firmware_state_clean = (uint8_t)(
        !out->translation_was_enabled && dte_base == 0U && cmd_base == 0U &&
        event_base == 0U && command_head == 0U && command_tail == 0U &&
        event_head == 0U && event_tail == 0U &&
        (status & AMDVI_STATUS_ACTIVE_MASK) == 0U && control == 0U);

    int ivinfo_efr = (ivrs->ivinfo & AMDVI_IVINFO_EFRSUP) != 0U;
    int pci_cap_efr = (capability & AMDVI_PCI_CAP_EFR) != 0U;
    if (ivinfo_efr != pci_cap_efr) return -1;
    if (ivinfo_efr) {
        const volatile uint8_t *mmio =
            (const volatile uint8_t *)mmio_virt;
        out->efr = mmio_read64(mmio, AMDVI_MMIO_EFR);
        out->efr2 = mmio_read64(mmio, AMDVI_MMIO_EFR2);
        out->efr_valid = 1U;
        if (out->efr != ivrs->first_unit_efr ||
            out->efr2 != ivrs->first_unit_efr2)
            return -1;
    } else if (ivrs->first_unit_efr || ivrs->first_unit_efr2) {
        return -1;
    }

    out->hardware_validated = 1U;
    return 0;
}

static uint64_t *amdvi_table_at(uint64_t phys) {
    return (uint64_t *)(uintptr_t)pmm_phys_to_virt(phys);
}

static amdvi_dte_t *amdvi_dte_table(void) {
    return (amdvi_dte_t *)(uintptr_t)pmm_phys_to_virt(amdvi_dte_phys);
}

static volatile uint32_t *amdvi_event_ring(void) {
    return (volatile uint32_t *)(uintptr_t)pmm_phys_to_virt(amdvi_event_phys);
}

static volatile uint32_t *amdvi_command_ring(void) {
    return (volatile uint32_t *)(uintptr_t)pmm_phys_to_virt(amdvi_command_phys);
}

static uint32_t amdvi_reg_read32(uint32_t offset) {
    if (!amdvi_mmio || offset > AMDVI_MMIO_STATUS ||
        offset > AMDVI_MMIO_STANDARD_WINDOW - sizeof(uint32_t))
        return UINT32_MAX;
    return mmio_read32(amdvi_mmio, offset);
}

static uint64_t amdvi_reg_read64(uint32_t offset) {
    if (!amdvi_mmio || offset > AMDVI_MMIO_STATUS ||
        offset > AMDVI_MMIO_STANDARD_WINDOW - sizeof(uint64_t))
        return UINT64_MAX;
    return mmio_read64(amdvi_mmio, offset);
}

static void amdvi_reg_write32(uint32_t offset, uint32_t value) {
    if (!amdvi_mmio || offset > AMDVI_MMIO_STATUS ||
        offset > AMDVI_MMIO_STANDARD_WINDOW - sizeof(uint32_t))
        kpanic("amdvi: out-of-window 32-bit register write %lx",
               (uint64_t)offset);
    *(volatile uint32_t *)(amdvi_mmio + offset) = value;
}

static void amdvi_reg_write64(uint32_t offset, uint64_t value) {
    if (!amdvi_mmio || offset > AMDVI_MMIO_STATUS ||
        offset > AMDVI_MMIO_STANDARD_WINDOW - sizeof(uint64_t))
        kpanic("amdvi: out-of-window 64-bit register write %lx",
               (uint64_t)offset);
    *(volatile uint64_t *)(amdvi_mmio + offset) = value;
}

static void amdvi_quarantine_panic(const char *reason) {
    amdvi_dma_blocked = 1;
    amdvi_quarantined = 1;
    kpanic("amdvi: DMA state quarantined: %s", reason);
}

static int amdvi_ring_cursor_valid(uint32_t cursor) {
    return cursor < AMDVI_RING_BYTES && (cursor & 15U) == 0U;
}

/* The event log is a hardware-owned ring. Inspect, but do not consume, entries
 * here so ordinary I/O faults remain visible to the kernel fault monitor. */
static int amdvi_fatal_event_pending_locked(void) {
    uint32_t status = amdvi_reg_read32(AMDVI_MMIO_STATUS);
    if (status == UINT32_MAX || (status & AMDVI_STATUS_EVENT_OVERFLOW))
        return 1;
    uint32_t tail = amdvi_reg_read32(AMDVI_MMIO_EVT_TAIL);
    if (!amdvi_ring_cursor_valid(amdvi_event_head) ||
        !amdvi_ring_cursor_valid(tail))
        return 1;
    uint32_t cursor = amdvi_event_head;
    for (uint32_t scanned = 0; cursor != tail &&
         scanned < AMDVI_QUEUE_ENTRIES; ++scanned) {
        volatile uint32_t *event = amdvi_event_ring() + cursor / 4U;
        uint32_t type = (event[1] >> 28) & 0xFU;
        if (type == 1U ||
            (type >= AMDVI_EVT_FATAL_MIN &&
             type <= AMDVI_EVT_FATAL_MAX))
            return 1;
        cursor = (cursor + 16U) % AMDVI_RING_BYTES;
    }
    return cursor != tail;
}

static void amdvi_queue_command_locked(const amdvi_command_t *command) {
    if (!amdvi_ready || amdvi_quarantined || !command)
        amdvi_quarantine_panic("command queue is unavailable");
    uint32_t next = (amdvi_command_tail + 16U) % AMDVI_RING_BYTES;
    int slot_ready = 0;
    for (uint32_t spin = 0; spin < AMDVI_IOMMU_TIMEOUT; ++spin) {
        uint32_t head = amdvi_reg_read32(AMDVI_MMIO_CMD_HEAD);
        if (head == UINT32_MAX || !amdvi_ring_cursor_valid(head))
            amdvi_quarantine_panic("invalid command head register");
        if (next != head) {
            slot_ready = 1;
            break;
        }
        cpu_pause();
    }
    if (!slot_ready)
        amdvi_quarantine_panic("command ring remained full");

    volatile uint32_t *ring = amdvi_command_ring();
    uint32_t word = amdvi_command_tail / 4U;
    for (uint32_t i = 0; i < 4U; ++i) ring[word + i] = command->data[i];
    __sync_synchronize();
    amdvi_command_tail = next;
    /* CMD_HEAD/TAIL are byte offsets, in 16-byte steps. */
    amdvi_reg_write32(AMDVI_MMIO_CMD_TAIL, amdvi_command_tail);
}

static void amdvi_completion_wait_locked(void) {
    if (!amdvi_completion_sem || !amdvi_sem_phys ||
        amdvi_sem_phys >= (1ULL << 48))
        amdvi_quarantine_panic("invalid completion semaphore address");
    if (++amdvi_completion_sequence == 0U)
        amdvi_quarantine_panic("completion sequence exhausted");
    uint64_t sequence = amdvi_completion_sequence;
    *amdvi_completion_sem = ~sequence;
    __sync_synchronize();
    amdvi_command_t command = {{0, 0, 0, 0}};
    command.data[0] = (uint32_t)amdvi_sem_phys | AMDVI_CMD_CWAIT_STORE;
    command.data[1] = (uint32_t)(amdvi_sem_phys >> 32);
    command.data[2] = (uint32_t)sequence;
    command.data[3] = (uint32_t)(sequence >> 32);
    command.data[1] |= AMDVI_CMD_COMPLETION_WAIT << AMDVI_CMD_TYPE_SHIFT;
    amdvi_queue_command_locked(&command);

    for (uint32_t spin = 0; spin < AMDVI_IOMMU_TIMEOUT; ++spin) {
        if (*amdvi_completion_sem == sequence) {
            __sync_synchronize();
            if (amdvi_fatal_event_pending_locked())
                amdvi_quarantine_panic("fatal AMD-Vi event or event overflow");
            return;
        }
        cpu_pause();
    }
    amdvi_quarantine_panic("completion wait timed out");
}

static void amdvi_invalidate_device_locked(uint16_t devid) {
    amdvi_command_t command = {{0, 0, 0, 0}};
    command.data[0] = devid;
    command.data[1] = AMDVI_CMD_INV_DEV_ENTRY << AMDVI_CMD_TYPE_SHIFT;
    amdvi_queue_command_locked(&command);
}

static void amdvi_invalidate_domain_locked(uint32_t did) {
    if (did >= AMDVI_MAX_DOMAIN_ID)
        amdvi_quarantine_panic("invalid domain ID in invalidation");
    amdvi_command_t command = {{0, 0, 0, 0}};
    command.data[1] = (AMDVI_CMD_INV_IOMMU_PAGES <<
                       AMDVI_CMD_TYPE_SHIFT) | did;
    command.data[2] = (uint32_t)AMDVI_INV_ALL_ADDRESS |
                      AMDVI_INV_PAGES_SIZE | AMDVI_INV_PAGES_PDE;
    command.data[3] = (uint32_t)(AMDVI_INV_ALL_ADDRESS >> 32);
    amdvi_queue_command_locked(&command);
}

static void amdvi_invalidate_domain_sync_locked(uint32_t did) {
    amdvi_invalidate_domain_locked(did);
    amdvi_completion_wait_locked();
}

static void amdvi_invalidate_requester_domain_sync_locked(
    uint16_t devid, uint32_t did) {
    amdvi_invalidate_device_locked(devid);
    amdvi_invalidate_domain_locked(did);
    amdvi_completion_wait_locked();
}

static uint32_t amdvi_did_alloc_locked(void) {
    for (uint32_t did = 1; did < AMDVI_MAX_DOMAIN_ID; ++did) {
        uint32_t word = did / 64U;
        uint64_t bit = 1ULL << (did % 64U);
        if (!(amdvi_did_bitmap[word] & bit)) {
            amdvi_did_bitmap[word] |= bit;
            return did;
        }
    }
    return 0;
}

static void amdvi_did_release_locked(uint32_t did) {
    if (!did || did >= AMDVI_MAX_DOMAIN_ID)
        kpanic("amdvi: invalid domain ID release %lu", (uint64_t)did);
    uint32_t word = did / 64U;
    uint64_t bit = 1ULL << (did % 64U);
    if (!(amdvi_did_bitmap[word] & bit))
        kpanic("amdvi: domain ID released twice %lu", (uint64_t)did);
    amdvi_did_bitmap[word] &= ~bit;
}

static int amdvi_page_mapped(uint64_t root, uint64_t iova) {
    uint64_t *table = amdvi_table_at(root);
    for (uint32_t level = 4U; level > 1U; --level) {
        uint32_t shift = 12U + 9U * (level - 1U);
        uint64_t entry = table[(iova >> shift) & 0x1FFU];
        if (!(entry & AMDVI_PTE_PRESENT)) return 0;
        uint32_t next_level = (uint32_t)((entry >>
            AMDVI_PTE_NEXT_LEVEL_SHIFT) & 7U);
        if (next_level != level - 1U) return -1;
        table = amdvi_table_at(entry & AMDVI_ADDR_MASK);
    }
    return (table[(iova >> 12) & 0x1FFU] & AMDVI_PTE_PRESENT) != 0U;
}

static int amdvi_slpt_map(amdvi_domain_t *dom, uint64_t iova,
                          uint64_t phys, uint8_t permissions) {
    uint64_t *table = amdvi_table_at(dom->slpt_root);
    for (uint32_t level = 4U; level > 1U; --level) {
        uint32_t shift = 12U + 9U * (level - 1U);
        uint64_t *slot = &table[(iova >> shift) & 0x1FFU];
        if (!(*slot & AMDVI_PTE_PRESENT)) {
            if (dom->table_pages >= AMDVI_DOMAIN_MAX_TABLE_PAGES ||
                amdvi_table_pages_total >= AMDVI_MAX_TABLE_PAGES_TOTAL)
                return -1;
            uint64_t frame = pmm_alloc_user_frames(1U);
            if (!frame) return -1;
            if (frame >= AMDVI_ADDR_LIMIT || (frame & (PAGE_SIZE - 1U))) {
                pmm_free_frames(frame, 1U);
                return -1;
            }
            /* Intermediate entries allow both directions; leaf permissions
             * below impose the mapping's actual read/write policy. */
            *slot = frame | AMDVI_PTE_PRESENT | AMDVI_PTE_READ |
                    AMDVI_PTE_WRITE |
                    ((uint64_t)(level - 1U) <<
                     AMDVI_PTE_NEXT_LEVEL_SHIFT);
            ++dom->table_pages;
            ++amdvi_table_pages_total;
        } else if (((*slot >> AMDVI_PTE_NEXT_LEVEL_SHIFT) & 7U) !=
                   level - 1U) {
            return -1;
        }
        table = amdvi_table_at(*slot & AMDVI_ADDR_MASK);
    }
    uint64_t *leaf = &table[(iova >> 12) & 0x1FFU];
    if (*leaf & AMDVI_PTE_PRESENT) return -1;
    uint64_t flags = AMDVI_PTE_PRESENT;
    if (permissions & AMDVI_DMA_READ) flags |= AMDVI_PTE_READ;
    if (permissions & AMDVI_DMA_WRITE) flags |= AMDVI_PTE_WRITE;
    *leaf = phys | flags;
    return 0;
}

static int amdvi_slpt_unmap(uint64_t root, uint64_t iova) {
    uint64_t *table = amdvi_table_at(root);
    for (uint32_t level = 4U; level > 1U; --level) {
        uint32_t shift = 12U + 9U * (level - 1U);
        uint64_t entry = table[(iova >> shift) & 0x1FFU];
        if (!(entry & AMDVI_PTE_PRESENT) ||
            ((entry >> AMDVI_PTE_NEXT_LEVEL_SHIFT) & 7U) != level - 1U)
            return -1;
        table = amdvi_table_at(entry & AMDVI_ADDR_MASK);
    }
    uint64_t *leaf = &table[(iova >> 12) & 0x1FFU];
    if (!(*leaf & AMDVI_PTE_PRESENT)) return -1;
    *leaf = 0;
    return 0;
}

static uint32_t amdvi_slpt_free_tree(uint64_t frame, uint32_t level) {
    uint32_t freed_pages = 1U;
    if (level > 1U) {
        uint64_t *table = amdvi_table_at(frame);
        for (uint32_t i = 0; i < 512U; ++i) {
            uint64_t entry = table[i];
            if (!(entry & AMDVI_PTE_PRESENT)) continue;
            if (((entry >> AMDVI_PTE_NEXT_LEVEL_SHIFT) & 7U) != level - 1U)
                kpanic("amdvi: malformed SLPT while freeing a domain");
            freed_pages += amdvi_slpt_free_tree(entry & AMDVI_ADDR_MASK,
                                                level - 1U);
        }
    }
    pmm_free_frames(frame, 1U);
    return freed_pages;
}

static uint16_t amdvi_domain_devid(const amdvi_domain_t *dom) {
    return (uint16_t)(((uint16_t)dom->bus << 8) |
                      ((uint16_t)dom->dev << 3) | dom->fn);
}

static int amdvi_set_dte_translation_locked(amdvi_domain_t *dom) {
    uint16_t devid = amdvi_domain_devid(dom);
    amdvi_dte_t *dte = &amdvi_dte_table()[devid];
    /* Keep V=1 and TV=0 while changing the 128-bit DMA half. TV is the final
     * publication store, so every transient image remains default-deny. */
    dte->data[0] = AMDVI_DTE_VALID;
    dte->data[1] = dom->did;
    dte->data[2] = 0;
    dte->data[3] = 0;
    __sync_synchronize();
    dte->data[0] = AMDVI_DTE_VALID | AMDVI_DTE_MODE4 |
                   (dom->slpt_root & AMDVI_ADDR_MASK) |
                   AMDVI_DTE_READ | AMDVI_DTE_WRITE;
    __sync_synchronize();
    dte->data[0] |= AMDVI_DTE_TRANSLATION_VALID;
    __sync_synchronize();
    return 0;
}

static void amdvi_set_dte_deny_locked(amdvi_domain_t *dom) {
    amdvi_dte_t *dte = &amdvi_dte_table()[amdvi_domain_devid(dom)];
    /* Preserve V while clearing TV first. A TV=0 DTE with V=1 denies a page
     * walk; V=0 would mean pass-through and must never be written. */
    dte->data[0] = AMDVI_DTE_VALID;
    __sync_synchronize();
}

static uint64_t amdvi_slpt_pages_free(amdvi_domain_t *dom) {
    if (!dom->slpt_root) return 0;
    if (dom->mapped_pages > amdvi_mapped_pages_total)
        kpanic("amdvi: global mapped-page accounting underflow");
    if (dom->table_pages > amdvi_table_pages_total)
        kpanic("amdvi: global SLPT accounting underflow");
    amdvi_mapped_pages_total -= dom->mapped_pages;
    uint32_t freed = amdvi_slpt_free_tree(dom->slpt_root, 4U);
    if (freed != dom->table_pages)
        kpanic("amdvi: SLPT page accounting mismatch (%lu != %lu)",
               (uint64_t)freed, (uint64_t)dom->table_pages);
    amdvi_table_pages_total -= freed;
    dom->slpt_root = 0;
    dom->table_pages = 0;
    dom->mapped_pages = 0;
    return freed;
}

int amdvi_init(uint64_t hhdm) {
    (void)hhdm;
    if (amdvi_ready || amdvi_hardware_touched || amdvi_quarantined) return -1;

    amdvi_ivrs_info_t ivrs;
    int discovery = amdvi_ivrs_discover(hhdm, &ivrs);
    if ((discovery != AMDVI_DISCOVERY_PARSED &&
         discovery != AMDVI_DISCOVERY_PARSED_WITH_UNSUPPORTED) ||
        !ivrs.dma_topology_candidate)
        return -1;
    amdvi_hardware_info_t hardware;
    if (amdvi_hardware_probe(&ivrs, &hardware) != 0 ||
        !hardware.hardware_validated || !hardware.firmware_state_clean ||
        hardware.translation_was_enabled ||
        hardware.pci_mmio_base != ivrs.first_unit_mmio_base ||
        (hardware.efr_valid &&
         (hardware.efr & AMDVI_IOMMU_EFR_HATS_MASK) ==
             AMDVI_IOMMU_EFR_HATS_MASK))
        return -1;

    /* Reconfirm the platform's early boot invariant immediately before taking
     * over the unit: no PCI Bus Master, ATS, PRI, or PASID requester is active. */
    uint32_t bus_master_count = 0;
    uint32_t interrupt_count = 0;
    if (pci_quiesce_all_devices(&bus_master_count, &interrupt_count) != 0 ||
        pci_quiesce_extended_dma_features() != 0)
        return -1;

    /* Freeze the ACPI-declared requester routing set before enabling the
     * IOMMU. Domain creation below must reject BDFs outside this set. */
    memcpy(amdvi_active_scope, amdvi_candidate_scope,
           sizeof(amdvi_active_scope));
    amdvi_active_scope_all = amdvi_candidate_scope_all;

    amdvi_mmio = (volatile uint8_t *)(uintptr_t)hardware.mmio_virtual;
    amdvi_dte_phys = 0;
    amdvi_command_phys = 0;
    amdvi_event_phys = 0;
    amdvi_sem_phys = 0;
    amdvi_completion_sem = 0;
    amdvi_command_tail = 0;
    amdvi_event_head = 0;
    amdvi_completion_sequence = 0;
    amdvi_domain_count = 0;
    amdvi_table_pages_total = 0;
    amdvi_mapped_pages_total = 0;
    memset(amdvi_did_bitmap, 0, sizeof(amdvi_did_bitmap));
    amdvi_did_bitmap[0] = 1U;
    memset(amdvi_requester_domains, 0, sizeof(amdvi_requester_domains));
    amdvi_dma_blocked = 0;
    amdvi_quarantined = 0;
    amdvi_ready = 0;

    uint64_t dte_phys = pmm_alloc_user_frames_aligned(
        AMDVI_DTE_TABLE_PAGES, AMDVI_DTE_TABLE_PAGES);
    uint64_t command_phys = pmm_alloc_user_frames_aligned(2U, 2U);
    uint64_t event_phys = pmm_alloc_user_frames_aligned(2U, 2U);
    uint64_t sem_phys = pmm_alloc_user_frames(1U);
    if (!dte_phys || !command_phys || !event_phys || !sem_phys) {
        if (dte_phys) pmm_free_frames(dte_phys, AMDVI_DTE_TABLE_PAGES);
        if (command_phys) pmm_free_frames(command_phys, 2U);
        if (event_phys) pmm_free_frames(event_phys, 2U);
        if (sem_phys) pmm_free_frames(sem_phys, 1U);
        amdvi_mmio = 0;
        return -1;
    }
    if ((dte_phys & (AMDVI_DTE_TABLE_BYTES - 1U)) ||
        (command_phys & (AMDVI_RING_BYTES - 1U)) ||
        (event_phys & (AMDVI_RING_BYTES - 1U)) ||
        (sem_phys & 7U) ||
        dte_phys >= AMDVI_ADDR_LIMIT - AMDVI_DTE_TABLE_BYTES ||
        command_phys >= AMDVI_ADDR_LIMIT - AMDVI_RING_BYTES ||
        event_phys >= AMDVI_ADDR_LIMIT - AMDVI_RING_BYTES ||
        sem_phys >= (1ULL << 48)) {
        pmm_free_frames(dte_phys, AMDVI_DTE_TABLE_PAGES);
        pmm_free_frames(command_phys, 2U);
        pmm_free_frames(event_phys, 2U);
        pmm_free_frames(sem_phys, 1U);
        amdvi_mmio = 0;
        return -1;
    }

    amdvi_dte_phys = dte_phys;
    amdvi_command_phys = command_phys;
    amdvi_event_phys = event_phys;
    amdvi_sem_phys = sem_phys;
    amdvi_completion_sem =
        (volatile uint64_t *)(uintptr_t)pmm_phys_to_virt(sem_phys);
    *amdvi_completion_sem = 0;
    amdvi_dte_t *dte = amdvi_dte_table();
    for (uint32_t i = 0; i < AMDVI_DTE_COUNT; ++i)
        dte[i].data[0] = AMDVI_DTE_VALID;
    __sync_synchronize();

    uint64_t dte_register = dte_phys | (AMDVI_DTE_TABLE_PAGES - 1U);
    uint64_t command_register = command_phys | AMDVI_RING_SIZE_ENCODING;
    uint64_t event_register = event_phys | AMDVI_RING_SIZE_ENCODING;
    amdvi_hardware_touched = 1;
    amdvi_reg_write64(AMDVI_MMIO_DEV_TABLE, dte_register);
    amdvi_reg_write64(AMDVI_MMIO_CMD_BASE, command_register);
    amdvi_reg_write64(AMDVI_MMIO_EVT_BASE, event_register);
    amdvi_reg_write32(AMDVI_MMIO_CMD_HEAD, 0U);
    amdvi_reg_write32(AMDVI_MMIO_CMD_TAIL, 0U);
    amdvi_reg_write32(AMDVI_MMIO_EVT_HEAD, 0U);
    amdvi_reg_write32(AMDVI_MMIO_EVT_TAIL, 0U);
    __sync_synchronize();
    if (amdvi_reg_read64(AMDVI_MMIO_DEV_TABLE) != dte_register ||
        amdvi_reg_read64(AMDVI_MMIO_CMD_BASE) != command_register ||
        amdvi_reg_read64(AMDVI_MMIO_EVT_BASE) != event_register ||
        amdvi_reg_read32(AMDVI_MMIO_CMD_HEAD) != 0U ||
        amdvi_reg_read32(AMDVI_MMIO_CMD_TAIL) != 0U ||
        amdvi_reg_read32(AMDVI_MMIO_EVT_HEAD) != 0U ||
        amdvi_reg_read32(AMDVI_MMIO_EVT_TAIL) != 0U) {
        amdvi_quarantined = 1;
        return -1;
    }

    /* The standard queues and table are all resident before any enable bit is
     * set. CoherentEn is required for the hardware completion store to be
     * observed by the CPU without architecture-specific cache maintenance. */
    amdvi_reg_write64(AMDVI_MMIO_CONTROL,
        AMDVI_CONTROL_COHERENT | AMDVI_CONTROL_COMWAIT |
        AMDVI_CONTROL_EVENT_LOG | AMDVI_CONTROL_CMD_BUFFER |
        AMDVI_CONTROL_IOMMU_ENABLE);
    __sync_synchronize();
    uint32_t enable_ok = 0;
    for (uint32_t spin = 0; spin < AMDVI_IOMMU_TIMEOUT; ++spin) {
        uint64_t control = amdvi_reg_read64(AMDVI_MMIO_CONTROL);
        uint32_t status = amdvi_reg_read32(AMDVI_MMIO_STATUS);
        if (control == UINT64_MAX || status == UINT32_MAX) break;
        if ((control & (AMDVI_CONTROL_IOMMU_ENABLE |
                        AMDVI_CONTROL_COMWAIT |
                        AMDVI_CONTROL_EVENT_LOG |
                        AMDVI_CONTROL_CMD_BUFFER |
                        AMDVI_CONTROL_COHERENT)) ==
                       (AMDVI_CONTROL_IOMMU_ENABLE |
                        AMDVI_CONTROL_COMWAIT |
                        AMDVI_CONTROL_EVENT_LOG |
                        AMDVI_CONTROL_CMD_BUFFER |
                        AMDVI_CONTROL_COHERENT) &&
            (status & AMDVI_STATUS_EVENT_RUN)) {
            enable_ok = 1;
            break;
        }
        cpu_pause();
    }
    if (!enable_ok) {
        amdvi_quarantined = 1;
        return -1;
    }
    amdvi_ready = 1;
    amdvi_command_tail = 0;
    amdvi_event_head = 0;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    uint16_t unit_devid = ivrs.first_unit_device_id;
    amdvi_invalidate_device_locked(unit_devid);
    amdvi_completion_wait_locked();
    spin_unlock_irqrestore(&amdvi_lock, flags);
    kprintf("amdvi: translation enabled with 65536 default-deny DTEs; DMA remains policy-gated\n");
    return 0;
}

int amdvi_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        dev >= 32U || fn >= 8U)
        return 0;
    uint16_t devid = (uint16_t)(((uint16_t)bus << 8) |
                                ((uint16_t)dev << 3) | fn);
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    amdvi_domain_t *dom = amdvi_requester_domains[devid];
    int ready = dom && dom->active && !dom->detached;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return ready;
}

amdvi_domain_t *amdvi_domain_create(uint8_t bus, uint8_t dev, uint8_t fn) {
    uint16_t requested_devid = (uint16_t)(((uint16_t)bus << 8) |
                                          ((uint16_t)dev << 3) | fn);
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        dev >= 32U || fn >= 8U ||
        !amdvi_active_scope_allows(requested_devid) ||
        !pci_function_reachable(bus, dev, fn) ||
        !pci_requester_dma_isolation_ready(bus, dev, fn) ||
        pci_disable_bus_master(bus, dev, fn) != 0)
        return 0;
    uint64_t root = pmm_alloc_user_frames(1U);
    amdvi_domain_t *dom = kmalloc(sizeof(*dom));
    if (!root || !dom || root >= AMDVI_ADDR_LIMIT) {
        if (root) pmm_free_frames(root, 1U);
        if (dom) kfree(dom);
        return 0;
    }
    *dom = (amdvi_domain_t){
        .slpt_root = root,
        .table_pages = 1U,
        .bus = bus,
        .dev = dev,
        .fn = fn,
        .iova_cursor = AMDVI_AUTO_IOVA_BASE,
    };

    uint16_t devid = amdvi_domain_devid(dom);
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        amdvi_requester_domains[devid] ||
        amdvi_domain_count >= AMDVI_MAX_DOMAINS ||
        amdvi_table_pages_total >= AMDVI_MAX_TABLE_PAGES_TOTAL) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        pmm_free_frames(root, 1U);
        kfree(dom);
        return 0;
    }
    uint32_t did = amdvi_did_alloc_locked();
    if (!did) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        pmm_free_frames(root, 1U);
        kfree(dom);
        return 0;
    }
    dom->did = did;
    amdvi_requester_domains[devid] = dom;
    ++amdvi_domain_count;
    ++amdvi_table_pages_total;
    amdvi_set_dte_translation_locked(dom);
    amdvi_invalidate_device_locked(devid);
    amdvi_completion_wait_locked();
    dom->active = 1U;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return dom;
}

int amdvi_dma_map(amdvi_domain_t *dom, uint64_t iova, uint64_t phys,
                  uint64_t pages, uint8_t permissions) {
    const uint64_t iova_limit = 1ULL << 48;
    const uint8_t valid_permissions = AMDVI_DMA_READ | AMDVI_DMA_WRITE;
    if (!dom || !pages || !permissions || (permissions & ~valid_permissions) ||
        (iova & (PAGE_SIZE - 1U)) || (phys & (PAGE_SIZE - 1U)) ||
        iova >= iova_limit || pages > AMDVI_DOMAIN_MAX_MAPPED_PAGES ||
        pages > (iova_limit - iova) / PAGE_SIZE || phys >= AMDVI_ADDR_LIMIT ||
        pages > (AMDVI_ADDR_LIMIT - phys) / PAGE_SIZE)
        return -1;
    if (pci_disable_bus_master(dom->bus, dom->dev, dom->fn) != 0) return -1;

    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        !dom->active || dom->detached ||
        dom->mapped_pages > AMDVI_DOMAIN_MAX_MAPPED_PAGES ||
        pages > AMDVI_DOMAIN_MAX_MAPPED_PAGES - dom->mapped_pages ||
        amdvi_mapped_pages_total > AMDVI_MAX_MAPPED_PAGES_TOTAL ||
        pages > AMDVI_MAX_MAPPED_PAGES_TOTAL - amdvi_mapped_pages_total) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return -1;
    }
    for (uint64_t i = 0; i < pages; ++i) {
        int mapped = amdvi_page_mapped(dom->slpt_root,
                                       iova + i * PAGE_SIZE);
        if (mapped != 0) {
            if (mapped < 0)
                amdvi_quarantine_panic("malformed SLPT during DMA map");
            spin_unlock_irqrestore(&amdvi_lock, flags);
            return -1;
        }
    }
    uint64_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        if (amdvi_slpt_map(dom, iova + mapped * PAGE_SIZE,
                           phys + mapped * PAGE_SIZE, permissions) != 0)
            break;
    }
    if (mapped != pages) {
        for (uint64_t i = 0; i < mapped; ++i)
            if (amdvi_slpt_unmap(dom->slpt_root,
                                 iova + i * PAGE_SIZE) != 0)
                amdvi_quarantine_panic("SLPT rollback failed after DMA map");
        __sync_synchronize();
        amdvi_invalidate_domain_sync_locked(dom->did);
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return -1;
    }
    dom->mapped_pages += (uint32_t)pages;
    amdvi_mapped_pages_total += (uint32_t)pages;
    __sync_synchronize();
    /* A full-DID page/PDE invalidation plus CWAIT makes the new mapping
     * visible before policy code is allowed to re-enable PCI Bus Master. */
    amdvi_invalidate_domain_sync_locked(dom->did);
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return 0;
}

static int amdvi_dma_unmap_batch_internal(
    amdvi_domain_t *dom, const amdvi_unmap_range_t *ranges,
    uint32_t count, int allow_retained_buffer_cleanup) {
    const uint64_t iova_limit = 1ULL << 48;
    if (!dom || !ranges || !count ||
        count > IOMMU_DOMAIN_MAX_MAPPING_RECORDS)
        return -1;
    if (pci_disable_bus_master(dom->bus, dom->dev, dom->fn) != 0) return -1;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    /* A failed domain teardown deliberately retains the deny DTE, DID, and
     * page tables while DMA buffer references remain. `domain_disable()` has
     * already written V=1/TV=0 and completed DeviceID plus DomainID
     * invalidations before releasing this lock; the AMD IOMMU spec's DTE
     * state table says that such page walks terminate. Buffer release may
     * therefore drain retained mappings after detach. Ordinary callers may
     * unmap only an active, attached domain. */
    int active_domain = dom->active && !dom->detached && dom->did &&
                        dom->slpt_root;
    int retained_buffer_cleanup = allow_retained_buffer_cleanup &&
        !dom->active && dom->detached && dom->did && dom->slpt_root &&
        dom->dma_buffers;
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        (!active_domain && !retained_buffer_cleanup))
        goto invalid;

    uint64_t total_pages = 0;
    uint64_t previous_end = 0;
    for (uint32_t r = 0; r < count; ++r) {
        uint64_t iova = ranges[r].iova;
        uint64_t pages = ranges[r].pages;
        if (!pages || (iova & (PAGE_SIZE - 1U)) || iova >= iova_limit ||
            pages > (iova_limit - iova) / PAGE_SIZE ||
            (r && iova < previous_end) || total_pages > dom->mapped_pages ||
            pages > dom->mapped_pages - total_pages)
            goto invalid;
        for (uint64_t i = 0; i < pages; ++i) {
            if (amdvi_page_mapped(dom->slpt_root,
                                  iova + i * PAGE_SIZE) != 1)
                goto invalid;
        }
        total_pages += pages;
        previous_end = iova + pages * PAGE_SIZE;
    }
    for (uint32_t r = 0; r < count; ++r) {
        for (uint64_t i = 0; i < ranges[r].pages; ++i) {
            if (amdvi_slpt_unmap(dom->slpt_root,
                    ranges[r].iova + i * PAGE_SIZE) != 0)
                amdvi_quarantine_panic("SLPT changed during DMA unmap");
        }
    }
    __sync_synchronize();
    /* One all-pages/PDE invalidation drains every range in the domain. Keep
     * all table pages until domain retirement to avoid unmapping a live walk. */
    amdvi_invalidate_domain_sync_locked(dom->did);
    if (total_pages > dom->mapped_pages ||
        total_pages > amdvi_mapped_pages_total)
        kpanic("amdvi: DMA page accounting underflow");
    dom->mapped_pages -= (uint32_t)total_pages;
    amdvi_mapped_pages_total -= (uint32_t)total_pages;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return 0;

invalid:
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return -1;
}

int amdvi_dma_unmap_batch(amdvi_domain_t *dom,
                          const amdvi_unmap_range_t *ranges,
                          uint32_t count) {
    return amdvi_dma_unmap_batch_internal(dom, ranges, count, 0);
}

int amdvi_dma_unmap(amdvi_domain_t *dom, uint64_t iova, uint64_t pages) {
    const amdvi_unmap_range_t range = { .iova = iova, .pages = pages };
    return amdvi_dma_unmap_batch(dom, &range, 1U);
}

static int amdvi_dma_buffer_ref(amdvi_domain_t *dom) {
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
        !dom->active || dom->detached || dom->dma_buffers == UINT32_MAX) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return -1;
    }
    ++dom->dma_buffers;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return 0;
}

static void amdvi_dma_buffer_unref(amdvi_domain_t *dom) {
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (!dom->dma_buffers)
        kpanic("amdvi: DMA buffer reference underflow");
    --dom->dma_buffers;
    spin_unlock_irqrestore(&amdvi_lock, flags);
}

int amdvi_dma_buffer_alloc(amdvi_domain_t *dom, uint64_t iova,
                           uint64_t pages, uint8_t permissions,
                           amdvi_dma_buffer_t *buffer) {
    if (!dom || !buffer || buffer->domain || buffer->virtual_address ||
        buffer->physical_address || buffer->iova || buffer->pages ||
        buffer->permissions || !iova || !pages ||
        pages > AMDVI_DOMAIN_MAX_MAPPED_PAGES ||
        pages > (UINT64_MAX / PAGE_SIZE) || amdvi_dma_buffer_ref(dom) != 0)
        return -1;
    uint64_t physical = pmm_alloc_user_frames(pages);
    if (!physical || physical >= AMDVI_ADDR_LIMIT ||
        pages > (AMDVI_ADDR_LIMIT - physical) / PAGE_SIZE) {
        if (physical) pmm_free_frames(physical, pages);
        amdvi_dma_buffer_unref(dom);
        return -1;
    }
    if (amdvi_dma_map(dom, iova, physical, pages, permissions) != 0) {
        pmm_free_frames(physical, pages);
        amdvi_dma_buffer_unref(dom);
        return -1;
    }
    *buffer = (amdvi_dma_buffer_t){
        .domain = dom,
        .virtual_address = (void *)(uintptr_t)pmm_phys_to_virt(physical),
        .physical_address = physical,
        .iova = iova,
        .pages = pages,
        .permissions = permissions,
    };
    return 0;
}

int amdvi_dma_buffer_alloc_auto(amdvi_domain_t *dom, uint64_t pages,
                                uint8_t permissions,
                                amdvi_dma_buffer_t *buffer) {
    if (!dom || !buffer || !pages ||
        pages > AMDVI_DOMAIN_MAX_MAPPED_PAGES ||
        pages > (AMDVI_AUTO_IOVA_LIMIT - AMDVI_AUTO_IOVA_BASE) / PAGE_SIZE)
        return -1;
    uint64_t span = pages * PAGE_SIZE;
    /* Bound collision retries by the mapping-record cap, not the page cap. */
    for (uint32_t attempt = 0;
         attempt < IOMMU_DOMAIN_MAX_MAPPING_RECORDS; ++attempt) {
        uint64_t flags = spin_lock_irqsave(&amdvi_lock);
        if (!amdvi_ready || amdvi_dma_blocked || amdvi_quarantined ||
            !dom->active || dom->detached) {
            spin_unlock_irqrestore(&amdvi_lock, flags);
            return -1;
        }
        uint64_t candidate = dom->iova_cursor;
        if (candidate < AMDVI_AUTO_IOVA_BASE ||
            candidate > AMDVI_AUTO_IOVA_LIMIT - span)
            candidate = AMDVI_AUTO_IOVA_BASE;
        int occupied = 0;
        for (uint64_t i = 0; i < pages; ++i) {
            int mapped = amdvi_page_mapped(dom->slpt_root,
                                           candidate + i * PAGE_SIZE);
            if (mapped < 0)
                amdvi_quarantine_panic("malformed SLPT during IOVA search");
            if (mapped) { occupied = 1; break; }
        }
        dom->iova_cursor = candidate + span;
        if (dom->iova_cursor >= AMDVI_AUTO_IOVA_LIMIT)
            dom->iova_cursor = AMDVI_AUTO_IOVA_BASE;
        spin_unlock_irqrestore(&amdvi_lock, flags);
        if (occupied) continue;
        if (amdvi_dma_buffer_alloc(dom, candidate, pages, permissions,
                                   buffer) == 0)
            return 0;
        flags = spin_lock_irqsave(&amdvi_lock);
        occupied = 0;
        if (dom->active && !dom->detached) {
            for (uint64_t i = 0; i < pages; ++i) {
                if (amdvi_page_mapped(dom->slpt_root,
                        candidate + i * PAGE_SIZE) == 1) {
                    occupied = 1;
                    break;
                }
            }
        }
        spin_unlock_irqrestore(&amdvi_lock, flags);
        if (!occupied) return -1;
    }
    return -1;
}

static int amdvi_dma_buffer_span(const amdvi_dma_buffer_t *buffer,
                                 uint64_t base, uint64_t address,
                                 uint64_t length, uint64_t *offset_out) {
    if (!buffer || !buffer->domain || !buffer->virtual_address ||
        !buffer->physical_address || !buffer->iova || !buffer->pages ||
        !length || buffer->pages > UINT64_MAX / PAGE_SIZE)
        return -1;
    uint64_t bytes = buffer->pages * PAGE_SIZE;
    if (base > UINT64_MAX - bytes || address < base) return -1;
    uint64_t offset = address - base;
    if (offset > bytes || length > bytes - offset) return -1;
    if (offset_out) *offset_out = offset;
    return 0;
}

int amdvi_dma_buffer_iova(const amdvi_dma_buffer_t *buffer,
                          const void *virtual_address, uint64_t length,
                          uint64_t *iova_out) {
    if (!buffer || !virtual_address || !iova_out) return -1;
    uint64_t offset;
    if (amdvi_dma_buffer_span(buffer,
            (uint64_t)(uintptr_t)buffer->virtual_address,
            (uint64_t)(uintptr_t)virtual_address, length, &offset) != 0 ||
        buffer->iova > UINT64_MAX - offset)
        return -1;
    *iova_out = buffer->iova + offset;
    return 0;
}

int amdvi_dma_buffer_resolve(const amdvi_dma_buffer_t *buffer, uint64_t iova,
                             uint64_t length, void **virtual_address_out) {
    if (!buffer || !virtual_address_out) return -1;
    uint64_t offset;
    if (amdvi_dma_buffer_span(buffer, buffer->iova, iova, length,
                              &offset) != 0 ||
        (uint64_t)(uintptr_t)buffer->virtual_address > UINTPTR_MAX - offset)
        return -1;
    *virtual_address_out = (void *)((uintptr_t)buffer->virtual_address +
                                    (uintptr_t)offset);
    return 0;
}

int amdvi_dma_buffer_free(amdvi_domain_t *dom,
                          amdvi_dma_buffer_t *buffer) {
    if (!dom || !buffer || buffer->domain != dom ||
        !buffer->virtual_address || !buffer->physical_address ||
        !buffer->iova || !buffer->pages ||
        (buffer->physical_address & (PAGE_SIZE - 1U)) ||
        (buffer->iova & (PAGE_SIZE - 1U)) ||
        buffer->virtual_address !=
            (void *)(uintptr_t)pmm_phys_to_virt(buffer->physical_address))
        return -1;
    const amdvi_unmap_range_t range = {
        .iova = buffer->iova,
        .pages = buffer->pages,
    };
    if (amdvi_dma_unmap_batch_internal(dom, &range, 1U, 1) != 0)
        return -1;
    pmm_free_frames(buffer->physical_address, buffer->pages);
    amdvi_dma_buffer_unref(dom);
    *buffer = (amdvi_dma_buffer_t){0};
    return 0;
}

int amdvi_domain_disable(amdvi_domain_t *dom) {
    if (!dom) return 0;
    if (!amdvi_ready || amdvi_quarantined) return -1;
    int bus_master_stopped =
        pci_disable_bus_master(dom->bus, dom->dev, dom->fn) == 0;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (!dom->did && !dom->slpt_root) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return bus_master_stopped ? 0 : -1;
    }
    if (dom->did && !dom->detached) {
        amdvi_set_dte_deny_locked(dom);
        dom->active = 0;
        dom->detached = 1U;
    }
    if (dom->did)
        amdvi_invalidate_requester_domain_sync_locked(
            amdvi_domain_devid(dom), dom->did);
    if (!bus_master_stopped || dom->dma_buffers) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return -1;
    }
    if (dom->did) {
        amdvi_did_release_locked(dom->did);
        dom->did = 0;
    }
    amdvi_slpt_pages_free(dom);
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return 0;
}

int amdvi_domain_destroy(amdvi_domain_t *dom) {
    if (!dom) return 0;
    if (amdvi_domain_disable(dom) != 0) return -1;
    uint16_t devid = amdvi_domain_devid(dom);
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (amdvi_requester_domains[devid] != dom) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return -1;
    }
    amdvi_requester_domains[devid] = 0;
    if (!amdvi_domain_count)
        kpanic("amdvi: domain count underflow");
    --amdvi_domain_count;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    kfree(dom);
    return 0;
}

int amdvi_fail_closed(void) {
    if (!amdvi_ready || amdvi_quarantined) return -1;
    int failed = 0;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    amdvi_dma_blocked = 1;
    for (uint32_t devid = 0; devid < AMDVI_DTE_COUNT; ++devid) {
        amdvi_domain_t *dom = amdvi_requester_domains[devid];
        if (!dom || !dom->did) continue;
        if (pci_disable_bus_master(dom->bus, dom->dev, dom->fn) != 0)
            failed = 1;
        amdvi_set_dte_deny_locked(dom);
        dom->active = 0;
        dom->detached = 1U;
        amdvi_invalidate_requester_domain_sync_locked((uint16_t)devid,
                                                       dom->did);
    }
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return failed ? -1 : 0;
}

void amdvi_flush(void) {
    if (!amdvi_ready || amdvi_quarantined) return;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    if (amdvi_fatal_event_pending_locked())
        amdvi_quarantine_panic("fatal AMD-Vi event or event overflow");
    spin_unlock_irqrestore(&amdvi_lock, flags);
}

int amdvi_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                        uint16_t *source_id, uint32_t *record_index) {
    if (!amdvi_ready || !fault_addr || !reason || !source_id ||
        !record_index)
        return 0;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    uint32_t tail = amdvi_reg_read32(AMDVI_MMIO_EVT_TAIL);
    if (!amdvi_ring_cursor_valid(amdvi_event_head) ||
        !amdvi_ring_cursor_valid(tail))
        amdvi_quarantine_panic("invalid event ring cursor");
    if (amdvi_event_head == tail) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return 0;
    }
    volatile uint32_t *event = amdvi_event_ring() + amdvi_event_head / 4U;
    uint32_t event0 = event[0];
    uint32_t event1 = event[1];
    uint32_t event2 = event[2];
    uint32_t event3 = event[3];
    uint32_t type = (event1 >> 28) & 0xFU;
    if (!type) {
        spin_unlock_irqrestore(&amdvi_lock, flags);
        return 0;
    }
    *fault_addr = ((uint64_t)event3 << 32) | event2;
    *reason = (type << 16) | ((event1 >> 16) & 0xFFFU);
    *source_id = (uint16_t)(event0 & 0xFFFFU);
    *record_index = amdvi_event_head;
    spin_unlock_irqrestore(&amdvi_lock, flags);
    return 1;
}

void amdvi_fault_clear(uint32_t record_index) {
    if (!amdvi_ready) return;
    uint64_t flags = spin_lock_irqsave(&amdvi_lock);
    uint32_t tail = amdvi_reg_read32(AMDVI_MMIO_EVT_TAIL);
    if (!amdvi_ring_cursor_valid(amdvi_event_head) ||
        !amdvi_ring_cursor_valid(tail))
        amdvi_quarantine_panic("invalid event cursor while clearing fault");
    if (record_index == amdvi_event_head && amdvi_event_head != tail) {
        amdvi_event_head = (amdvi_event_head + 16U) % AMDVI_RING_BYTES;
        __sync_synchronize();
        amdvi_reg_write32(AMDVI_MMIO_EVT_HEAD, amdvi_event_head);
    }
    spin_unlock_irqrestore(&amdvi_lock, flags);
}

int amdvi_fault_overflow_pending(void) {
    return amdvi_ready &&
           (amdvi_reg_read32(AMDVI_MMIO_STATUS) &
            AMDVI_STATUS_EVENT_OVERFLOW) != 0U;
}

void amdvi_fault_overflow_clear(void) {
    if (amdvi_ready && amdvi_fault_overflow_pending()) {
        /* Clearing the diagnostic bit does not restart or grant DMA. */
        amdvi_reg_write32(AMDVI_MMIO_STATUS,
                          AMDVI_STATUS_EVENT_OVERFLOW);
    }
}
