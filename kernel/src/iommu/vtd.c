#include "vtd.h"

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

_Static_assert(VTD_DOMAIN_MAX_MAPPED_PAGES <= VTD_MAX_MAPPED_PAGES_TOTAL,
               "VT-d domain page cap exceeds its global mapped-page budget");
_Static_assert(VTD_DOMAIN_MAX_TABLE_PAGES <= VTD_MAX_TABLE_PAGES_TOTAL,
               "VT-d domain table-page cap exceeds its global table budget");

#define VTD_DMA_AUTO_IOVA_BASE  0x10000000ULL
#define VTD_DMA_AUTO_IOVA_LIMIT 0x100000000ULL

/* Register offsets (QEMU intel_iommu_internal.h / VT-d spec). */
#define REG_VER 0x00
#define REG_CAP 0x08
#define REG_ECAP 0x10
#define REG_GCMD 0x18
#define REG_GSTS 0x1C
#define REG_RTADDR 0x20
#define REG_CCMD 0x28
#define REG_FSTS 0x34
#define REG_IQT 0x88
#define REG_IQA 0x90
#define REG_IOTLB_COMMAND 0x08 /* IOTLB_REG follows the IVA register at IRO. */

#define GCMD_TE (1U << 31)
#define GCMD_SRTP (1U << 30)
#define GCMD_QIE (1U << 26)
#define GSTS_TES (1U << 31)
#define GSTS_RTPS (1U << 30)
#define GSTS_QIES (1U << 26)
#define CCMD_ICC (1ULL << 63)
#define CCMD_CIRG_GLOBAL (1ULL << 61) /* context-cache invalidate: global */
#define TLB_IVT (1ULL << 63)
#define TLB_GLOBAL_FLUSH (1ULL << 60)
#define CAP_DMA_READ_DRAIN (1ULL << 55)
#define CAP_DMA_WRITE_DRAIN (1ULL << 54)
#define TLB_DRAIN_READS (1ULL << 49)
#define TLB_DRAIN_WRITES (1ULL << 48)
#define FSTS_PPF (1U << 1)
#define FSTS_PFO (1U << 0)
#define FSTS_IQE (1U << 4)
#define FSTS_ITE (1U << 6)
#define FRCD_F (1U << 31)
#define ECAP_QI (1ULL << 1)
#define QI_QUEUE_BYTES 4096U
#define QI_CC_GLOBAL (0x1ULL | (1ULL << 4))
#define QI_IOTLB_GLOBAL (0x2ULL | (1ULL << 4) | (1ULL << 6) | (1ULL << 7))
#define QI_IWD_TYPE 0x5ULL
#define QI_IWD_STATUS_WRITE (1ULL << 5)
#define QI_IWD_FENCE (1ULL << 6)

#define ENTRY_PRESENT (1ULL << 0)
#define ENTRY_WRITABLE (1ULL << 1)
#define ENTRY_ADDR_MASK 0x000FFFFFFFFFF000ULL

static volatile uint8_t *iommu; /* MMIO base (uncacheable mapping) */
static uint64_t hhdm_off;
static uint64_t root_table_phys;
static uint64_t context_tables[256]; /* per-bus context table phys, 0=none */
static uint32_t max_domain_count;
static uint32_t vtd_table_pages_total;
static uint32_t vtd_mapped_pages_total;
static uint32_t storahci_pte_trace_count;
#define VTD_DID_BITMAP_WORDS 1024U /* 65536 possible 16-bit domain IDs */
static uint64_t did_bitmap[VTD_DID_BITMAP_WORDS];
static uint32_t iotlb_reg_offset;
static uint32_t fault_record_offset;
static uint32_t fault_record_count;
static int fault_records_mapped;
typedef struct {
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
    uint8_t bridge_scope;
} vtd_rmrr_scope_t;
#define VTD_RMRR_SCOPE_LIMIT 128U
static int drhd_include_all;
static uint32_t drhd_scope_count;
static vtd_rmrr_scope_t drhd_scopes[VTD_RMRR_SCOPE_LIMIT];
static vtd_rmrr_scope_t rmrr_scopes[VTD_RMRR_SCOPE_LIMIT];
static uint32_t rmrr_scope_count;
static uint64_t qi_queue_phys;
static uint64_t qi_status_phys;
static uint32_t qi_tail;
static uint32_t qi_sequence;
static int qi_enabled;
static spinlock_t vtd_lock = SPINLOCK_INIT;
static int vtd_ready;
static int vtd_dma_blocked;
static uint8_t vtd_slpt_aw = 2;
static uint64_t iotlb_drain_flags;

static uint32_t reg_read32(uint32_t off) {
    return *(volatile uint32_t *)(iommu + off);
}

static uint64_t reg_read64(uint32_t off) {
    return *(volatile uint64_t *)(iommu + off);
}

static void reg_write32(uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(iommu + off) = v;
}

static void reg_write64(uint32_t off, uint64_t v) {
    *(volatile uint64_t *)(iommu + off) = v;
}

static uint64_t *table_at(uint64_t phys) {
    return (uint64_t *)(hhdm_off + phys);
}

/* Caller holds vtd_lock. Domain IDs are reused only after teardown has
 * detached the context and completed a global context/IOTLB invalidation. */
static uint32_t did_alloc_locked(void) {
    uint32_t limit = max_domain_count;
    if (limit > 0x10000U) limit = 0x10000U;
    for (uint32_t did = 1; did < limit; ++did) {
        uint32_t word = did / 64;
        uint64_t bit = 1ULL << (did % 64);
        if (!(did_bitmap[word] & bit)) {
            did_bitmap[word] |= bit;
            return did;
        }
    }
    return 0;
}

/* Caller holds vtd_lock. */
static void did_release_locked(uint32_t did) {
    if (did == 0 || did >= VTD_DID_BITMAP_WORDS * 64U)
        kpanic("vtd: invalid domain ID release %lu", (uint64_t)did);
    uint32_t word = did / 64;
    uint64_t bit = 1ULL << (did % 64);
    if (!(did_bitmap[word] & bit))
        kpanic("vtd: domain ID released twice %lu", (uint64_t)did);
    did_bitmap[word] &= ~bit;
}

static void vtd_invalidate_caches_locked(void);

/* Parse one ACPI DMAR Reserved Memory Region Reporting structure. RMRR
 * memory must be excluded from ordinary mappings, and a requester that needs
 * it cannot use our MemoryObject-only DMA domain safely. */
static int vtd_parse_rmrr(const uint8_t *record, uint16_t length) {
    if (!record || length < 32 || record[4] || record[5] ||
        *(const uint16_t *)(record + 6) != 0) return -1;
    uint64_t base = *(const uint64_t *)(record + 8);
    uint64_t limit = *(const uint64_t *)(record + 16);
    if ((base & (PAGE_SIZE - 1)) ||
        (limit & (PAGE_SIZE - 1)) != PAGE_SIZE - 1 ||
        base >= limit || limit == UINT64_MAX) return -1;
    uint64_t pages = (limit - base + 1) / PAGE_SIZE;
    if (!pages || !pmm_phys_range_is_reserved_or_mapped(base, pages) ||
        mmio_protect_phys_range(base, pages) != 0) return -1;

    uint16_t segment = *(const uint16_t *)(record + 6);
    if (segment != 0) return -1; /* This kernel has one segment-0 unit. */
    uint32_t cursor = 24;
    uint32_t scopes_before = rmrr_scope_count;
    while (cursor < length) {
        uint32_t remaining = length - cursor;
        if (remaining < 8) return -1;
        const uint8_t *scope = record + cursor;
        uint8_t scope_type = scope[0];
        uint8_t scope_length = scope[1];
        if (scope_length < 8 || scope_length > remaining || scope[2] ||
            scope[3] || (scope_type != 1 && scope_type != 2))
            return -1;
        uint8_t bus, dev, fn;
        if (pci_resolve_device_scope(scope[5], scope + 6,
                                     scope_length - 6,
                                     scope_type == 2,
                                     &bus, &dev, &fn) != 0 ||
            rmrr_scope_count >= VTD_RMRR_SCOPE_LIMIT) return -1;
        rmrr_scopes[rmrr_scope_count++] = (vtd_rmrr_scope_t){
            .bus = bus, .dev = dev, .fn = fn,
            .bridge_scope = (uint8_t)(scope_type == 2),
        };
        cursor += scope_length;
    }
    return rmrr_scope_count == scopes_before ? -1 : 0;
}

static int vtd_requester_requires_rmrr(uint8_t bus, uint8_t dev,
                                       uint8_t fn) {
    for (uint32_t i = 0; i < rmrr_scope_count; ++i) {
        const vtd_rmrr_scope_t *scope = &rmrr_scopes[i];
        if (scope->bridge_scope
                ? pci_function_below_bridge(bus, dev, fn, scope->bus,
                                            scope->dev, scope->fn)
                : bus == scope->bus && dev == scope->dev && fn == scope->fn)
            return 1;
    }
    return 0;
}

static int vtd_requester_in_drhd_scope(uint8_t bus, uint8_t dev,
                                      uint8_t fn) {
    if (drhd_include_all) return 1;
    for (uint32_t i = 0; i < drhd_scope_count; ++i) {
        const vtd_rmrr_scope_t *scope = &drhd_scopes[i];
        if (scope->bridge_scope
                ? pci_function_below_bridge(bus, dev, fn, scope->bus,
                                            scope->dev, scope->fn)
                : bus == scope->bus && dev == scope->dev && fn == scope->fn)
            return 1;
    }
    return 0;
}

/* A single segment-0 remapping unit may cover the whole segment or a set of
 * explicit endpoint/bridge scopes. Other scope types describe non-PCI
 * interrupt controllers and do not grant DMA authority to PCI requesters. */
static int vtd_parse_drhd_scopes(const uint8_t *record, uint16_t length) {
    if (!record || length < 16) return -1;
    uint32_t cursor = 16;
    while (cursor < length) {
        uint32_t remaining = length - cursor;
        if (remaining < 8) return -1;
        const uint8_t *scope = record + cursor;
        uint8_t type = scope[0];
        uint8_t scope_length = scope[1];
        if (scope_length < 8 || scope_length > remaining || scope[2] ||
            scope[3] || (type < 1 || type > 5)) {
            kprintf("vtd: invalid DRHD scope header type %lu length %lu remaining %lu\n",
                    (uint64_t)type, (uint64_t)scope_length,
                    (uint64_t)remaining);
            return -1;
        }
        if (type == 1 || type == 2) {
            if (((scope_length - 6) & 1U) || scope[4]) {
                kprintf("vtd: invalid PCI scope path type %lu length %lu start-bus %lu\n",
                        (uint64_t)type, (uint64_t)scope_length,
                        (uint64_t)scope[5]);
                return -1;
            }
            uint8_t bus, dev, fn;
            if (pci_resolve_device_scope(scope[5], scope + 6,
                                         scope_length - 6, type == 2,
                                         &bus, &dev, &fn) != 0) {
                uint8_t scope_dev = scope[6];
                uint8_t scope_fn = scope[7];
                uint16_t vendor = pci_read16(scope[5], scope_dev, scope_fn, 0);
                uint16_t device = pci_read16(scope[5], scope_dev, scope_fn, 2);
                kprintf("vtd: unreachable PCI scope type %lu start-bus %lu path-bytes %lu first %lu.%lu\n",
                        (uint64_t)type, (uint64_t)scope[5],
                        (uint64_t)(scope_length - 6),
                        (uint64_t)scope[6], (uint64_t)scope[7]);
                kprintf("vtd: scope first function vendor/device %04x:%04x\n",
                        (uint64_t)vendor, (uint64_t)device);
                return -1;
            }
            if (drhd_scope_count >= VTD_RMRR_SCOPE_LIMIT) return -1;
            drhd_scopes[drhd_scope_count++] = (vtd_rmrr_scope_t){
                .bus = bus, .dev = dev, .fn = fn,
                .bridge_scope = (uint8_t)(type == 2),
            };
        }
        cursor += scope_length;
    }
    return 0;
}

typedef struct {
    uint64_t qw0;
    uint64_t qw1;
} qi_desc_t;

static int qi_enable(void) {
    if (!qi_queue_phys || !qi_status_phys) return -1;
    reg_write64(REG_IQA, qi_queue_phys); /* 4 KiB, 128-bit descriptors */
    reg_write64(REG_IQT, 0);
    reg_write32(REG_GCMD, GCMD_QIE);
    for (uint32_t i = 0; i < 1000000; ++i) {
        if (reg_read32(REG_GSTS) & GSTS_QIES) {
            qi_enabled = 1;
            return 0;
        }
        cpu_pause();
    }
    return -1;
}

/* Caller holds vtd_lock. A completion status write is required because queue
 * head advancement alone does not prove that invalidation and DMA draining
 * have completed. */
static void qi_global_invalidate(void) {
    if (!qi_enabled || (reg_read32(REG_FSTS) & (FSTS_IQE | FSTS_ITE)))
        kpanic("vtd: queued invalidation unavailable or faulted");

    qi_desc_t *queue = (qi_desc_t *)table_at(qi_queue_phys);
    volatile uint32_t *status = (volatile uint32_t *)table_at(qi_status_phys);
    uint32_t sequence = ++qi_sequence;
    if (sequence == 0) sequence = ++qi_sequence;

    queue[qi_tail / 16].qw0 = QI_CC_GLOBAL;
    queue[qi_tail / 16].qw1 = 0;
    qi_tail = (qi_tail + 16) % QI_QUEUE_BYTES;

    queue[qi_tail / 16].qw0 = QI_IOTLB_GLOBAL;
    queue[qi_tail / 16].qw1 = 0;
    qi_tail = (qi_tail + 16) % QI_QUEUE_BYTES;

    *status = ~sequence;
    queue[qi_tail / 16].qw0 = ((uint64_t)sequence << 32) |
                               QI_IWD_STATUS_WRITE | QI_IWD_FENCE |
                               QI_IWD_TYPE;
    queue[qi_tail / 16].qw1 = qi_status_phys;
    qi_tail = (qi_tail + 16) % QI_QUEUE_BYTES;

    __sync_synchronize();
    reg_write64(REG_IQT, qi_tail);
    for (uint32_t i = 0; i < 1000000; ++i) {
        if (reg_read32(REG_FSTS) & (FSTS_IQE | FSTS_ITE))
            kpanic("vtd: queued invalidation hardware error");
        if (*status == sequence) return;
        cpu_pause();
    }
    kpanic("vtd: queued invalidation completion timed out");
}

int vtd_init(uint64_t hhdm) {
    vtd_ready = 0;
    vtd_dma_blocked = 0;
    vtd_table_pages_total = 0;
    vtd_mapped_pages_total = 0;
    iotlb_drain_flags = 0;
    max_domain_count = 0;
    memset(did_bitmap, 0, sizeof(did_bitmap));
    did_bitmap[0] = 1; /* Keep the allocator's domain ID zero unused. */
    iotlb_reg_offset = 0;
    fault_record_offset = 0;
    fault_record_count = 0;
    fault_records_mapped = 0;
    rmrr_scope_count = 0;
    drhd_include_all = 0;
    drhd_scope_count = 0;
    memset(drhd_scopes, 0, sizeof(drhd_scopes));
    qi_queue_phys = 0;
    qi_status_phys = 0;
    qi_tail = 0;
    qi_sequence = 0;
    qi_enabled = 0;
    hhdm_off = hhdm;
    const uint8_t *dmar = acpi_find_table("DMAR", hhdm);
    if (!dmar) {
        return -1;
    }
    uint32_t length = *(const uint32_t *)(dmar + 4);
    if (length < 48) return -1;

    /* This implementation installs one root/context table set. It can safely
     * use one include-all unit or one unit with explicit PCI scopes; multiple
     * units and nonzero segments remain unsupported. */
    uint64_t reg_base = 0;
    uint32_t segment0_drhd_count = 0;
    uint32_t segment0_include_all_count = 0;
    uint32_t off = 48;
    while (off < length) {
        if (length - off < 4) {
            kprintf("vtd: malformed DMAR subtable header\n");
            return -1;
        }
        uint16_t type = *(const uint16_t *)(dmar + off);
        uint16_t len = *(const uint16_t *)(dmar + off + 2);
        if (len < 4 || len > length - off) {
            kprintf("vtd: malformed DMAR subtable length\n");
            return -1;
        }
        if (type == 0) { /* DRHD */
            if (len < 16 || dmar[off + 5]) {
                kprintf("vtd: truncated DMAR DRHD\n");
                return -1;
            }
            uint8_t flags = dmar[off + 4];
            uint16_t segment = *(const uint16_t *)(dmar + off + 6);
            if (flags & ~1U) {
                kprintf("vtd: malformed DRHD flags\n");
                return -1;
            }
            if (segment != 0) {
                kpanic("vtd: DMAR declares unsupported PCI segment %u; refusing unmanaged DMA",
                       (uint64_t)segment);
            }
            segment0_drhd_count++;
            if (flags & 1) segment0_include_all_count++;
            reg_base = *(const uint64_t *)(dmar + off + 8);
            if (vtd_parse_drhd_scopes(dmar + off, len) != 0) {
                kprintf("vtd: malformed or unreachable DRHD device scope\n");
                return -1;
            }
        } else if (type == 1) { /* Reserved Memory Region Reporting */
            if (vtd_parse_rmrr(dmar + off, len) != 0) {
                kprintf("vtd: malformed, unreserved, or unsupported DMAR RMRR; refusing DMA domains\n");
                return -1;
            }
        }
        off += len;
    }
    if (!reg_base || segment0_drhd_count != 1 ||
        segment0_include_all_count > 1 ||
        (!segment0_include_all_count && !drhd_scope_count)) {
        kprintf("vtd: refusing DMA domains (need one segment-0 DRHD with include-all or PCI scopes; found %lu units, %lu include-all, %lu PCI scopes)\n",
                (uint64_t)segment0_drhd_count,
                (uint64_t)segment0_include_all_count,
                (uint64_t)drhd_scope_count);
        return -1;
    }
    drhd_include_all = segment0_include_all_count == 1;

    if ((reg_base & (PAGE_SIZE - 1)) ||
        reg_base > (1ULL << 52) - 0x5000 ||
        !pmm_phys_range_is_device_mmio(reg_base, 5)) {
        kprintf("vtd: refusing register window %lx that overlaps non-device memory\n",
                reg_base);
        return -1;
    }
    if (mmio_protect_phys_range(reg_base, 5) != 0) {
        kprintf("vtd: unable to protect register window %lx from drivers\n",
                reg_base);
        return -1;
    }

    /* CAP.FRO and ECAP.IRO are 10-bit offsets in 16-byte units. A 20 KiB
     * window covers the maximum fault-record array as well as the maximum
     * IOTLB register offset, without relying on QEMU's common layout. */
    iommu = (volatile uint8_t *)vmm_map_mmio(reg_base, 0x5000);
    kprintf("vtd: iommu at %lx (ver %x)\n", reg_base, reg_read32(REG_VER));

    uint32_t version = reg_read32(REG_VER);
    uint32_t major = (version >> 4) & 0xF;
    uint64_t cap = reg_read64(REG_CAP);
    uint64_t ecap = reg_read64(REG_ECAP);

    /* Do not replace tables underneath firmware-owned active translation or
     * an unknown invalidation queue. PCI bus mastering has already been
     * disabled by early boot; turn off old translation and require the queue
     * to be inactive before installing our own structures. */
    uint32_t status = reg_read32(REG_GSTS);
    if (status & GSTS_QIES) {
        kprintf("vtd: refusing firmware-active queued invalidation\n");
        return -1;
    }
    if (status & GSTS_TES) {
        reg_write32(REG_GCMD, 0);
        uint32_t i;
        for (i = 0; i < 1000000; ++i) {
            if (!(reg_read32(REG_GSTS) & GSTS_TES)) break;
            cpu_pause();
        }
        if (i == 1000000) {
            kprintf("vtd: failed to stop firmware translation\n");
            return -1;
        }
    }
    if (major == 0 || (major >= 6 && !(ecap & ECAP_QI))) {
        kprintf("vtd: refusing unsupported invalidation interface version %x\n",
                version);
        return -1;
    }
    /* Prefer four-level (48-bit) second-level tables, but tolerate older
     * VT-d implementations that only advertise the 39-bit SAGAW encoding. */
    uint32_t sagaw = (uint32_t)((cap >> 8) & 0x1F);
    if (sagaw & (1U << 2)) {
        vtd_slpt_aw = 2;
    } else if (sagaw & (1U << 1)) {
        vtd_slpt_aw = 1;
    } else {
        kprintf("vtd: refusing DMA domains (no supported second-level paging width)\n");
        return -1;
    }
    uint32_t mgaw = (uint32_t)((cap >> 16) & 0x3F) + 1;
    uint32_t required_mgaw = vtd_slpt_aw == 2 ? 48U : 39U;
    if (mgaw < required_mgaw) {
        kprintf("vtd: refusing DMA domains (required %lu-bit IOVA width; MGAW %lu)\n",
                (uint64_t)required_mgaw, (uint64_t)mgaw);
        return -1;
    }
    kprintf("vtd: second-level paging width = %lu-bit%s\n",
            (uint64_t)(vtd_slpt_aw == 2 ? 48U : 39U),
            vtd_slpt_aw == 2 ? "" : " (39-bit fallback)");
    /* Decode the hardware's actual domain-ID capacity; DID 0 remains unused. */
    uint32_t nd = (uint32_t)(cap & 0x7);
    if (nd >= 7) {
        kprintf("vtd: refusing DMA domains (reserved domain-count encoding)\n");
        return -1;
    }
    max_domain_count = 1U << (4 + 2 * nd);

    /* IRO/FRO are expressed in 16-byte units. */
    iotlb_reg_offset = (uint32_t)((ecap >> 8) & 0x3FF) * 16;
    if (major < 6 &&
        (iotlb_reg_offset < REG_FSTS + sizeof(uint32_t) ||
         iotlb_reg_offset > 0x5000U - REG_IOTLB_COMMAND - sizeof(uint64_t))) {
        kprintf("vtd: refusing invalid IOTLB register offset %x\n",
                iotlb_reg_offset);
        return -1;
    }
    fault_record_offset = (uint32_t)((cap >> 24) & 0x3FF) * 16;
    fault_record_count = (uint32_t)((cap >> 40) & 0xFF) + 1;
    fault_records_mapped =
        fault_record_offset + fault_record_count * 16 <= 0x5000;

    /* Older units require explicit read/write drain support. Version 2+
     * units guarantee the required drain as part of invalidation. */
    if (major < 2 &&
        (!(cap & CAP_DMA_READ_DRAIN) || !(cap & CAP_DMA_WRITE_DRAIN))) {
        kprintf("vtd: refusing DMA domains (read/write drain unsupported)\n");
        return -1;
    }
    if (major < 2) iotlb_drain_flags = TLB_DRAIN_READS | TLB_DRAIN_WRITES;

    if (major >= 6) {
        if (!(ecap & ECAP_QI)) return -1;
        reg_write32(REG_FSTS, FSTS_IQE | FSTS_ITE);
        qi_queue_phys = pmm_alloc_frame();
        qi_status_phys = pmm_alloc_frame();
        if (!qi_queue_phys || !qi_status_phys) {
            kprintf("vtd: unable to allocate queued invalidation buffers\n");
            return -1;
        }
        memset(table_at(qi_queue_phys), 0, PAGE_SIZE);
        memset(table_at(qi_status_phys), 0, PAGE_SIZE);
    }

    /* Root table + default-deny context tables for every bus. */
    root_table_phys = pmm_alloc_frame();
    if (!root_table_phys) {
        return -1;
    }
    memset(table_at(root_table_phys), 0, PAGE_SIZE);

    for (int bus = 0; bus < 256; bus++) {
        uint64_t ct = pmm_alloc_frame();
        if (!ct) {
            return -1;
        }
        memset(table_at(ct), 0, PAGE_SIZE); /* all contexts: not present */
        context_tables[bus] = ct;
        uint64_t *root = table_at(root_table_phys);
        root[bus * 2] = ct | ENTRY_PRESENT;
        root[bus * 2 + 1] = 0;
    }

    reg_write64(REG_RTADDR, root_table_phys);
    reg_write32(REG_GCMD, GCMD_SRTP);
    uint32_t root_wait;
    for (root_wait = 0; root_wait < 1000000; ++root_wait) {
        if (reg_read32(REG_GSTS) & GSTS_RTPS) {
            break;
        }
        cpu_pause();
    }
    if (root_wait == 1000000 ||
        (reg_read64(REG_RTADDR) & ENTRY_ADDR_MASK) != root_table_phys) {
        kprintf("vtd: root table pointer setup failed (gsts %x rtaddr %lx)\n",
                reg_read32(REG_GSTS), reg_read64(REG_RTADDR));
        return -1;
    }
    if (major >= 6 && qi_enable() != 0) {
        kprintf("vtd: unable to enable queued invalidation\n");
        return -1;
    }
    uint64_t inv_flags = spin_lock_irqsave(&vtd_lock);
    vtd_invalidate_caches_locked();
    spin_unlock_irqrestore(&vtd_lock, inv_flags);
    /* Preserve QI state when enabling translation. SRTP is a one-shot command
     * and must not be reissued in the same write. */
    reg_write32(REG_GCMD, GCMD_TE | (qi_enabled ? GCMD_QIE : 0));
    for (int i = 0; i < 1000000; i++) {
        if (reg_read32(REG_GSTS) & GSTS_TES) {
            break;
        }
    }
    if (!(reg_read32(REG_GSTS) & GSTS_TES)) {
        kprintf("vtd: FAILED to enable translation (gsts %x)\n",
                reg_read32(REG_GSTS));
        return -1;
    }
    vtd_ready = 1;
    kprintf("vtd: translation enabled; bus mastering remains policy-gated\n");
    return 0;
}

vtd_domain_t *vtd_domain_create(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!vtd_ready || dev >= 32 || fn >= 8 ||
        !vtd_requester_in_drhd_scope(bus, dev, fn) ||
        !pci_requester_dma_isolation_ready(bus, dev, fn) ||
        vtd_requester_requires_rmrr(bus, dev, fn)) {
        return 0;
    }
    uint64_t slpt = pmm_alloc_user_frames(1);
    vtd_domain_t *dom = kmalloc(sizeof(vtd_domain_t));
    if (!slpt || !dom) {
        if (slpt) pmm_free_frames(slpt, 1);
        if (dom) kfree(dom);
        return 0;
    }
    dom->slpt_root = slpt;
    dom->bus = bus;
    dom->dev = dev;
    dom->fn = fn;
    dom->mapped_pages = 0;
    dom->table_pages = 1;
    dom->dma_buffers = 0;
    dom->active = 0;
    dom->aw = vtd_slpt_aw;
    dom->iova_cursor = VTD_DMA_AUTO_IOVA_BASE;

    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    uint64_t *ctx = table_at(context_tables[bus]);
    int slot = dev * 8 + fn;
    if (vtd_dma_blocked || (ctx[slot * 2] & ENTRY_PRESENT)) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        pmm_free_frames(slpt, 1);
        kfree(dom);
        return 0;
    }
    if (vtd_table_pages_total >= VTD_MAX_TABLE_PAGES_TOTAL) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        pmm_free_frames(slpt, 1);
        kfree(dom);
        return 0;
    }
    uint32_t did = did_alloc_locked();
    if (!did) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        pmm_free_frames(slpt, 1);
        kfree(dom);
        return 0;
    }
    vtd_table_pages_total++;
    dom->did = did;
    /* hi: DID at bits 23:8, AW at bits 2:0 (AW=2: 48-bit/4-level,
     * AW=1: 39-bit/3-level second-level page tables). */
    ctx[slot * 2 + 1] = (((uint64_t)dom->did) << 8) | dom->aw;
    /* Publish Present only after all context fields are visible to hardware. */
    __sync_synchronize();
    ctx[slot * 2] = slpt | ENTRY_PRESENT; /* TT=00: second-level translate */
    dom->active = 1;
    spin_unlock_irqrestore(&vtd_lock, flags);
    /* No invalidation here: the caller batches changes and flushes once
     * via vtd_flush_caches(). */
    return dom;
}

int vtd_device_translation_ready(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (!vtd_ready || dev >= 32 || fn >= 8) return 0;
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    uint64_t *ctx = table_at(context_tables[bus]);
    uint32_t slot = (uint32_t)dev * 8 + fn;
    int ready = !vtd_dma_blocked &&
                (ctx[slot * 2] & ENTRY_PRESENT) != 0;
    spin_unlock_irqrestore(&vtd_lock, flags);
    return ready;
}

static int vtd_slpt_first_shift(uint8_t aw) {
    return aw == 2 ? 39 : 30;
}

/* Map one 4K page in the domain's second-level tables. */
static int slpt_page_mapped(uint64_t root, uint64_t iova, uint8_t aw) {
    uint64_t *table = table_at(root);
    for (int shift = vtd_slpt_first_shift(aw); shift >= 21; shift -= 9) {
        uint64_t e = table[(iova >> shift) & 0x1FF];
        if (!(e & ENTRY_PRESENT)) return 0;
        table = table_at(e & ENTRY_ADDR_MASK);
    }
    /* Second-level leaf R and W permissions are independent; W-only is a
     * valid mapping and must not be mistaken for an absent PTE. */
    return (table[(iova >> 12) & 0x1FF] &
            (ENTRY_PRESENT | ENTRY_WRITABLE)) != 0;
}

static int slpt_map(vtd_domain_t *dom, uint64_t iova, uint64_t phys,
                    uint8_t permissions) {
    uint64_t mid = ENTRY_PRESENT | ENTRY_WRITABLE;
    uint64_t *table = table_at(dom->slpt_root);
    for (int shift = vtd_slpt_first_shift(dom->aw); shift >= 21; shift -= 9) {
        uint64_t *e = &table[(iova >> shift) & 0x1FF];
        if (!(*e & ENTRY_PRESENT)) {
            if (dom->table_pages >= VTD_DOMAIN_MAX_TABLE_PAGES ||
                vtd_table_pages_total >= VTD_MAX_TABLE_PAGES_TOTAL)
                return -1;
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) {
                return -1;
            }
            *e = frame | mid;
            dom->table_pages++;
            vtd_table_pages_total++;
        }
        table = table_at(*e & ENTRY_ADDR_MASK);
    }
    uint64_t *e = &table[(iova >> 12) & 0x1FF];
    if (*e & (ENTRY_PRESENT | ENTRY_WRITABLE)) {
        return -1;
    }
    uint64_t access = 0;
    if (permissions & VTD_DMA_READ) access |= ENTRY_PRESENT;
    if (permissions & VTD_DMA_WRITE) access |= ENTRY_WRITABLE;
    *e = phys | access;
    return 0;
}

static int slpt_unmap(uint64_t root, uint64_t iova, uint8_t aw) {
    uint64_t *table = table_at(root);
    for (int shift = vtd_slpt_first_shift(aw); shift >= 21; shift -= 9) {
        uint64_t entry = table[(iova >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT)) return -1;
        table = table_at(entry & ENTRY_ADDR_MASK);
    }
    uint64_t *leaf = &table[(iova >> 12) & 0x1FF];
    if (!(*leaf & (ENTRY_PRESENT | ENTRY_WRITABLE))) return -1;
    *leaf = 0;
    return 0;
}

static int slpt_table_empty(uint64_t frame) {
    uint64_t *table = table_at(frame);
    for (uint32_t i = 0; i < 512; ++i)
        if (table[i] & (ENTRY_PRESENT | ENTRY_WRITABLE)) return 0;
    return 1;
}

/* Reclaim empty lower-level tables only after an IOTLB invalidation has
 * completed. The root page remains owned by the domain until teardown. */
static void slpt_prune_empty_path(vtd_domain_t *dom, uint64_t iova) {
    uint64_t *tables[4];
    uint64_t frames[4];
    uint16_t indices[3];
    uint32_t leaf_level = dom->aw == 2 ? 3U : 2U;
    uint32_t first_shift = (uint32_t)vtd_slpt_first_shift(dom->aw);
    frames[0] = dom->slpt_root;
    tables[0] = table_at(frames[0]);
    for (uint32_t level = 0; level < leaf_level; ++level) {
        uint32_t shift = first_shift - level * 9U;
        indices[level] = (uint16_t)((iova >> shift) & 0x1FFU);
        uint64_t entry = tables[level][indices[level]];
        if (!(entry & ENTRY_PRESENT)) return;
        frames[level + 1] = entry & ENTRY_ADDR_MASK;
        tables[level + 1] = table_at(frames[level + 1]);
    }
    for (uint32_t level = leaf_level; level > 0; --level) {
        if (!slpt_table_empty(frames[level])) return;
        uint64_t *parent = tables[level - 1];
        uint64_t entry = parent[indices[level - 1]];
        if (!(entry & ENTRY_PRESENT))
            kpanic("vtd: second-level table disappeared during pruning");
        parent[indices[level - 1]] = 0;
        pmm_free_frames(entry & ENTRY_ADDR_MASK, 1);
        if (dom->table_pages <= 1)
            kpanic("vtd: domain page-table accounting underflow");
        if (vtd_table_pages_total == 0)
            kpanic("vtd: global page-table accounting underflow");
        dom->table_pages--;
        vtd_table_pages_total--;
    }
}

int vtd_dma_map(vtd_domain_t *dom, uint64_t iova, uint64_t phys,
                uint64_t pages, uint8_t permissions) {
    const uint64_t iova_limit = dom && dom->aw == 1 ? (1ULL << 39) : (1ULL << 48);
    const uint8_t valid_permissions = VTD_DMA_READ | VTD_DMA_WRITE;
    if (!dom || !pages || !permissions ||
        (permissions & ~valid_permissions) != 0 ||
        (iova & (PAGE_SIZE - 1)) ||
        (phys & (PAGE_SIZE - 1)) || iova >= iova_limit ||
        pages > (iova_limit - iova) / PAGE_SIZE ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE ||
        phys + (pages - 1) * PAGE_SIZE > ENTRY_ADDR_MASK) {
        return -1;
    }
    /* Enforce the requester-stop invariant at the VT-d boundary too, so a
     * future internal caller cannot expose partially built mappings to DMA. */
    if (pci_disable_bus_master(dom->bus, dom->dev, dom->fn) != 0) return -1;

    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!vtd_ready || vtd_dma_blocked || !dom->active) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return -1;
    }
    if (dom->mapped_pages > VTD_DOMAIN_MAX_MAPPED_PAGES ||
        pages > VTD_DOMAIN_MAX_MAPPED_PAGES - dom->mapped_pages ||
        vtd_mapped_pages_total > VTD_MAX_MAPPED_PAGES_TOTAL ||
        pages > VTD_MAX_MAPPED_PAGES_TOTAL - vtd_mapped_pages_total) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return -1;
    }
    for (uint64_t i = 0; i < pages; ++i) {
        if (slpt_page_mapped(dom->slpt_root, iova + i * PAGE_SIZE,
                             dom->aw)) {
            spin_unlock_irqrestore(&vtd_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i) {
        if (slpt_map(dom, iova + i * PAGE_SIZE,
                     phys + i * PAGE_SIZE, permissions) != 0) {
            for (uint64_t j = 0; j < i; ++j)
                (void)slpt_unmap(dom->slpt_root, iova + j * PAGE_SIZE,
                                 dom->aw);
            /* A requester may have cached a partial translation while the
             * map was being built. Drain it before the caller drops its pin. */
            __sync_synchronize();
            vtd_invalidate_caches_locked();
            for (uint64_t j = 0; j <= i; ++j)
                if (j == i || (((iova >> 12) + j) & 0x1FFU) == 0x1FFU)
                    slpt_prune_empty_path(dom, iova + j * PAGE_SIZE);
            spin_unlock_irqrestore(&vtd_lock, flags);
            return -1;
        }
    }
#if defined(OS_WINDOWS_STORAHCI_QEMU_TEST)
    if (dom->bus == 2U && dom->dev == 0U && dom->fn == 0U &&
        iova == 0x1000U && pages == 1U && storahci_pte_trace_count < 16U) {
        uint64_t *leaf_table = table_at(dom->slpt_root);
        for (int shift = vtd_slpt_first_shift(dom->aw); shift >= 21; shift -= 9) {
            uint64_t path = leaf_table[(iova >> shift) & 0x1FFU];
            if (!(path & ENTRY_PRESENT)) {
                leaf_table = 0;
                break;
            }
            leaf_table = table_at(path & ENTRY_ADDR_MASK);
        }
        if (leaf_table) {
            uint64_t *leaf = &leaf_table[(iova >> 12) & 0x1FFU];
            uint64_t leaf_phys = 0U;
            if (pmm_hhdm_virt_to_phys((uint64_t)(uintptr_t)leaf,
                                      sizeof(*leaf), &leaf_phys) == 0) {
                storahci_pte_trace_count++;
                kprintf("vtd: StorAHCI map PTE bdf=2:0.0 iova=%lx phys=%lx permissions=%u leaf_gpa=%lx value=%lx R=%u W=%u\n",
                        iova, phys, (uint64_t)permissions, leaf_phys, *leaf,
                        (uint64_t)((*leaf & ENTRY_PRESENT) != 0U),
                        (uint64_t)((*leaf & ENTRY_WRITABLE) != 0U));
            }
        }
    }
#endif
    dom->mapped_pages += (uint32_t)pages;
    vtd_mapped_pages_total += (uint32_t)pages;
    spin_unlock_irqrestore(&vtd_lock, flags);
    return 0;
}

int vtd_dma_unmap_batch(vtd_domain_t *dom,
                        const vtd_unmap_range_t *ranges, uint32_t count) {
    const uint64_t iova_limit = dom && dom->aw == 1 ? (1ULL << 39) : (1ULL << 48);
    if (!dom || !ranges || !count ||
        count > IOMMU_DOMAIN_MAX_MAPPING_RECORDS)
        return -1;

    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!vtd_ready || !dom->active) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return -1;
    }
    uint64_t total_pages = 0;
    uint64_t previous_end = 0;
    for (uint32_t r = 0; r < count; ++r) {
        uint64_t iova = ranges[r].iova;
        uint64_t pages = ranges[r].pages;
        if (!pages || (iova & (PAGE_SIZE - 1)) || iova >= iova_limit ||
            pages > (iova_limit - iova) / PAGE_SIZE ||
            (r && iova < previous_end) ||
            total_pages > dom->mapped_pages ||
            pages > dom->mapped_pages - total_pages) {
            spin_unlock_irqrestore(&vtd_lock, flags);
            return -1;
        }
        uint64_t end = iova + pages * PAGE_SIZE;
        for (uint64_t i = 0; i < pages; ++i) {
            if (!slpt_page_mapped(dom->slpt_root, iova + i * PAGE_SIZE,
                                  dom->aw)) {
                spin_unlock_irqrestore(&vtd_lock, flags);
                return -1;
            }
        }
        total_pages += pages;
        previous_end = end;
    }

    for (uint32_t r = 0; r < count; ++r) {
        uint64_t iova = ranges[r].iova;
        for (uint64_t i = 0; i < ranges[r].pages; ++i)
            (void)slpt_unmap(dom->slpt_root, iova + i * PAGE_SIZE,
                             dom->aw);
    }
    /* Do not reclaim any table page until hardware has drained accesses that
     * could have used the removed translations. */
    __sync_synchronize();
    vtd_invalidate_caches_locked();
    for (uint32_t r = 0; r < count; ++r) {
        uint64_t iova = ranges[r].iova;
        uint64_t pages = ranges[r].pages;
        for (uint64_t i = 0; i < pages; ++i)
            if (i == pages - 1 || (((iova >> 12) + i) & 0x1FFU) == 0x1FFU)
                slpt_prune_empty_path(dom, iova + i * PAGE_SIZE);
    }
    if (total_pages > vtd_mapped_pages_total)
        kpanic("vtd: global DMA page accounting underflow on unmap");
    vtd_mapped_pages_total -= (uint32_t)total_pages;
    dom->mapped_pages -= (uint32_t)total_pages;
    spin_unlock_irqrestore(&vtd_lock, flags);
    return 0;
}

int vtd_dma_unmap(vtd_domain_t *dom, uint64_t iova, uint64_t pages) {
    const vtd_unmap_range_t range = { .iova = iova, .pages = pages };
    return vtd_dma_unmap_batch(dom, &range, 1);
}

static int vtd_dma_buffer_ref(vtd_domain_t *dom) {
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!vtd_ready || vtd_dma_blocked || !dom->active ||
        dom->dma_buffers == UINT32_MAX) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return -1;
    }
    dom->dma_buffers++;
    spin_unlock_irqrestore(&vtd_lock, flags);
    return 0;
}

static void vtd_dma_buffer_unref(vtd_domain_t *dom) {
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!dom->dma_buffers) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        kpanic("vtd: DMA buffer reference underflow");
    }
    dom->dma_buffers--;
    spin_unlock_irqrestore(&vtd_lock, flags);
}

int vtd_dma_buffer_alloc(vtd_domain_t *dom, uint64_t iova, uint64_t pages,
                         uint8_t permissions, vtd_dma_buffer_t *buffer) {
    if (!dom || !buffer || buffer->domain || buffer->virtual_address ||
        buffer->physical_address || buffer->iova || buffer->pages ||
        buffer->permissions || !iova || !pages ||
        pages > VTD_DOMAIN_MAX_MAPPED_PAGES)
        return -1;

    if (vtd_dma_buffer_ref(dom) != 0) return -1;
    uint64_t physical = pmm_alloc_user_frames(pages);
    if (!physical) {
        vtd_dma_buffer_unref(dom);
        return -1;
    }
    if (vtd_dma_map(dom, iova, physical, pages, permissions) != 0) {
        pmm_free_frames(physical, pages);
        vtd_dma_buffer_unref(dom);
        return -1;
    }
    /* Publish no DMA address to the caller until VT-d has invalidated stale
     * translations and completed the mapping operation. */
    vtd_flush_caches();
    *buffer = (vtd_dma_buffer_t){
        .domain = dom,
        .virtual_address = (void *)(uintptr_t)pmm_phys_to_virt(physical),
        .physical_address = physical,
        .iova = iova,
        .pages = pages,
        .permissions = permissions,
    };
    return 0;
}

int vtd_dma_buffer_alloc_auto(vtd_domain_t *dom, uint64_t pages,
                              uint8_t permissions,
                              vtd_dma_buffer_t *buffer) {
    if (!dom || !buffer || buffer->domain || buffer->virtual_address ||
        buffer->physical_address || buffer->iova || buffer->pages ||
        buffer->permissions || !pages ||
        pages > VTD_DOMAIN_MAX_MAPPED_PAGES ||
        pages > (VTD_DMA_AUTO_IOVA_LIMIT - VTD_DMA_AUTO_IOVA_BASE) /
                    PAGE_SIZE)
        return -1;

    uint64_t span = pages * PAGE_SIZE;
    /* Bound collision retries by the mapping-record cap, not the page cap. */
    for (uint32_t attempt = 0;
         attempt < IOMMU_DOMAIN_MAX_MAPPING_RECORDS; ++attempt) {
        uint64_t flags = spin_lock_irqsave(&vtd_lock);
        if (!vtd_ready || !dom->active || vtd_dma_blocked) {
            spin_unlock_irqrestore(&vtd_lock, flags);
            return -1;
        }
        uint64_t candidate = dom->iova_cursor;
        if (candidate < VTD_DMA_AUTO_IOVA_BASE ||
            candidate > VTD_DMA_AUTO_IOVA_LIMIT - span)
            candidate = VTD_DMA_AUTO_IOVA_BASE;

        int occupied = 0;
        for (uint64_t page = 0; page < pages; ++page) {
            if (slpt_page_mapped(dom->slpt_root,
                                 candidate + page * PAGE_SIZE, dom->aw)) {
                occupied = 1;
                break;
            }
        }
        if (occupied) {
            candidate += PAGE_SIZE;
            if (candidate > VTD_DMA_AUTO_IOVA_LIMIT - PAGE_SIZE)
                candidate = VTD_DMA_AUTO_IOVA_BASE;
            dom->iova_cursor = candidate;
            spin_unlock_irqrestore(&vtd_lock, flags);
            continue;
        }
        spin_unlock_irqrestore(&vtd_lock, flags);

        if (vtd_dma_buffer_alloc(dom, candidate, pages, permissions,
                                 buffer) == 0) {
            flags = spin_lock_irqsave(&vtd_lock);
            uint64_t next = candidate + span;
            dom->iova_cursor = next >= VTD_DMA_AUTO_IOVA_LIMIT
                                   ? VTD_DMA_AUTO_IOVA_BASE : next;
            spin_unlock_irqrestore(&vtd_lock, flags);
            return 0;
        }

        /* Concurrent auto allocators may have won this candidate after the
         * check. Retry only when the IOVA is now occupied; propagate other
         * errors such as allocation failure or a rejected DMA direction. */
        flags = spin_lock_irqsave(&vtd_lock);
        if (!vtd_ready || !dom->active || vtd_dma_blocked) {
            spin_unlock_irqrestore(&vtd_lock, flags);
            return -1;
        }
        occupied = 0;
        for (uint64_t page = 0; page < pages; ++page) {
            if (slpt_page_mapped(dom->slpt_root,
                                 candidate + page * PAGE_SIZE, dom->aw)) {
                occupied = 1;
                break;
            }
        }
        if (occupied) {
            uint64_t next = candidate + PAGE_SIZE;
            dom->iova_cursor = next > VTD_DMA_AUTO_IOVA_LIMIT - PAGE_SIZE
                                   ? VTD_DMA_AUTO_IOVA_BASE : next;
        }
        spin_unlock_irqrestore(&vtd_lock, flags);
        if (!occupied) return -1;
    }
    return -1;
}

static int vtd_dma_buffer_span(const vtd_dma_buffer_t *buffer,
                              uint64_t base, uint64_t address,
                              uint64_t length, uint64_t *offset_out) {
    if (!buffer || !buffer->domain || !buffer->virtual_address ||
        !buffer->physical_address || !buffer->iova || !buffer->pages ||
        !length || buffer->pages > UINT64_MAX / PAGE_SIZE)
        return -1;
    uint64_t bytes = buffer->pages * PAGE_SIZE;
    if (base > UINT64_MAX - bytes || address < base)
        return -1;
    uint64_t offset = address - base;
    if (offset > bytes || length > bytes - offset)
        return -1;
    if (offset_out) *offset_out = offset;
    return 0;
}

int vtd_dma_buffer_iova(const vtd_dma_buffer_t *buffer,
                        const void *virtual_address, uint64_t length,
                        uint64_t *iova_out) {
    if (!buffer || !virtual_address || !iova_out) return -1;
    uint64_t offset;
    if (vtd_dma_buffer_span(buffer,
            (uint64_t)(uintptr_t)buffer->virtual_address,
            (uint64_t)(uintptr_t)virtual_address, length, &offset) != 0 ||
        buffer->iova > UINT64_MAX - offset)
        return -1;
    *iova_out = buffer->iova + offset;
    return 0;
}

int vtd_dma_buffer_resolve(const vtd_dma_buffer_t *buffer, uint64_t iova,
                           uint64_t length, void **virtual_address_out) {
    if (!buffer || !virtual_address_out) return -1;
    uint64_t offset;
    if (vtd_dma_buffer_span(buffer, buffer->iova, iova, length,
                            &offset) != 0 ||
        (uint64_t)(uintptr_t)buffer->virtual_address > UINTPTR_MAX - offset)
        return -1;
    *virtual_address_out = (void *)((uintptr_t)buffer->virtual_address +
                                    (uintptr_t)offset);
    return 0;
}

int vtd_dma_buffer_free(vtd_domain_t *dom, vtd_dma_buffer_t *buffer) {
    if (!dom || !buffer || buffer->domain != dom ||
        !buffer->virtual_address ||
        !buffer->physical_address || !buffer->iova || !buffer->pages ||
        (buffer->physical_address & (PAGE_SIZE - 1ULL)) ||
        (buffer->iova & (PAGE_SIZE - 1ULL)) ||
        buffer->virtual_address !=
            (void *)(uintptr_t)pmm_phys_to_virt(buffer->physical_address))
        return -1;

    /* Retain the allocation if a requester cannot be stopped or its IOTLB
     * entries cannot be drained; returning these frames would permit a DMA
     * use-after-free. */
    if (pci_disable_bus_master(dom->bus, dom->dev, dom->fn) != 0 ||
        vtd_dma_unmap(dom, buffer->iova, buffer->pages) != 0)
        return -1;
    pmm_free_frames(buffer->physical_address, buffer->pages);
    vtd_dma_buffer_unref(dom);
    *buffer = (vtd_dma_buffer_t){0};
    return 0;
}

static uint32_t slpt_free_tree(uint64_t frame, unsigned level) {
    uint32_t freed_pages = 1;
    if (level > 1) {
        uint64_t *table = table_at(frame);
        for (uint32_t i = 0; i < 512; ++i) {
            if (table[i] & ENTRY_PRESENT)
                freed_pages += slpt_free_tree(table[i] & ENTRY_ADDR_MASK,
                                              level - 1);
        }
    }
    pmm_free_frames(frame, 1);
    return freed_pages;
}

int vtd_domain_disable(vtd_domain_t *dom) {
    if (!dom) return 0;
    if (!vtd_ready) return -1;
    /* Stop new requester traffic before detaching and invalidating its domain. */
    (void)pci_disable_bus_master(dom->bus, dom->dev, dom->fn);
    (void)pci_disable_memory_space(dom->bus, dom->dev, dom->fn);
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (dom->dma_buffers) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return -1;
    }
    int flush_needed = !vtd_dma_blocked;
    if (dom->active) {
        uint64_t *ctx = table_at(context_tables[dom->bus]);
        uint32_t slot = (uint32_t)dom->dev * 8 + dom->fn;
        uint64_t lo = ctx[slot * 2];
        uint64_t hi = ctx[slot * 2 + 1];
        if ((lo & ENTRY_PRESENT) && ((hi >> 8) & 0xFFFF) == dom->did) {
            ctx[slot * 2] = 0;
            ctx[slot * 2 + 1] = 0;
        }
        dom->active = 0;
    }
    spin_unlock_irqrestore(&vtd_lock, flags);
    if (flush_needed) vtd_flush_caches();

    /* The device context is detached and IOTLB invalidation completed, so no
     * new page walk can reach these tables. Reclaim them only at this point. */
    flags = spin_lock_irqsave(&vtd_lock);
    if (dom->did) {
        did_release_locked(dom->did);
        dom->did = 0;
    }
    if (dom->slpt_root) {
        if (dom->mapped_pages > vtd_mapped_pages_total)
            kpanic("vtd: global DMA page accounting underflow on teardown");
        vtd_mapped_pages_total -= dom->mapped_pages;
        if (dom->table_pages > vtd_table_pages_total)
            kpanic("vtd: global page-table accounting underflow on teardown");
        uint32_t freed_pages = slpt_free_tree(dom->slpt_root,
                                              dom->aw == 2 ? 4U : 3U);
        if (freed_pages != dom->table_pages)
            kpanic("vtd: second-level page-table count mismatch (%lu != %lu)",
                   (uint64_t)freed_pages, (uint64_t)dom->table_pages);
        vtd_table_pages_total -= freed_pages;
        dom->slpt_root = 0;
        dom->mapped_pages = 0;
        dom->table_pages = 0;
    }
    spin_unlock_irqrestore(&vtd_lock, flags);
    return 0;
}

int vtd_fail_closed(void) {
    if (!vtd_ready) return -1;
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!vtd_dma_blocked) {
        vtd_dma_blocked = 1;
        for (uint32_t bus = 0; bus < 256; ++bus) {
            if (!context_tables[bus]) continue;
            uint64_t *ctx = table_at(context_tables[bus]);
            /* One context entry per devfn (32 devices * 8 functions). */
            for (uint32_t slot = 0; slot < 256; ++slot)
                ctx[slot * 2] &= ~ENTRY_PRESENT;
            __sync_synchronize();
            memset(ctx, 0, PAGE_SIZE);
        }
        __sync_synchronize();
        vtd_invalidate_caches_locked();
    }
    spin_unlock_irqrestore(&vtd_lock, flags);
    return 0;
}

int vtd_domain_destroy(vtd_domain_t *dom) {
    if (!dom) return 0;
    if (vtd_domain_disable(dom) != 0) return -1;
    kfree(dom);
    return 0;
}

static void vtd_invalidate_caches_locked(void) {
    if (qi_enabled) {
        qi_global_invalidate();
        return;
    }
    reg_write64(REG_CCMD, CCMD_ICC | CCMD_CIRG_GLOBAL);
    int context_done = 0;
    for (uint32_t i = 0; i < 1000000; ++i) {
        if ((reg_read64(REG_CCMD) & CCMD_ICC) == 0) {
            context_done = 1;
            break;
        }
        cpu_pause();
    }
    if (!context_done) {
        kpanic("vtd: context-cache invalidation timed out");
    }
    /* ECAP.IRO points to the IVA register; the IOTLB command is at IRO+8. */
    const uint32_t iotlb_command_offset =
        iotlb_reg_offset + REG_IOTLB_COMMAND;
    reg_write64(iotlb_command_offset,
                TLB_IVT | TLB_GLOBAL_FLUSH | iotlb_drain_flags);
    int iotlb_done = 0;
    for (uint32_t i = 0; i < 1000000; ++i) {
        if ((reg_read64(iotlb_command_offset) & TLB_IVT) == 0) {
            iotlb_done = 1;
            break;
        }
        cpu_pause();
    }
    if (!iotlb_done) {
        kpanic("vtd: IOTLB invalidation timed out");
    }
}

void vtd_flush_caches(void) {
    uint64_t flags = spin_lock_irqsave(&vtd_lock);
    if (!vtd_ready) {
        spin_unlock_irqrestore(&vtd_lock, flags);
        return;
    }
    vtd_invalidate_caches_locked();
    spin_unlock_irqrestore(&vtd_lock, flags);
}

int vtd_fault_pending(uint64_t *fault_addr, uint32_t *reason,
                      uint16_t *source_id, uint32_t *record_index) {
    if (!vtd_ready || !fault_records_mapped || !fault_addr || !reason ||
        !source_id || !record_index) {
        return 0;
    }
    uint32_t fsts = reg_read32(REG_FSTS);
    uint32_t start = (fsts >> 8) & 0xFF;
    if (start >= fault_record_count) start = 0;

    /* FSTS.FRI is a moving hardware index. Scan for a valid record so that
     * faults arriving while software handles an earlier record are not lost
     * when the pending bit or index changes. Return the exact slot snapshot. */
    for (uint32_t i = 0; i < fault_record_count; ++i) {
        uint32_t index = (start + i) % fault_record_count;
        uint32_t record = fault_record_offset + index * 16;
        uint32_t upper = reg_read32(record + 12);
        if (!(upper & FRCD_F)) continue;
        uint64_t lo = reg_read64(record);
        uint32_t lower = reg_read32(record + 8);
        *fault_addr = lo & ~0xFFFULL;
        *reason = upper & 0xFF;
        *source_id = (uint16_t)(lower & 0xFFFF);
        *record_index = index;
        return 1;
    }
    return 0;
}

void vtd_fault_clear(uint32_t record_index) {
    if (!vtd_ready || !fault_records_mapped ||
        record_index >= fault_record_count) return;
    uint32_t record = fault_record_offset + record_index * 16;
    if (!(reg_read32(record + 12) & FRCD_F)) return;
    reg_write32(record + 12, FRCD_F); /* W1C only this record's F bit. */
    reg_write32(REG_FSTS, FSTS_PPF); /* Clear the summary; scanner checks slots. */
}

int vtd_fault_overflow_pending(void) {
    return vtd_ready && (reg_read32(REG_FSTS) & FSTS_PFO) != 0;
}

void vtd_fault_overflow_clear(void) {
    if (vtd_ready) reg_write32(REG_FSTS, FSTS_PFO);
}
