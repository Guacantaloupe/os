#include "device.h"

#include "cap.h"
#include "memobj.h"
#include "mmio.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../sync.h"
#include "../kprintf.h"
#include "../net/netdev_endpoint.h"

#if defined(__x86_64__)
#include "../arch/x86_64/apic.h"
#include "../arch/x86_64/pci.h"
#include "../iommu/dma.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../rng.h"
#include "../drivers/intel_i915_ggtt.h"
#include "../string.h"

_Static_assert(PCI_BAR_PRESENT == KERNEL_DEVICE_BAR_PRESENT &&
               PCI_BAR_IO == KERNEL_DEVICE_BAR_IO &&
               PCI_BAR_PREFETCHABLE == KERNEL_DEVICE_BAR_PREFETCHABLE &&
               PCI_BAR_64BIT == KERNEL_DEVICE_BAR_64BIT,
               "PCI BAR and user ABI flags diverged");

#define AMD_NAVI31_IP_DISCOVERY_VERSION_BAR5_OFFSET 0x5A800ULL
#define AMD_NAVI31_RCC_CONFIG_MEMSIZE_BAR5_OFFSET   0x0378CULL
#define AMD_NAVI31_IP_DISCOVERY_VERSION_PAGE        0x5A000ULL
#define AMD_NAVI31_RCC_CONFIG_MEMSIZE_PAGE          0x03000ULL
#define AMD_NAVI31_C2PMSG_33_BAR5_OFFSET             0x58184ULL
#define AMD_NAVI31_C2PMSG_33_PAGE                    0x58000ULL
#define AMD_NAVI31_MM_INDEX_BAR5_OFFSET              0x00000ULL
#define AMD_NAVI31_MM_DATA_BAR5_OFFSET               0x00004ULL
#define AMD_NAVI31_MM_INDEX_HI_BAR5_OFFSET           0x00018ULL
#define AMD_NAVI31_DISCOVERY_TMR_TAIL_BYTES           0x10000ULL
#define AMD_NAVI31_DISCOVERY_BINARY_SIGNATURE         0x28211407U
#define AMD_NAVI31_DISCOVERY_TMR_BYTES                10240U
#define AMD_NAVI31_DISCOVERY_TOTAL_TABLES             7U

/* CAP_INPUT lets a trusted input controller inject global keyboard and
 * pointer events. Only the exact EHCI USB HID controllers and the exact
 * VirtIO-input relative mouse (QEMU vendor/device/class identity) qualify. */
static int pci_identity_is_virtio_input_mouse(uint32_t identity,
                                              uint32_t class_code) {
    return (uint16_t)identity == 0x1AF4U &&
           (uint16_t)(identity >> 16) == 0x1052U &&
           ((class_code >> 8) & 0xFFFFFFU) == 0x090200U;
}

static int pci_identity_allows_input_source(uint32_t identity,
                                            uint32_t class_code) {
    return ((class_code >> 8) & 0xFFFFFFU) == 0x0C0320U ||
           pci_identity_is_virtio_input_mouse(identity, class_code);
}

_Static_assert(AMD_NAVI31_IP_DISCOVERY_VERSION_BAR5_OFFSET == 0x5A800ULL &&
               AMD_NAVI31_RCC_CONFIG_MEMSIZE_BAR5_OFFSET == 0x378CULL,
               "pinned Navi 31 BAR5 observation offsets changed");
_Static_assert(AMD_NAVI31_C2PMSG_33_BAR5_OFFSET == 0x58184ULL &&
               AMD_NAVI31_MM_INDEX_BAR5_OFFSET == 0x00ULL &&
               AMD_NAVI31_MM_DATA_BAR5_OFFSET == 0x04ULL &&
               AMD_NAVI31_MM_INDEX_HI_BAR5_OFFSET == 0x18ULL &&
               AMD_NAVI31_DISCOVERY_TMR_BYTES ==
                   KERNEL_AMD_IP_DISCOVERY_TMR_MAX_BYTES,
               "pinned Navi 31 TMR indirect-read profile changed");

typedef struct dma_mapping {
    memobj_t *object;
    struct cap *memobj_authority;
    uint64_t iova;
    uint64_t pages;
    uint8_t permissions;
    struct dma_mapping *next;
} dma_mapping_t;

typedef struct device {
    iommu_domain_t *domain;
    dma_mapping_t *dma_mappings;
    uint32_t dma_mapping_records;
    struct device *next_active;
    uint32_t cap_refs;
    uint64_t owner_id;
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
    uint32_t pci_identity;
    uint32_t pci_class;
    uint16_t pci_subsystem_vendor;
    uint16_t pci_subsystem_device;
    kernel_device_bar_info_t bars[6];
    uint64_t msix_table_phys;
    uint32_t msix_table_entries;
    uint64_t msix_pba_phys;
    uint64_t msix_pba_bytes;
    uint8_t faulted;
    uint8_t bus_master_enabled;
    uint8_t owner_quarantine_done;
    /* One exclusive kernel-owned hardware observation/operation. It pins
     * register windows against user MMIO and device-state changes while the
     * operation performs bounded MMIO outside sched_lock. */
    uint8_t hardware_operation_busy;
    /* One read-only-observed ADLP GGTT reservation. It lives only while the
     * exact sealed stage still has its DMA lease; no PTE has been changed. */
    memobj_t *i915_guc_ggtt_stage;
    uint64_t i915_guc_ggtt_start_page;
    uint64_t i915_guc_ggtt_page_count;
    uint64_t i915_guc_ggtt_iova;
    uint64_t i915_guc_ggtt_gsm_phys;
    uint64_t i915_guc_ggtt_table_bytes;
    uint64_t i915_guc_ggtt_aperture_bytes;
    uint64_t i915_guc_ggtt_cookie;
    uint64_t i915_guc_ggtt_next_cookie;
    uint8_t i915_guc_ggtt_quarantined;
    /* Set only while this kernel owns the exact reserved 84 PTEs. Removal
     * verifies all entries are zero before clearing this bit. Teardown paths
     * must retain the Device, DMA pin, and reservation while it is set. */
    uint8_t i915_guc_ggtt_pte_installed;
    /* One bit per reserved PTE (84 bits in two words) recording that this
     * reservation published write intent for that entry. Removal may zero an
     * entry only when its bit is set and the live qword still equals the exact
     * PTE plan derived from the same sealed DMA lease and reservation cookie. */
    uint64_t i915_guc_ggtt_pte_written[2];
    /* Final-cap teardown could not prove IOMMU disable/drain. Keep this
     * tombstone on active_devices so the requester and all DMA pins survive. */
    uint8_t orphaned_quarantine;
} device_t;

static int device_msix_region_overlaps(const device_t *device,
                                       uint64_t range_start,
                                       uint64_t range_bytes) {
    if (!device || !range_bytes || range_start > UINT64_MAX - range_bytes)
        return -1;
    if (!device->msix_table_entries) return 0;
    if (device->msix_table_entries > 2048U || !device->msix_pba_bytes ||
        device->msix_table_phys > UINT64_MAX -
            (uint64_t)device->msix_table_entries * 16U ||
        device->msix_pba_phys > UINT64_MAX - device->msix_pba_bytes)
        return -1;

    const uint64_t table_end_raw = device->msix_table_phys +
        (uint64_t)device->msix_table_entries * 16U;
    if (table_end_raw > UINT64_MAX - (PAGE_SIZE - 1U) ||
        device->msix_pba_phys + device->msix_pba_bytes >
            UINT64_MAX - (PAGE_SIZE - 1U))
        return -1;
    const uint64_t table_start = device->msix_table_phys &
                                 ~(PAGE_SIZE - 1U);
    const uint64_t table_end = (table_end_raw + PAGE_SIZE - 1U) &
                               ~(PAGE_SIZE - 1U);
    const uint64_t pba_start = device->msix_pba_phys &
                               ~(PAGE_SIZE - 1U);
    const uint64_t pba_end =
        (device->msix_pba_phys + device->msix_pba_bytes + PAGE_SIZE - 1U) &
        ~(PAGE_SIZE - 1U);
    const uint64_t range_end = range_start + range_bytes;
    return (range_start < table_end && table_start < range_end) ||
           (range_start < pba_end && pba_start < range_end);
}

static int device_dma_mapping_retain(memobj_t *object, uint64_t owner_group_id,
                                    uint8_t permissions, int split) {
    return memobj_dma_mapping_acquire(
        object, owner_group_id,
        (permissions & DMA_DEVICE_WRITE) != 0, split,
        (permissions & DMA_DEVICE_SHARED) != 0);
}

static void device_dma_mapping_release(memobj_t *object,
                                       uint8_t permissions) {
    memobj_dma_mapping_release(
        object, (permissions & DMA_DEVICE_WRITE) != 0,
        (permissions & DMA_DEVICE_SHARED) != 0);
}

#if defined(OS_WINDOWS_STORAHCI_QEMU_TEST)
static uint8_t storahci_dma_map_failure_logged;
static uint32_t storahci_dma_map_trace_count;
static uint32_t storahci_dma_unmap_trace_count;
static void device_storahci_dma_map_failure(
    uint8_t trace, const device_t *device, uint32_t reason, int result) {
    if (!trace || !device || device->bus != 2U || device->dev != 0U ||
        storahci_dma_map_failure_logged)
        return;
    storahci_dma_map_failure_logged = 1U;
    kprintf("device: StorAHCI DMA auto-map reason=%u result=%d\n",
            reason, result);
}
static void device_storahci_dma_map_trace(
    const device_t *device, uint64_t iova, uint64_t physical, uint64_t pages,
    uint8_t permissions, uint8_t iommu_permissions,
    uint64_t map_start, uint64_t map_end,
    uint64_t flush_start, uint64_t flush_end) {
    if (!device || device->bus != 2U || device->dev != 0U ||
        device->fn != 0U || iova != 0x1000U || pages != 1U ||
        storahci_dma_map_trace_count >= 32U)
        return;
    storahci_dma_map_trace_count++;
    kprintf("device: StorAHCI DMA map iova=%lx phys=%lx pages=%lu permissions=%u iommu=%u map=%lu..%lu flush=%lu..%lu\n",
            iova, physical, pages, permissions, iommu_permissions,
            map_start, map_end, flush_start, flush_end);
}
static void device_storahci_dma_unmap_trace(
    const device_t *device, uint64_t iova, uint64_t pages,
    uint8_t permissions, uint64_t start, uint64_t end) {
    if (!device || device->bus != 2U || device->dev != 0U ||
        device->fn != 0U || iova != 0x1000U || pages != 1U ||
        storahci_dma_unmap_trace_count >= 32U)
        return;
    storahci_dma_unmap_trace_count++;
    kprintf("device: StorAHCI DMA unmap iova=%lx pages=%lu permissions=%u invalidate=%lu..%lu\n",
            iova, pages, permissions, start, end);
}
#else
#define device_storahci_dma_map_failure(trace, device, reason, result) \
    do { (void)(trace); (void)(device); (void)(reason); (void)(result); } while (0)
#define device_storahci_dma_map_trace(device, iova, physical, pages, permissions, iommu_permissions, map_start, map_end, flush_start, flush_end) \
    do { (void)(device); (void)(iova); (void)(physical); (void)(pages); (void)(permissions); (void)(iommu_permissions); (void)(map_start); (void)(map_end); (void)(flush_start); (void)(flush_end); } while (0)
#define device_storahci_dma_unmap_trace(device, iova, pages, permissions, start, end) \
    do { (void)(device); (void)(iova); (void)(pages); (void)(permissions); (void)(start); (void)(end); } while (0)
#endif

/* A PCI function has one owner at a time. Functions in the same slot are also
 * kept under one driver owner: multifunction hardware may route peer traffic
 * internally without passing through the IOMMU. Keep each lease until the
 * last Device capability is released. */
static spinlock_t device_lease_lock = SPINLOCK_INIT;
static device_t *active_devices;
/* device_quarantine_all() is serialized by the scheduler lock. */
static uint64_t device_quarantine_owner_scratch[THREAD_TABLE_LIMIT];
/* Scheduler/capability locks serialize revocation callbacks. Keep the largest
 * supported mapping-record cleanup batch off the small per-thread kernel stack.
 * This is intentionally independent of the 32768-page domain capacity. */
_Static_assert(IOMMU_DOMAIN_MAX_MAPPING_RECORDS <= 4096U,
               "device DMA cleanup batch cap must stay explicitly bounded");
static iommu_unmap_range_t device_dma_unmap_ranges[
    IOMMU_DOMAIN_MAX_MAPPING_RECORDS];

static int device_lease_acquire(device_t *device) {
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *active = active_devices; active;
         active = active->next_active) {
        if (active->bus == device->bus && active->dev == device->dev) {
            if (active->fn == device->fn ||
                active->owner_id != device->owner_id) {
                spin_unlock_irqrestore(&device_lease_lock, flags);
                return -1;
            }
        }
    }
    device->next_active = active_devices;
    active_devices = device;
    spin_unlock_irqrestore(&device_lease_lock, flags);
    return 0;
}

static void device_lease_release(device_t *device) {
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    device_t **link = &active_devices;
    while (*link && *link != device) link = &(*link)->next_active;
    if (*link != device) kpanic("device lease missing on release");
    *link = device->next_active;
    device->next_active = 0;
    spin_unlock_irqrestore(&device_lease_lock, flags);
}

static void i915_guc_ggtt_clear_reservation(device_t *device) {
    if (!device) return;
    /* Keep the per-entry write ledger while PTE ownership may still be
     * outstanding: failed removal needs it to distinguish entries written by
     * this reservation from foreign values. A successful removal clears the
     * ownership bit first, so the ledger is discarded with the reservation. */
    if (!device->i915_guc_ggtt_pte_installed) {
        device->i915_guc_ggtt_pte_written[0] = 0U;
        device->i915_guc_ggtt_pte_written[1] = 0U;
    }
    device->i915_guc_ggtt_stage = 0;
    device->i915_guc_ggtt_start_page = 0U;
    device->i915_guc_ggtt_page_count = 0U;
    device->i915_guc_ggtt_iova = 0U;
    device->i915_guc_ggtt_gsm_phys = 0U;
    device->i915_guc_ggtt_table_bytes = 0U;
    device->i915_guc_ggtt_aperture_bytes = 0U;
    device->i915_guc_ggtt_cookie = 0U;
}

static void i915_guc_ggtt_drop_reservation(device_t *device) {
    if (!device) return;
    /* The reservation is the only record of which PTEs the kernel owns.
     * Keep it while an install is in flight or entries may still be present. */
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed)
        return;
    i915_guc_ggtt_clear_reservation(device);
}

static void device_release_dma_pins(device_t *device) {
    if (!device) return;
    /* A busy MMIO operation or an installed PTE still references the exact
     * DMA IOVA. Keep every pin and record until a verified remove exists. */
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed)
        return;
    i915_guc_ggtt_drop_reservation(device);
    dma_mapping_t *mapping = device->dma_mappings;
    device->dma_mappings = 0;
    device->dma_mapping_records = 0;
    while (mapping) {
        dma_mapping_t *next = mapping->next;
        device_dma_mapping_release(mapping->object, mapping->permissions);
        kfree(mapping);
        mapping = next;
    }
}

/* Caller has stopped the requester or globally quarantined the IOMMU. Keep
 * every MemoryObject pin and mapping record if the backend cannot prove that
 * its context is detached and drained. */
static int device_disable_domain_and_release_pins(device_t *device) {
    if (!device) return -1;
    /* Do not detach the IOMMU context while an MMIO operation or installed
     * GGTT PTE still references this device's DMA lease. */
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed)
        return -1;
    if (!device->domain && device->dma_mappings) return -1;
    if (device->domain && iommu_domain_disable(device->domain) != 0)
        return -1;
    device_release_dma_pins(device);
    return 0;
}

static void device_forget_memobj_authority(device_t *device,
                                           struct cap *authority) {
    if (!device || !authority) return;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (mapping->memobj_authority == authority)
            mapping->memobj_authority = 0;
    }
}

static void device_forget_all_memobj_authorities(device_t *device) {
    if (!device) return;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next)
        mapping->memobj_authority = 0;
}

/* Destroy the isolated requester context before dropping the BDF lease or any
 * DMA backing. On failure, the caller must keep this device tombstone linked
 * in active_devices so the requester cannot be reassigned. */
static int device_retire_final(device_t *device) {
    if (!device) return -1;
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed ||
        device->orphaned_quarantine)
        return -1;
    if (device->domain) {
        if (iommu_domain_destroy(device->domain) != 0) return -1;
        device->domain = 0;
    } else if (device->dma_mappings) {
        return -1;
    }
    device_release_dma_pins(device);
    device_lease_release(device);
    kfree(device);
    return 0;
}

/* Stop all PCI functions exposed to a failed driver. The IOMMU teardown is
 * still mandatory even when one of these config-space writes fails. */
static void device_quiesce_pci(device_t *device) {
    if (!device) return;
    (void)pci_disable_bus_master(device->bus, device->dev, device->fn);
    (void)pci_disable_function_interrupts(device->bus, device->dev,
                                         device->fn);
    (void)pci_disable_memory_space(device->bus, device->dev, device->fn);
    (void)pci_disable_io_space(device->bus, device->dev, device->fn);
    device->bus_master_enabled = 0;
}

static int device_identity_matches(const device_t *device) {
    if (!pci_function_reachable(device->bus, device->dev, device->fn))
        return 0;
    uint32_t identity = pci_read32(device->bus, device->dev, device->fn, 0x00);
    uint32_t class_code = pci_read32(device->bus, device->dev, device->fn, 0x08);
    uint32_t header = pci_read32(device->bus, device->dev, device->fn, 0x0C);
    uint32_t subsystem = pci_read32(device->bus, device->dev, device->fn,
                                    0x2C);
    if (identity != device->pci_identity || class_code != device->pci_class ||
        ((header >> 16) & 0x7FU) != 0 ||
        (uint16_t)subsystem != device->pci_subsystem_vendor ||
        (uint16_t)(subsystem >> 16) != device->pci_subsystem_device)
        return 0;
    /* A hotplug replacement with matching IDs must not inherit an old
     * capability if its assigned BAR locations or types changed. Read BAR
     * values without the destructive size-probe writes used at discovery. */
    for (uint8_t bar = 0; bar < 6; ++bar) {
        if (!pci_bar_assignment_matches(
                device->bus, device->dev, device->fn, bar,
                device->bars[bar].base, device->bars[bar].flags)) return 0;
    }
    return 1;
}

/* Caller holds the scheduler lock. Do not release DMA pins until the IOMMU
 * context has been detached and the hardware drain has completed. */
static void device_quarantine_identity_mismatch(device_t *device) {
    if (!device || device->faulted) return;
    i915_guc_ggtt_drop_reservation(device);
    device->faulted = 1;
    device->bus_master_enabled = 0;
    device->owner_quarantine_done = 1;
    device_quiesce_pci(device);
    /* Revoke the owner's raw I/O-port and MMIO capabilities as well as its
     * Device handle. cap_drop_all performs the usual IOMMU drain and pin drop. */
    if (sched_kill_user_group_locked(device->owner_id) != 0) {
        /* Also cover an already-dead or non-user owner whose capability was
         * delegated by trusted kernel code. */
        if (device_disable_domain_and_release_pins(device) != 0) {
            device->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(device);
            kprintf("device: requester %u:%u.%u retained in DMA quarantine\n",
                    (uint64_t)device->bus, (uint64_t)device->dev,
                    (uint64_t)device->fn);
        }
    }
}

static void device_unlock_and_handoff_dead(struct thread *caller) {
    int handoff = caller && caller == sched_current() &&
                  caller->state == THREAD_DEAD;
    sched_unlock();
    if (handoff) sched_tick();
}

int device_install_pci_cap(struct thread *t, uint8_t bus, uint8_t dev,
                           uint8_t fn, uint8_t rights) {
    const uint8_t valid_rights =
        CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT;
    if (!t || !(rights & CAP_READ) || (rights & (uint8_t)~valid_rights) ||
        ((rights & (CAP_GRANT | CAP_INPUT)) && !(rights & CAP_WRITE)) ||
        ((rights & CAP_INPUT) && !(rights & CAP_WRITE)) ||
        dev >= 32 || fn >= 8 ||
        !pci_function_reachable(bus, dev, fn)) {
        kprintf("device: PCI capability rejected unreachable BDF %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }
    uint32_t identity = pci_read32(bus, dev, fn, 0x00);
    uint32_t class_code = pci_read32(bus, dev, fn, 0x08);
    uint32_t header = pci_read32(bus, dev, fn, 0x0C);
    uint32_t subsystem = pci_read32(bus, dev, fn, 0x2C);
    if ((rights & CAP_INPUT) &&
        !pci_identity_allows_input_source(identity, class_code)) {
        kprintf("device: input authority rejected unapproved source BDF %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }
    if (identity == UINT32_MAX ||
        (uint16_t)identity == 0 || ((header >> 16) & 0x7FU) != 0) {
        kprintf("device: PCI capability rejected BDF %u:%u.%u id %x header %x\n",
                bus, dev, fn, identity, header);
        return -1;
    }
    device_t *device = kmalloc(sizeof(*device));
    if (!device) {
        kprintf("device: PCI capability allocation failed at %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }
    device->dma_mappings = 0;
    device->dma_mapping_records = 0;
    device->cap_refs = 0;
    device->owner_id = t->group_id ? t->group_id : t->id;
    device->bus = bus;
    device->dev = dev;
    device->fn = fn;
    device->pci_identity = identity;
    device->pci_class = class_code;
    device->pci_subsystem_vendor = (uint16_t)subsystem;
    device->pci_subsystem_device = (uint16_t)(subsystem >> 16);
    device->msix_table_phys = 0;
    device->msix_table_entries = 0;
    device->msix_pba_phys = 0U;
    device->msix_pba_bytes = 0U;
    device->faulted = 0;
    device->bus_master_enabled = 0;
    device->owner_quarantine_done = 0;
    device->hardware_operation_busy = 0U;
    device->i915_guc_ggtt_stage = 0;
    device->i915_guc_ggtt_start_page = 0U;
    device->i915_guc_ggtt_page_count = 0U;
    device->i915_guc_ggtt_iova = 0U;
    device->i915_guc_ggtt_gsm_phys = 0U;
    device->i915_guc_ggtt_table_bytes = 0U;
    device->i915_guc_ggtt_aperture_bytes = 0U;
    device->i915_guc_ggtt_cookie = 0U;
    device->i915_guc_ggtt_next_cookie = 1U;
    device->i915_guc_ggtt_quarantined = 0U;
    device->i915_guc_ggtt_pte_installed = 0U;
    device->i915_guc_ggtt_pte_written[0] = 0U;
    device->i915_guc_ggtt_pte_written[1] = 0U;
    device->orphaned_quarantine = 0;
    device->next_active = 0;
    if (device_lease_acquire(device) != 0) {
        kprintf("device: PCI lease conflict at %u:%u.%u\n", bus, dev, fn);
        kfree(device);
        return -1;
    }
    /* Even a non-DMA Device capability must never inherit firmware BME. */
    if (pci_disable_bus_master(bus, dev, fn) != 0 ||
        pci_disable_function_interrupts(bus, dev, fn) != 0) {
        kprintf("device: PCI function could not be quiesced at %u:%u.%u\n",
                bus, dev, fn);
        device_lease_release(device);
        kfree(device);
        return -1;
    }
    for (uint8_t bar = 0; bar < 6; ++bar) {
        if (pci_bar_info(bus, dev, fn, bar, &device->bars[bar].base,
                         &device->bars[bar].size,
                         &device->bars[bar].flags) != 0) {
            kprintf("device: PCI BAR%u probe failed at %u:%u.%u\n",
                    bar, bus, dev, fn);
            device_lease_release(device);
            kfree(device);
            return -1;
        }
        device->bars[bar].reserved = 0;
    }
    int msix = pci_msix_prepare(bus, dev, fn, identity,
                                &device->msix_table_phys,
                                &device->msix_table_entries,
                                &device->msix_pba_phys,
                                &device->msix_pba_bytes);
    if (msix < 0) {
        kprintf("device: PCI MSI-X validation failed at %u:%u.%u\n",
                bus, dev, fn);
        device_lease_release(device);
        kfree(device);
        return -1;
    }
    if (msix > 0) {
        uint64_t bytes = (uint64_t)device->msix_table_entries * 16U;
        uint64_t page = device->msix_table_phys & ~(PAGE_SIZE - 1);
        uint64_t pages = ((device->msix_table_phys - page) + bytes +
                          PAGE_SIZE - 1) / PAGE_SIZE;
        if (!pages || mmio_protect_phys_range(page, pages) != 0) {
            kprintf("device: PCI MSI-X table protection failed at %u:%u.%u\n",
                    bus, dev, fn);
            device_lease_release(device);
            kfree(device);
            return -1;
        }
        uint64_t pba_page = device->msix_pba_phys & ~(PAGE_SIZE - 1U);
        uint64_t pba_pages =
            ((device->msix_pba_phys - pba_page) +
             device->msix_pba_bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
        if (!device->msix_pba_bytes || !pba_pages ||
            mmio_protect_phys_range(pba_page, pba_pages) != 0) {
            kprintf("device: PCI MSI-X PBA protection failed at %u:%u.%u\n",
                    bus, dev, fn);
            device_lease_release(device);
            kfree(device);
            return -1;
        }
    }
    /* Quiesce inherited firmware state before rejecting a DMA grant. Do not
     * hand out DMA authority unless the complete requester path has a
     * verifiable isolation boundary. */
    if ((rights & CAP_DMA) &&
        !pci_requester_dma_isolation_ready(bus, dev, fn)) {
        kprintf("device: PCI DMA grant rejected; isolation unproven for %u:%u.%u\n",
                bus, dev, fn);
        device_lease_release(device);
        kfree(device);
        return -1;
    }
    device->domain = 0;
    if (rights & CAP_DMA) {
        device->domain = iommu_domain_create(bus, dev, fn);
        if (!device->domain) {
            kprintf("device: IOMMU domain creation failed at %u:%u.%u\n",
                    bus, dev, fn);
            device_lease_release(device);
            kfree(device);
            return -1;
        }
    }
    if (device->domain) iommu_flush();
    int handle = cap_install(t, OBJ_DEVICE, device, rights);
    if (handle < 0) {
        kprintf("device: PCI capability table install failed at %u:%u.%u\n",
                bus, dev, fn);
        if (device_retire_final(device) != 0) {
            device->faulted = 1;
            device->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(device);
            kprintf("device: failed to retire IOMMU domain at %u:%u.%u; requester, domain, and DMA pins retained\n",
                    (uint64_t)bus, (uint64_t)dev, (uint64_t)fn);
            return -1;
        }
        return -1;
    }
    return handle;
}

int device_install_pci_match_cap(struct thread *t, uint16_t vendor_id,
                                 uint16_t device_id, uint32_t class_code,
                                 uint8_t rights) {
    uint8_t bus = 0, dev = 0, fn = 0;
    if (pci_find_unique_match(vendor_id, device_id, class_code,
                              &bus, &dev, &fn) != 0) return -1;
    uint32_t identity = pci_read32(bus, dev, fn, 0x00);
    uint32_t actual_class = pci_read32(bus, dev, fn, 0x08) >> 8;
    if ((vendor_id != UINT16_MAX && (uint16_t)identity != vendor_id) ||
        (device_id != UINT16_MAX && (uint16_t)(identity >> 16) != device_id) ||
        (class_code != UINT32_MAX &&
         (actual_class & 0xFFFFFFU) != class_code)) return -1;
    int handle = device_install_pci_cap(t, bus, dev, fn, rights);
    if (handle < 0) return handle;
    device_t *device = cap_resolve(t, handle, OBJ_DEVICE);
    if (!device || !device_identity_matches(device) ||
        (vendor_id != UINT16_MAX && (uint16_t)device->pci_identity != vendor_id) ||
        (device_id != UINT16_MAX &&
         (uint16_t)(device->pci_identity >> 16) != device_id) ||
        (class_code != UINT32_MAX &&
         ((device->pci_class >> 8) & 0xFFFFFFU) != class_code)) {
        if (device) {
            sched_lock();
            (void)cap_revoke(t, handle,
                             CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                                 CAP_INPUT);
            sched_unlock();
        }
        return -1;
    }
    return handle;
}

int device_install_pci_match_subsystem_cap(
    struct thread *t, uint16_t vendor_id, uint16_t device_id,
    uint16_t subsystem_vendor_id, uint16_t subsystem_device_id,
    uint8_t rights) {
    uint8_t bus = 0, dev = 0, fn = 0;
    if (pci_find_unique_subsystem_match(
            vendor_id, device_id, subsystem_vendor_id,
            subsystem_device_id, &bus, &dev, &fn) != 0) return -1;
    int handle = device_install_pci_cap(t, bus, dev, fn, rights);
    if (handle < 0) return handle;
    device_t *device = cap_resolve(t, handle, OBJ_DEVICE);
    if (!device || !device_identity_matches(device) ||
        (uint16_t)device->pci_identity != vendor_id ||
        (uint16_t)(device->pci_identity >> 16) != device_id ||
        device->pci_subsystem_vendor != subsystem_vendor_id ||
        device->pci_subsystem_device != subsystem_device_id) {
        sched_lock();
        (void)cap_revoke(t, handle,
                         CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                             CAP_INPUT);
        sched_unlock();
        return -1;
    }
    return handle;
}

int device_input_cap_authorized(struct thread *t, int device_handle) {
    if (!t || device_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE) return -1;
    sched_lock();
    device_t *device = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_WRITE | CAP_INPUT);
    int identity_ok = device && !device->faulted &&
        device->owner_id == (t->group_id ? t->group_id : t->id) &&
        pci_identity_allows_input_source(device->pci_identity,
                                         device->pci_class) &&
        device_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    device_unlock_and_handoff_dead(t);
    return identity_ok ? 0 : -1;
}

static device_t *device_for_thread(struct thread *t, int handle) {
    device_t *device = cap_resolve_rights(t, handle, OBJ_DEVICE, CAP_WRITE);
    return device && t && device->owner_id == t->group_id ? device : 0;
}

static device_t *device_for_dma_thread(struct thread *t, int handle) {
    device_t *device = cap_resolve_rights(
        t, handle, OBJ_DEVICE, CAP_WRITE | CAP_DMA);
    return device && t && device->owner_id == t->group_id ? device : 0;
}

static device_t *device_for_dma_read_thread(struct thread *t, int handle) {
    device_t *device = cap_resolve_rights(
        t, handle, OBJ_DEVICE, CAP_READ | CAP_DMA);
    return device && t && device->owner_id == t->group_id ? device : 0;
}

static device_t *device_for_manager_thread(struct thread *t, int handle) {
    device_t *device = cap_resolve_rights(
        t, handle, OBJ_DEVICE, CAP_READ | CAP_WRITE);
    return device && t && device->owner_id == t->group_id ? device : 0;
}

static int device_enable_decode(device_t *device, int memory_space) {
    if (!device || device->hardware_operation_busy) return -1;
    int rc = memory_space
        ? pci_enable_memory_space_checked(
              device->bus, device->dev, device->fn, device->pci_identity,
              device->pci_class)
        : pci_enable_io_space_checked(
              device->bus, device->dev, device->fn, device->pci_identity,
              device->pci_class);
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        return -1;
    }
    return rc;
}

int device_mmio_range_authorized(struct thread *t, int device_handle,
                                 uint64_t phys, uint64_t pages) {
    sched_lock();
    device_t *device = device_for_manager_thread(t, device_handle);
    int identity_ok = device && !device->faulted &&
                      device_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    int allowed = identity_ok && !device->hardware_operation_busy;
    if (identity_ok && !device->hardware_operation_busy && pages &&
        pages <= UINT64_MAX / PAGE_SIZE) {
        uint64_t bytes = pages * PAGE_SIZE;
        if (phys <= UINT64_MAX - bytes) {
            uint64_t end = phys + bytes;
            for (uint32_t i = 0; i < 6; ++i) {
                kernel_device_bar_info_t *bar = &device->bars[i];
                if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                    (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
                    bar->base > UINT64_MAX - bar->size) continue;
                uint64_t bar_end = bar->base + bar->size;
                if (phys >= bar->base && end <= bar_end) {
                    allowed = 1;
                    break;
                }
            }
        }
    }
    if (allowed && device_msix_region_overlaps(
            device, phys, pages * PAGE_SIZE) != 0)
        allowed = 0;
    if (allowed && device_enable_decode(device, 1) != 0) allowed = 0;
    device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_platform_mmio_range_authorized(struct thread *t, int device_handle,
                                          uint64_t phys, uint64_t pages) {
    (void)t; (void)device_handle; (void)phys; (void)pages;
    return -1;
}

int device_mmio_user_mapping_allowed(void *device_owner, int writable) {
    device_t *device = device_owner;
    return device && !device->faulted && !device->hardware_operation_busy &&
           (!writable || !device->i915_guc_ggtt_stage);
}

int device_mmio_bar_range_authorized(struct thread *t, int device_handle,
                                     uint8_t bar, uint64_t offset_pages,
                                     uint64_t pages, uint64_t *phys_out) {
    if (!phys_out) return -1;
    sched_lock();
    device_t *device = device_for_manager_thread(t, device_handle);
    int identity_ok = device && !device->faulted &&
                      device_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    int allowed = identity_ok && !device->hardware_operation_busy;
    if (identity_ok && !device->hardware_operation_busy && bar < 6 && pages &&
        pages <= UINT64_MAX / PAGE_SIZE &&
        offset_pages <= UINT64_MAX / PAGE_SIZE) {
        allowed = !device->hardware_operation_busy;
        kernel_device_bar_info_t *cached = &device->bars[bar];
        uint64_t size_pages = cached->size / PAGE_SIZE;
        if ((cached->flags & KERNEL_DEVICE_BAR_PRESENT) &&
            !(cached->flags & KERNEL_DEVICE_BAR_IO) &&
            offset_pages <= size_pages && pages <= size_pages - offset_pages) {
            uint64_t offset = offset_pages * PAGE_SIZE;
            if (cached->base <= UINT64_MAX - offset) {
                uint64_t phys = cached->base + offset;
                uint64_t bytes = pages * PAGE_SIZE;
                if (!(phys & (PAGE_SIZE - 1)) && phys <= UINT64_MAX - bytes) {
                    *phys_out = phys;
                    allowed = 1;
                }
            }
        }
    }
    if (allowed && device_msix_region_overlaps(
            device, *phys_out, pages * PAGE_SIZE) != 0)
        allowed = 0;
    if (!allowed && identity_ok && bar < 6) {
        const kernel_device_bar_info_t *cached = &device->bars[bar];
        kprintf("device: MMIO BAR range denied %u:%u.%u bar=%u base=%lx size=%lx flags=%x offset_pages=%lu pages=%lu\n",
                device->bus, device->dev, device->fn, bar,
                cached->base, cached->size, cached->flags,
                offset_pages, pages);
    }
    if (allowed && device_enable_decode(device, 1) != 0) allowed = 0;
    device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_io_range_authorized(struct thread *t, int device_handle,
                               uint16_t first, uint16_t count) {
    sched_lock();
    device_t *device = device_for_manager_thread(t, device_handle);
    int identity_ok = device && !device->faulted &&
                      device_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    int allowed = 0;
    uint32_t end = (uint32_t)first + count;
    if (identity_ok && count && end <= 0x10000U) {
        for (uint32_t i = 0; i < 6; ++i) {
            kernel_device_bar_info_t *bar = &device->bars[i];
            if (!(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                !(bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->size ||
                bar->base > UINT64_MAX - bar->size) continue;
            uint64_t bar_end = bar->base + bar->size;
            if ((uint64_t)first >= bar->base && end <= bar_end) {
                allowed = 1;
                break;
            }
        }
    }
    if (allowed && device_enable_decode(device, 0) != 0) allowed = 0;
    device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_irq_line_authorized(struct thread *t, int device_handle,
                               uint32_t irq_line) {
    /* Legacy INTx lines are authorized by the device's Interrupt Line.
     * PCIe root ports expose INTx through the ACPI _PRT GSIA..GSIH link
     * devices (GSI 16..23), which the firmware's PIC-mode Interrupt Line
     * field does not name. Trusted manifests may grant one of those GSIs
     * for a PCI device with a valid INTx pin. */
    if (irq_line >= 24) return -1;
    sched_lock();
    device_t *device = device_for_manager_thread(t, device_handle);
    int identity_ok = device && !device->faulted &&
                      device_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    uint32_t interrupt = identity_ok
        ? pci_read32(device->bus, device->dev, device->fn, 0x3C)
        : UINT32_MAX;
    uint8_t line = (uint8_t)interrupt;
    uint8_t pin = (uint8_t)(interrupt >> 8);
    int allowed = identity_ok && pin >= 1 && pin <= 4 &&
                  (irq_line >= 16 || line == irq_line);
    device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_msi_authorized(struct thread *t, int device_handle,
                          uint8_t *bus, uint8_t *dev, uint8_t *fn,
                          uint32_t *identity, uint64_t *msix_table_phys,
                          uint32_t *msix_table_entries) {
    if (!bus || !dev || !fn || !identity || !msix_table_phys ||
        !msix_table_entries) return -1;
    sched_lock();
    device_t *device = device_for_manager_thread(t, device_handle);
    int valid = device && !device->faulted &&
                device_identity_matches(device);
    if (device && !device->faulted && !valid)
        device_quarantine_identity_mismatch(device);
    if (valid) {
        *bus = device->bus;
        *dev = device->dev;
        *fn = device->fn;
        *identity = device->pci_identity;
        *msix_table_phys = device->msix_table_phys;
        *msix_table_entries = device->msix_table_entries;
    }
    device_unlock_and_handoff_dead(t);
    return valid ? 0 : -1;
}

static int device_dma_map_internal(struct thread *t, int device_handle,
                                   int memobj_handle, uint64_t iova,
                                   uint64_t object_offset_pages,
                                   uint64_t pages, uint8_t permissions,
                                   uint8_t address_bits,
                                   uint64_t alignment_pages,
                                   uint64_t *iova_out) {
    uint8_t trace_storahci = (uint8_t)(iova_out && pages == 1U &&
        (permissions == DMA_DEVICE_READ ||
         permissions == DMA_DEVICE_WRITE));
    const uint8_t valid = DMA_DEVICE_READ | DMA_DEVICE_WRITE |
                          DMA_DEVICE_SHARED;
    if (!permissions || (permissions & ~valid) != 0 || !pages ||
        !(permissions & (DMA_DEVICE_READ | DMA_DEVICE_WRITE))) {
        device_storahci_dma_map_failure(trace_storahci, 0, 1U, -1);
        return -1;
    }
    /* Serialize authorization and the hardware update against cap revocation. */
    sched_lock();
    device_t *device = (permissions & DMA_DEVICE_WRITE)
        ? device_for_dma_thread(t, device_handle)
        : device_for_dma_read_thread(t, device_handle);
    uint8_t required = 0;
    if (permissions & DMA_DEVICE_READ) required |= CAP_READ;
    if (permissions & DMA_DEVICE_WRITE) required |= CAP_WRITE;
    memobj_t *mo = cap_resolve_rights(t, memobj_handle, OBJ_MEMOBJ, required);
    if (!device || device->hardware_operation_busy) {
        device_storahci_dma_map_failure(trace_storahci, device, 2U, -1);
        sched_unlock();
        return -1;
    }
    /* MemoryObject alignment constrains its base, not the size of every DMA
     * subrange. A driver may map a page-aligned prefix of a 2 MiB-aligned
     * buffer; the IOMMU backend maps ordinary 4 KiB leaves for that range. */
    if (!device->faulted && !device_identity_matches(device)) {
        device_storahci_dma_map_failure(trace_storahci, device, 3U, -1);
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (device->faulted || !device->domain || !mo || mo->external_pages ||
        object_offset_pages > mo->pages ||
        pages > mo->pages - object_offset_pages) {
        device_storahci_dma_map_failure(trace_storahci, device, 4U, -1);
        sched_unlock();
        return -1;
    }
    /* The translation page cap is larger than the fixed cleanup-record cap.
     * Refuse another lease before allocating its record or changing the IOMMU. */
    if (device->dma_mapping_records >= IOMMU_DOMAIN_MAX_MAPPING_RECORDS) {
        device_storahci_dma_map_failure(trace_storahci, device, 5U, -1);
        sched_unlock();
        return -1;
    }

    if (iova_out) {
        if (address_bits < 32 || address_bits > 48) {
            device_storahci_dma_map_failure(trace_storahci, device, 6U, -1);
            sched_unlock();
            return -1;
        }
        if (!alignment_pages || alignment_pages > 512U ||
            (alignment_pages & (alignment_pages - 1U)) ||
            pages > UINT64_MAX / PAGE_SIZE) {
            device_storahci_dma_map_failure(trace_storahci, device, 7U, -1);
            sched_unlock();
            return -1;
        }
        uint64_t alignment = alignment_pages * PAGE_SIZE;
        uint64_t limit = 1ULL << address_bits;
        uint64_t bytes = pages * PAGE_SIZE;
        uint64_t candidate = PAGE_SIZE;
        for (dma_mapping_t *current = device->dma_mappings;
             current; current = current->next) {
            uint64_t current_end = current->iova +
                                   current->pages * PAGE_SIZE;
            uint64_t aligned_candidate =
                (candidate + alignment - 1U) & ~(alignment - 1U);
            if (aligned_candidate <= current->iova &&
                bytes <= current->iova - aligned_candidate) {
                candidate = aligned_candidate;
                break;
            }
            if (candidate < current_end) candidate = current_end;
        }
        if (candidate <= UINT64_MAX - (alignment - 1U))
            candidate = (candidate + alignment - 1U) & ~(alignment - 1U);
        else {
            device_storahci_dma_map_failure(trace_storahci, device, 8U, -1);
            sched_unlock();
            return -1;
        }
        if (candidate >= limit || bytes > limit - candidate) {
            device_storahci_dma_map_failure(trace_storahci, device, 9U, -1);
            sched_unlock();
            return -1;
        }
        iova = candidate;
    }

    uint8_t iommu_permissions = 0;
    if (permissions & DMA_DEVICE_READ) iommu_permissions |= IOMMU_DMA_READ;
    if (permissions & DMA_DEVICE_WRITE) iommu_permissions |= IOMMU_DMA_WRITE;
    dma_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        device_storahci_dma_map_failure(trace_storahci, device, 11U, -1);
        sched_unlock();
        return -1;
    }
    if (device_dma_mapping_retain(mo, device->owner_id, permissions, 0) < 0) {
        device_storahci_dma_map_failure(trace_storahci, device, 12U, -1);
        kfree(mapping);
        sched_unlock();
        return -1;
    }
    uint64_t phys = mo->phys + object_offset_pages * PAGE_SIZE;
    int restore_bus_master = device->bus_master_enabled;
    if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
        device_storahci_dma_map_failure(trace_storahci, device, 13U, -1);
        device_dma_mapping_release(mo, permissions);
        kfree(mapping);
        sched_unlock();
        return -1;
    }
    device->bus_master_enabled = 0;

    /* Keep the requester stopped while IOMMU changes are invalidated. This
     * makes rollback safe even when a failed partial map prunes empty tables. */
    uint64_t iommu_map_start_ticks = apic_ticks();
    int rc = iommu_dma_map(device->domain, iova, phys, pages, iommu_permissions);
    if (rc == 0) {
        mapping->object = mo;
        mapping->memobj_authority = &t->caps[memobj_handle];
        mapping->iova = iova;
        mapping->pages = pages;
        mapping->permissions = permissions;
        /* Keep leases ordered by IOVA so validating a multi-record unmap is
         * linear even when a driver has filled its entire mapping quota. */
        dma_mapping_t **link = &device->dma_mappings;
        dma_mapping_t *previous = 0;
        while (*link && (*link)->iova < iova) {
            previous = *link;
            link = &(*link)->next;
        }
        if (*link && iova + pages * PAGE_SIZE > (*link)->iova)
            kpanic("device DMA lease overlaps an existing record");
        if (previous &&
            previous->iova + previous->pages * PAGE_SIZE > iova)
            kpanic("device DMA lease overlaps its predecessor");
        mapping->next = *link;
        *link = mapping;
        device->dma_mapping_records++;
        uint64_t iommu_map_end_ticks = apic_ticks();
        uint64_t iommu_flush_start_ticks = apic_ticks();
        iommu_flush();
        uint64_t iommu_flush_end_ticks = apic_ticks();
        device_storahci_dma_map_trace(
            device, iova, phys, pages, permissions, iommu_permissions,
            iommu_map_start_ticks, iommu_map_end_ticks,
            iommu_flush_start_ticks, iommu_flush_end_ticks);
    } else {
        device_dma_mapping_release(mo, permissions);
        kfree(mapping);
    }
    if (restore_bus_master &&
        pci_enable_bus_master(device->bus, device->dev, device->fn) == 0) {
        device->bus_master_enabled = 1;
        /* A hotplug replacement can appear between the first identity check
         * and restoration of Bus Master. Do not let it inherit this domain. */
        if (!device_identity_matches(device)) {
            device_quarantine_identity_mismatch(device);
            rc = -1;
        }
    }
    if (rc != 0)
        device_storahci_dma_map_failure(trace_storahci, device, 14U, rc);
    device_unlock_and_handoff_dead(t);
    if (rc == 0 && iova_out) *iova_out = iova;
    return rc;
}

int device_dma_map(struct thread *t, int device_handle, int memobj_handle,
                   uint64_t iova, uint64_t object_offset_pages,
                   uint64_t pages, uint8_t permissions) {
    return device_dma_map_internal(t, device_handle, memobj_handle, iova,
                                   object_offset_pages, pages, permissions,
                                   48, 1, 0);
}

uint64_t device_dma_map_auto(struct thread *t, int device_handle,
                             int memobj_handle, uint64_t object_offset_pages,
                             uint64_t pages, uint8_t permissions,
                             uint8_t address_bits) {
    uint64_t iova = 0;
    if (device_dma_map_internal(t, device_handle, memobj_handle, 0,
                                object_offset_pages, pages, permissions,
                                address_bits, 1, &iova) != 0)
        return UINT64_MAX;
    return iova;
}

uint64_t device_dma_map_auto_aligned(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t object_offset_pages, uint64_t pages, uint8_t permissions,
    uint8_t address_bits, uint64_t alignment_pages) {
    uint64_t iova = 0;
    if (device_dma_map_internal(t, device_handle, memobj_handle, 0,
                                object_offset_pages, pages, permissions,
                                address_bits, alignment_pages, &iova) != 0)
        return UINT64_MAX;
    return iova;
}

static int device_dma_range_tracked(device_t *device, uint64_t iova,
                                    uint64_t pages, int *needs_split) {
    const uint64_t limit = 1ULL << 48;
    if (!pages || (iova & (PAGE_SIZE - 1)) || iova >= limit ||
        pages > (limit - iova) / PAGE_SIZE) return 0;
    uint64_t end = iova + pages * PAGE_SIZE;
    uint64_t cursor = iova;
    *needs_split = 0;
    for (dma_mapping_t *m = device->dma_mappings; m && cursor < end;
         m = m->next) {
        uint64_t m_end = m->iova + m->pages * PAGE_SIZE;
        if (m_end <= cursor) continue;
        if (m->iova > cursor) return 0; /* uncovered IOVA gap */
        if (iova > m->iova && end < m_end) *needs_split = 1;
        cursor = m_end < end ? m_end : end;
    }
    return cursor == end;
}

/* Installed PTEs point at the exact stage IOVA. Never let a DMA unmap or
 * capability revoke recycle that range before an explicit verified remove. */
static int i915_guc_ggtt_pte_unmap_blocked(device_t *device, uint64_t iova,
                                           uint64_t pages) {
    if (!device || !device->i915_guc_ggtt_pte_installed ||
        !device->i915_guc_ggtt_stage || !pages ||
        !device->i915_guc_ggtt_page_count ||
        device->i915_guc_ggtt_page_count > UINT64_MAX / PAGE_SIZE)
        return 0;
    uint64_t stage_start = device->i915_guc_ggtt_iova;
    uint64_t stage_bytes =
        device->i915_guc_ggtt_page_count * PAGE_SIZE;
    uint64_t unmap_bytes = pages * PAGE_SIZE;
    if (!stage_start || stage_start > UINT64_MAX - stage_bytes ||
        iova > UINT64_MAX - unmap_bytes)
        return 1;
    uint64_t stage_end = stage_start + stage_bytes;
    uint64_t unmap_end = iova + unmap_bytes;
    return iova < stage_end && stage_start < unmap_end ? 1 : 0;
}

int device_dma_sync(struct thread *t, int device_handle,
                    uint64_t mapping_iova, uint64_t byte_offset,
                    uint64_t byte_length, int before_device) {
    const uint64_t page_mask = PAGE_SIZE - 1U;
    if (!t || !byte_length || byte_length > KERNEL_DMA_SYNC_MAX_BYTES ||
        (before_device != 0 && before_device != 1) ||
        (mapping_iova & page_mask) ||
        mapping_iova > UINT64_MAX - byte_offset)
        return -1;
    uint64_t start = mapping_iova + byte_offset;
    if (start > UINT64_MAX - byte_length ||
        start + byte_length > UINT64_MAX - page_mask)
        return -1;
    uint64_t page_start = start & ~page_mask;
    uint64_t page_end = (start + byte_length + page_mask) & ~page_mask;
    uint64_t pages = (page_end - page_start) / PAGE_SIZE;

    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    if (!device || device->faulted || !device->domain) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int needs_split = 0;
    if (!device_dma_range_tracked(device, page_start, pages, &needs_split)) {
        sched_unlock();
        return -1;
    }
    (void)needs_split;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sched_unlock();
    return 0;
}

static void device_remove_dma_records(device_t *device, uint64_t iova,
                                     uint64_t pages, dma_mapping_t *split) {
    uint64_t end = iova + pages * PAGE_SIZE;
    dma_mapping_t **link = &device->dma_mappings;
    while (*link) {
        dma_mapping_t *mapping = *link;
        uint64_t map_start = mapping->iova;
        uint64_t map_end = map_start + mapping->pages * PAGE_SIZE;
        uint64_t cut_start = map_start > iova ? map_start : iova;
        uint64_t cut_end = map_end < end ? map_end : end;
        if (cut_start >= cut_end) {
            link = &mapping->next;
            continue;
        }

        /* The GGTT scan reservation is tied to one complete sealed stage
         * mapping. Any trim/split/unmap invalidates it before the DMA record
         * or its MemoryObject pin can be released. No GGTT PTE is removed. */
        if (mapping->object == device->i915_guc_ggtt_stage)
            i915_guc_ggtt_drop_reservation(device);

        if (cut_start == map_start && cut_end == map_end) {
            *link = mapping->next;
            if (!device->dma_mapping_records)
                kpanic("device DMA mapping record count underflow");
            device->dma_mapping_records--;
            device_dma_mapping_release(mapping->object,
                                       mapping->permissions);
            kfree(mapping);
        } else if (cut_start == map_start) {
            mapping->iova = cut_end;
            mapping->pages = (map_end - cut_end) / PAGE_SIZE;
            link = &mapping->next;
        } else if (cut_end == map_end) {
            mapping->pages = (cut_start - map_start) / PAGE_SIZE;
            link = &mapping->next;
        } else {
            if (!split) kpanic("device DMA split record missing");
            split->object = mapping->object;
            split->memobj_authority = mapping->memobj_authority;
            split->iova = cut_end;
            split->pages = (map_end - cut_end) / PAGE_SIZE;
            split->permissions = mapping->permissions;
            split->next = mapping->next;
            if (device_dma_mapping_retain(split->object, device->owner_id,
                                          split->permissions, 1) < 0)
                kpanic("device DMA W^X split accounting failed");
            if (device->dma_mapping_records >=
                IOMMU_DOMAIN_MAX_MAPPING_RECORDS)
                kpanic("device DMA mapping record cap exceeded on split");
            device->dma_mapping_records++;
            mapping->pages = (cut_start - map_start) / PAGE_SIZE;
            mapping->next = split;
            split = 0;
            link = &mapping->next->next;
        }
    }
    if (split) kfree(split);
}

int device_dma_verify(struct thread *t, int device_handle, int memobj_handle,
                      uint64_t iova, uint64_t pages, uint8_t permissions) {
    /* This query exists to prove the narrow read-only lease used by the
     * Navi 31 PSP staging path. Do not grow it into a general mapping oracle:
     * only exact DMA_DEVICE_READ leases are accepted. */
    if (!t || !pages || permissions != DMA_DEVICE_READ ||
        !iova || (iova & (PAGE_SIZE - 1U)) || iova >= (1ULL << 48) ||
        pages > ((1ULL << 48) - iova) / PAGE_SIZE)
        return -1;
    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    memobj_t *mo = cap_resolve_rights(t, memobj_handle, OBJ_MEMOBJ, CAP_READ);
    if (!device || !mo) {
        sched_unlock();
        return -1;
    }
    if (device->faulted || !mo->writes_sealed ||
        mo->dma_owner_group_id != device->owner_id) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int found = 0;
    if (device->domain) {
        for (dma_mapping_t *mapping = device->dma_mappings; mapping;
             mapping = mapping->next) {
            if (mapping->object == mo && mapping->iova == iova &&
                mapping->pages == pages &&
                mapping->permissions == DMA_DEVICE_READ) {
                found = 1;
                break;
            }
        }
    }
    device_unlock_and_handoff_dead(t);
    return found ? 0 : -1;
}

int device_amd_navi31_psp_mailbox_read(struct thread *t, int device_handle,
                                       uint32_t selector,
                                       uint32_t *value_out) {
    /* Source: ROCm/amdgpu f818e1c3fa05eb652ece8680f63a5eae22daadba
     * drivers/gpu/drm/amd/include/asic_reg/mp/mp_13_0_2_offset.h.
     * MP0 SMN C2PMSG_n is dword index n+0x40; BAR5 byte offset is index*4. */
    static const uint32_t register_offsets[4] = {
        0x18CU, /* regMP0_SMN_C2PMSG_35  (0x0063) */
        0x190U, /* regMP0_SMN_C2PMSG_36  (0x0064) */
        0x1E8U, /* regMP0_SMN_C2PMSG_58  (0x007A) */
        0x244U, /* regMP0_SMN_C2PMSG_81  (0x0091) */
    };
    if (!t || !value_out ||
        selector >= sizeof(register_offsets) / sizeof(register_offsets[0]))
        return -1;

    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    if (!device || device->faulted || !device->domain) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if ((uint16_t)device->pci_identity != 0x1002U ||
        (uint16_t)(device->pci_identity >> 16) != 0x744CU ||
        ((device->pci_class >> 8) & 0xFFFFFFU) != 0x030000U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    /* The mailbox probe is only meaningful after this driver group has built
     * an isolated, device-read-only lease. No such lease means no observation
     * authority; never fall back to a generic MMIO capability. */
    int read_lease = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (mapping->permissions == DMA_DEVICE_READ) {
            read_lease = 1;
            break;
        }
    }
    if (!read_lease) {
        sched_unlock();
        return -1;
    }

    uint32_t command = 0;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0 ||
        (command & (1U << 1)) == 0U || (command & (1U << 2)) != 0U) {
        /* Never enable Memory Space or clear Bus Master from this read-only
         * broker. An unprepared command register fails closed. */
        sched_unlock();
        return -1;
    }
    const kernel_device_bar_info_t *bar5 = &device->bars[5];
    const uint64_t offset = register_offsets[selector];
    if (!(bar5->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar5->flags & KERNEL_DEVICE_BAR_IO) || !bar5->base ||
        !bar5->size || bar5->base > UINT64_MAX - offset ||
        bar5->size < offset + sizeof(uint32_t)) {
        sched_unlock();
        return -1;
    }
    uint64_t physical = bar5->base + offset;
    if (physical & (sizeof(uint32_t) - 1U)) {
        sched_unlock();
        return -1;
    }
    if (device->msix_table_entries) {
        const uint64_t table_bytes =
            (uint64_t)device->msix_table_entries * 16U;
        if (device->msix_table_phys >
            UINT64_MAX - table_bytes - (PAGE_SIZE - 1U)) {
            sched_unlock();
            return -1;
        }
        const uint64_t table_start =
            device->msix_table_phys & ~(PAGE_SIZE - 1U);
        const uint64_t table_end =
            (device->msix_table_phys + table_bytes + PAGE_SIZE - 1U) &
            ~(PAGE_SIZE - 1U);
        if (physical < table_end &&
            table_start < physical + sizeof(uint32_t)) {
            sched_unlock();
            return -1;
        }
    }
    uint64_t mapped = vmm_map_mmio_try(physical, sizeof(uint32_t));
    if (!mapped) {
        sched_unlock();
        return -1;
    }
    uint32_t value = *(volatile const uint32_t *)(uintptr_t)mapped;
    __asm__ volatile ("" ::: "memory");

    uint32_t after = 0;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &after) != 0 ||
        (after & (1U << 1)) == 0U || (after & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    *value_out = value;
    device_unlock_and_handoff_dead(t);
    return 0;
}

/* Read only one source-pinned BAR5 register. Its whole page is first pinned by
 * the kernel MMIO guard; callers hold the device operation gate and revalidate
 * PCI/lease state after the unlocked read. */
static int amd_navi31_bar5_read_u32(device_t *device, uint64_t page_offset,
                                    uint64_t register_offset,
                                    uint32_t *value_out) {
    const kernel_device_bar_info_t *bar = &device->bars[5];
    if (!value_out || !(bar->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar->flags & KERNEL_DEVICE_BAR_IO) || !bar->base || !bar->size ||
        (bar->base & (PAGE_SIZE - 1U)) ||
        (bar->size & (PAGE_SIZE - 1U)) || bar->base > UINT64_MAX - bar->size ||
        register_offset < page_offset ||
        register_offset - page_offset > PAGE_SIZE - sizeof(uint32_t) ||
        page_offset > bar->size || PAGE_SIZE > bar->size - page_offset ||
        bar->base > UINT64_MAX - register_offset ||
        bar->base > UINT64_MAX - page_offset)
        return -1;

    const uint64_t physical = bar->base + register_offset;
    if (physical & (sizeof(uint32_t) - 1U)) return -1;
    const uint64_t page_phys = bar->base + page_offset;
    if (device_msix_region_overlaps(device, page_phys, PAGE_SIZE) != 0)
        return -2;

    const uint64_t mapped =
        mmio_kernel_map_device_bar_page(device, page_phys, 0);
    if (!mapped) return -3;
    const uint64_t in_page = register_offset - page_offset;
    *value_out = *(volatile const uint32_t *)(uintptr_t)(mapped + in_page);
    __asm__ volatile ("" ::: "memory");
    return 0;
}

static int amd_navi31_refresh_pci_command(device_t *device,
                                          uint32_t *command_out) {
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        command_out) != 0)
        return -1;
    if (!device_identity_matches(device)) return -2;
    return 0;
}

/* Caller holds sched_lock. A TMR lease is one sealed, read-only DMA mapping
 * derived from the exact MemoryObject capability supplied to this syscall. */
static int amd_navi31_tmr_lease_matches(
    const device_t *device, const memobj_t *object,
    const struct cap *authority, uint64_t owner_id, uint64_t iova,
    uint64_t pages) {
    if (!device || !object || !authority || !pages ||
        device->faulted || !device->domain || device->owner_id != owner_id ||
        device->bus_master_enabled || !object->writes_sealed ||
        object->external_pages || object->writable_mappings ||
        object->dma_mappings != 1U || object->dma_owner_group_id != owner_id ||
        object->pages != pages || !device->dma_mappings)
        return 0;

    uint32_t matches = 0U;
    for (const dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (mapping->object != object) continue;
        if (mapping->memobj_authority != authority || mapping->iova != iova ||
            mapping->pages != pages ||
            mapping->permissions != DMA_DEVICE_READ)
            return 0;
        matches++;
    }
    return matches == 1U;
}

static uint16_t amd_navi31_load_le16(const uint8_t *bytes);

static int amd_navi31_validate_table_directory(
    const uint8_t *table, uint16_t major, uint32_t binary_size) {
    if (!table || binary_size < 12U ||
        binary_size > AMD_NAVI31_DISCOVERY_TMR_BYTES)
        return -1;

    uint32_t directory_offset = 12U;
    uint32_t table_count = AMD_NAVI31_DISCOVERY_TOTAL_TABLES;
    if (major == 2U) {
        if (binary_size < 16U) return -1;
        table_count = amd_navi31_load_le16(table + 12U);
        directory_offset = 16U;
    } else if (major != 0U && major != 1U) {
        return -1;
    }
    if (table_count < AMD_NAVI31_DISCOVERY_TOTAL_TABLES ||
        table_count > (binary_size - directory_offset) / 8U)
        return -1;

    const uint32_t directory_end = directory_offset + table_count * 8U;
    for (uint32_t index = 0U; index < table_count; ++index) {
        const uint8_t *entry = table + directory_offset + index * 8U;
        const uint16_t offset = amd_navi31_load_le16(entry);
        const uint16_t size = amd_navi31_load_le16(entry + 4U);
        if (!offset) {
            if (size) return -1;
            continue;
        }
        if (offset < directory_end || offset >= binary_size || !size ||
            size > binary_size - offset)
            return -1;
    }
    return 0;
}

int device_amd_gart_geometry_query(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t iova, uint64_t pages,
    kernel_amd_gart_geometry_v1_t *query_out) {
    const uint64_t dma_limit = 1ULL << 44U;
    if (!t || !query_out || !pages || !iova ||
        (iova & (PAGE_SIZE - 1U)) || iova >= dma_limit ||
        pages > (dma_limit - iova) / PAGE_SIZE)
        return -1;

    memset(query_out, 0, sizeof(*query_out));
    query_out->size = sizeof(*query_out);
    query_out->version = 1U;
    query_out->status = KERNEL_AMD_GART_QUERY_BLOCKED;
    query_out->bar_mmio_reads = 0U;
    query_out->lease_iova = iova;
    query_out->lease_pages = pages;

    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    memobj_t *object = cap_resolve_rights(
        t, memobj_handle, OBJ_MEMOBJ, CAP_READ);
    const uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || !object || device->faulted || !device->domain ||
        device->owner_id != owner_id || !object->writes_sealed ||
        object->dma_owner_group_id != device->owner_id) {
        sched_unlock();
        return -1;
    }

    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if ((uint16_t)device->pci_identity != 0x1002U ||
        (uint16_t)(device->pci_identity >> 16U) != 0x744CU ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    uint32_t exact_lease = 0U;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (mapping->object != object || mapping->iova != iova ||
            mapping->pages != pages ||
            mapping->permissions != DMA_DEVICE_READ)
            continue;
        if (exact_lease) {
            device_unlock_and_handoff_dead(t);
            return -1;
        }
        exact_lease = 1U;
    }
    if (!exact_lease) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    uint32_t command = 0U;
    int refresh_status = amd_navi31_refresh_pci_command(device, &command);
    if (refresh_status == -2) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (refresh_status != 0) {
        sched_unlock();
        return -1;
    }

    query_out->valid_fields =
        KERNEL_AMD_GART_VALID_EXACT_DEVICE |
        KERNEL_AMD_GART_VALID_LIVE_SEALED_READ_LEASE |
        KERNEL_AMD_GART_VALID_PCI_COMMAND;
    query_out->vendor_id = 0x1002U;
    query_out->device_id = 0x744CU;
    query_out->pci_command = command & 0xFFFFU;
    query_out->blockers =
        KERNEL_AMD_GART_BLOCKED_NO_KERNEL_GMC_OWNER |
        KERNEL_AMD_GART_BLOCKED_NO_GC_IP_DISCOVERY |
        KERNEL_AMD_GART_BLOCKED_NO_LIVE_APERTURE |
        KERNEL_AMD_GART_BLOCKED_NO_GART_TABLE_OWNER |
        KERNEL_AMD_GART_BLOCKED_NO_CACHE_POLICY |
        KERNEL_AMD_GART_BLOCKED_NO_ENABLE_OR_FLUSH_PATH;

    /* The protocol-version and VRAM-capacity registers are fixed BAR5 offsets
     * in the already admitted Navi 31 profile. They require no IP-table base
     * decoding and precede any firmware/runtime ownership transition. */
    if (!device->bus_master_enabled && (command & (1U << 2U)) == 0U) {
        query_out->valid_fields |= KERNEL_AMD_GART_VALID_BME_OFF;
    } else {
        query_out->blockers |= KERNEL_AMD_GART_BLOCKED_BME_NOT_OFF;
    }
    if ((command & (1U << 1U)) == 0U) {
        query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MSE_NOT_ON;
    }

    if ((command & ((1U << 1U) | (1U << 2U))) == (1U << 1U) &&
        !device->bus_master_enabled) {
        uint32_t observed = 0U;
        int read_status = amd_navi31_bar5_read_u32(
            device, AMD_NAVI31_IP_DISCOVERY_VERSION_PAGE,
            AMD_NAVI31_IP_DISCOVERY_VERSION_BAR5_OFFSET, &observed);
        if (read_status == 0) {
            query_out->ip_discovery_version = observed;
            query_out->valid_fields |=
                KERNEL_AMD_GART_VALID_IP_DISCOVERY_VERSION;
            query_out->bar_mmio_reads++;
        } else if (read_status == -2) {
            query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MSIX_OVERLAP;
        } else if (read_status == -3) {
            query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MMIO_READ_FAILED;
        } else {
            query_out->blockers |= KERNEL_AMD_GART_BLOCKED_BAR5_UNAVAILABLE;
        }

        uint32_t after = 0U;
        int refresh_status = amd_navi31_refresh_pci_command(device, &after);
        if (refresh_status == -2) {
            device_quarantine_identity_mismatch(device);
            device_unlock_and_handoff_dead(t);
            return -1;
        }
        if (refresh_status != 0) {
            sched_unlock();
            return -1;
        }
        command = after;
        query_out->pci_command = command & 0xFFFFU;
        if ((command & (1U << 2U)) == 0U && !device->bus_master_enabled)
            query_out->valid_fields |= KERNEL_AMD_GART_VALID_BME_OFF;
        else {
            query_out->valid_fields &= ~KERNEL_AMD_GART_VALID_BME_OFF;
            query_out->blockers |= KERNEL_AMD_GART_BLOCKED_BME_NOT_OFF;
        }
        if ((command & (1U << 1U)) == 0U)
            query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MSE_NOT_ON;

        if ((command & ((1U << 1U) | (1U << 2U))) == (1U << 1U) &&
            !device->bus_master_enabled) {
            read_status = amd_navi31_bar5_read_u32(
                device, AMD_NAVI31_RCC_CONFIG_MEMSIZE_PAGE,
                AMD_NAVI31_RCC_CONFIG_MEMSIZE_BAR5_OFFSET, &observed);
            if (read_status == 0) {
                query_out->rcc_config_memsize = observed;
                query_out->valid_fields |=
                    KERNEL_AMD_GART_VALID_RCC_CONFIG_MEMSIZE;
                query_out->bar_mmio_reads++;
            } else if (read_status == -2) {
                query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MSIX_OVERLAP;
            } else if (read_status == -3) {
                query_out->blockers |=
                    KERNEL_AMD_GART_BLOCKED_MMIO_READ_FAILED;
            } else {
                query_out->blockers |=
                    KERNEL_AMD_GART_BLOCKED_BAR5_UNAVAILABLE;
            }

            refresh_status = amd_navi31_refresh_pci_command(device, &after);
            if (refresh_status == -2) {
                device_quarantine_identity_mismatch(device);
                device_unlock_and_handoff_dead(t);
                return -1;
            }
            if (refresh_status != 0) {
                sched_unlock();
                return -1;
            }
            query_out->pci_command = after & 0xFFFFU;
            if ((after & (1U << 2U)) == 0U &&
                !device->bus_master_enabled)
                query_out->valid_fields |= KERNEL_AMD_GART_VALID_BME_OFF;
            else {
                query_out->valid_fields &= ~KERNEL_AMD_GART_VALID_BME_OFF;
                query_out->blockers |= KERNEL_AMD_GART_BLOCKED_BME_NOT_OFF;
            }
            if ((after & (1U << 1U)) == 0U)
                query_out->blockers |= KERNEL_AMD_GART_BLOCKED_MSE_NOT_ON;
        }
    }

    /* AMDGPU's pinned MMHUB v3.0 register offsets are relative to a runtime
     * IP-discovery base. Upstream writes context0 page-table base/start/end
     * during GART enable; this kernel has no discovery-base decoder, GMC/GART
     * owner, VRAM page-table BO, or cache-policy metadata. Reading the fixed
     * IP discovery protocol version does not expose/validate its table bases.
     * Do not guess BAR0 offsets or infer live geometry from software defaults. */

    device_unlock_and_handoff_dead(t);
    return 0;
}

static uint16_t amd_navi31_load_le16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] |
                      ((uint16_t)bytes[1] << 8U));
}

static uint32_t amd_navi31_load_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] |
           ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) |
           ((uint32_t)bytes[3] << 24U);
}

/* SYS_AMD_IP_DISCOVERY_TMR_READ never accepts a caller VRAM offset or size.
 * It reads only the default Navi 31 TMR at VRAM_bytes-64KiB, exactly 10KiB.
 * The MM_INDEX/HIGH selector writes are kernel-controlled BAR5 MMIO; MM_DATA
 * is read only. This does not enable BME, write GPU VRAM, or start firmware. */
int device_amd_navi31_ip_discovery_tmr_read(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t iova, uint64_t pages,
    kernel_amd_ip_discovery_tmr_v1_t *snapshot_out) {
    const uint64_t dma_limit = 1ULL << 44U;
    device_t *device = 0;
    memobj_t *object = 0;
    struct cap *authority = 0;
    uint64_t owner_id = 0U;
    uint64_t bar5_base = 0U;
    uint64_t index_mapping = 0U;
    uint32_t command = 0U;
    int operation_held = 0;
    int rc = -1;

    if (!t || !snapshot_out || device_handle < 0 || memobj_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE ||
        (uint32_t)memobj_handle >= CAP_TABLE_SIZE || !pages || !iova ||
        (iova & (PAGE_SIZE - 1U)) || iova >= dma_limit ||
        pages > (dma_limit - iova) / PAGE_SIZE)
        return -1;

    memset(snapshot_out, 0, sizeof(*snapshot_out));
    snapshot_out->size = sizeof(*snapshot_out);
    snapshot_out->version = 1U;
    snapshot_out->status = KERNEL_AMD_IP_DISCOVERY_TMR_RETRY;

    sched_lock();
    device = device_for_dma_read_thread(t, device_handle);
    object = cap_resolve_rights(
        t, memobj_handle, OBJ_MEMOBJ, CAP_READ);
    authority = &t->caps[memobj_handle];
    owner_id = t->group_id ? t->group_id : t->id;
    if (!device || !object || authority->type != OBJ_MEMOBJ ||
        authority->obj != object || !(authority->rights & CAP_READ) ||
        device->hardware_operation_busy ||
        (uint16_t)device->pci_identity != 0x1002U ||
        (uint16_t)(device->pci_identity >> 16U) != 0x744CU ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U ||
        !amd_navi31_tmr_lease_matches(device, object, authority, owner_id,
                                      iova, pages)) {
        sched_unlock();
        return -1;
    }

    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (mmio_device_has_writable_mappings(device)) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    int refresh_status = amd_navi31_refresh_pci_command(device, &command);
    if (refresh_status == -2) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (refresh_status != 0 || device->bus_master_enabled ||
        (command & (1U << 1U)) == 0U || (command & (1U << 2U)) != 0U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    const kernel_device_bar_info_t *bar5 = &device->bars[5];
    if (!(bar5->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar5->flags & KERNEL_DEVICE_BAR_IO) || !bar5->base || !bar5->size ||
        (bar5->base & (PAGE_SIZE - 1U)) ||
        (bar5->size & (PAGE_SIZE - 1U)) || bar5->size < PAGE_SIZE ||
        bar5->base > UINT64_MAX - bar5->size) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    static const uint64_t fixed_bar5_pages[] = {
        0x00000ULL, AMD_NAVI31_RCC_CONFIG_MEMSIZE_PAGE,
        AMD_NAVI31_C2PMSG_33_PAGE, AMD_NAVI31_IP_DISCOVERY_VERSION_PAGE,
    };
    for (uint32_t index = 0U;
         index < sizeof(fixed_bar5_pages) / sizeof(fixed_bar5_pages[0]);
         ++index) {
        const uint64_t page_offset = fixed_bar5_pages[index];
        if (page_offset > bar5->size ||
            PAGE_SIZE > bar5->size - page_offset ||
            bar5->base > UINT64_MAX - page_offset ||
            device_msix_region_overlaps(
                device, bar5->base + page_offset, PAGE_SIZE) != 0) {
            device_unlock_and_handoff_dead(t);
            return -1;
        }
    }

    bar5_base = bar5->base;
    device->hardware_operation_busy = 1U;
    device_cap_acquire(OBJ_DEVICE, device);
    memobj_retain(object);
    operation_held = 1;

    snapshot_out->valid_fields =
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_EXACT_DEVICE |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_SEALED_READ_LEASE |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_PCI_COMMAND |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_MSE_ON |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BME_OFF;
    snapshot_out->vendor_id = 0x1002U;
    snapshot_out->device_id = 0x744CU;
    snapshot_out->pci_command = command & 0xFFFFU;
    sched_unlock();

    index_mapping =
        mmio_kernel_map_device_bar_page(device, bar5_base, 1);
    if (!index_mapping) {
        goto tmr_finish;
    }
    volatile uint32_t *index_regs =
        (volatile uint32_t *)(uintptr_t)index_mapping;

    uint32_t c2pmsg_33 = 0U;
    int read_status = amd_navi31_bar5_read_u32(
        device, AMD_NAVI31_C2PMSG_33_PAGE,
        AMD_NAVI31_C2PMSG_33_BAR5_OFFSET, &c2pmsg_33);
    if (read_status != 0 || c2pmsg_33 == UINT32_MAX) goto tmr_finish;
    snapshot_out->c2pmsg_33 = c2pmsg_33;
    if ((c2pmsg_33 & 0x80000000U) == 0U) {
        snapshot_out->status = KERNEL_AMD_IP_DISCOVERY_TMR_RETRY;
        snapshot_out->blockers =
            KERNEL_AMD_IP_DISCOVERY_TMR_BLOCKED_C2PMSG_NOT_READY;
        rc = 0;
        goto tmr_finish;
    }
    snapshot_out->valid_fields |=
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_C2PMSG_READY;

    uint32_t protocol_version = 0U;
    read_status = amd_navi31_bar5_read_u32(
        device, AMD_NAVI31_IP_DISCOVERY_VERSION_PAGE,
        AMD_NAVI31_IP_DISCOVERY_VERSION_BAR5_OFFSET, &protocol_version);
    if (read_status != 0 || protocol_version != 4U) goto tmr_finish;
    snapshot_out->protocol_version = protocol_version;

    uint32_t vram_capacity_mb = 0U;
    read_status = amd_navi31_bar5_read_u32(
        device, AMD_NAVI31_RCC_CONFIG_MEMSIZE_PAGE,
        AMD_NAVI31_RCC_CONFIG_MEMSIZE_BAR5_OFFSET, &vram_capacity_mb);
    if (read_status != 0 || !vram_capacity_mb ||
        vram_capacity_mb == UINT32_MAX) goto tmr_finish;
    const uint64_t vram_bytes = (uint64_t)vram_capacity_mb << 20U;
    if (vram_bytes < AMD_NAVI31_DISCOVERY_TMR_TAIL_BYTES) goto tmr_finish;
    const uint64_t tmr_offset =
        vram_bytes - AMD_NAVI31_DISCOVERY_TMR_TAIL_BYTES;
    if (tmr_offset > vram_bytes - AMD_NAVI31_DISCOVERY_TMR_BYTES ||
        (tmr_offset & 3U) != 0U) {
        goto tmr_finish;
    }
    snapshot_out->rcc_config_memsize_mb = vram_capacity_mb;
    snapshot_out->tmr_offset_bytes = tmr_offset;
    snapshot_out->tmr_size_bytes = AMD_NAVI31_DISCOVERY_TMR_BYTES;
    snapshot_out->table_bytes = AMD_NAVI31_DISCOVERY_TMR_BYTES;
    snapshot_out->valid_fields |=
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_VRAM_CAPACITY |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_DEFAULT_RANGE;

    uint32_t previous_high = UINT32_MAX;
    for (uint32_t byte_offset = 0U;
         byte_offset < AMD_NAVI31_DISCOVERY_TMR_BYTES; byte_offset += 4U) {
        const uint64_t position = tmr_offset + byte_offset;
        const uint32_t high = (uint32_t)(position >> 31U);

        /* This order matches pinned upstream amdgpu_device_mm_access():
         * low index (with indirect enable), high address slice if changed,
         * then a read from the single MM_DATA port. Never write MM_DATA. */
        index_regs[AMD_NAVI31_MM_INDEX_BAR5_OFFSET / 4U] =
            (uint32_t)position | 0x80000000U;
        if (high != previous_high) {
            index_regs[AMD_NAVI31_MM_INDEX_HI_BAR5_OFFSET / 4U] = high;
            previous_high = high;
        }
        const uint32_t word =
            index_regs[AMD_NAVI31_MM_DATA_BAR5_OFFSET / 4U];
        snapshot_out->table[byte_offset + 0U] = (uint8_t)word;
        snapshot_out->table[byte_offset + 1U] = (uint8_t)(word >> 8U);
        snapshot_out->table[byte_offset + 2U] = (uint8_t)(word >> 16U);
        snapshot_out->table[byte_offset + 3U] = (uint8_t)(word >> 24U);
    }
    __asm__ volatile ("" ::: "memory");

    const uint8_t *table = snapshot_out->table;
    const uint32_t signature = amd_navi31_load_le32(table);
    const uint16_t major = amd_navi31_load_le16(table + 4U);
    const uint16_t binary_checksum = amd_navi31_load_le16(table + 8U);
    const uint16_t binary_size = amd_navi31_load_le16(table + 10U);
    if (signature != AMD_NAVI31_DISCOVERY_BINARY_SIGNATURE ||
        binary_size > AMD_NAVI31_DISCOVERY_TMR_BYTES || binary_size < 12U) {
        goto tmr_finish;
    }
    if (amd_navi31_validate_table_directory(table, major, binary_size) != 0)
        goto tmr_finish;

    uint16_t checksum = 0U;
    for (uint32_t byte = 10U; byte < binary_size; ++byte)
        checksum = (uint16_t)(checksum + table[byte]);
    if (checksum != binary_checksum) goto tmr_finish;
    snapshot_out->binary_size_bytes = binary_size;
    snapshot_out->valid_fields |=
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_HEADER |
        KERNEL_AMD_IP_DISCOVERY_TMR_VALID_BINARY_CHECKSUM;

    snapshot_out->status = KERNEL_AMD_IP_DISCOVERY_TMR_READY;
    rc = 0;

tmr_finish:
    sched_lock();
    if (operation_held && rc == 0) {
        device_t *current_device = device_for_dma_read_thread(t, device_handle);
        memobj_t *current_object = cap_resolve_rights(
            t, memobj_handle, OBJ_MEMOBJ, CAP_READ);
        uint32_t command_after = 0U;
        int identity_ok = current_device == device &&
            current_object == object && authority == &t->caps[memobj_handle] &&
            authority->type == OBJ_MEMOBJ && authority->obj == object &&
            !device->faulted && device->hardware_operation_busy &&
            device_identity_matches(device);
        if (current_device == device && !device->faulted && !identity_ok)
            device_quarantine_identity_mismatch(device);
        refresh_status = identity_ok
            ? amd_navi31_refresh_pci_command(device, &command_after) : -1;
        if (refresh_status == -2) {
            device_quarantine_identity_mismatch(device);
            rc = -1;
        } else if (!identity_ok || refresh_status != 0 ||
                   !amd_navi31_tmr_lease_matches(
                       device, object, authority, owner_id, iova, pages) ||
                   (command_after & ((1U << 1U) | (1U << 2U))) !=
                       (1U << 1U) ||
                   mmio_device_has_writable_mappings(device)) {
            rc = -1;
        } else {
            snapshot_out->pci_command = command_after & 0xFFFFU;
        }
    }
    if (operation_held) {
        device->hardware_operation_busy = 0U;
        device_cap_release(OBJ_DEVICE, device);
        memobj_release(object);
    }
    sched_unlock();
    return rc;
}

/* NVIDIA's ksec2ReadUcodeFuseVersion_GA100() treats a nonzero raw fuse dword as
 * HIGHESTBITIDX_32(raw) + 1, where HIGHESTBITIDX_32 is destructive and leaves
 * the index of the highest set bit. A zero raw value stays version 0. */
static uint32_t sec2_ucode_fuse_version_derive(uint32_t raw) {
    if (!raw) return 0U;
    uint32_t highest = 0U;
    while (raw >>= 1) ++highest;
    return highest + 1U;
}

int device_sec2_ucode_fuse_version_read(struct thread *t, int device_handle,
                                        uint32_t ucode_id,
                                        uint32_t *fuse_version_out) {
    /* Source: NVIDIA/open-gpu-kernel-modules 620.85.02 commit
     * f6913565e860631c94879f463d0f3e0a7e7da9e2.
     * src/nvidia/src/kernel/gpu/sec2/arch/ampere/kernel_sec2_ga100.c
     * accepts only 1-based ucode ids 1..16 and reads
     * NV_FUSE_OPT_FPF_SEC2_UCODE1_VERSION + 4 * (id - 1).
     * src/common/inc/swref/published/ampere/ga100/dev_fuse.h defines that
     * dword at 0x00824140 in BAR0. This function performs one kernel-side read
     * of exactly that dword and returns only the derived version. After the
     * exact BAR0/MSI-X bounds and Bus Master checks, it may set only Memory
     * Space Enable through the checked kernel helper if that bit is clear. */
    if (!t || !fuse_version_out || ucode_id < 1U || ucode_id > 16U)
        return -1;

    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    if (!device || device->faulted || !device->domain) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if ((uint16_t)device->pci_identity != 0x10DEU ||
        (uint16_t)(device->pci_identity >> 16) != 0x28A0U ||
        ((device->pci_class >> 8) & 0xFFFFFFU) != 0x030000U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    /* Require this exact owner's live, sealed read-only lease. A generic MMIO
     * capability, a writable mapping, or another group's object is not fuse
     * observation authority. */
    int read_lease = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        memobj_t *object = mapping->object;
        if (mapping->permissions == DMA_DEVICE_READ && object &&
            object->writes_sealed &&
            object->dma_owner_group_id == device->owner_id) {
            read_lease = 1;
            break;
        }
    }
    if (!read_lease) {
        sched_unlock();
        return -1;
    }

    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    const uint64_t offset =
        0x00824140ULL + (uint64_t)(ucode_id - 1U) * 4U;
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) || !bar0->base || !bar0->size ||
        bar0->base > UINT64_MAX - bar0->size ||
        bar0->base > UINT64_MAX - offset ||
        bar0->size < offset + sizeof(uint32_t)) {
        sched_unlock();
        return -1;
    }
    uint64_t physical = bar0->base + offset;
    if (physical & (sizeof(uint32_t) - 1U)) {
        sched_unlock();
        return -1;
    }
    if (device->msix_table_entries) {
        const uint64_t table_bytes =
            (uint64_t)device->msix_table_entries * 16U;
        if (device->msix_table_phys >
            UINT64_MAX - table_bytes - (PAGE_SIZE - 1U)) {
            sched_unlock();
            return -1;
        }
        const uint64_t table_start =
            device->msix_table_phys & ~(PAGE_SIZE - 1U);
        const uint64_t table_end =
            (device->msix_table_phys + table_bytes + PAGE_SIZE - 1U) &
            ~(PAGE_SIZE - 1U);
        if (physical < table_end &&
            table_start < physical + sizeof(uint32_t)) {
            sched_unlock();
            return -1;
        }
    }

    /* Only after the exact BAR0/MSI-X bounds are proven may this accessor
     * touch the command register. Bus Master must already be off. If Memory
     * Space decoding is off, device_enable_decode() may set only that bit
     * through the checked kernel helper; the caller still has no CAP_WRITE
     * and this is not a general PCI-write API. */
    uint32_t command = 0;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0) {
        sched_unlock();
        return -1;
    }
    if ((command & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    if ((command & (1U << 1)) == 0U) {
        if (device_enable_decode(device, 1) != 0) {
            device_unlock_and_handoff_dead(t);
            return -1;
        }
    }
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0 ||
        (command & (1U << 1)) == 0U || (command & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    uint64_t mapped = vmm_map_mmio_try(physical, sizeof(uint32_t));
    if (!mapped) {
        sched_unlock();
        return -1;
    }
    uint32_t raw = *(volatile const uint32_t *)(uintptr_t)mapped;
    __asm__ volatile ("" ::: "memory");
    uint32_t derived = sec2_ucode_fuse_version_derive(raw);
    raw = 0U;

    /* Identity and the read-only/prepared command state are rechecked after
     * the observation. Any change fails closed without publishing a value. */
    uint32_t after = 0;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &after) != 0 ||
        (after & (1U << 1)) == 0U || (after & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    *fuse_version_out = derived;
    device_unlock_and_handoff_dead(t);
    return 0;
}

static int device_nvidia_bar0_readonly_offset(device_t *device,
                                               uint64_t offset,
                                               uint64_t *physical_out) {
    if (!device || !physical_out || (offset & 3U)) return -1;
    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) || !bar0->base || !bar0->size ||
        bar0->base > UINT64_MAX - bar0->size ||
        bar0->base > UINT64_MAX - offset ||
        bar0->size < offset + sizeof(uint32_t))
        return -1;

    uint64_t physical = bar0->base + offset;
    if (physical & (sizeof(uint32_t) - 1U)) return -1;
    if (device->msix_table_entries) {
        const uint64_t entries = device->msix_table_entries;
        if (entries > UINT64_MAX / 16U) return -1;
        const uint64_t table_bytes = entries * 16U;
        if (device->msix_table_phys >
            UINT64_MAX - table_bytes - (PAGE_SIZE - 1U))
            return -1;
        const uint64_t table_start =
            device->msix_table_phys & ~(PAGE_SIZE - 1U);
        const uint64_t table_end =
            (device->msix_table_phys + table_bytes + PAGE_SIZE - 1U) &
            ~(PAGE_SIZE - 1U);
        if (physical < table_end && table_start < physical + sizeof(uint32_t))
            return -1;
    }

    *physical_out = physical;
    return 0;
}

static int device_nvidia_bar0_readonly_dword(device_t *device,
                                              uint64_t offset,
                                              uint32_t *value_out) {
    uint64_t physical = 0U;
    if (!value_out || device_nvidia_bar0_readonly_offset(
            device, offset, &physical) != 0)
        return -1;
    uint64_t mapped = vmm_map_mmio_try(physical, sizeof(uint32_t));
    if (!mapped) return -1;
    *value_out = *(volatile const uint32_t *)(uintptr_t)mapped;
    __asm__ volatile ("" ::: "memory");
    return 0;
}

int device_nvidia_wpr_hw_state_read(
    struct thread *t, int device_handle,
    kernel_nvidia_wpr_hw_state_v1_t *state_out) {
    /* NVIDIA/open-gpu-kernel-modules 620.85.02, AD107's GA102/GA100/TU102 HALs:
     * NV_USABLE_FB_SIZE_IN_MB (BAR0+0x001183A4), NV_FUSE_STATUS_OPT_DISPLAY
     * (+0x00820C04), NV_PDISP_VGA_WORKSPACE_BASE (+0x00625F04), and GA100
     * display-fuse polarity. The GA102 VGA and GA100 fuse HALs feed the TU102
     * WPR layout path. AD107's generated MMU-lock HAL returns invalid without
     * reading the GA100 lock registers, so the output reports that query as
     * completed with no valid lock range. */
    if (!t || !state_out) return -1;

    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    if (!device || device->faulted || !device->domain) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if ((uint16_t)device->pci_identity != 0x10DEU ||
        (uint16_t)(device->pci_identity >> 16) != 0x28A0U ||
        ((device->pci_class >> 8) & 0xFFFFFFU) != 0x030000U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    int read_lease = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        memobj_t *object = mapping->object;
        if (mapping->permissions == DMA_DEVICE_READ && object &&
            object->writes_sealed &&
            object->dma_owner_group_id == device->owner_id) {
            read_lease = 1;
            break;
        }
    }
    if (!read_lease) {
        sched_unlock();
        return -1;
    }

    uint32_t command = 0U;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0 || (command & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    /* Validate each fixed register and the MSI-X exclusion before enabling
     * memory decode. The caller receives no BAR mapping or MMIO capability. */
    static const uint64_t offsets[] = {
        0x001183A4ULL, 0x00820C04ULL, 0x00625F04ULL,
    };
    for (uint32_t i = 0U; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        uint64_t physical = 0U;
        if (device_nvidia_bar0_readonly_offset(
                device, offsets[i], &physical) != 0) {
            sched_unlock();
            return -1;
        }
    }
    if ((command & (1U << 1)) == 0U) {
        if (device_enable_decode(device, 1) != 0) {
            device_unlock_and_handoff_dead(t);
            return -1;
        }
    }
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0 || (command & (1U << 1)) == 0U ||
        (command & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }

    uint32_t fb_size_mb = 0U;
    uint32_t display_fuse = 0U;
    uint32_t vga_base = 0U;
    if (device_nvidia_bar0_readonly_dword(device, offsets[0],
                                          &fb_size_mb) != 0 ||
        device_nvidia_bar0_readonly_dword(device, offsets[1],
                                          &display_fuse) != 0 ||
        device_nvidia_bar0_readonly_dword(device, offsets[2],
                                          &vga_base) != 0 ||
        !fb_size_mb || fb_size_mb == UINT32_MAX ||
        display_fuse == UINT32_MAX || vga_base == UINT32_MAX) {
        sched_unlock();
        return -1;
    }

    const uint64_t fb_bytes = (uint64_t)fb_size_mb << 20U;
    const uint64_t pramin_bytes = 0x100000ULL;
    if (fb_bytes < pramin_bytes || fb_size_mb > (1U << 28U)) {
        sched_unlock();
        return -1;
    }
    const uint32_t display_supported = (display_fuse & 1U) == 0U;
    const uint32_t vga_register_valid = (vga_base & (1U << 3U)) != 0U;
    uint64_t vga_offset = fb_bytes - pramin_bytes;
    if (display_supported && vga_register_valid) {
        const uint64_t reported_offset =
            (uint64_t)((vga_base >> 8U) & 0x00FFFFFFU) << 16U;
        if (reported_offset >= fb_bytes) {
            sched_unlock();
            return -1;
        }
        vga_offset = reported_offset;
        if (vga_offset < fb_bytes - pramin_bytes)
            vga_offset = fb_bytes - 0x20000ULL;
    }

    kernel_nvidia_wpr_hw_state_v1_t state = {
        .size = sizeof(kernel_nvidia_wpr_hw_state_v1_t),
        .version = 1U,
        .present_fields = KERNEL_NVIDIA_WPR_HW_FB_SIZE_VALID |
                          KERNEL_NVIDIA_WPR_HW_VGA_OFFSET_VALID |
                          KERNEL_NVIDIA_WPR_HW_MMU_LOCK_QUERY_VALID,
        .state_flags = (display_supported
                ? KERNEL_NVIDIA_WPR_HW_DISPLAY_SUPPORTED : 0U) |
            (display_supported && vga_register_valid
                ? KERNEL_NVIDIA_WPR_HW_VGA_REGISTER_VALID : 0U),
        .usable_fb_bytes = fb_bytes,
        .vga_workspace_offset = vga_offset,
        .mmu_lock_low = 0U,
        .mmu_lock_high = 0U,
    };

    uint32_t after = 0U;
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &after) != 0 || (after & (1U << 1)) == 0U ||
        (after & (1U << 2)) != 0U) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    *state_out = state;
    device_unlock_and_handoff_dead(t);
    return 0;
}

int device_dma_unmap(struct thread *t, int device_handle, uint64_t iova,
                     uint64_t pages) {
    sched_lock();
    device_t *device = device_for_dma_read_thread(t, device_handle);
    if (device && !device->faulted &&
        !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int needs_split = 0;
    uint8_t trace_permissions = 0U;
#if defined(OS_WINDOWS_STORAHCI_QEMU_TEST)
    if (device && device->bus == 2U && device->dev == 0U &&
        device->fn == 0U && iova == 0x1000U && pages == 1U) {
        for (const dma_mapping_t *entry = device->dma_mappings;
             entry; entry = entry->next) {
            if (entry->iova == iova && entry->pages == pages) {
                trace_permissions = entry->permissions;
                break;
            }
        }
    }
#endif
    if (!device || device->faulted || device->hardware_operation_busy ||
        !device->domain ||
        !device_dma_range_tracked(device, iova, pages, &needs_split) ||
        i915_guc_ggtt_pte_unmap_blocked(device, iova, pages)) {
        sched_unlock();
        return -1;
    }
    /* A middle unmap splits one record into two. Refuse it rather than exceed
     * the fixed cleanup-batch bound; full/trim unmaps never add a record. */
    if (needs_split &&
        device->dma_mapping_records >= IOMMU_DOMAIN_MAX_MAPPING_RECORDS) {
        sched_unlock();
        return -1;
    }
    dma_mapping_t *split = needs_split ? kmalloc(sizeof(*split)) : 0;
    if (needs_split && !split) {
        sched_unlock();
        return -1;
    }
    /* Stop new DMA before changing the page tables. If PCI configuration
     * cannot confirm the stop, keep the mapping and its backing pinned. */
    if (device->bus_master_enabled) {
        if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
            if (split) kfree(split);
            sched_unlock();
            return -1;
        }
        device->bus_master_enabled = 0;
    }
    uint64_t iommu_unmap_start_ticks = apic_ticks();
    int rc = iommu_dma_unmap(device->domain, iova, pages);
    uint64_t iommu_unmap_end_ticks = apic_ticks();
    if (rc == 0) {
        device_remove_dma_records(device, iova, pages, split);
        device_storahci_dma_unmap_trace(
            device, iova, pages, trace_permissions,
            iommu_unmap_start_ticks, iommu_unmap_end_ticks);
    } else if (split) {
        kfree(split);
    }
    sched_unlock();
    return rc;
}

int device_set_bus_master(struct thread *t, int device_handle, int enable) {
    if (!t || (enable != 0 && enable != 1)) return -1;
    /* Serialize this hardware transition against Device capability revoke. */
    sched_lock();
    device_t *device = enable
        ? device_for_dma_thread(t, device_handle)
        : device_for_thread(t, device_handle);
    if (!device || device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    int rc;
    if (enable && (device->faulted || !device->domain ||
                   !device->dma_mappings)) {
        rc = -1;
    } else if (enable && !device_identity_matches(device)) {
        /* A hotplug replacement at the same BDF must not inherit an old
         * Device capability or its DMA mappings. */
        device_quarantine_identity_mismatch(device);
        rc = -1;
    } else if (enable) {
        rc = pci_enable_bus_master(device->bus, device->dev, device->fn);
        if (rc == 0 && !device_identity_matches(device)) {
            /* Close the hotplug race around the PCI command update. The
             * replacement stays quarantined and its DMA context is drained. */
            device_quarantine_identity_mismatch(device);
            rc = -1;
        }
    } else {
        rc = pci_disable_bus_master(device->bus, device->dev, device->fn);
    }
    if (rc == 0) device->bus_master_enabled = (uint8_t)enable;
    device_unlock_and_handoff_dead(t);
    return rc;
}

int device_get_info(struct thread *t, int device_handle,
                    kernel_device_info_t *info) {
    if (!t || !info) return -1;
    /* Keep the resolved capability object alive while its fields are copied.
     * Final capability release uses the same scheduler-lock boundary before
     * unlinking the requester and freeing this object. */
    sched_lock();
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                          CAP_READ);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device) {
        sched_unlock();
        return -1;
    }
    if (device->owner_id != owner_id || device->faulted) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    uint32_t class_register = device->pci_class;
    *info = (kernel_device_info_t){
        .size = sizeof(*info),
        .class_code = (class_register >> 8) & 0xFFFFFFU,
        .vendor_id = (uint16_t)device->pci_identity,
        .device_id = (uint16_t)(device->pci_identity >> 16),
        .bus = device->bus,
        .device = device->dev,
        .function = device->fn,
        .revision = (uint8_t)class_register,
        .programming_interface = (uint8_t)(class_register >> 8),
        .subclass = (uint8_t)(class_register >> 16),
        .base_class = (uint8_t)(class_register >> 24),
        .header_type = 0,
        .reserved = 0,
        .subsystem_vendor_id = device->pci_subsystem_vendor,
        .subsystem_device_id = device->pci_subsystem_device,
        .reserved1 = 0,
    };
    for (uint8_t bar = 0; bar < 6; ++bar)
        info->bars[bar] = device->bars[bar];
    device_unlock_and_handoff_dead(t);
    return 0;
}

int device_pci_config_read(struct thread *t, int device_handle,
                           uint16_t offset, uint8_t width,
                           uint32_t *value_out) {
    if (!t || !value_out ||
        (width != 8 && width != 16 && width != 32)) return -1;
    sched_lock();
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                          CAP_READ);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || device->owner_id != owner_id || device->faulted ||
        device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    uint32_t value = 0;
    int rc = pci_config_read(device->bus, device->dev, device->fn,
                             offset, width, &value);
    if (rc == 0 && !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        rc = -1;
    }
    if (rc == 0) *value_out = value;
    device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_command_update(struct thread *t, int device_handle,
                              uint16_t set, uint16_t clear) {
    const uint16_t allowed = (1U << 1) | (1U << 10);
    if (!t || ((set | clear) & (uint16_t)~allowed) || (set & clear))
        return -1;
    sched_lock();
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                          CAP_WRITE);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || device->owner_id != owner_id || device->faulted ||
        device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_command_update(device->bus, device->dev, device->fn,
                                set, clear);
    if (rc == 0 && !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        rc = -1;
    }
    device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_mwi_update(struct thread *t, int device_handle, int enable) {
    if (!t || (enable != 0 && enable != 1)) return -1;
    sched_lock();
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                          CAP_WRITE);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || device->owner_id != owner_id || device->faulted ||
        device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_mwi_update(device->bus, device->dev, device->fn, enable);
    if (rc == 0 && !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        rc = -1;
    }
    device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_pcix_mmrbc_update(struct thread *t, int device_handle,
                                 uint32_t requested_bytes) {
    if (!t) return -1;
    uint8_t rights = requested_bytes ? CAP_WRITE : CAP_READ;
    sched_lock();
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE, rights);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || device->owner_id != owner_id || device->faulted ||
        device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_pcix_mmrbc_update(
        device->bus, device->dev, device->fn, device->pci_identity,
        device->pci_class, requested_bytes);
    if (rc >= 0 && !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        rc = -1;
    }
    device_unlock_and_handoff_dead(t);
    return rc;
}

int device_i915_forcewake_update(struct thread *t, int device_handle,
                                 uint32_t mask, uint32_t value) {
    const uint64_t request_offset = 0xA278ULL;
    if (!t || (mask != (1U << 0) && mask != (1U << 15)) ||
        (value & ~mask)) return -1;

    sched_lock();
    device_t *device = device_for_thread(t, device_handle);
    if (!device || device->faulted || device->hardware_operation_busy) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if ((uint16_t)device->pci_identity != 0x8086U ||
        (uint16_t)(device->pci_identity >> 16) != 0xA7A8U ||
        ((device->pci_class >> 8) & 0xFFFFFFU) != 0x030000U) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) ||
        bar0->base > UINT64_MAX - request_offset ||
        bar0->size < request_offset + sizeof(uint32_t)) {
        sched_unlock();
        return -1;
    }
    uint64_t physical = bar0->base + request_offset;
    if (physical > UINT64_MAX - sizeof(uint32_t) ||
        device_enable_decode(device, 1) != 0) {
        device_unlock_and_handoff_dead(t);
        return -1;
    }

    uint64_t mapped = vmm_map_mmio_try(physical, sizeof(uint32_t));
    if (!mapped) {
        sched_unlock();
        return -1;
    }
    volatile uint32_t *request = (volatile uint32_t *)(uintptr_t)mapped;
    *request = (mask << 16) | value;
    __asm__ volatile ("" ::: "memory");

    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    device_unlock_and_handoff_dead(t);
    return 0;
}

uint64_t device_quarantine_requester(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (dev >= 32 || fn >= 8) return 0;
    uint64_t owner_id = 0;
    device_t *owned = 0;
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *device = active_devices; device;
         device = device->next_active) {
        if (device->bus == bus && device->dev == dev && device->fn == fn) {
            device->faulted = 1;
            device->owner_quarantine_done = 1;
            owner_id = device->owner_id;
            owned = device;
            break;
        }
    }
    spin_unlock_irqrestore(&device_lease_lock, flags);
    /* Faulting hardware is no longer trusted. Try to stop transactions, then
     * detach its context even if PCI config writes fail. The global default-
     * deny context prevents further access after the invalidation completes. */
    if (owned) {
        device_quiesce_pci(owned);
        if (device_disable_domain_and_release_pins(owned) != 0) {
            owned->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(owned);
            kprintf("device: requester %u:%u.%u remains DMA-quarantined; backing retained\n",
                    (uint64_t)bus, (uint64_t)dev, (uint64_t)fn);
        }
    } else {
        (void)pci_disable_bus_master(bus, dev, fn);
        (void)pci_disable_function_interrupts(bus, dev, fn);
        (void)pci_disable_memory_space(bus, dev, fn);
        (void)pci_disable_io_space(bus, dev, fn);
    }
    return owner_id;
}

void device_quarantine_owner(uint64_t owner_id) {
    if (!owner_id) return;
    for (;;) {
        device_t *target = 0;
        uint64_t flags = spin_lock_irqsave(&device_lease_lock);
        for (device_t *device = active_devices; device;
             device = device->next_active) {
            if (device->owner_id == owner_id &&
                !device->owner_quarantine_done) {
                i915_guc_ggtt_drop_reservation(device);
                device->owner_quarantine_done = 1;
                device->faulted = 1;
                device->bus_master_enabled = 0;
                target = device;
                break;
            }
        }
        spin_unlock_irqrestore(&device_lease_lock, flags);
        if (!target) break;

        /* Stop new DMA first; the detached default-deny domain and completed
         * drain make releasing pinned pages safe even if the command update
         * did not stick. */
        device_quiesce_pci(target);
        if (device_disable_domain_and_release_pins(target) != 0) {
            target->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(target);
            kprintf("device: owner %lu requester %u:%u.%u retained in DMA quarantine\n",
                    owner_id, (uint64_t)target->bus, (uint64_t)target->dev,
                    (uint64_t)target->fn);
        }
    }
}

void device_quarantine_all(void) {
    uint64_t *owners = device_quarantine_owner_scratch;
    uint32_t owner_count = 0;
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *device = active_devices; device;
         device = device->next_active) {
        i915_guc_ggtt_drop_reservation(device);
        device->faulted = 1;
        device->bus_master_enabled = 0;
        device->owner_quarantine_done = 1;
        /* Best-effort hardware stop precedes the global IOMMU invalidation. */
        device_quiesce_pci(device);
        uint32_t i;
        for (i = 0; i < owner_count; ++i)
            if (owners[i] == device->owner_id) break;
        if (i == owner_count) {
            if (owner_count >= THREAD_TABLE_LIMIT)
                kpanic("device quarantine owner limit exceeded");
            owners[owner_count++] = device->owner_id;
        }
    }
    spin_unlock_irqrestore(&device_lease_lock, flags);

    /* Even if a device ignored the Bus Master command, the global context
     * removal and drain turn all subsequent DMA into default-deny faults. */
    int global_rc = iommu_fail_closed();
    if (global_rc != 0)
        kprintf("device: global IOMMU quarantine did not confirm; retaining DMA backing unless per-domain drain succeeds\n");

    flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *device = active_devices; device;
         device = device->next_active) {
        device->faulted = 1;
        device->bus_master_enabled = 0;
        device->owner_quarantine_done = 1;
        uint32_t i;
        for (i = 0; i < owner_count; ++i)
            if (owners[i] == device->owner_id) break;
        if (i == owner_count) {
            if (owner_count >= THREAD_TABLE_LIMIT)
                kpanic("device quarantine owner limit exceeded");
            owners[owner_count++] = device->owner_id;
        }
        /* Retire software domains and drop pins only after the invalidation. */
        if (device_disable_domain_and_release_pins(device) != 0) {
            device->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(device);
            kprintf("device: requester %u:%u.%u retained in DMA quarantine\n",
                    (uint64_t)device->bus, (uint64_t)device->dev,
                    (uint64_t)device->fn);
        }
    }
    spin_unlock_irqrestore(&device_lease_lock, flags);
    for (uint32_t i = 0; i < owner_count; ++i)
        (void)sched_kill_user_group_locked(owners[i]);
}

void device_memobj_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority || !(rights & (CAP_READ | CAP_WRITE))) return;
    uint8_t revoked_dma = 0;
    if (rights & CAP_READ) revoked_dma |= DMA_DEVICE_READ;
    if (rights & CAP_WRITE) revoked_dma |= DMA_DEVICE_WRITE;

    /* Capability revocation and DMA operations share the scheduler lock.
     * Keep the lease list stable while detaching every mapping derived from
     * this exact MemoryObject authority. */
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *device = active_devices; device;
         device = device->next_active) {
        /* Revoking the staging authority while an MMIO operation is using its
         * DMA lease, or while GGTT PTEs still reference that exact IOVA, must
         * not unmap the backing. Retain the tombstone and all pins. */
        if (device->hardware_operation_busy ||
            device->i915_guc_ggtt_pte_installed) {
            int retain = 0;
            for (dma_mapping_t *mapping = device->dma_mappings; mapping;
                 mapping = mapping->next) {
                if (mapping->memobj_authority == authority &&
                    (mapping->permissions & revoked_dma) &&
                    mapping->object == device->i915_guc_ggtt_stage) {
                    retain = 1;
                    break;
                }
            }
            if (retain) {
                device->faulted = 1;
                device->bus_master_enabled = 0;
                device->owner_quarantine_done = 1;
                device->orphaned_quarantine = 1;
                device_forget_memobj_authority(device, authority);
                continue;
            }
        }
        uint32_t range_count = 0;
        for (dma_mapping_t *mapping = device->dma_mappings; mapping;
             mapping = mapping->next) {
            if (mapping->memobj_authority == authority &&
                (mapping->permissions & revoked_dma)) {
                if (range_count >= IOMMU_DOMAIN_MAX_MAPPING_RECORDS)
                    kpanic("device DMA unmap batch exceeds mapping-record cap");
                device_dma_unmap_ranges[range_count++] =
                    (iommu_unmap_range_t){mapping->iova, mapping->pages};
            }
        }
        if (!range_count) continue;

        /* Stop new transactions before removing translations. If the PCI
         * command register cannot be cleared, detach the whole IOMMU domain
         * and keep the device quarantined before releasing any pinned page. */
        if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
            i915_guc_ggtt_drop_reservation(device);
            device->faulted = 1;
            device->bus_master_enabled = 0;
            device_quiesce_pci(device);
            if (device_disable_domain_and_release_pins(device) != 0) {
                device->orphaned_quarantine = 1;
                device_forget_memobj_authority(device, authority);
            }
            continue;
        }
        device->bus_master_enabled = 0;

        if (iommu_dma_unmap_batch(device->domain, device_dma_unmap_ranges,
                                range_count) != 0) {
            i915_guc_ggtt_drop_reservation(device);
            device->faulted = 1;
            device_quiesce_pci(device);
            if (device_disable_domain_and_release_pins(device) != 0) {
                device->orphaned_quarantine = 1;
                device_forget_memobj_authority(device, authority);
            }
            continue;
        }

        dma_mapping_t **link = &device->dma_mappings;
        while (*link) {
            dma_mapping_t *mapping = *link;
            if (mapping->memobj_authority != authority ||
                !(mapping->permissions & revoked_dma)) {
                link = &mapping->next;
                continue;
            }
            *link = mapping->next;
            if (!device->dma_mapping_records)
                kpanic("device DMA mapping record count underflow on revoke");
            device->dma_mapping_records--;
            if (mapping->object == device->i915_guc_ggtt_stage)
                i915_guc_ggtt_drop_reservation(device);
            device_dma_mapping_release(mapping->object,
                                       mapping->permissions);
            kfree(mapping);
        }
    }
    spin_unlock_irqrestore(&device_lease_lock, flags);
}

void device_memobj_cap_move(struct cap *authority) {
    device_memobj_cap_revoke(authority, CAP_READ | CAP_WRITE);
}

/* Caller holds scheduler and capability-table locks. Remove all DMA authority
 * while leaving ordinary MMIO control available when CAP_WRITE remains. */
static void device_revoke_dma_authority(device_t *device) {
    if (!device) return;
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed) {
        /* The GGTT PTE range still references the stage IOVA, or an MMIO
         * operation is using it. Do not unmap or recycle anything. */
        device->faulted = 1;
        device->bus_master_enabled = 0;
        device->owner_quarantine_done = 1;
        device->orphaned_quarantine = 1;
        return;
    }
    i915_guc_ggtt_drop_reservation(device);
    if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
        device->faulted = 1;
        device->bus_master_enabled = 0;
        device_quiesce_pci(device);
        if (device_disable_domain_and_release_pins(device) != 0)
            device->orphaned_quarantine = 1;
        return;
    }
    device->bus_master_enabled = 0;
    uint32_t range_count = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (range_count >= IOMMU_DOMAIN_MAX_MAPPING_RECORDS)
            kpanic("device DMA revoke batch exceeds mapping-record cap");
        device_dma_unmap_ranges[range_count++] =
            (iommu_unmap_range_t){mapping->iova, mapping->pages};
    }
    if (range_count &&
        iommu_dma_unmap_batch(device->domain, device_dma_unmap_ranges,
                            range_count) != 0) {
        device->faulted = 1;
        device_quiesce_pci(device);
        if (device_disable_domain_and_release_pins(device) != 0)
            device->orphaned_quarantine = 1;
        return;
    }
    device_release_dma_pins(device);
}

void device_cap_revoke(uint8_t type, void *object, uint8_t rights) {
    if (type == OBJ_DEVICE)
        netdev_endpoint_device_revoke_locked(object, rights);
    if (type != OBJ_DEVICE ||
        !(rights & (CAP_WRITE | CAP_DMA)) || !object) return;
    device_t *device = object;
    if (device->hardware_operation_busy || device->i915_guc_ggtt_pte_installed) {
        /* Keep the Device, IOMMU domain, DMA pins, and reservation until the
         * in-flight operation or explicit PTE remove finishes. */
        device->faulted = 1;
        device->bus_master_enabled = 0;
        device->owner_quarantine_done = 1;
        device->orphaned_quarantine = 1;
        return;
    }
    i915_guc_ggtt_drop_reservation(device);
    device->owner_quarantine_done = 1;
    if (!(rights & CAP_WRITE)) {
        device_revoke_dma_authority(device);
        return;
    }
    /* Quarantine a still-owned requester before detaching its translation.
     * A failing PCI command update cannot expose memory: the IOMMU domain is
     * disabled and drained immediately afterward. */
    if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0)
        kprintf("device: failed to clear Bus Master for %02x:%02x.%x; disabling DMA domain\n",
                (uint64_t)device->bus, (uint64_t)device->dev,
                (uint64_t)device->fn);
    else
        device->bus_master_enabled = 0;
    if (pci_disable_function_interrupts(device->bus, device->dev,
                                        device->fn) != 0 ||
        pci_disable_memory_space(device->bus, device->dev, device->fn) != 0 ||
        pci_disable_io_space(device->bus, device->dev, device->fn) != 0)
        kprintf("device: failed to quiesce PCI interrupts/decode for %02x:%02x.%x\n",
                (uint64_t)device->bus, (uint64_t)device->dev,
                (uint64_t)device->fn);
    if (device_disable_domain_and_release_pins(device) != 0) {
        device->orphaned_quarantine = 1;
        device_forget_all_memobj_authorities(device);
    }
}

void device_cap_acquire(uint8_t type, void *object) {
    if (type != OBJ_DEVICE || !object) return;
    device_t *device = object;
    if (device->cap_refs == UINT32_MAX)
        kpanic("device capability reference overflow");
    device->cap_refs++;
}

void device_cap_release(uint8_t type, void *object) {
    if (type != OBJ_DEVICE || !object) return;
    device_t *device = object;
    if (device->cap_refs == 0) kpanic("device capability reference underflow");
    if (--device->cap_refs == 0) {
        if (device->i915_guc_ggtt_pte_installed ||
            device->hardware_operation_busy) {
            device->faulted = 1;
            device->owner_quarantine_done = 1;
            device->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(device);
            kprintf("device: final release deferred at %u:%u.%u; owned GGTT PTEs and DMA backing retained\n",
                    (uint64_t)device->bus, (uint64_t)device->dev,
                    (uint64_t)device->fn);
            return;
        }
        i915_guc_ggtt_drop_reservation(device);
        /* Keep the requester lease until its old IOMMU context and DMA pins
         * are gone. Otherwise another driver can acquire the same BDF while
         * teardown is still detaching the previous domain. */
        if (device_retire_final(device) != 0) {
            device->faulted = 1;
            device->orphaned_quarantine = 1;
            device_forget_all_memobj_authorities(device);
            kprintf("device: final IOMMU retirement failed at %u:%u.%u; tombstone and DMA pins retained\n",
                    (uint64_t)device->bus, (uint64_t)device->dev,
                    (uint64_t)device->fn);
        }
    }
}

int device_cap_transfer_allowed(void *object, uint64_t source_group,
                                uint64_t destination_group) {
    if (!object) return 0;
    const device_t *device = object;
    return device->owner_id == source_group &&
           device->owner_id == destination_group;
}

static uint32_t i915_guc_read_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
           ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static int i915_guc_equal(const uint8_t *left, const uint8_t *right,
                          uint64_t bytes) {
    uint8_t difference = 0U;
    for (uint64_t i = 0; i < bytes; ++i)
        difference |= (uint8_t)(left[i] ^ right[i]);
    return difference == 0U;
}

/* Caller holds sched_lock. Accept only the single full-object read-only DMA
 * lease used by the sealed GuC staging service. The returned address is an
 * IOMMU IOVA and must never be substituted for a GGTT offset. */
static int i915_guc_dma_lease_matches(device_t *device, memobj_t *stage,
                                      uint64_t *iova_out) {
    if (!device || !stage || !iova_out || device->faulted ||
        device->bus_master_enabled || !device->domain ||
        stage->external_pages || !stage->writes_sealed ||
        stage->writable_mappings || stage->dma_mappings != 1U ||
        stage->dma_owner_group_id != device->owner_id || !stage->pages ||
        stage->pages > UINT64_MAX / PAGE_SIZE)
        return 0;

    dma_mapping_t *found = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (mapping->object != stage) continue;
        if (found || mapping->pages != stage->pages ||
            mapping->permissions != DMA_DEVICE_READ || !mapping->iova ||
            (mapping->iova & (PAGE_SIZE - 1U)) ||
            mapping->iova >= (1ULL << 48U) ||
            mapping->pages > ((1ULL << 48U) - mapping->iova) / PAGE_SIZE)
            return 0;
        found = mapping;
    }
    if (!found) return 0;
    *iova_out = found->iova;
    return 1;
}

#define I915_GUC_FW_REQUEST_GT_GEN9 0xA188U
#define I915_GUC_FW_ACK_GT_GEN9     0x130044U
#define I915_GUC_STATUS             0xC000U
#define I915_GUC_WOPCM_SIZE         0xC050U
#define I915_GUC_SHIM_CONTROL2      0xC068U
#define I915_GUC_DMA_CTRL           0xC314U
#define I915_GUC_DMA_WOPCM_OFFSET   0xC340U
#define I915_GUC_TLB_INV_CR         0xCEE8U
#define I915_GUC_TLB_INV_CR_INVALIDATE 1U
#define I915_GUC_GGTT_TOP           0xFEE00000ULL
#define I915_GUC_GGTT_LOW_LIMIT     (2ULL * 1024ULL * 1024ULL)
#define I915_GUC_GGTT_SCAN_WINDOW_PAGES 4096ULL
#define I915_GUC_STAGE_PAGES        84ULL
/* Per-entry write ledger. It is populated before each PTE store so a failed
 * install remains inspectable by a later remove. A set bit is only permission
 * to consider an entry; removal still requires the exact PTE value match. */
#define I915_GUC_PTE_WRITTEN_WORDS  2U
_Static_assert(I915_GUC_STAGE_PAGES <= I915_GUC_PTE_WRITTEN_WORDS * 64U,
               "GGTT PTE write ledger is too small");
#define I915_GUC_FW_KERNEL_BIT      (1U << 0)
#define I915_GUC_FW_FALLBACK_BIT    (1U << 15)
#define I915_GUC_FW_TIMEOUT_PASSES  5000U
#define I915_GUC_FIRMWARE_BYTES     341696ULL
#define I915_GUC_FIRMWARE_PAGES     84ULL

static int i915_guc_pte_write_recorded(const device_t *device, uint64_t page) {
    if (!device || page >= I915_GUC_STAGE_PAGES) return 0;
    return (int)((device->i915_guc_ggtt_pte_written[page / 64U] >>
                  (page % 64U)) & 1U);
}

static void i915_guc_pte_record_write(device_t *device, uint64_t page) {
    if (!device || page >= I915_GUC_STAGE_PAGES) return;
    device->i915_guc_ggtt_pte_written[page / 64U] |=
        UINT64_C(1) << (page % 64U);
}

/* linux-firmware revision 397a1b97, adlp_guc_70.bin. */
static const uint8_t i915_guc_expected_sha256[32] = {
    0x45, 0x1e, 0xe3, 0x9d, 0x1d, 0xcd, 0x0c, 0x81,
    0x69, 0xdf, 0xb6, 0xaf, 0x7b, 0x58, 0x5e, 0x48,
    0x73, 0xe8, 0xbf, 0x5c, 0xa7, 0x2e, 0x76, 0x25,
    0xe4, 0xd7, 0x9b, 0x9c, 0xc6, 0x6c, 0x2f, 0x4c,
};

static int i915_guc_fw_wait(volatile uint32_t *ack, uint32_t mask,
                            uint32_t expected) {
    for (uint32_t pass = 0; pass < I915_GUC_FW_TIMEOUT_PASSES; ++pass) {
        uint32_t value = *ack;
        if (value == UINT32_MAX) return -1;
        if ((value & mask) == expected) return 0;
        if (apic_stall_microseconds(10U) != 0) return -1;
    }
    return -1;
}

/* Read only fixed GuC/WOPCM registers on the exact ADLP profile. The only
 * MMIO write is a temporary kernel GT forcewake request and its release. */
int device_i915_guc_hw_state(
    struct thread *t, int device_handle, int staged_memobj_handle,
    kernel_intel_i915_guc_hw_state_v1_t *state_out) {
    const uint32_t fw_mask = I915_GUC_FW_KERNEL_BIT |
                             I915_GUC_FW_FALLBACK_BIT;
    device_t *device = 0;
    memobj_t *stage = 0;
    uint64_t owner_id = 0;
    uint64_t bar_base = 0, bar_size = 0;
    uint64_t fw_phys = 0, ack_phys = 0, guc_phys = 0;
    uint64_t fw_page = 0, ack_page = 0, guc_page = 0;
    volatile uint32_t *fw_request = 0, *fw_ack = 0, *guc_regs = 0;
    uint32_t pci_command = 0;
    int request_written = 0;
    int quarantine = 0;
    int rc = -1;

    if (!t || !state_out || device_handle < 0 || staged_memobj_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE ||
        (uint32_t)staged_memobj_handle >= CAP_TABLE_SIZE)
        return -1;
    memset(state_out, 0, sizeof(*state_out));
    state_out->size = sizeof(*state_out);
    state_out->version = 1U;
    state_out->status = OS_INTEL_I915_GUC_HW_STATE_STATUS_UNAVAILABLE;
    state_out->blocker_flags =
        OS_INTEL_I915_GUC_HW_BLOCK_GT_OWNERSHIP_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_GGTT_RESERVED_RANGE_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_HARDWARE_WRITER_DISABLED |
        OS_INTEL_I915_GUC_HW_BLOCK_GUC_RESET_PATH_MISSING |
        OS_INTEL_I915_GUC_HW_BLOCK_GUC_INTERRUPT_PATH_MISSING;

    sched_lock();
    cap_t *device_cap = &t->caps[device_handle];
    cap_t *stage_cap = &t->caps[staged_memobj_handle];
    device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                CAP_READ | CAP_DMA);
    stage = cap_resolve_rights(t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    owner_id = t->group_id ? t->group_id : t->id;
    uint64_t ignored_iova = UINT64_MAX;
    if (!device || !stage || device_cap->rights != (CAP_READ | CAP_DMA) ||
        stage_cap->rights != CAP_READ || device->owner_id != owner_id ||
        device->faulted || device->bus_master_enabled ||
        (uint16_t)device->pci_identity != 0x8086U ||
        (uint16_t)(device->pci_identity >> 16U) != 0xA7A8U ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U ||
        device->hardware_operation_busy || !device_identity_matches(device)) {
        sched_unlock();
        return -1;
    }

    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) ||
        (bar0->base & (PAGE_SIZE - 1U)) ||
        bar0->base > UINT64_MAX - bar0->size ||
        ((uint64_t)(I915_GUC_FW_REQUEST_GT_GEN9 & ~(PAGE_SIZE - 1U)) >
             bar0->size ||
         PAGE_SIZE > bar0->size -
             (uint64_t)(I915_GUC_FW_REQUEST_GT_GEN9 & ~(PAGE_SIZE - 1U))) ||
        ((uint64_t)(I915_GUC_FW_ACK_GT_GEN9 & ~(PAGE_SIZE - 1U)) >
             bar0->size ||
         PAGE_SIZE > bar0->size -
             (uint64_t)(I915_GUC_FW_ACK_GT_GEN9 & ~(PAGE_SIZE - 1U))) ||
        ((uint64_t)(I915_GUC_STATUS & ~(PAGE_SIZE - 1U)) > bar0->size ||
         PAGE_SIZE > bar0->size -
             (uint64_t)(I915_GUC_STATUS & ~(PAGE_SIZE - 1U))) ||
        pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &pci_command) != 0 ||
        !device_identity_matches(device)) {
        sched_unlock();
        return -1;
    }
    state_out->valid_fields = OS_INTEL_I915_GUC_HW_VALID_DEVICE |
                              OS_INTEL_I915_GUC_HW_VALID_PCI_COMMAND;
    state_out->pci_command = pci_command & 0xFFFFU;
    if (!(pci_command & (1U << 1)))
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_PCI_MSE_DISABLED;
    if ((pci_command & (1U << 2)) || device->bus_master_enabled)
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_PCI_BME_ENABLED;
    if (!(pci_command & (1U << 1)) || (pci_command & (1U << 2))) {
        sched_unlock();
        return 0;
    }
    /* The fixed register mappings are full pages. MSI-X table pages are
     * kernel-owned writable MMIO, so reject any page alias before mapping
     * these windows. IRQ-driven table updates may continue on other pages;
     * user processes have no raw mapping authority to the table itself. */
    if (device->msix_table_entries) {
        const uint64_t fixed_page_offsets[] = {
            I915_GUC_FW_REQUEST_GT_GEN9 & ~(PAGE_SIZE - 1U),
            I915_GUC_FW_ACK_GT_GEN9 & ~(PAGE_SIZE - 1U),
            I915_GUC_STATUS & ~(PAGE_SIZE - 1U),
        };
        uint64_t table_bytes =
            (uint64_t)device->msix_table_entries * 16U;
        uint64_t table_end_raw = 0U;
        /* The PCI parser bounds MSI-X tables to 2048 entries; the explicit
         * widening above makes this multiplication safe in uint64_t. */
        int table_geometry_valid =
            device->msix_table_phys <= UINT64_MAX - table_bytes;
        if (table_geometry_valid) {
            table_end_raw = device->msix_table_phys + table_bytes;
            table_geometry_valid = table_end_raw <=
                UINT64_MAX - (PAGE_SIZE - 1U);
        }
        if (!table_geometry_valid) {
            state_out->blocker_flags |=
                OS_INTEL_I915_GUC_HW_BLOCK_MSIX_TABLE_UNAVAILABLE;
            sched_unlock();
            return 0;
        }
        uint64_t table_start = device->msix_table_phys &
                               ~(PAGE_SIZE - 1U);
        uint64_t table_end = (table_end_raw + PAGE_SIZE - 1U) &
                             ~(PAGE_SIZE - 1U);
        int overlap = 0;
        for (uint32_t index = 0U;
             index < sizeof(fixed_page_offsets) /
                         sizeof(fixed_page_offsets[0]); ++index) {
            uint64_t page_start = bar0->base + fixed_page_offsets[index];
            uint64_t page_end = page_start + PAGE_SIZE;
            if (page_start < table_end && table_start < page_end)
                overlap = 1;
        }
        if (overlap) {
            state_out->blocker_flags |=
                OS_INTEL_I915_GUC_HW_BLOCK_MSIX_TABLE_OVERLAP;
            sched_unlock();
            return 0;
        }
    }
    if (device->bus_master_enabled ||
        !i915_guc_dma_lease_matches(device, stage, &ignored_iova)) {
        sched_unlock();
        return -1;
    }
    if (mmio_device_has_writable_mappings(device)) {
        state_out->blocker_flags |=
            OS_INTEL_I915_GUC_HW_BLOCK_WRITABLE_MMIO_MAPPED;
        sched_unlock();
        return 0;
    }

    device->hardware_operation_busy = 1U;
    device_cap_acquire(OBJ_DEVICE, device);
    memobj_retain(stage);
    bar_base = bar0->base;
    bar_size = bar0->size;
    sched_unlock();

    const uint64_t fw_offset =
        I915_GUC_FW_REQUEST_GT_GEN9 & ~(PAGE_SIZE - 1U);
    const uint64_t ack_offset = I915_GUC_FW_ACK_GT_GEN9 & ~(PAGE_SIZE - 1U);
    const uint64_t guc_offset = I915_GUC_STATUS & ~(PAGE_SIZE - 1U);
    if (bar_base > UINT64_MAX - bar_size || fw_offset > bar_size ||
        PAGE_SIZE > bar_size - fw_offset || ack_offset > bar_size ||
        PAGE_SIZE > bar_size - ack_offset || guc_offset > bar_size ||
        PAGE_SIZE > bar_size - guc_offset ||
        bar_base > UINT64_MAX - fw_offset ||
        bar_base + fw_offset > UINT64_MAX - PAGE_SIZE ||
        bar_base > UINT64_MAX - ack_offset ||
        bar_base + ack_offset > UINT64_MAX - PAGE_SIZE ||
        bar_base > UINT64_MAX - guc_offset ||
        bar_base + guc_offset > UINT64_MAX - PAGE_SIZE) {
        state_out->blocker_flags |=
            OS_INTEL_I915_GUC_HW_BLOCK_GUC_MMIO_UNAVAILABLE;
        rc = 0;
        goto release_state;
    }
    fw_phys = bar_base + fw_offset;
    ack_phys = bar_base + ack_offset;
    guc_phys = bar_base + guc_offset;
    fw_page = vmm_map_mmio_try(fw_phys, PAGE_SIZE);
    ack_page = vmm_map_mmio_try(ack_phys, PAGE_SIZE);
    guc_page = vmm_map_mmio_try(guc_phys, PAGE_SIZE);
    if (!fw_page || !ack_page || !guc_page) {
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_GUC_MMIO_UNAVAILABLE;
        rc = 0;
        goto release_state;
    }
    fw_request = (volatile uint32_t *)(uintptr_t)(fw_page +
        (I915_GUC_FW_REQUEST_GT_GEN9 & (PAGE_SIZE - 1U)));
    fw_ack = (volatile uint32_t *)(uintptr_t)(ack_page +
        (I915_GUC_FW_ACK_GT_GEN9 & (PAGE_SIZE - 1U)));
    guc_regs = (volatile uint32_t *)(uintptr_t)guc_page;

    if (*fw_ack == UINT32_MAX) {
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_GUC_MMIO_UNAVAILABLE;
        rc = 0;
        goto release_state;
    }
    if (*fw_ack & fw_mask) {
        state_out->blocker_flags |=
            OS_INTEL_I915_GUC_HW_BLOCK_FORCEWAKE_ALREADY_ACTIVE;
        rc = 0;
        goto release_state;
    }

    sched_lock();
    int identity_ok = !device->faulted && device_identity_matches(device);
    if (identity_ok) {
        *fw_request = (1U << 16) | I915_GUC_FW_KERNEL_BIT;
        __asm__ volatile ("" ::: "memory");
        request_written = 1;
    }
    sched_unlock();
    if (!identity_ok) {
        quarantine = 1;
        goto cleanup_forcewake;
    }
    if (i915_guc_fw_wait(fw_ack, fw_mask,
                         I915_GUC_FW_KERNEL_BIT) != 0) {
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_FORCEWAKE_ACK_TIMEOUT;
        goto cleanup_forcewake;
    }
    state_out->forcewake_flags |= OS_INTEL_I915_GUC_HW_FORCEWAKE_ACQUIRED;

    sched_lock();
    identity_ok = !device->faulted && device_identity_matches(device);
    if (!identity_ok) {
        sched_unlock();
        quarantine = 1;
        goto cleanup_forcewake;
    }
    uint32_t status = guc_regs[(I915_GUC_STATUS - 0xC000U) / 4U];
    uint32_t wopcm_size = guc_regs[(I915_GUC_WOPCM_SIZE - 0xC000U) / 4U];
    uint32_t shim = guc_regs[(I915_GUC_SHIM_CONTROL2 - 0xC000U) / 4U];
    uint32_t dma = guc_regs[(I915_GUC_DMA_CTRL - 0xC000U) / 4U];
    uint32_t offset = guc_regs[(I915_GUC_DMA_WOPCM_OFFSET - 0xC000U) / 4U];
    sched_unlock();
    if (status != UINT32_MAX) {
        state_out->valid_fields |= OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS;
        state_out->guc_mia_reset = status & 1U;
        state_out->guc_bootrom_status = (status >> 1U) & 0x7FU;
        state_out->guc_ukernel_status = (status >> 8U) & 0xFFU;
        state_out->guc_mia_status = (status >> 16U) & 0x7U;
        state_out->guc_auth_status = (status >> 30U) & 0x3U;
    }
    if (dma != UINT32_MAX) {
        state_out->valid_fields |= OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL;
        state_out->dma_active = dma & 1U;
    }
    if (wopcm_size != UINT32_MAX) {
        state_out->valid_fields |= OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE;
        state_out->wopcm_size_bytes = wopcm_size & 0xFFFFF000U;
        state_out->wopcm_size_locked = wopcm_size & 1U;
    }
    if (offset != UINT32_MAX) {
        state_out->valid_fields |= OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET;
        state_out->guc_wopcm_base_bytes = offset & 0x0FFFC000U;
        state_out->guc_wopcm_offset_valid = offset & 1U;
        state_out->huc_loading_agent = (offset >> 1U) & 1U;
    }
    if (shim != UINT32_MAX) {
        state_out->valid_fields |= OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2;
        state_out->guc_is_privileged = (shim >> 29U) & 1U;
    }
    if ((state_out->valid_fields & (OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS |
          OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL |
          OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE |
          OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET |
          OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2)) !=
        (OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS |
         OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL |
         OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE |
         OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET |
         OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2))
        state_out->blocker_flags |= OS_INTEL_I915_GUC_HW_BLOCK_GUC_MMIO_UNAVAILABLE;

cleanup_forcewake:
    if (request_written) {
        sched_lock();
        identity_ok = !device->faulted && device_identity_matches(device);
        if (identity_ok) {
            *fw_request = (1U << 16);
            __asm__ volatile ("" ::: "memory");
        }
        sched_unlock();
        if (!identity_ok || i915_guc_fw_wait(fw_ack, fw_mask, 0U) != 0) {
            quarantine = 1;
            state_out->blocker_flags |=
                OS_INTEL_I915_GUC_HW_BLOCK_FORCEWAKE_ACK_TIMEOUT;
        } else {
            state_out->forcewake_flags |= OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASED |
                OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASE_VERIFIED;
        }
    }
    if (quarantine) {
        /* A stuck/unknown forcewake request makes further MMIO unsafe. The
         * requester has BME disabled; quarantine it and keep this result
         * unavailable rather than claiming the state snapshot was clean. */
        device_quarantine_owner(owner_id);
    } else if (state_out->forcewake_flags &
               OS_INTEL_I915_GUC_HW_FORCEWAKE_RELEASE_VERIFIED) {
        uint32_t required = OS_INTEL_I915_GUC_HW_VALID_DEVICE |
            OS_INTEL_I915_GUC_HW_VALID_PCI_COMMAND |
            OS_INTEL_I915_GUC_HW_VALID_GUC_STATUS |
            OS_INTEL_I915_GUC_HW_VALID_DMA_CTRL |
            OS_INTEL_I915_GUC_HW_VALID_WOPCM_SIZE |
            OS_INTEL_I915_GUC_HW_VALID_GUC_WOPCM_OFFSET |
            OS_INTEL_I915_GUC_HW_VALID_SHIM_CONTROL2;
        if ((state_out->valid_fields & required) == required)
            state_out->status =
                OS_INTEL_I915_GUC_HW_STATE_STATUS_OBSERVED_BLOCKED;
    }
    rc = 0;

release_state:
    sched_lock();
    if (device) {
        device->hardware_operation_busy = 0U;
        memobj_release(stage);
        device_cap_release(OBJ_DEVICE, device);
    }
    sched_unlock();
    return rc;
}

static int i915_guc_ggtt_msix_overlap(const device_t *device,
                                     uint64_t range_start,
                                     uint64_t range_bytes) {
    if (!device || !range_bytes || range_start > UINT64_MAX - range_bytes)
        return -1;
    if (!device->msix_table_entries) return 0;
    if (device->msix_table_entries > 2048U) return -1;
    const uint64_t table_bytes =
        (uint64_t)device->msix_table_entries * 16U;
    if (device->msix_table_phys > UINT64_MAX - table_bytes)
        return -1;
    const uint64_t table_end_raw = device->msix_table_phys + table_bytes;
    if (table_end_raw > UINT64_MAX - (PAGE_SIZE - 1U)) return -1;
    const uint64_t table_start = device->msix_table_phys &
                                 ~(PAGE_SIZE - 1U);
    const uint64_t table_end = (table_end_raw + PAGE_SIZE - 1U) &
                               ~(PAGE_SIZE - 1U);
    const uint64_t range_end = range_start + range_bytes;
    return range_start < table_end && table_start < range_end ? 1 : 0;
}

static int i915_guc_mmio_page_phys(const device_t *device, uint32_t offset,
                                   uint64_t *phys_out) {
    if (!device || !phys_out || (offset & (PAGE_SIZE - 1U))) return -1;
    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) || (bar0->base & (PAGE_SIZE - 1U)) ||
        !bar0->size || bar0->base > UINT64_MAX - bar0->size ||
        offset > bar0->size || PAGE_SIZE > bar0->size - offset ||
        bar0->base > UINT64_MAX - offset ||
        bar0->base + offset > UINT64_MAX - PAGE_SIZE)
        return -1;
    *phys_out = bar0->base + offset;
    return 0;
}

static int i915_guc_ggtt_range_zero(
    const volatile uint64_t *pte_table, uint64_t pte_count,
    uint64_t start_page, uint64_t page_count) {
    if (!pte_table || !page_count || start_page > pte_count ||
        page_count > pte_count - start_page)
        return -1;
    for (uint64_t page = 0U; page < page_count; ++page) {
        const uint64_t value = pte_table[start_page + page];
        if (value == UINT64_MAX) return -1;
        if (value != 0U) return 0;
    }
    return 1;
}

/* The scan and PTE update must use the identical bounded GGTT window. */
static int i915_guc_ggtt_scan_window(
    const intel_i915_ggtt_geometry_t *geometry,
    uint64_t *first_page_out, uint64_t *pte_count_out) {
    if (!geometry || !first_page_out || !pte_count_out ||
        !geometry->aperture_pages)
        return -1;
    uint64_t first = I915_GUC_GGTT_LOW_LIMIT >>
                     INTEL_I915_GGTT_PAGE_SHIFT;
    uint64_t end = geometry->aperture_pages - 1U;
    const uint64_t guc_top =
        I915_GUC_GGTT_TOP >> INTEL_I915_GGTT_PAGE_SHIFT;
    if (end > guc_top) end = guc_top;
    if (first <= UINT64_MAX - I915_GUC_GGTT_SCAN_WINDOW_PAGES &&
        end > first + I915_GUC_GGTT_SCAN_WINDOW_PAGES)
        end = first + I915_GUC_GGTT_SCAN_WINDOW_PAGES;
    if (end <= first || end - first < I915_GUC_STAGE_PAGES)
        return -1;
    *first_page_out = first;
    *pte_count_out = end - first;
    return 0;
}

/* This query observes Gen12 PTEs only through a supervisor read-only GSM
 * mapping. It reserves a run in the kernel's per-device ledger, tied to the
 * exact sealed 84-page DMA stage. No PTE, GGTT invalidation, PCI command, or
 * GuC register is written. The returned offset is not a GT execution lease. */
int device_i915_guc_ggtt_scan_reserve(
    struct thread *t, int device_handle, int staged_memobj_handle,
    kernel_intel_i915_guc_ggtt_scan_v1_t *scan_out) {
    device_t *device = 0;
    memobj_t *stage = 0;
    uint64_t owner_id = 0U;
    uint64_t iova = UINT64_MAX;
    uint64_t map_phys = 0U;
    uint64_t map_bytes = 0U;
    uint64_t scan_first_page = 0U;
    uint64_t scan_end_page = 0U;
    uint64_t scan_pte_count = 0U;
    uint64_t start_page = 0U;
    uint64_t reserved_page = 0U;
    uint32_t gmch_control = 0U;
    uint32_t command = 0U;
    int existing = 0;
    int locked_operation = 0;
    int rc = -1;

    if (!t || !scan_out || device_handle < 0 || staged_memobj_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE ||
        (uint32_t)staged_memobj_handle >= CAP_TABLE_SIZE)
        return -1;
    memset(scan_out, 0, sizeof(*scan_out));
    scan_out->size = sizeof(*scan_out);
    scan_out->version = 1U;
    scan_out->status = OS_INTEL_I915_GUC_GGTT_SCAN_STATUS_BLOCKED;
    scan_out->ggtt_offset_bytes = UINT64_MAX;
    scan_out->dma_iova = UINT64_MAX;
    scan_out->page_count = I915_GUC_STAGE_PAGES;

    sched_lock();
    cap_t *device_cap = &t->caps[device_handle];
    cap_t *stage_cap = &t->caps[staged_memobj_handle];
    device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                CAP_READ | CAP_DMA);
    stage = cap_resolve_rights(t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    owner_id = t->group_id ? t->group_id : t->id;
    if (!device || !stage || device_cap->rights != (CAP_READ | CAP_DMA) ||
        stage_cap->rights != CAP_READ || device->owner_id != owner_id ||
        device->faulted || device->hardware_operation_busy ||
        (uint16_t)device->pci_identity != 0x8086U ||
        (uint16_t)(device->pci_identity >> 16U) != 0xA7A8U ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    scan_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DEVICE;
    if (device->i915_guc_ggtt_quarantined) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CHANGED;
        sched_unlock();
        return 0;
    }
    if (stage->external_pages || !stage->writes_sealed ||
        stage->writable_mappings || stage->pages != I915_GUC_STAGE_PAGES ||
        !i915_guc_dma_lease_matches(device, stage, &iova)) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_DMA_LEASE_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    scan_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_SCAN_VALID_DMA_LEASE;
    scan_out->dma_iova = iova;

    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) || !bar0->size ||
        (bar0->base & (PAGE_SIZE - 1U)) ||
        bar0->base > UINT64_MAX - bar0->size ||
        pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    scan_out->valid_fields |=
        OS_INTEL_I915_GUC_GGTT_SCAN_VALID_PCI_COMMAND;
    if (!(command & (1U << 1U)))
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_MSE_DISABLED;
    if ((command & (1U << 2U)) || device->bus_master_enabled)
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_BME_ENABLED;
    if (scan_out->blocker_flags &
        (OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_MSE_DISABLED |
         OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_PCI_BME_ENABLED)) {
        sched_unlock();
        return 0;
    }
    if (mmio_device_has_writable_mappings(device)) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_WRITABLE_MMIO_MAPPED;
        sched_unlock();
        return 0;
    }
    if (pci_config_read(device->bus, device->dev, device->fn, 0x50U, 16U,
                        &gmch_control) != 0) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    intel_i915_ggtt_geometry_t geometry = {0};
    if (intel_i915_adlp_ggtt_geometry(
            0x8086U, 0xA7A8U, 0x030000U, bar0->base, bar0->size,
            (uint16_t)gmch_control, &geometry) != 0 ||
        geometry.gsm_phys < bar0->base + bar0->size / 2U ||
        geometry.pte_table_bytes > bar0->size / 2U ||
        geometry.gsm_phys > UINT64_MAX - geometry.pte_table_bytes) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    scan_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_SCAN_VALID_GEOMETRY;
    scan_out->ggtt_gsm_phys = geometry.gsm_phys;
    scan_out->ggtt_pte_table_bytes = geometry.pte_table_bytes;
    scan_out->ggtt_aperture_bytes = geometry.aperture_bytes;
    if (i915_guc_ggtt_scan_window(&geometry, &scan_first_page,
                                  &scan_pte_count) != 0) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_NO_ZERO_RANGE;
        sched_unlock();
        return 0;
    }
    scan_end_page = scan_first_page + scan_pte_count;
    if (scan_first_page >
            (UINT64_MAX - geometry.gsm_phys) / INTEL_I915_GGTT_PTE_BYTES ||
        scan_pte_count > UINT64_MAX / INTEL_I915_GGTT_PTE_BYTES) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    map_phys = geometry.gsm_phys +
               scan_first_page * INTEL_I915_GGTT_PTE_BYTES;
    map_bytes = scan_pte_count * INTEL_I915_GGTT_PTE_BYTES;
    if (map_phys < geometry.gsm_phys ||
        map_phys > geometry.gsm_phys + geometry.pte_table_bytes ||
        map_bytes > geometry.gsm_phys + geometry.pte_table_bytes - map_phys) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    const int scan_msix_overlap = i915_guc_ggtt_msix_overlap(
        device, map_phys, map_bytes);
    if (scan_msix_overlap < 0) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    if (scan_msix_overlap) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MSIX_TABLE_OVERLAP;
        sched_unlock();
        return 0;
    }

    existing = device->i915_guc_ggtt_stage != 0;
    /* While this kernel owns the reserved PTEs, a scan would see a non-zero
     * range and could otherwise quarantine/clear the only record remove needs.
     * Refuse the scan and keep ownership for an explicit retryable remove. */
    if (device->i915_guc_ggtt_pte_installed) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CONFLICT;
        sched_unlock();
        return 0;
    }
    if (existing) {
        if (device->i915_guc_ggtt_stage != stage ||
            device->i915_guc_ggtt_iova != iova ||
            device->i915_guc_ggtt_page_count != I915_GUC_STAGE_PAGES ||
            device->i915_guc_ggtt_gsm_phys != geometry.gsm_phys ||
            device->i915_guc_ggtt_table_bytes != geometry.pte_table_bytes ||
            device->i915_guc_ggtt_aperture_bytes != geometry.aperture_bytes ||
            device->i915_guc_ggtt_start_page < scan_first_page ||
            device->i915_guc_ggtt_start_page > scan_end_page ||
            I915_GUC_STAGE_PAGES >
                scan_end_page - device->i915_guc_ggtt_start_page ||
            !device->i915_guc_ggtt_cookie) {
            scan_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CONFLICT;
            sched_unlock();
            return 0;
        }
        reserved_page = device->i915_guc_ggtt_start_page;
    }

    /* Serialize user MMIO/DMA/PCI changes but do not hold the global scheduler
     * lock across a bounded scan of 4096 PTEs (16 MiB of GGTT aperture). */
    device->hardware_operation_busy = 1U;
    device_cap_acquire(OBJ_DEVICE, device);
    memobj_retain(stage);
    locked_operation = 1;
    sched_unlock();

/* Map the exact bounded PTE window once, supervisor-only. The scan below
     * only reads it; the separate PTE-update syscall is the sole writer and is
     * restricted to the reserved 84 entries. A read-only alias cannot later be
     * upgraded because x86_64 MMIO mappings are permanent and type-stable. */
    const uint64_t gsm = vmm_map_mmio_try(map_phys, map_bytes);
    if (!gsm) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MMIO_UNAVAILABLE;
        rc = 0;
        goto ggtt_scan_cleanup;
    }
    volatile uint64_t *pte_table = (volatile uint64_t *)(uintptr_t)gsm;
    __asm__ volatile ("" ::: "memory");

    int range_state = 0;
    if (existing) {
        range_state = i915_guc_ggtt_range_zero(
            pte_table, scan_pte_count,
            reserved_page - scan_first_page,
            I915_GUC_STAGE_PAGES);
        if (range_state == 1) {
            start_page = reserved_page;
        } else if (range_state == 0) {
            scan_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CHANGED;
        } else {
            scan_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MMIO_UNAVAILABLE;
        }
    } else {
        uint64_t zero_run = 0U;
        if (scan_pte_count >= I915_GUC_STAGE_PAGES) {
            for (uint64_t index = 0U; index < scan_pte_count; ++index) {
                const uint64_t value = pte_table[index];
                if (value == UINT64_MAX) {
                    range_state = -1;
                    scan_out->blocker_flags |=
                        OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MMIO_UNAVAILABLE;
                    zero_run = 0U;
                    break;
                }
                if (value == 0U) {
                    if (++zero_run == I915_GUC_STAGE_PAGES) {
                        start_page = scan_first_page + index + 1U -
                                     I915_GUC_STAGE_PAGES;
                        range_state = 1;
                        break;
                    }
                } else {
                    zero_run = 0U;
                }
            }
        }
        if (range_state == 0)
            scan_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_NO_ZERO_RANGE;
    }
    if (range_state == 1) {
        const int recheck = i915_guc_ggtt_range_zero(
            pte_table, scan_pte_count,
            start_page - scan_first_page, I915_GUC_STAGE_PAGES);
        if (recheck != 1) {
            range_state = recheck;
            scan_out->blocker_flags |= recheck < 0
                ? OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_MMIO_UNAVAILABLE
                : OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_RESERVATION_CHANGED;
        }
    }
    __asm__ volatile ("" ::: "memory");

    sched_lock();
    device_t *current_device = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_READ | CAP_DMA);
    memobj_t *current_stage = cap_resolve_rights(
        t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    uint64_t current_iova = UINT64_MAX;
    uint32_t command_after = 0U;
    const int identity_ok = current_device == device &&
        !device->faulted && device_identity_matches(device);
    if (current_device == device && !device->faulted && !identity_ok)
        device_quarantine_identity_mismatch(device);
    int valid = current_device == device && current_stage == stage &&
        !device->faulted && device->hardware_operation_busy &&
        i915_guc_dma_lease_matches(device, stage, &current_iova) &&
        current_iova == iova && identity_ok &&
        pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command_after) == 0 &&
        (command_after & ((1U << 1U) | (1U << 2U))) == (1U << 1U) &&
        !device->bus_master_enabled;
    if (!valid) {
        scan_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_SCAN_BLOCK_DEVICE_UNAVAILABLE;
        rc = 0;
    } else if (range_state == 1) {
        scan_out->valid_fields |=
            OS_INTEL_I915_GUC_GGTT_SCAN_VALID_LIVE_ZERO_RANGE;
        if (!existing) {
            uint64_t cookie = device->i915_guc_ggtt_next_cookie++;
            if (!cookie) cookie = device->i915_guc_ggtt_next_cookie++;
            if (!device->i915_guc_ggtt_next_cookie)
                device->i915_guc_ggtt_next_cookie = 1U;
            device->i915_guc_ggtt_stage = stage;
            device->i915_guc_ggtt_start_page = start_page;
            device->i915_guc_ggtt_page_count = I915_GUC_STAGE_PAGES;
            device->i915_guc_ggtt_iova = iova;
            device->i915_guc_ggtt_gsm_phys = geometry.gsm_phys;
            device->i915_guc_ggtt_table_bytes = geometry.pte_table_bytes;
            device->i915_guc_ggtt_aperture_bytes = geometry.aperture_bytes;
            device->i915_guc_ggtt_cookie = cookie;
            device->i915_guc_ggtt_pte_written[0] = 0U;
            device->i915_guc_ggtt_pte_written[1] = 0U;
        }
        scan_out->valid_fields |=
            OS_INTEL_I915_GUC_GGTT_SCAN_VALID_RESERVATION;
        scan_out->status = OS_INTEL_I915_GUC_GGTT_SCAN_STATUS_RESERVED;
        scan_out->ggtt_offset_bytes =
            start_page << INTEL_I915_GGTT_PAGE_SHIFT;
        scan_out->reservation_cookie = device->i915_guc_ggtt_cookie;
        rc = 0;
    } else {
        if (range_state != 1 && existing) {
            device->i915_guc_ggtt_quarantined = 1U;
            i915_guc_ggtt_clear_reservation(device);
        }
        rc = 0;
    }
    sched_unlock();

ggtt_scan_cleanup:
    if (locked_operation) {
        sched_lock();
        device->hardware_operation_busy = 0U;
        memobj_release(stage);
        device_cap_release(OBJ_DEVICE, device);
        sched_unlock();
    }
    return rc;
}

/* A sealed 84-page object is not enough by itself: the PTE install may only
 * target the exact pinned ADLP GuC 70.44.1 CSS+uKernel image and its zero
 * padding. The object is sealed and the caller holds a read-only pin, so this
 * bounded read cannot race a writer. */
static int i915_guc_stage_exact_for_pte(const memobj_t *stage) {
    const uint64_t mapped_bytes = I915_GUC_FIRMWARE_PAGES * PAGE_SIZE;
    if (!stage || stage->external_pages ||
        stage->pages != I915_GUC_FIRMWARE_PAGES ||
        (stage->phys & (PAGE_SIZE - 1U)) ||
        stage->phys > UINT64_MAX - mapped_bytes)
        return 0;
    const uint8_t *firmware = (const uint8_t *)(uintptr_t)
                              pmm_phys_to_virt(stage->phys);
    if (!firmware) return 0;
    uint8_t digest[32] = {0};
    if (kernel_sha256_digest(firmware, (size_t)I915_GUC_FIRMWARE_BYTES,
                             digest) != 0 ||
        !i915_guc_equal(digest, i915_guc_expected_sha256, sizeof(digest)))
        return 0;
    for (uint64_t i = I915_GUC_FIRMWARE_BYTES; i < mapped_bytes; ++i)
        if (firmware[i] != 0U) return 0;

    uint32_t header_dwords = i915_guc_read_le32(firmware + 4U);
    uint32_t image_dwords = i915_guc_read_le32(firmware + 24U);
    uint32_t key_dwords = i915_guc_read_le32(firmware + 28U);
    uint32_t modulus_dwords = i915_guc_read_le32(firmware + 32U);
    uint32_t exponent_dwords = i915_guc_read_le32(firmware + 36U);
    uint64_t rsa_header_dwords = (uint64_t)key_dwords + modulus_dwords +
                                 exponent_dwords;
    if (rsa_header_dwords > header_dwords ||
        header_dwords - rsa_header_dwords != 32U ||
        image_dwords < header_dwords || key_dwords != 64U ||
        i915_guc_read_le32(firmware + 64U) != 0x00462C01U ||
        i915_guc_read_le32(firmware + 68U) != 0x00011401U)
        return 0;
    uint64_t upload_bytes = 128U +
        ((uint64_t)image_dwords - header_dwords) * 4U;
    uint64_t rsa_bytes = (uint64_t)key_dwords * 4U;
    return upload_bytes <= I915_GUC_FIRMWARE_BYTES &&
        rsa_bytes == 256U &&
        rsa_bytes <= I915_GUC_FIRMWARE_BYTES - upload_bytes &&
        upload_bytes + rsa_bytes == I915_GUC_FIRMWARE_BYTES;
}

/* Reversibly install or zero the exact 84 PTEs in the per-device reservation.
 *
 * Upstream gen8_ggtt_insert_page() writes a 64-bit PTE with writeq() and then
 * runs the GGTT invalidate callback. For ADLP with GuC submission that callback
 * writes GEN12_GUC_TLB_INV_CR (0xCEE8, bit 0) under GT forcewake. This path uses
 * that register form, not a GuC H2G command, because GuC is not loaded. PTE and
 * invalidate writes are CPU MMIO; upstream does not require Bus Master for
 * them, and this OS keeps Bus Master off.
 *
 * The exact PTE range is mapped supervisor-only and is never exposed to Ring 3.
 * Only the reserved qwords are written. Install records a per-entry write
 * ledger before each store, so remove can safely roll back a partial install:
 * it zeroes only entries whose ledger bit is set and whose live value still
 * equals the PTE plan for the same sealed DMA lease and reservation cookie.
 * Untracked or replaced entries are never overwritten. TLB invalidation and a
 * full 84-entry zero readback must both succeed before ownership, the
 * reservation, and the DMA pin are released; otherwise they are retained for a
 * retryable remove or quarantine. */
int device_i915_guc_ggtt_pte_update(
    struct thread *t, int device_handle, int staged_memobj_handle,
    uint64_t reservation_cookie, uint32_t action,
    kernel_intel_i915_guc_ggtt_pte_v1_t *pte_out) {
    const uint32_t fw_mask = I915_GUC_FW_KERNEL_BIT |
                             I915_GUC_FW_FALLBACK_BIT;
    const uint64_t stage_pages = I915_GUC_STAGE_PAGES;
    device_t *device = 0;
    memobj_t *stage = 0;
    uint64_t owner_id = 0U;
    uint64_t iova = UINT64_MAX;
    uint32_t gmch_control = 0U;
    uint64_t map_phys = 0U;
    uint64_t map_bytes = 0U;
    uint64_t scan_first_page = 0U;
    uint64_t scan_pte_count = 0U;
    uint64_t scan_end_page = 0U;
    uint64_t pte_window = 0U;
    uint64_t fw_page = 0U;
    uint64_t ack_page = 0U;
    uint64_t inv_page = 0U;
    uint64_t request_phys = 0U;
    uint64_t ack_phys = 0U;
    uint64_t inv_phys = 0U;
    uint64_t bar_base = 0U;
    uint64_t bar_size = 0U;
    uint32_t command = 0U;
    int install = action == OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL;
    int busy_set = 0;
    int request_written = 0;
    int quarantine = 0;
    int action_completed = 0;
    int installed_now = 0;
    int pte_foreign_entry = 0;
    int pte_zeroed_any = 0;
    int rc = -1;
    intel_i915_ggtt_geometry_t geometry = {0};
    intel_i915_ggtt_pte_plan_entry_t entries[I915_GUC_STAGE_PAGES];
    volatile uint64_t *pte_window_regs = 0;
    volatile uint32_t *fw_request = 0;
    volatile uint32_t *fw_ack = 0;
    volatile uint32_t *inv_reg = 0;

    if (!t || !pte_out || device_handle < 0 || staged_memobj_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE ||
        (uint32_t)staged_memobj_handle >= CAP_TABLE_SIZE ||
        !reservation_cookie ||
        (action != OS_INTEL_I915_GUC_GGTT_PTE_ACTION_INSTALL &&
         action != OS_INTEL_I915_GUC_GGTT_PTE_ACTION_REMOVE))
        return -1;
    memset(pte_out, 0, sizeof(*pte_out));
    pte_out->size = sizeof(*pte_out);
    pte_out->version = 1U;
    pte_out->status = OS_INTEL_I915_GUC_GGTT_PTE_STATUS_BLOCKED;
    pte_out->ggtt_offset_bytes = UINT64_MAX;
    pte_out->dma_iova = UINT64_MAX;
    pte_out->page_count = stage_pages;

    sched_lock();
    cap_t *device_cap = &t->caps[device_handle];
    cap_t *stage_cap = &t->caps[staged_memobj_handle];
    device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                CAP_READ | CAP_DMA);
    stage = cap_resolve_rights(t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    owner_id = t->group_id ? t->group_id : t->id;
    if (!device || !stage || device_cap->rights != (CAP_READ | CAP_DMA) ||
        stage_cap->rights != CAP_READ || device->owner_id != owner_id ||
        device->faulted || device->hardware_operation_busy ||
        (uint16_t)device->pci_identity != 0x8086U ||
        (uint16_t)(device->pci_identity >> 16U) != 0xA7A8U ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U) {
        sched_unlock();
        return -1;
    }
    if (!device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_DEVICE;
    if (device->i915_guc_ggtt_quarantined) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED;
        sched_unlock();
        return 0;
    }
    if (stage->external_pages || !stage->writes_sealed ||
        stage->writable_mappings || stage->executable_mappings ||
        stage->pages != stage_pages ||
        !i915_guc_dma_lease_matches(device, stage, &iova)) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_DMA_LEASE_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_DMA_LEASE;
    pte_out->dma_iova = iova;

    if (!device->i915_guc_ggtt_stage || device->i915_guc_ggtt_stage != stage ||
        device->i915_guc_ggtt_cookie != reservation_cookie ||
        device->i915_guc_ggtt_page_count != stage_pages ||
        device->i915_guc_ggtt_iova != iova ||
        !device->i915_guc_ggtt_start_page ||
        !device->i915_guc_ggtt_gsm_phys ||
        !device->i915_guc_ggtt_table_bytes ||
        !device->i915_guc_ggtt_aperture_bytes) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_MISSING;
        sched_unlock();
        return 0;
    }
    if (install && device->i915_guc_ggtt_pte_installed) {
        pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_INSTALLED;
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_ALREADY_INSTALLED;
        sched_unlock();
        return 0;
    }
    if (!install && !device->i915_guc_ggtt_pte_installed) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_NOT_INSTALLED;
        sched_unlock();
        return 0;
    }

    const kernel_device_bar_info_t *bar0 = &device->bars[0];
    if (!(bar0->flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0->flags & KERNEL_DEVICE_BAR_IO) || !bar0->size ||
        (bar0->base & (PAGE_SIZE - 1U)) ||
        bar0->base > UINT64_MAX - bar0->size ||
        pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_PCI_COMMAND;
    if (!(command & (1U << 1U)))
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_MSE_DISABLED;
    if ((command & (1U << 2U)) || device->bus_master_enabled)
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_BME_ENABLED;
    if (pte_out->blocker_flags &
        (OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_MSE_DISABLED |
         OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_BME_ENABLED)) {
        sched_unlock();
        return 0;
    }
    if (mmio_device_has_writable_mappings(device)) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_WRITABLE_MMIO_MAPPED;
        sched_unlock();
        return 0;
    }
    if (pci_config_read(device->bus, device->dev, device->fn, 0x50U, 16U,
                        &gmch_control) != 0 ||
        intel_i915_adlp_ggtt_geometry(
            0x8086U, 0xA7A8U, 0x030000U, bar0->base, bar0->size,
            (uint16_t)gmch_control, &geometry) != 0 ||
        geometry.gsm_phys < bar0->base + bar0->size / 2U ||
        geometry.pte_table_bytes > bar0->size / 2U ||
        geometry.gsm_phys > UINT64_MAX - geometry.pte_table_bytes) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_GEOMETRY;
    pte_out->ggtt_gsm_phys = geometry.gsm_phys;
    pte_out->ggtt_pte_table_bytes = geometry.pte_table_bytes;
    pte_out->ggtt_aperture_bytes = geometry.aperture_bytes;
    if (geometry.gsm_phys != device->i915_guc_ggtt_gsm_phys ||
        geometry.pte_table_bytes != device->i915_guc_ggtt_table_bytes ||
        geometry.aperture_bytes != device->i915_guc_ggtt_aperture_bytes) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED;
        sched_unlock();
        return 0;
    }
    if (i915_guc_ggtt_scan_window(&geometry, &scan_first_page,
                                  &scan_pte_count) != 0) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    scan_end_page = scan_first_page + scan_pte_count;
    if (device->i915_guc_ggtt_start_page < scan_first_page ||
        device->i915_guc_ggtt_start_page > scan_end_page ||
        stage_pages > scan_end_page - device->i915_guc_ggtt_start_page) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED;
        sched_unlock();
        return 0;
    }
    if (scan_first_page >
            (UINT64_MAX - geometry.gsm_phys) / INTEL_I915_GGTT_PTE_BYTES ||
        scan_pte_count > UINT64_MAX / INTEL_I915_GGTT_PTE_BYTES) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
        sched_unlock();
        return 0;
    }
    map_phys = geometry.gsm_phys +
               scan_first_page * INTEL_I915_GGTT_PTE_BYTES;
    map_bytes = scan_pte_count * INTEL_I915_GGTT_PTE_BYTES;
    if (map_phys < geometry.gsm_phys ||
        map_phys > geometry.gsm_phys + geometry.pte_table_bytes ||
        map_bytes > geometry.gsm_phys + geometry.pte_table_bytes - map_phys ||
        i915_guc_ggtt_msix_overlap(device, map_phys, map_bytes) != 0 ||
        i915_guc_mmio_page_phys(device,
            I915_GUC_FW_REQUEST_GT_GEN9 & ~(PAGE_SIZE - 1U),
            &request_phys) != 0 ||
        i915_guc_mmio_page_phys(device,
            I915_GUC_FW_ACK_GT_GEN9 & ~(PAGE_SIZE - 1U),
            &ack_phys) != 0 ||
        i915_guc_mmio_page_phys(device,
            I915_GUC_TLB_INV_CR & ~(PAGE_SIZE - 1U),
            &inv_phys) != 0 ||
        i915_guc_ggtt_msix_overlap(device, request_phys, PAGE_SIZE) != 0 ||
        i915_guc_ggtt_msix_overlap(device, ack_phys, PAGE_SIZE) != 0 ||
        i915_guc_ggtt_msix_overlap(device, inv_phys, PAGE_SIZE) != 0) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MSIX_TABLE_OVERLAP;
        sched_unlock();
        return 0;
    }
    pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_RESERVATION;
    pte_out->ggtt_offset_bytes =
        device->i915_guc_ggtt_start_page << INTEL_I915_GGTT_PAGE_SHIFT;
    pte_out->reservation_cookie = reservation_cookie;

    device->hardware_operation_busy = 1U;
    device_cap_acquire(OBJ_DEVICE, device);
    memobj_retain(stage);
    busy_set = 1;
    bar_base = bar0->base;
    bar_size = bar0->size;
    sched_unlock();

    if (install && !i915_guc_stage_exact_for_pte(stage)) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_STAGE_CONTENT_MISMATCH;
        goto pte_release;
    }
    if (bar_base > UINT64_MAX - bar_size ||
        request_phys < bar_base ||
        request_phys > bar_base + bar_size ||
        PAGE_SIZE > bar_base + bar_size - request_phys ||
        ack_phys < bar_base || ack_phys > bar_base + bar_size ||
        PAGE_SIZE > bar_base + bar_size - ack_phys ||
        inv_phys < bar_base || inv_phys > bar_base + bar_size ||
        PAGE_SIZE > bar_base + bar_size - inv_phys) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MMIO_UNAVAILABLE;
        goto pte_release;
    }
    pte_window = vmm_map_mmio_try(map_phys, map_bytes);
    fw_page = vmm_map_mmio_try(request_phys, PAGE_SIZE);
    ack_page = vmm_map_mmio_try(ack_phys, PAGE_SIZE);
    inv_page = vmm_map_mmio_try(inv_phys, PAGE_SIZE);
    if (!pte_window || !fw_page || !ack_page || !inv_page) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MMIO_UNAVAILABLE;
        goto pte_release;
    }
    pte_window_regs = (volatile uint64_t *)(uintptr_t)pte_window;
    fw_request = (volatile uint32_t *)(uintptr_t)
        (fw_page + (I915_GUC_FW_REQUEST_GT_GEN9 & (PAGE_SIZE - 1U)));
    fw_ack = (volatile uint32_t *)(uintptr_t)
        (ack_page + (I915_GUC_FW_ACK_GT_GEN9 & (PAGE_SIZE - 1U)));
    inv_reg = (volatile uint32_t *)(uintptr_t)
        (inv_page + (I915_GUC_TLB_INV_CR & (PAGE_SIZE - 1U)));

    if (intel_i915_ggtt_build_pte_plan_exact(
            &geometry, device->i915_guc_ggtt_start_page, stage_pages,
            device->i915_guc_ggtt_start_page, stage_pages,
            iova, stage_pages, entries, stage_pages) != 0) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
        goto pte_release;
    }
    for (uint64_t page = 0U; page < stage_pages; ++page) {
        if (entries[page].pte_mmio_phys < map_phys ||
            entries[page].pte_mmio_phys - map_phys >
                map_bytes - INTEL_I915_GGTT_PTE_BYTES) {
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_GEOMETRY_UNAVAILABLE;
            goto pte_release;
        }
    }
    if (pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command) != 0 ||
        (command & ((1U << 1U) | (1U << 2U))) != (1U << 1U)) {
        pte_out->blocker_flags |=
            (command & (1U << 2U))
                ? OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_BME_ENABLED
                : OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PCI_MSE_DISABLED;
        goto pte_release;
    }
    if (*fw_ack == UINT32_MAX) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_MMIO_UNAVAILABLE;
        goto pte_release;
    }
    if (*fw_ack & fw_mask) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_FORCEWAKE_ALREADY_ACTIVE;
        goto pte_release;
    }

    sched_lock();
    int identity_ok = !device->faulted && device_identity_matches(device);
    if (identity_ok) {
        *fw_request = (1U << 16) | I915_GUC_FW_KERNEL_BIT;
        __asm__ volatile ("" ::: "memory");
        request_written = 1;
    }
    sched_unlock();
    if (!identity_ok) {
        quarantine = 1;
        goto pte_release;
    }
    if (i915_guc_fw_wait(fw_ack, fw_mask,
                         I915_GUC_FW_KERNEL_BIT) != 0) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_FORCEWAKE_ACK_TIMEOUT;
        goto pte_release;
    }
    pte_out->action_flags |=
        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_ACQUIRED;

    if (install) {
        for (uint64_t page = 0U; page < stage_pages; ++page) {
            uint64_t offset = entries[page].pte_mmio_phys - map_phys;
            if (pte_window_regs[offset / sizeof(uint64_t)] != 0U) {
                pte_out->blocker_flags |=
                    OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RANGE_NOT_ZERO;
                goto pte_release;
            }
        }
    } else {
        /* A failed install may leave a mix of installed and still-zero
         * entries. Zero only entries this reservation recorded writing and
         * whose live value still equals the exact PTE plan for the same
         * sealed DMA lease and cookie. An untracked or replaced qword is
         * foreign: report it and never overwrite it. */
        for (uint64_t page = 0U; page < stage_pages; ++page) {
            uint64_t offset = entries[page].pte_mmio_phys - map_phys;
            uint64_t value = pte_window_regs[offset / sizeof(uint64_t)];
            if (value == 0U) continue;
            if (!i915_guc_pte_write_recorded(device, page) ||
                value != entries[page].pte_value) {
                pte_foreign_entry = 1;
                continue;
            }
            pte_window_regs[offset / sizeof(uint64_t)] = 0U;
            pte_zeroed_any = 1;
        }
        __asm__ volatile ("" ::: "memory");
        if (pte_foreign_entry) {
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_OWNED_VALUE_MISMATCH;
        }
        if (!pte_foreign_entry || pte_zeroed_any) {
            /* The range was zeroed as far as this reservation can prove. */
            pte_out->action_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_ZEROED;
        }
    }

    if (install) {
        /* Publish ownership before the first write. If a later step fails,
         * remove can still inspect and clear only the expected values. */
        sched_lock();
        if (device->i915_guc_ggtt_pte_installed || device->faulted) {
            sched_unlock();
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED;
            goto pte_release;
        }
        device->i915_guc_ggtt_pte_installed = 1U;
        sched_unlock();
        for (uint64_t page = 0U; page < stage_pages; ++page) {
            uint64_t offset = entries[page].pte_mmio_phys - map_phys;
            i915_guc_pte_record_write(device, page);
            __asm__ volatile ("" ::: "memory");
            pte_window_regs[offset / sizeof(uint64_t)] =
                entries[page].pte_value;
        }
        pte_out->action_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_WRITTEN;
    }
    __asm__ volatile ("" ::: "memory");
    *inv_reg = I915_GUC_TLB_INV_CR_INVALIDATE;
    __asm__ volatile ("" ::: "memory");
    pte_out->action_flags |=
        OS_INTEL_I915_GUC_GGTT_PTE_ACTION_TLB_INVALIDATED;

    int verified = 1;
    for (uint64_t page = 0U; page < stage_pages; ++page) {
        uint64_t offset = entries[page].pte_mmio_phys - map_phys;
        uint64_t expected = install ? entries[page].pte_value : 0U;
        if (pte_window_regs[offset / sizeof(uint64_t)] != expected) {
            verified = 0;
            break;
        }
    }
    if (!verified || (!install && pte_foreign_entry)) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_CLEANUP_INCOMPLETE;
        if (!install) {
            /* Ownership, the reservation, and the DMA pin stay live so the
             * same remove can be retried after the foreign condition clears. */
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_PARTIAL_ROLLBACK_PENDING;
            if (pte_zeroed_any || pte_foreign_entry)
                pte_out->action_flags |=
                    OS_INTEL_I915_GUC_GGTT_PTE_ACTION_PTE_PARTIAL_ROLLBACK;
        }
        goto pte_release;
    }

    sched_lock();
    device_t *current_device = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_READ | CAP_DMA);
    memobj_t *current_stage = cap_resolve_rights(
        t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    uint64_t current_iova = UINT64_MAX;
    uint32_t command_after = 0U;
    uint32_t gmch_after = 0U;
    const int still_owned = current_device == device &&
        current_stage == stage && !device->faulted &&
        device->i915_guc_ggtt_stage == stage &&
        device->i915_guc_ggtt_cookie == reservation_cookie &&
        device->i915_guc_ggtt_start_page ==
            (pte_out->ggtt_offset_bytes >> INTEL_I915_GGTT_PAGE_SHIFT) &&
        device->i915_guc_ggtt_page_count == stage_pages &&
        device->i915_guc_ggtt_gsm_phys == geometry.gsm_phys &&
        device->i915_guc_ggtt_table_bytes == geometry.pte_table_bytes &&
        device->i915_guc_ggtt_aperture_bytes == geometry.aperture_bytes &&
        i915_guc_dma_lease_matches(device, stage, &current_iova) &&
        current_iova == iova && device_identity_matches(device) &&
        pci_config_read(device->bus, device->dev, device->fn, 0x04U, 16U,
                        &command_after) == 0 &&
        pci_config_read(device->bus, device->dev, device->fn, 0x50U, 16U,
                        &gmch_after) == 0 &&
        (uint16_t)gmch_after == (uint16_t)gmch_control &&
        (command_after & ((1U << 1U) | (1U << 2U))) == (1U << 1U) &&
        !device->bus_master_enabled;
    if (!still_owned) {
        pte_out->blocker_flags |=
            OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_RESERVATION_CHANGED;
        sched_unlock();
        goto pte_release;
    }
    if (install) {
        pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_INSTALLED;
        pte_out->status = OS_INTEL_I915_GUC_GGTT_PTE_STATUS_INSTALLED;
    } else {
        device->i915_guc_ggtt_pte_installed = 0U;
        i915_guc_ggtt_clear_reservation(device);
        pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_REMOVED;
        pte_out->status = OS_INTEL_I915_GUC_GGTT_PTE_STATUS_REMOVED;
    }
    action_completed = 1;
    sched_unlock();

pte_release:
    if (request_written) {
        sched_lock();
        int identity_ok = !device->faulted && device_identity_matches(device);
        if (identity_ok) {
            *fw_request = (1U << 16);
            __asm__ volatile ("" ::: "memory");
        }
        sched_unlock();
        if (!identity_ok || i915_guc_fw_wait(fw_ack, fw_mask, 0U) != 0) {
            quarantine = 1;
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_FORCEWAKE_ACK_TIMEOUT;
        } else {
            pte_out->action_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_ACTION_FORCEWAKE_RELEASED;
        }
    }
    if (quarantine) {
        sched_lock();
        device->faulted = 1;
        device->owner_quarantine_done = 1;
        device->orphaned_quarantine = 1;
        sched_unlock();
    }
    if (busy_set) {
        sched_lock();
        installed_now = device->i915_guc_ggtt_pte_installed;
        device->hardware_operation_busy = 0U;
        memobj_release(stage);
        device_cap_release(OBJ_DEVICE, device);
        sched_unlock();
    }
    if (quarantine) device_quarantine_owner(owner_id);
    if (quarantine || !action_completed) {
        if (quarantine)
            pte_out->blocker_flags |=
                OS_INTEL_I915_GUC_GGTT_PTE_BLOCK_CLEANUP_INCOMPLETE;
        pte_out->status = OS_INTEL_I915_GUC_GGTT_PTE_STATUS_BLOCKED;
    }
    if (installed_now)
        pte_out->valid_fields |= OS_INTEL_I915_GUC_GGTT_PTE_VALID_INSTALLED;
    rc = 0;
    return rc;
}

/* Read-only ADLP GuC profile and GGTT-geometry plan. It may verify an already
 * installed, sealed, device-read-only IOMMU lease, but never creates one. It
 * stops before allocating a GGTT lease or touching GPU MMIO. The profile is
 * linux-firmware revision
 * 397a1b97, adlp_guc_70.bin; CSS span fields mirror upstream i915's
 * __check_ccs_header()/intel_guc_fw.c sequence. */
int device_i915_guc_plan(struct thread *t, int device_handle,
                         int staged_memobj_handle,
                         kernel_intel_i915_guc_plan_t *plan) {
    const uint64_t firmware_bytes = I915_GUC_FIRMWARE_BYTES;
    const uint64_t firmware_pages = I915_GUC_FIRMWARE_PAGES;
    const uint64_t mapped_bytes = firmware_pages * PAGE_SIZE;
    uint64_t physical = 0;
    uint64_t pages = 0;
    uint64_t dma_iova = UINT64_MAX;
    uint32_t gmch_control = 0;
    kernel_device_bar_info_t bar0 = {0};
    memobj_t *stage = 0;
    int snapshot_held = 0;
    int stage_retained = 0;
    int dma_lease_valid = 0;
    device_t *device = 0;

    if (!t || !plan || device_handle < 0 || staged_memobj_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE ||
        (uint32_t)staged_memobj_handle >= CAP_TABLE_SIZE)
        return -1;

    memset(plan, 0, sizeof(*plan));
    plan->size = sizeof(*plan);
    plan->version = 1U;
    plan->ggtt_offset_bytes = UINT64_MAX;
    plan->dma_iova = UINT64_MAX;

    sched_lock();
    device = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_READ);
    stage = cap_resolve_rights(
        t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    cap_t *stage_cap = &t->caps[staged_memobj_handle];
    if (!device || !stage || (stage_cap->rights & CAP_WRITE) ||
        device->owner_id != owner_id || device->faulted ||
        device->bus_master_enabled ||
        (uint16_t)device->pci_identity != 0x8086U ||
        (uint16_t)(device->pci_identity >> 16U) != 0xA7A8U ||
        ((device->pci_class >> 8U) & 0xFFFFFFU) != 0x030000U ||
        !device_identity_matches(device)) {
        sched_unlock();
        return -1;
    }

    bar0 = device->bars[0];
    if (!(bar0.flags & KERNEL_DEVICE_BAR_PRESENT) ||
        (bar0.flags & KERNEL_DEVICE_BAR_IO) || !bar0.size ||
        pci_config_read(device->bus, device->dev, device->fn, 0x50U,
                        16U, &gmch_control) != 0 ||
        !device_identity_matches(device)) {
        sched_unlock();
        return -1;
    }

    if (stage->external_pages || stage->pages != firmware_pages ||
        stage->phys & (PAGE_SIZE - 1U) || stage->phys > UINT64_MAX - mapped_bytes ||
        stage->writable_mappings || stage->firmware_metadata_valid) {
        sched_unlock();
        return -1;
    }
    if (stage->dma_mappings == 0U) {
        if (memobj_readonly_snapshot_acquire(stage) != 0) {
            sched_unlock();
            return -1;
        }
        snapshot_held = 1;
    } else {
        uint64_t granted_iova = UINT64_MAX;
        if (!cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                CAP_READ | CAP_DMA) ||
            !i915_guc_dma_lease_matches(device, stage, &granted_iova)) {
            sched_unlock();
            return -1;
        }
        memobj_retain(stage);
        stage_retained = 1;
        dma_lease_valid = 1;
        dma_iova = granted_iova;
    }
    physical = stage->phys;
    pages = stage->pages;
    sched_unlock();

    const uint8_t *firmware = (const uint8_t *)(uintptr_t)
                              pmm_phys_to_virt(physical);
    uint8_t digest[32] = {0};
    if (!firmware || pages != firmware_pages ||
        kernel_sha256_digest(firmware, (size_t)firmware_bytes, digest) != 0 ||
        !i915_guc_equal(digest, i915_guc_expected_sha256, sizeof(digest)))
        goto invalid_stage;

    for (uint64_t i = firmware_bytes; i < mapped_bytes; ++i)
        if (firmware[i] != 0U) goto invalid_stage;

    uint32_t header_dwords = i915_guc_read_le32(firmware + 4U);
    uint32_t image_dwords = i915_guc_read_le32(firmware + 24U);
    uint32_t key_dwords = i915_guc_read_le32(firmware + 28U);
    uint32_t modulus_dwords = i915_guc_read_le32(firmware + 32U);
    uint32_t exponent_dwords = i915_guc_read_le32(firmware + 36U);
    uint64_t rsa_header_dwords = (uint64_t)key_dwords + modulus_dwords +
                                 exponent_dwords;
    if (rsa_header_dwords > header_dwords ||
        header_dwords - rsa_header_dwords != 32U || image_dwords < header_dwords ||
        key_dwords != 64U ||
        i915_guc_read_le32(firmware + 64U) != 0x00462C01U ||
        i915_guc_read_le32(firmware + 68U) != 0x00011401U)
        goto invalid_stage;

    uint64_t upload_bytes = 128U +
        ((uint64_t)image_dwords - header_dwords) * 4U;
    uint64_t rsa_bytes = (uint64_t)key_dwords * 4U;
    if (upload_bytes > firmware_bytes || rsa_bytes > firmware_bytes - upload_bytes ||
        upload_bytes + rsa_bytes != firmware_bytes || rsa_bytes != 256U)
        goto invalid_stage;

    /* ADLP, no HuC profile: upstream gen11+ WOPCM partition constants. */
    const uint64_t wopcm_total = 2ULL * 1024ULL * 1024ULL;
    const uint64_t context_reserved = 36ULL * 1024ULL;
    const uint64_t huc_reserved = 16ULL * 1024ULL;
    const uint64_t guc_reserved = 16ULL * 1024ULL;
    const uint64_t guc_stack_reserved = 8ULL * 1024ULL;
    const uint64_t wopcm_base = huc_reserved;
    const uint64_t usable_total = wopcm_total - context_reserved;
    const uint64_t wopcm_size = usable_total - wopcm_base;
    if (upload_bytes + guc_reserved + guc_stack_reserved > wopcm_size)
        goto invalid_stage;

    intel_i915_ggtt_geometry_t geometry = {0};
    if (intel_i915_adlp_ggtt_geometry(
            0x8086U, 0xA7A8U, 0x030000U, bar0.base, bar0.size,
            (uint16_t)gmch_control, &geometry) != 0)
        goto invalid_stage;

    /* Hashing runs without sched_lock. Recheck that the DMA lease is still
     * live before publishing its IOVA in this advisory plan. */
    if (dma_lease_valid) {
        sched_lock();
        device_t *current_device = cap_resolve_rights(
            t, device_handle, OBJ_DEVICE, CAP_READ | CAP_DMA);
        memobj_t *current_stage = cap_resolve_rights(
            t, staged_memobj_handle, OBJ_MEMOBJ, CAP_READ);
        uint64_t current_iova = UINT64_MAX;
        int still_live = current_device == device && current_stage == stage &&
            i915_guc_dma_lease_matches(current_device, current_stage,
                                       &current_iova) &&
            current_iova == dma_iova;
        if (current_device && !current_device->faulted &&
            !device_identity_matches(current_device)) {
            device_quarantine_identity_mismatch(current_device);
            if (stage_retained) {
                memobj_release(stage);
                stage_retained = 0;
            }
            device_unlock_and_handoff_dead(t);
            memset(plan, 0, sizeof(*plan));
            return -1;
        }
        sched_unlock();
        if (!still_live) goto invalid_stage;
    }

    plan->flags = OS_INTEL_I915_GUC_PLAN_DEVICE_EXACT |
                  OS_INTEL_I915_GUC_PLAN_FIRMWARE_HASH_VALID |
                  OS_INTEL_I915_GUC_PLAN_CSS_VALID |
                  OS_INTEL_I915_GUC_PLAN_WOPCM_VALID |
                  OS_INTEL_I915_GUC_PLAN_GGTT_GEOMETRY_VALID;
    if (dma_lease_valid)
        plan->flags |= OS_INTEL_I915_GUC_PLAN_DMA_LEASE_VALID;
    plan->status = OS_INTEL_I915_GUC_PLAN_STATUS_VALIDATED_BLOCKED;
    plan->blocker_flags = OS_INTEL_I915_GUC_BLOCK_GT_OWNERSHIP_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GGTT_RESERVED_RANGE_MISSING |
        OS_INTEL_I915_GUC_BLOCK_HARDWARE_WRITER_DISABLED |
        OS_INTEL_I915_GUC_BLOCK_WOPCM_HARDWARE_STATE_UNKNOWN |
        OS_INTEL_I915_GUC_BLOCK_GUC_RESET_PATH_MISSING |
        OS_INTEL_I915_GUC_BLOCK_GUC_INTERRUPT_PATH_MISSING;
    if (!dma_lease_valid)
        plan->blocker_flags |= OS_INTEL_I915_GUC_BLOCK_IOMMU_DMA_IOVA_MISSING;
    plan->hardware_action_flags = 0U;
    plan->firmware_size_bytes = firmware_bytes;
    plan->css_ucode_dma_bytes = upload_bytes;
    plan->rsa_offset_bytes = upload_bytes;
    plan->rsa_bytes = rsa_bytes;
    plan->wopcm_base_bytes = wopcm_base;
    plan->wopcm_size_bytes = wopcm_size;
    plan->ggtt_gsm_phys = geometry.gsm_phys;
    plan->ggtt_pte_table_bytes = geometry.pte_table_bytes;
    plan->ggtt_aperture_bytes = geometry.aperture_bytes;
    plan->dma_iova = dma_lease_valid ? dma_iova : UINT64_MAX;
    if (snapshot_held) memobj_readonly_snapshot_release(stage);
    if (stage_retained) memobj_release(stage);
    return 0;

invalid_stage:
    if (snapshot_held) memobj_readonly_snapshot_release(stage);
    if (stage_retained) memobj_release(stage);
    memset(plan, 0, sizeof(*plan));
    return -1;
}

int device_install_platform_cap(struct thread *t, uint64_t phys,
                                uint64_t pages, uint32_t irq_line,
                                uint8_t rights) {
    (void)t; (void)phys; (void)pages; (void)irq_line; (void)rights;
    return -1;
}

#else

#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../arch/aarch64/pci.h"
#include "../iommu/smmuv3.h"
#include "../string.h"

#define PLATFORM_DEVICE_SIGNATURE 0x504C4154U
#define AARCH64_PCI_DEVICE_SIGNATURE 0x41363450U

_Static_assert(AARCH64_PCI_BAR_PRESENT == KERNEL_DEVICE_BAR_PRESENT &&
               AARCH64_PCI_BAR_IO == KERNEL_DEVICE_BAR_IO &&
               AARCH64_PCI_BAR_PREFETCHABLE ==
                   KERNEL_DEVICE_BAR_PREFETCHABLE &&
               AARCH64_PCI_BAR_64BIT == KERNEL_DEVICE_BAR_64BIT,
               "AArch64 PCI BAR and user ABI flags diverged");

/* Exact same CAP_INPUT source restriction as the x86-64 path: EHCI USB HID
 * controllers and the VirtIO-input relative mouse only. */
static int aarch64_pci_allows_input_source(uint32_t identity,
                                           uint32_t class_register) {
    uint32_t class_code = (class_register >> 8U) & 0xFFFFFFU;
    return class_code == 0x0C0320U ||
           ((uint16_t)identity == 0x1AF4U &&
            (uint16_t)(identity >> 16) == 0x1052U &&
            class_code == 0x090200U);
}

typedef struct aarch64_pci_device {
    /* Device capability lifetime helpers inspect this tag before dispatching
     * acquire/release/transfer operations; keep it at offset zero. */
    uint32_t signature;
    smmuv3_dma_domain_t *domain;
    struct aarch64_dma_mapping *dma_mappings;
    uint32_t cap_refs;
    uint64_t owner_id;
    uint32_t pci_identity;
    uint32_t pci_class;
    uint16_t pci_subsystem_vendor;
    uint16_t pci_subsystem_device;
    uint32_t stream_id;
    uint32_t irq_line;
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;
    uint8_t faulted;
    uint8_t bus_master_enabled;
    uint8_t domain_attached;
    kernel_device_bar_info_t bars[6];
    struct aarch64_pci_device *next;
} aarch64_pci_device_t;

_Static_assert(__builtin_offsetof(aarch64_pci_device_t, signature) == 0U,
               "Device capability signature must be the first field");

typedef struct aarch64_dma_mapping {
    memobj_t *object;
    struct cap *memobj_authority;
    uint64_t iova;
    uint64_t object_offset_pages;
    uint64_t pages;
    uint8_t permissions;
    struct aarch64_dma_mapping *next;
} aarch64_dma_mapping_t;

static spinlock_t aarch64_pci_lease_lock = SPINLOCK_INIT;
static aarch64_pci_device_t *aarch64_pci_devices;

static int aarch64_dma_mapping_retain(memobj_t *object,
                                      uint64_t owner_group_id,
                                      uint8_t permissions, int split) {
    return memobj_dma_mapping_acquire(
        object, owner_group_id,
        (permissions & DMA_DEVICE_WRITE) != 0, split,
        (permissions & DMA_DEVICE_SHARED) != 0);
}

static void aarch64_dma_mapping_release(memobj_t *object,
                                        uint8_t permissions) {
    memobj_dma_mapping_release(
        object, (permissions & DMA_DEVICE_WRITE) != 0,
        (permissions & DMA_DEVICE_SHARED) != 0);
}

static int aarch64_dma_cache_sync_mapping(
    const aarch64_dma_mapping_t *mapping, uint64_t page_offset,
    uint64_t pages, int before_device) {
    if (!mapping || !mapping->object || !pages ||
        page_offset > mapping->pages ||
        pages > mapping->pages - page_offset ||
        mapping->object_offset_pages > mapping->object->pages ||
        page_offset > mapping->object->pages -
                          mapping->object_offset_pages ||
        pages > mapping->object->pages -
                    mapping->object_offset_pages - page_offset)
        return -1;
    uint64_t object_page = mapping->object_offset_pages + page_offset;
    if (object_page > UINT64_MAX / PAGE_SIZE) return -1;
    uint64_t byte_offset = object_page * PAGE_SIZE;
    if (mapping->object->phys > UINT64_MAX - byte_offset) return -1;
    return vmm_dma_cache_sync(
        mapping->object->phys + byte_offset, pages,
        (mapping->permissions & DMA_DEVICE_WRITE) != 0, before_device);
}

static int aarch64_pci_release_dma_pins(aarch64_pci_device_t *device) {
    for (aarch64_dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (aarch64_dma_cache_sync_mapping(
                mapping, 0U, mapping->pages, 0) != 0)
            return -1;
    }
    aarch64_dma_mapping_t *mapping = device->dma_mappings;
    device->dma_mappings = 0;
    while (mapping) {
        aarch64_dma_mapping_t *next = mapping->next;
        aarch64_dma_mapping_release(mapping->object, mapping->permissions);
        kfree(mapping);
        mapping = next;
    }
    return 0;
}

/* Domain disable waits for STE/VMID invalidations before any backing pin is
 * released. A destroy failure may leak the detached tables, but the requester
 * remains quarantined and those tables no longer reference the buffers. */
static int aarch64_pci_detach_dma_domain(aarch64_pci_device_t *device,
                                         int release_pins) {
    if (!device) return -1;
    if (!device->domain) {
        if (release_pins && aarch64_pci_release_dma_pins(device) != 0)
            return -1;
        return 0;
    }
    if (smmuv3_dma_domain_disable(device->domain) != 0) return -1;
    device->domain_attached = 0U;
    if (release_pins && aarch64_pci_release_dma_pins(device) != 0)
        return -1;
    if (smmuv3_dma_domain_destroy(device->domain) != 0) return 1;
    device->domain = 0;
    device->stream_id = 0U;
    return 0;
}

static int aarch64_pci_lease_acquire(aarch64_pci_device_t *device) {
    uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
    for (aarch64_pci_device_t *active = aarch64_pci_devices; active;
         active = active->next) {
        if (active->bus == device->bus && active->dev == device->dev &&
            (active->fn == device->fn ||
             active->owner_id != device->owner_id)) {
            spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
            return -1;
        }
    }
    device->next = aarch64_pci_devices;
    aarch64_pci_devices = device;
    spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
    return 0;
}

static void aarch64_pci_lease_release(aarch64_pci_device_t *device) {
    uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
    aarch64_pci_device_t **link = &aarch64_pci_devices;
    while (*link && *link != device) link = &(*link)->next;
    if (*link != device) kpanic("AArch64 PCI Device lease missing");
    *link = device->next;
    device->next = 0;
    spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
}

static int aarch64_pci_identity_matches(const aarch64_pci_device_t *device) {
    uint32_t identity, class_register, subsystem;
    uint8_t header;
    if (!device || device->signature != AARCH64_PCI_DEVICE_SIGNATURE ||
        pci_aarch64_function_info(device->bus, device->dev, device->fn,
                                  &identity, &class_register, &header) != 0 ||
        identity != device->pci_identity ||
        class_register != device->pci_class || header != 0U ||
        pci_segment_config_read(0, device->bus, device->dev, device->fn,
                                0x2CU, 32U, &subsystem) != 0 ||
        (uint16_t)subsystem != device->pci_subsystem_vendor ||
        (uint16_t)(subsystem >> 16) != device->pci_subsystem_device)
        return 0;
    for (uint8_t bar = 0; bar < 6U; ++bar) {
        const kernel_device_bar_info_t *expected = &device->bars[bar];
        if (!pci_aarch64_bar_assignment_matches(
                device->bus, device->dev, device->fn, bar, identity,
                expected->base, expected->flags)) return 0;
    }
    return 1;
}

static aarch64_pci_device_t *aarch64_pci_for_owned(
    struct thread *t, int handle, uint8_t rights) {
    aarch64_pci_device_t *device = cap_resolve_rights(
        t, handle, OBJ_DEVICE, rights);
    uint64_t owner = t && t->group_id ? t->group_id : (t ? t->id : 0);
    return device && device->signature == AARCH64_PCI_DEVICE_SIGNATURE &&
                   owner && device->owner_id == owner
               ? device : 0;
}

static aarch64_pci_device_t *aarch64_pci_for_manager(
    struct thread *t, int handle) {
    return aarch64_pci_for_owned(t, handle,
                                 CAP_READ | CAP_WRITE | CAP_GRANT);
}

static void aarch64_pci_quarantine(aarch64_pci_device_t *device) {
    if (!device || device->signature != AARCH64_PCI_DEVICE_SIGNATURE) return;
    uint8_t bus, dev, fn;
    uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
    device->faulted = 1U;
    bus = device->bus;
    dev = device->dev;
    fn = device->fn;
    spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
    int requester_quiesced =
        pci_aarch64_quiesce_requester(bus, dev, fn) == 0;
    if (requester_quiesced)
        device->bus_master_enabled = 0U;
    else
        kprintf("aarch64 pci: failed to quiesce quarantined %u:%u.%u\n",
                bus, dev, fn);
    int dma_cleanup =
        aarch64_pci_detach_dma_domain(device, requester_quiesced);
    if (dma_cleanup < 0)
        kprintf("aarch64 pci: DMA domain/pins retained for quarantined %u:%u.%u\n",
                bus, dev, fn);
    else if (dma_cleanup > 0)
        kprintf("aarch64 pci: detached DMA tables retained for quarantined %u:%u.%u\n",
                bus, dev, fn);
    if (!requester_quiesced)
        kprintf("aarch64 pci: DMA backing pins retained for quarantined %u:%u.%u\n",
                bus, dev, fn);
}

/* Caller holds the scheduler and capability-table locks. Remove only mappings
 * whose authority is being revoked; release each backing pin after SMMUv3 has
 * completed the corresponding invalidation. On any failure the caller must
 * quarantine the full requester and retain every remaining pin. */
static int aarch64_pci_unmap_dma_authority(
    aarch64_pci_device_t *device, struct cap *authority,
    uint8_t revoked_permissions) {
    aarch64_dma_mapping_t **link = &device->dma_mappings;
    while (*link) {
        aarch64_dma_mapping_t *mapping = *link;
        if ((authority && mapping->memobj_authority != authority) ||
            (revoked_permissions &&
             !(mapping->permissions & revoked_permissions))) {
            link = &mapping->next;
            continue;
        }
        if (smmuv3_dma_domain_unmap(device->domain, mapping->iova,
                                    (uint32_t)mapping->pages) != 0)
            return -1;
        if (aarch64_dma_cache_sync_mapping(
                mapping, 0U, mapping->pages, 0) != 0)
            return -1;
        *link = mapping->next;
        aarch64_dma_mapping_release(mapping->object, mapping->permissions);
        kfree(mapping);
    }
    return 0;
}

static void aarch64_pci_revoke_dma_authority(
    aarch64_pci_device_t *device) {
    if (!device || device->faulted) return;
    if (pci_aarch64_disable_bus_master(
            device->bus, device->dev, device->fn, device->pci_identity,
            device->pci_class) != 0) {
        aarch64_pci_quarantine(device);
        return;
    }
    device->bus_master_enabled = 0U;
    if (!device->domain || !device->dma_mappings) return;
    if (aarch64_pci_unmap_dma_authority(device, 0, 0U) != 0)
        aarch64_pci_quarantine(device);
}

static void aarch64_pci_quarantine_owner_group(
    aarch64_pci_device_t *device) {
    if (!device) return;
    uint64_t owner_id = device->owner_id;
    aarch64_pci_quarantine(device);
    if (owner_id) (void)sched_kill_user_group_locked(owner_id);
}

static void aarch64_device_unlock_and_handoff_dead(struct thread *caller) {
    int handoff = caller && caller == sched_current() &&
                  caller->state == THREAD_DEAD;
    sched_unlock();
    if (handoff) sched_tick();
}

typedef struct platform_device {
    uint32_t signature;
    uint32_t cap_refs;
    uint64_t owner_id;
    uint64_t phys;
    uint64_t pages;
    uint32_t irq_line;
    struct platform_device *next;
} platform_device_t;

static spinlock_t platform_device_lease_lock = SPINLOCK_INIT;
static platform_device_t *platform_devices;

static int platform_device_lease_acquire(platform_device_t *device) {
    uint64_t flags = spin_lock_irqsave(&platform_device_lease_lock);
    uint64_t end = device->phys + device->pages * PAGE_SIZE;
    for (platform_device_t *active = platform_devices; active;
         active = active->next) {
        uint64_t active_end = active->phys + active->pages * PAGE_SIZE;
        if (active->owner_id != device->owner_id &&
            device->phys < active_end && active->phys < end) {
            spin_unlock_irqrestore(&platform_device_lease_lock, flags);
            return -1;
        }
    }
    device->next = platform_devices;
    platform_devices = device;
    spin_unlock_irqrestore(&platform_device_lease_lock, flags);
    return 0;
}

static void platform_device_lease_release(platform_device_t *device) {
    uint64_t flags = spin_lock_irqsave(&platform_device_lease_lock);
    platform_device_t **link = &platform_devices;
    while (*link && *link != device) link = &(*link)->next;
    if (*link != device) kpanic("platform Device lease missing on release");
    *link = device->next;
    device->next = 0;
    spin_unlock_irqrestore(&platform_device_lease_lock, flags);
}

static platform_device_t *platform_device_for_manager(
    struct thread *t, int device_handle) {
    platform_device_t *device = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_READ | CAP_WRITE | CAP_GRANT);
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    return device && device->signature == PLATFORM_DEVICE_SIGNATURE &&
                   group_id && device->owner_id == group_id
               ? device : 0;
}

int device_install_platform_cap(struct thread *t, uint64_t phys,
                                uint64_t pages, uint32_t irq_line,
                                uint8_t rights) {
    const uint8_t required = CAP_READ | CAP_WRITE | CAP_GRANT;
    const uint8_t valid = required;
    if (!t || (rights & required) != required || (rights & ~valid) ||
        !pages || pages > 4096U || (phys & (PAGE_SIZE - 1)) ||
        phys < 0x100000ULL || pages > (UINT64_MAX - phys) / PAGE_SIZE ||
        !pmm_phys_range_is_reserved(phys, pages) ||
        (irq_line != UINT32_MAX &&
         (irq_line < 32U || irq_line >= 1020U))) return -1;
    platform_device_t *device = kmalloc(sizeof(*device));
    if (!device) return -1;
    device->signature = PLATFORM_DEVICE_SIGNATURE;
    device->cap_refs = 0;
    device->owner_id = t->group_id ? t->group_id : t->id;
    device->phys = phys;
    device->pages = pages;
    device->irq_line = irq_line;
    device->next = 0;
    if (platform_device_lease_acquire(device) != 0) {
        kfree(device);
        return -1;
    }
    int handle = cap_install(t, OBJ_DEVICE, device, rights);
    if (handle < 0) {
        platform_device_lease_release(device);
        kfree(device);
    }
    return handle;
}

int device_install_pci_cap(struct thread *t, uint8_t bus, uint8_t dev,
                           uint8_t fn, uint8_t rights) {
    return device_install_pci_cap_with_irq(t, bus, dev, fn, UINT32_MAX,
                                          rights);
}

int device_install_pci_cap_with_irq(struct thread *t, uint8_t bus,
                                    uint8_t dev, uint8_t fn,
                                    uint32_t irq_line, uint8_t rights) {
    const uint8_t allowed = CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                            CAP_INPUT;
    if (!t || !(rights & CAP_READ) || (rights & (uint8_t)~allowed) ||
        ((rights & (CAP_GRANT | CAP_INPUT)) &&
         !(rights & CAP_WRITE)) ||
        dev >= 32U || fn >= 8U ||
        (irq_line != UINT32_MAX &&
         (irq_line < 32U || irq_line >= 1020U))) return -1;
    uint32_t identity, class_register;
    uint32_t subsystem;
    uint8_t header;
    if (pci_aarch64_function_info(bus, dev, fn, &identity, &class_register,
                                  &header) != 0 || header != 0U ||
        pci_segment_config_read(0, bus, dev, fn, 0x2CU, 32U,
                                &subsystem) != 0)
        return -1;
    if ((rights & CAP_INPUT) &&
        !aarch64_pci_allows_input_source(identity, class_register))
        return -1;
    if (irq_line != UINT32_MAX) {
        uint32_t live_irq;
        if (pci_aarch64_intx_irq(bus, dev, fn, &live_irq) != 0 ||
            live_irq != irq_line) return -1;
    }

    aarch64_pci_device_t *device = kmalloc(sizeof(*device));
    if (!device) return -1;
    device->signature = AARCH64_PCI_DEVICE_SIGNATURE;
    device->cap_refs = 0U;
    device->owner_id = t->group_id ? t->group_id : t->id;
    device->pci_identity = identity;
    device->pci_class = class_register;
    device->pci_subsystem_vendor = (uint16_t)subsystem;
    device->pci_subsystem_device = (uint16_t)(subsystem >> 16);
    device->domain = 0;
    device->dma_mappings = 0;
    device->stream_id = 0U;
    device->irq_line = irq_line;
    device->bus = bus;
    device->dev = dev;
    device->fn = fn;
    device->faulted = 0U;
    device->bus_master_enabled = 0U;
    device->domain_attached = 0U;
    device->next = 0;
    for (uint32_t bar = 0; bar < 6U; ++bar)
        device->bars[bar] = (kernel_device_bar_info_t){0};

    if (aarch64_pci_lease_acquire(device) != 0) {
        kfree(device);
        return -1;
    }
    if (pci_aarch64_quiesce_requester(bus, dev, fn) != 0) goto install_fail;
    for (uint8_t bar = 0; bar < 6U; ++bar) {
        if (pci_aarch64_bar_info(bus, dev, fn, bar,
                                 &device->bars[bar].base,
                                 &device->bars[bar].size,
                                 &device->bars[bar].flags) != 0)
            goto install_fail;
        device->bars[bar].reserved = 0U;
    }
    if (!aarch64_pci_identity_matches(device)) goto install_fail;
    if (rights & CAP_DMA) {
        uint32_t smmu_phandle;
        if (!pci_aarch64_requester_dma_isolation_ready(bus, dev, fn) ||
            pci_aarch64_requester_smmu_stream_id(
                bus, dev, fn, &smmu_phandle, &device->stream_id) != 0 ||
            !smmu_phandle ||
            !pci_aarch64_requester_dma_isolation_ready(bus, dev, fn))
            goto install_fail;
        device->domain = smmuv3_dma_domain_create(device->stream_id);
        if (!device->domain) goto install_fail;
        device->domain_attached = 1U;
    }
    int handle = cap_install(t, OBJ_DEVICE, device, rights);
    if (handle >= 0) return handle;

install_fail:
    ;
    int requester_quiesced =
        pci_aarch64_quiesce_requester(bus, dev, fn) == 0;
    int dma_cleanup = device->domain
        ? aarch64_pci_detach_dma_domain(device, requester_quiesced) : 0;
    if (dma_cleanup < 0) {
        kprintf("aarch64 pci: retaining failed install lease for %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }
    if (!requester_quiesced) {
        kprintf("aarch64 pci: retaining failed install pins/lease for %u:%u.%u\n",
                bus, dev, fn);
        return -1;
    }
    if (dma_cleanup > 0)
        kprintf("aarch64 pci: detached DMA tables leaked after install failure at %u:%u.%u\n",
                bus, dev, fn);
    aarch64_pci_lease_release(device);
    kfree(device);
    return -1;
}

int device_install_pci_match_cap(struct thread *t, uint16_t vendor_id,
                                 uint16_t device_id, uint32_t class_code,
                                 uint8_t rights) {
    uint8_t bus, dev, fn;
    if (pci_aarch64_find_unique_match(vendor_id, device_id, class_code,
                                      &bus, &dev, &fn) != 0) return -1;
    return device_install_pci_cap(t, bus, dev, fn, rights);
}

int device_install_pci_match_subsystem_cap(
    struct thread *t, uint16_t vendor_id, uint16_t device_id,
    uint16_t subsystem_vendor_id, uint16_t subsystem_device_id,
    uint8_t rights) {
    uint8_t bus, dev, fn;
    if (pci_aarch64_find_unique_subsystem_match(
            vendor_id, device_id, subsystem_vendor_id,
            subsystem_device_id, &bus, &dev, &fn) != 0) return -1;
    int handle = device_install_pci_cap(t, bus, dev, fn, rights);
    if (handle < 0) return handle;
    aarch64_pci_device_t *device = cap_resolve(t, handle, OBJ_DEVICE);
    if (!device || device->signature != AARCH64_PCI_DEVICE_SIGNATURE ||
        !aarch64_pci_identity_matches(device) ||
        (uint16_t)device->pci_identity != vendor_id ||
        (uint16_t)(device->pci_identity >> 16) != device_id ||
        device->pci_subsystem_vendor != subsystem_vendor_id ||
        device->pci_subsystem_device != subsystem_device_id) {
        sched_lock();
        (void)cap_revoke(t, handle,
                         CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA |
                             CAP_INPUT);
        sched_unlock();
        return -1;
    }
    return handle;
}

int device_input_cap_authorized(struct thread *t, int device_handle) {
    if (!t || device_handle < 0 ||
        (uint32_t)device_handle >= CAP_TABLE_SIZE)
        return -1;
    sched_lock();
    aarch64_pci_device_t *device = aarch64_pci_for_owned(
        t, device_handle, CAP_WRITE | CAP_INPUT);
    int identity_ok = device && !device->faulted &&
        aarch64_pci_allows_input_source(device->pci_identity,
                                        device->pci_class) &&
        aarch64_pci_identity_matches(device);
    if (device && !device->faulted && !identity_ok)
        aarch64_pci_quarantine_owner_group(device);
    aarch64_device_unlock_and_handoff_dead(t);
    return identity_ok ? 0 : -1;
}

int device_mmio_range_authorized(struct thread *t, int device_handle,
                                 uint64_t phys, uint64_t pages) {
    if (!pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return -1;
    sched_lock();
    platform_device_t *platform =
        platform_device_for_manager(t, device_handle);
    int allowed = 0;
    if (platform && phys >= platform->phys) {
        uint64_t offset_pages = (phys - platform->phys) / PAGE_SIZE;
        allowed = offset_pages <= platform->pages &&
                  pages <= platform->pages - offset_pages;
    }
    aarch64_pci_device_t *device = aarch64_pci_for_manager(t, device_handle);
    if (device && !device->faulted) {
        if (!aarch64_pci_identity_matches(device)) {
            aarch64_pci_quarantine_owner_group(device);
            aarch64_device_unlock_and_handoff_dead(t);
            return -1;
        } else {
            uint64_t bytes = pages * PAGE_SIZE;
            if (phys <= UINT64_MAX - bytes) {
                uint64_t end = phys + bytes;
                for (uint8_t bar = 0; bar < 6U; ++bar) {
                    const kernel_device_bar_info_t *entry = &device->bars[bar];
                    if (!(entry->flags & KERNEL_DEVICE_BAR_PRESENT) ||
                        (entry->flags & KERNEL_DEVICE_BAR_IO) ||
                        !entry->size || entry->base > UINT64_MAX - entry->size)
                        continue;
                    if (phys >= entry->base &&
                        end <= entry->base + entry->size) {
                        allowed = 1;
                        break;
                    }
                }
                if (allowed && pci_aarch64_command_update(
                        device->bus, device->dev, device->fn,
                        device->pci_identity, device->pci_class,
                        1U << 1, 0U) != 0)
                    allowed = 0;
            }
        }
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_platform_mmio_range_authorized(struct thread *t, int device_handle,
                                          uint64_t phys, uint64_t pages) {
    if (!pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return -1;
    sched_lock();
    platform_device_t *platform =
        platform_device_for_manager(t, device_handle);
    int allowed = 0;
    if (platform && phys >= platform->phys) {
        uint64_t offset_pages = (phys - platform->phys) / PAGE_SIZE;
        allowed = offset_pages <= platform->pages &&
                  pages <= platform->pages - offset_pages;
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_mmio_user_mapping_allowed(void *device_owner, int writable) {
    (void)writable;
    return device_owner != 0;
}

int device_mmio_bar_range_authorized(struct thread *t, int device_handle,
                                     uint8_t bar, uint64_t offset_pages,
                                     uint64_t pages, uint64_t *phys_out) {
    if (!phys_out || bar >= 6U || !pages ||
        pages > UINT64_MAX / PAGE_SIZE ||
        offset_pages > UINT64_MAX / PAGE_SIZE) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_manager(t, device_handle);
    int allowed = 0;
    if (device && !device->faulted) {
        if (!aarch64_pci_identity_matches(device)) {
            aarch64_pci_quarantine_owner_group(device);
            aarch64_device_unlock_and_handoff_dead(t);
            return -1;
        } else {
            const kernel_device_bar_info_t *entry = &device->bars[bar];
            uint64_t size_pages = entry->size / PAGE_SIZE;
            if ((entry->flags & KERNEL_DEVICE_BAR_PRESENT) &&
                !(entry->flags & KERNEL_DEVICE_BAR_IO) &&
                !(entry->base & (PAGE_SIZE - 1U)) &&
                !(entry->size & (PAGE_SIZE - 1U)) &&
                offset_pages <= size_pages &&
                pages <= size_pages - offset_pages) {
                uint64_t offset = offset_pages * PAGE_SIZE;
                uint64_t bytes = pages * PAGE_SIZE;
                if (entry->base <= UINT64_MAX - offset) {
                    uint64_t phys = entry->base + offset;
                    if (phys <= UINT64_MAX - bytes &&
                        pci_aarch64_command_update(
                            device->bus, device->dev, device->fn,
                            device->pci_identity, device->pci_class,
                            1U << 1, 0U) == 0) {
                        *phys_out = phys;
                        allowed = 1;
                    }
                }
            }
        }
    }
    if (!allowed) {
        if (device) {
            const kernel_device_bar_info_t *entry = &device->bars[bar];
            kprintf("aarch64 pci: BAR authorization failed %u:%u.%u bar=%u base=%lx size=%lu flags=%x offset=%lu pages=%lu\n",
                    device->bus, device->dev, device->fn, bar,
                    entry->base, entry->size, entry->flags,
                    offset_pages, pages);
        } else {
            kprintf("aarch64 pci: BAR authorization has no owned device cap handle=%d\n",
                    device_handle);
        }
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_io_range_authorized(struct thread *t, int device_handle,
                               uint16_t first, uint16_t count) {
    (void)t; (void)device_handle; (void)first; (void)count;
    return -1;
}

int device_irq_source_authorized(struct thread *t, int device_handle,
                                 uint32_t irq_line, void **source_out) {
    if (!source_out) return -1;
    *source_out = 0;
    platform_device_t *platform =
        platform_device_for_manager(t, device_handle);
    if (platform)
        return platform->irq_line == irq_line ? 0 : -1;
    aarch64_pci_device_t *pci = aarch64_pci_for_manager(t, device_handle);
    if (!pci || pci->faulted || pci->irq_line != irq_line) return -1;
    uint32_t live_irq;
    if (!aarch64_pci_identity_matches(pci) ||
        pci_aarch64_intx_irq(pci->bus, pci->dev, pci->fn, &live_irq) != 0 ||
        live_irq != irq_line) {
        aarch64_pci_quarantine(pci);
        return -1;
    }
    *source_out = pci;
    return 0;
}

int device_irq_line_authorized(struct thread *t, int device_handle,
                               uint32_t irq_line) {
    void *source = 0;
    return device_irq_source_authorized(t, device_handle, irq_line,
                                        &source);
}

int device_irq_source_set_masked(void *source, int masked) {
    if (!source || (masked != 0 && masked != 1)) return -1;
    aarch64_pci_device_t *device = source;
    if (device->signature != AARCH64_PCI_DEVICE_SIGNATURE) return -1;
    /* The immutable FDT route was checked when the PCI and derived IRQ
     * capabilities were installed. Do not rescan it here: this path runs
     * while binding/unbinding under the scheduler lock. */
    if (device->faulted) return -1;
    if (device->irq_line == UINT32_MAX ||
        !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine(device);
        return -1;
    }
    if (pci_aarch64_set_intx_enabled(
            device->bus, device->dev, device->fn, device->pci_identity,
            device->pci_class, !masked) != 0) {
        aarch64_pci_quarantine(device);
        return -1;
    }
    return 0;
}

int device_msi_authorized(struct thread *t, int device_handle,
                          uint8_t *bus, uint8_t *dev, uint8_t *fn,
                          uint32_t *identity, uint64_t *msix_table_phys,
                          uint32_t *msix_table_entries) {
    (void)t; (void)device_handle; (void)bus; (void)dev; (void)fn;
    (void)identity; (void)msix_table_phys; (void)msix_table_entries;
    return -1;
}

static int aarch64_dma_map_internal(struct thread *t, int device_handle,
                                    int memobj_handle, uint64_t iova,
                                    uint64_t object_offset_pages,
                                    uint64_t pages, uint8_t permissions,
                                    uint8_t address_bits,
                                    uint64_t alignment_pages,
                                    uint64_t *iova_out) {
    const uint8_t valid = DMA_DEVICE_READ | DMA_DEVICE_WRITE;
    if (!t || !permissions || (permissions & (uint8_t)~valid) || !pages ||
        pages > SMMUV3_DMA_MAX_PAGES || pages > UINT64_MAX / PAGE_SIZE)
        return -1;

    sched_lock();
    aarch64_pci_device_t *device = aarch64_pci_for_owned(
        t, device_handle,
        (permissions & DMA_DEVICE_WRITE)
            ? CAP_WRITE | CAP_DMA : CAP_READ | CAP_DMA);
    uint8_t required = 0U;
    if (permissions & DMA_DEVICE_READ) required |= CAP_READ;
    if (permissions & DMA_DEVICE_WRITE) required |= CAP_WRITE;
    memobj_t *mo = cap_resolve_rights(t, memobj_handle, OBJ_MEMOBJ, required);
    if (!device) {
        sched_unlock();
        return -1;
    }
    if (!device->faulted && !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (device->faulted || !device->domain || !mo || mo->external_pages ||
        object_offset_pages > mo->pages ||
        pages > mo->pages - object_offset_pages ||
        !smmuv3_dma_domain_ready(device->domain)) {
        sched_unlock();
        return -1;
    }
    if (!pci_aarch64_requester_dma_isolation_ready(
            device->bus, device->dev, device->fn)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }

    uint64_t bytes = pages * PAGE_SIZE;
    const uint64_t domain_limit = 1ULL << SMMUV3_DMA_INPUT_BITS;
    if (iova_out) {
        if (address_bits < 32U ||
            address_bits > SMMUV3_DMA_INPUT_BITS || !alignment_pages ||
            alignment_pages > 512U ||
            (alignment_pages & (alignment_pages - 1U))) {
            sched_unlock();
            return -1;
        }
        uint64_t alignment = alignment_pages * PAGE_SIZE;
        uint64_t limit = 1ULL << address_bits;
        uint64_t candidate = PAGE_SIZE;
        for (aarch64_dma_mapping_t *current = device->dma_mappings;
             current; current = current->next) {
            uint64_t current_end = current->iova + current->pages * PAGE_SIZE;
            if (candidate > UINT64_MAX - (alignment - 1U)) {
                sched_unlock();
                return -1;
            }
            uint64_t aligned = (candidate + alignment - 1U) &
                               ~(alignment - 1U);
            if (aligned <= current->iova &&
                bytes <= current->iova - aligned) {
                candidate = aligned;
                break;
            }
            if (candidate < current_end) candidate = current_end;
        }
        if (candidate > UINT64_MAX - (alignment - 1U)) {
            sched_unlock();
            return -1;
        }
        candidate = (candidate + alignment - 1U) & ~(alignment - 1U);
        if (candidate >= limit || bytes > limit - candidate) {
            sched_unlock();
            return -1;
        }
        iova = candidate;
    }
    if ((iova & (PAGE_SIZE - 1U)) || iova >= domain_limit ||
        bytes > domain_limit - iova) {
        sched_unlock();
        return -1;
    }

    uint64_t iova_end = iova + bytes;
    aarch64_dma_mapping_t **link = &device->dma_mappings;
    while (*link && (*link)->iova < iova) {
        uint64_t current_end = (*link)->iova + (*link)->pages * PAGE_SIZE;
        if (current_end > iova) {
            sched_unlock();
            return -1;
        }
        link = &(*link)->next;
    }
    if (*link && iova_end > (*link)->iova) {
        sched_unlock();
        return -1;
    }

    aarch64_dma_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        sched_unlock();
        return -1;
    }
    int first_dma_mapping = aarch64_dma_mapping_retain(
        mo, device->owner_id, permissions, 0);
    if (first_dma_mapping < 0) {
        kfree(mapping);
        sched_unlock();
        return -1;
    }

    int restore_bus_master = device->bus_master_enabled;
    if (pci_aarch64_disable_bus_master(
            device->bus, device->dev, device->fn, device->pci_identity,
            device->pci_class) != 0) {
        aarch64_dma_mapping_release(mo, permissions);
        kfree(mapping);
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    device->bus_master_enabled = 0U;

    uint8_t smmu_permissions = 0U;
    if (permissions & DMA_DEVICE_READ) smmu_permissions |= SMMUV3_DMA_READ;
    if (permissions & DMA_DEVICE_WRITE) smmu_permissions |= SMMUV3_DMA_WRITE;
    uint64_t physical = mo->phys + object_offset_pages * PAGE_SIZE;
    int rc = first_dma_mapping
        ? vmm_dma_cache_sync(
              physical, pages, (permissions & DMA_DEVICE_WRITE) != 0, 1)
        : 0;
    if (rc == 0)
        rc = smmuv3_dma_domain_map(device->domain, iova, physical,
                                   (uint32_t)pages, smmu_permissions);
    if (rc == 0 || rc == SMMUV3_DMA_ERROR_FAIL_CLOSED) {
        mapping->object = mo;
        mapping->memobj_authority = &t->caps[memobj_handle];
        mapping->iova = iova;
        mapping->object_offset_pages = object_offset_pages;
        mapping->pages = pages;
        mapping->permissions = permissions;
        mapping->next = *link;
        *link = mapping;
        if (rc == SMMUV3_DMA_ERROR_FAIL_CLOSED) {
            aarch64_pci_quarantine_owner_group(device);
            aarch64_device_unlock_and_handoff_dead(t);
            return -1;
        }
    } else {
        aarch64_dma_mapping_release(mo, permissions);
        kfree(mapping);
        if (!smmuv3_dma_domain_ready(device->domain)) {
            aarch64_pci_quarantine_owner_group(device);
            aarch64_device_unlock_and_handoff_dead(t);
            return -1;
        }
        /* No translation was published; leave any previous mappings usable
         * and let the driver retry after handling the allocation failure. */
        if (restore_bus_master &&
            pci_aarch64_enable_bus_master(
                device->bus, device->dev, device->fn, device->pci_identity,
                device->pci_class) == 0)
            device->bus_master_enabled = 1U;
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }

    if (restore_bus_master &&
        pci_aarch64_enable_bus_master(
            device->bus, device->dev, device->fn, device->pci_identity,
            device->pci_class) == 0) {
        device->bus_master_enabled = 1U;
        if (!aarch64_pci_identity_matches(device) ||
            !smmuv3_dma_domain_ready(device->domain)) {
            aarch64_pci_quarantine_owner_group(device);
            rc = -1;
        }
    }
    aarch64_device_unlock_and_handoff_dead(t);
    if (rc == 0 && iova_out) *iova_out = iova;
    return rc;
}

int device_dma_map(struct thread *t, int device_handle, int memobj_handle,
                   uint64_t iova, uint64_t object_offset_pages,
                   uint64_t pages, uint8_t permissions) {
    return aarch64_dma_map_internal(t, device_handle, memobj_handle, iova,
                                    object_offset_pages, pages, permissions,
                                    SMMUV3_DMA_INPUT_BITS, 1U, 0);
}

uint64_t device_dma_map_auto(struct thread *t, int device_handle,
                             int memobj_handle, uint64_t object_offset_pages,
                             uint64_t pages, uint8_t permissions,
                             uint8_t address_bits) {
    uint64_t iova = 0U;
    if (aarch64_dma_map_internal(
            t, device_handle, memobj_handle, 0U, object_offset_pages, pages,
            permissions, address_bits, 1U, &iova) != 0)
        return UINT64_MAX;
    return iova;
}

uint64_t device_dma_map_auto_aligned(
    struct thread *t, int device_handle, int memobj_handle,
    uint64_t object_offset_pages, uint64_t pages, uint8_t permissions,
    uint8_t address_bits, uint64_t alignment_pages) {
    uint64_t iova = 0U;
    if (aarch64_dma_map_internal(
            t, device_handle, memobj_handle, 0U, object_offset_pages, pages,
            permissions, address_bits, alignment_pages, &iova) != 0)
        return UINT64_MAX;
    return iova;
}

static int aarch64_dma_range_tracked(aarch64_pci_device_t *device,
                                     uint64_t iova, uint64_t pages,
                                     int *needs_split) {
    const uint64_t limit = 1ULL << SMMUV3_DMA_INPUT_BITS;
    if (!pages || pages > SMMUV3_DMA_MAX_PAGES ||
        (iova & (PAGE_SIZE - 1U)) || iova >= limit ||
        pages > (limit - iova) / PAGE_SIZE)
        return 0;
    uint64_t end = iova + pages * PAGE_SIZE;
    uint64_t cursor = iova;
    *needs_split = 0;
    for (aarch64_dma_mapping_t *mapping = device->dma_mappings;
         mapping && cursor < end; mapping = mapping->next) {
        uint64_t mapping_end = mapping->iova + mapping->pages * PAGE_SIZE;
        if (mapping_end <= cursor) continue;
        if (mapping->iova > cursor) return 0;
        if (iova > mapping->iova && end < mapping_end) *needs_split = 1;
        cursor = mapping_end < end ? mapping_end : end;
    }
    return cursor == end;
}

static int aarch64_dma_cache_sync_range(aarch64_pci_device_t *device,
                                        uint64_t iova, uint64_t pages,
                                        int before_device) {
    int needs_split = 0;
    if (!aarch64_dma_range_tracked(device, iova, pages, &needs_split))
        return -1;
    (void)needs_split;
    uint64_t end = iova + pages * PAGE_SIZE;
    uint64_t cursor = iova;
    for (aarch64_dma_mapping_t *mapping = device->dma_mappings;
         mapping && cursor < end; mapping = mapping->next) {
        uint64_t mapping_end = mapping->iova + mapping->pages * PAGE_SIZE;
        if (mapping_end <= cursor) continue;
        uint64_t cut_start = mapping->iova > cursor
            ? mapping->iova : cursor;
        uint64_t cut_end = mapping_end < end ? mapping_end : end;
        if (cut_start >= cut_end) return -1;
        uint64_t page_offset = (cut_start - mapping->iova) / PAGE_SIZE;
        uint64_t cut_pages = (cut_end - cut_start) / PAGE_SIZE;
        if (aarch64_dma_cache_sync_mapping(
                mapping, page_offset, cut_pages, before_device) != 0)
            return -1;
        cursor = cut_end;
    }
    return cursor == end ? 0 : -1;
}

static int aarch64_dma_cache_sync_bytes(aarch64_pci_device_t *device,
                                        uint64_t iova, uint64_t length,
                                        int before_device) {
    if (!device || !length || iova > UINT64_MAX - length) return -1;
    uint64_t end = iova + length;
    uint64_t cursor = iova;
    for (aarch64_dma_mapping_t *mapping = device->dma_mappings;
         mapping && cursor < end; mapping = mapping->next) {
        uint64_t mapping_start = mapping->iova;
        uint64_t mapping_end = mapping_start + mapping->pages * PAGE_SIZE;
        if (mapping_end <= cursor) continue;
        if (mapping_start > cursor) return -1;
        uint64_t cut_end = mapping_end < end ? mapping_end : end;
        if (mapping->object_offset_pages > UINT64_MAX / PAGE_SIZE)
            return -1;
        uint64_t object_offset = mapping->object_offset_pages * PAGE_SIZE;
        if (mapping->object->phys > UINT64_MAX - object_offset) return -1;
        if (vmm_dma_cache_sync_range(
                mapping->object->phys + object_offset,
                cursor - mapping_start, cut_end - cursor,
                (mapping->permissions & DMA_DEVICE_WRITE) != 0,
                before_device) != 0)
            return -1;
        cursor = cut_end;
    }
    return cursor == end ? 0 : -1;
}

int device_dma_sync(struct thread *t, int device_handle,
                    uint64_t mapping_iova, uint64_t byte_offset,
                    uint64_t byte_length, int before_device) {
    const uint64_t page_mask = PAGE_SIZE - 1U;
    if (!t || !byte_length || byte_length > KERNEL_DMA_SYNC_MAX_BYTES ||
        (before_device != 0 && before_device != 1) ||
        (mapping_iova & page_mask) ||
        mapping_iova > UINT64_MAX - byte_offset)
        return -1;
    uint64_t start = mapping_iova + byte_offset;
    if (start > UINT64_MAX - byte_length ||
        start + byte_length > UINT64_MAX - page_mask)
        return -1;
    uint64_t page_start = start & ~page_mask;
    uint64_t page_end = (start + byte_length + page_mask) & ~page_mask;
    uint64_t pages = (page_end - page_start) / PAGE_SIZE;

    sched_lock();
    aarch64_pci_device_t *device = aarch64_pci_for_owned(
        t, device_handle, CAP_READ | CAP_DMA);
    if (!device || device->faulted || !device->domain) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int needs_split = 0;
    if (!aarch64_dma_range_tracked(device, page_start, pages,
                                   &needs_split)) {
        sched_unlock();
        return -1;
    }
    (void)needs_split;
    if (aarch64_dma_cache_sync_bytes(device, start, byte_length,
                                     before_device) != 0) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    sched_unlock();
    return 0;
}

static void aarch64_dma_remove_records(aarch64_pci_device_t *device,
                                       uint64_t iova, uint64_t pages,
                                       aarch64_dma_mapping_t *split) {
    uint64_t end = iova + pages * PAGE_SIZE;
    aarch64_dma_mapping_t **link = &device->dma_mappings;
    while (*link) {
        aarch64_dma_mapping_t *mapping = *link;
        uint64_t map_start = mapping->iova;
        uint64_t map_end = map_start + mapping->pages * PAGE_SIZE;
        uint64_t cut_start = map_start > iova ? map_start : iova;
        uint64_t cut_end = map_end < end ? map_end : end;
        if (cut_start >= cut_end) {
            link = &mapping->next;
            continue;
        }
        if (cut_start == map_start && cut_end == map_end) {
            *link = mapping->next;
            aarch64_dma_mapping_release(mapping->object,
                                        mapping->permissions);
            kfree(mapping);
        } else if (cut_start == map_start) {
            mapping->object_offset_pages +=
                (cut_end - map_start) / PAGE_SIZE;
            mapping->iova = cut_end;
            mapping->pages = (map_end - cut_end) / PAGE_SIZE;
            link = &mapping->next;
        } else if (cut_end == map_end) {
            mapping->pages = (cut_start - map_start) / PAGE_SIZE;
            link = &mapping->next;
        } else {
            if (!split) kpanic("AArch64 DMA split record missing");
            split->object = mapping->object;
            split->memobj_authority = mapping->memobj_authority;
            split->iova = cut_end;
            split->object_offset_pages = mapping->object_offset_pages +
                (cut_end - map_start) / PAGE_SIZE;
            split->pages = (map_end - cut_end) / PAGE_SIZE;
            split->permissions = mapping->permissions;
            split->next = mapping->next;
            if (aarch64_dma_mapping_retain(split->object,
                                           device->owner_id,
                                           split->permissions, 1) < 0)
                kpanic("AArch64 DMA W^X split accounting failed");
            mapping->pages = (cut_start - map_start) / PAGE_SIZE;
            mapping->next = split;
            split = 0;
            link = &mapping->next->next;
        }
    }
    if (split) kfree(split);
}

int device_dma_unmap(struct thread *t, int device_handle, uint64_t iova,
                     uint64_t pages) {
    if (!t) return -1;
    sched_lock();
    aarch64_pci_device_t *device = aarch64_pci_for_owned(
        t, device_handle, CAP_READ | CAP_DMA);
    if (device && !device->faulted &&
        !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int needs_split = 0;
    if (!device || device->faulted || !device->domain ||
        !aarch64_dma_range_tracked(device, iova, pages, &needs_split)) {
        sched_unlock();
        return -1;
    }
    aarch64_dma_mapping_t *split = needs_split ? kmalloc(sizeof(*split)) : 0;
    if (needs_split && !split) {
        sched_unlock();
        return -1;
    }
    if (pci_aarch64_disable_bus_master(
            device->bus, device->dev, device->fn, device->pci_identity,
            device->pci_class) != 0) {
        if (split) kfree(split);
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    device->bus_master_enabled = 0U;
    int rc = smmuv3_dma_domain_unmap(device->domain, iova, (uint32_t)pages);
    if (rc == 0) {
        if (aarch64_dma_cache_sync_range(device, iova, pages, 0) != 0) {
            if (split) kfree(split);
            aarch64_pci_quarantine_owner_group(device);
            aarch64_device_unlock_and_handoff_dead(t);
            return -1;
        }
        aarch64_dma_remove_records(device, iova, pages, split);
    } else {
        if (split) kfree(split);
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    sched_unlock();
    return 0;
}

int device_set_bus_master(struct thread *t, int device_handle, int enable) {
    if (!t || (enable != 0 && enable != 1)) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle,
                              enable ? CAP_WRITE | CAP_DMA : CAP_WRITE);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc;
    if (!enable) {
        rc = pci_aarch64_disable_bus_master(
            device->bus, device->dev, device->fn,
            device->pci_identity, device->pci_class);
        if (rc != 0) aarch64_pci_quarantine_owner_group(device);
    } else if (!device->domain || !device->dma_mappings ||
               !device->domain_attached) {
        rc = -1;
    } else if (!smmuv3_dma_domain_ready(device->domain) ||
               !pci_aarch64_requester_dma_isolation_ready(
                   device->bus, device->dev, device->fn)) {
        aarch64_pci_quarantine_owner_group(device);
        rc = -1;
    } else {
        rc = pci_aarch64_enable_bus_master(
            device->bus, device->dev, device->fn,
            device->pci_identity, device->pci_class);
        if (rc == 0 && (!aarch64_pci_identity_matches(device) ||
                        !smmuv3_dma_domain_ready(device->domain))) {
            aarch64_pci_quarantine_owner_group(device);
            rc = -1;
        }
    }
    if (rc == 0) device->bus_master_enabled = (uint8_t)enable;
    else if (enable && device->domain && !device->faulted &&
             smmuv3_dma_domain_ready(device->domain)) {
        /* A failed PCI enable may have raced hotplug or configuration loss. */
        aarch64_pci_quarantine_owner_group(device);
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return rc;
}

int device_get_info(struct thread *t, int device_handle,
                    kernel_device_info_t *info) {
    if (!t || !info) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle, CAP_READ);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    uint32_t class_register = device->pci_class;
    *info = (kernel_device_info_t){
        .size = sizeof(*info),
        .class_code = (class_register >> 8) & 0xFFFFFFU,
        .vendor_id = (uint16_t)device->pci_identity,
        .device_id = (uint16_t)(device->pci_identity >> 16),
        .bus = device->bus,
        .device = device->dev,
        .function = device->fn,
        .revision = (uint8_t)class_register,
        .programming_interface = (uint8_t)(class_register >> 8),
        .subclass = (uint8_t)(class_register >> 16),
        .base_class = (uint8_t)(class_register >> 24),
        .header_type = 0U,
        .reserved = 0U,
        .subsystem_vendor_id = device->pci_subsystem_vendor,
        .subsystem_device_id = device->pci_subsystem_device,
        .reserved1 = 0U,
    };
    for (uint8_t bar = 0; bar < 6U; ++bar)
        info->bars[bar] = device->bars[bar];
    sched_unlock();
    return 0;
}

int device_pci_config_read(struct thread *t, int device_handle,
                           uint16_t offset, uint8_t width,
                           uint32_t *value_out) {
    if (!t || !value_out ||
        (width != 8U && width != 16U && width != 32U)) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle, CAP_READ);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    uint32_t value = 0U;
    int rc = pci_segment_config_read(0U, device->bus, device->dev,
                                    device->fn, offset, width, &value);
    if (rc == 0 && !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        rc = -1;
    }
    if (rc == 0) *value_out = value;
    aarch64_device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_command_update(struct thread *t, int device_handle,
                              uint16_t set, uint16_t clear) {
    const uint16_t allowed = (1U << 1) | (1U << 10);
    if (!t || ((set | clear) & (uint16_t)~allowed) || (set & clear) ||
        (clear & (1U << 10))) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle, CAP_WRITE);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_aarch64_command_update(
        device->bus, device->dev, device->fn, device->pci_identity,
        device->pci_class, set, clear);
    if (rc == 0 && !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        rc = -1;
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_mwi_update(struct thread *t, int device_handle, int enable) {
    if (!t || (enable != 0 && enable != 1)) return -1;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle, CAP_WRITE);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_aarch64_mwi_update(
        device->bus, device->dev, device->fn, device->pci_identity,
        device->pci_class, enable);
    if (rc == 0 && !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        rc = -1;
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return rc;
}

int device_pci_pcix_mmrbc_update(struct thread *t, int device_handle,
                                 uint32_t requested_bytes) {
    if (!t) return -1;
    uint8_t rights = requested_bytes ? CAP_WRITE : CAP_READ;
    sched_lock();
    aarch64_pci_device_t *device =
        aarch64_pci_for_owned(t, device_handle, rights);
    if (!device || device->faulted) {
        sched_unlock();
        return -1;
    }
    if (!aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        aarch64_device_unlock_and_handoff_dead(t);
        return -1;
    }
    int rc = pci_aarch64_pcix_mmrbc_update(
        device->bus, device->dev, device->fn, device->pci_identity,
        device->pci_class, requested_bytes);
    if (rc >= 0 && !aarch64_pci_identity_matches(device)) {
        aarch64_pci_quarantine_owner_group(device);
        rc = -1;
    }
    aarch64_device_unlock_and_handoff_dead(t);
    return rc;
}

uint64_t device_quarantine_requester(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (dev >= 32U || fn >= 8U) return 0;
    uint64_t owner = 0U;
    aarch64_pci_device_t *owned = 0;
    uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
    for (aarch64_pci_device_t *device = aarch64_pci_devices; device;
         device = device->next) {
        if (device->bus == bus && device->dev == dev && device->fn == fn) {
            owner = device->owner_id;
            owned = device;
            break;
        }
    }
    spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
    if (owned) aarch64_pci_quarantine(owned);
    else (void)pci_aarch64_quiesce_requester(bus, dev, fn);
    return owner;
}

void device_quarantine_owner(uint64_t owner_id) {
    if (!owner_id) return;
    for (;;) {
        aarch64_pci_device_t *owned = 0;
        uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
        for (aarch64_pci_device_t *device = aarch64_pci_devices; device;
             device = device->next) {
            if (device->owner_id != owner_id || device->faulted) continue;
            owned = device;
            break;
        }
        spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
        if (!owned) return;
        aarch64_pci_quarantine(owned);
    }
}

void device_quarantine_all(void) {
    for (;;) {
        aarch64_pci_device_t *owned = 0;
        uint64_t flags = spin_lock_irqsave(&aarch64_pci_lease_lock);
        for (aarch64_pci_device_t *device = aarch64_pci_devices; device;
             device = device->next) {
            if (device->faulted) continue;
            owned = device;
            break;
        }
        spin_unlock_irqrestore(&aarch64_pci_lease_lock, flags);
        if (!owned) return;
        aarch64_pci_quarantine(owned);
    }
}

void device_memobj_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority || !(rights & (CAP_READ | CAP_WRITE))) return;
    uint8_t revoked_permissions = 0U;
    if (rights & CAP_READ) revoked_permissions |= DMA_DEVICE_READ;
    if (rights & CAP_WRITE) revoked_permissions |= DMA_DEVICE_WRITE;
    for (aarch64_pci_device_t *device = aarch64_pci_devices; device;
         device = device->next) {
        int affected = 0;
        for (aarch64_dma_mapping_t *mapping = device->dma_mappings; mapping;
             mapping = mapping->next) {
            if (mapping->memobj_authority == authority &&
                (mapping->permissions & revoked_permissions)) {
                affected = 1;
                break;
            }
        }
        if (!affected) continue;
        if (device->faulted || !device->domain ||
            pci_aarch64_disable_bus_master(
                device->bus, device->dev, device->fn, device->pci_identity,
                device->pci_class) != 0) {
            aarch64_pci_quarantine(device);
            continue;
        }
        device->bus_master_enabled = 0U;
        if (aarch64_pci_unmap_dma_authority(
                device, authority, revoked_permissions) != 0)
            aarch64_pci_quarantine(device);
    }
}

void device_memobj_cap_move(struct cap *authority) {
    device_memobj_cap_revoke(authority, CAP_READ | CAP_WRITE);
}

void device_cap_revoke(uint8_t type, void *object, uint8_t rights) {
    if (type != OBJ_DEVICE || !object) return;
    aarch64_pci_device_t *device = object;
    if (device->signature != AARCH64_PCI_DEVICE_SIGNATURE) return;
    if (rights & CAP_WRITE) aarch64_pci_quarantine(device);
    else if (rights & CAP_DMA) aarch64_pci_revoke_dma_authority(device);
}

void device_cap_acquire(uint8_t type, void *object) {
    if (type != OBJ_DEVICE || !object) return;
    uint32_t signature = *(uint32_t *)object;
    uint32_t *cap_refs = 0;
    if (signature == PLATFORM_DEVICE_SIGNATURE)
        cap_refs = &((platform_device_t *)object)->cap_refs;
    else if (signature == AARCH64_PCI_DEVICE_SIGNATURE)
        cap_refs = &((aarch64_pci_device_t *)object)->cap_refs;
    if (!cap_refs) return;
    if (*cap_refs == UINT32_MAX)
        kpanic("Device capability reference overflow");
    (*cap_refs)++;
}

void device_cap_release(uint8_t type, void *object) {
    if (type != OBJ_DEVICE || !object) return;
    uint32_t signature = *(uint32_t *)object;
    if (signature == PLATFORM_DEVICE_SIGNATURE) {
        platform_device_t *device = object;
        if (!device->cap_refs)
            kpanic("platform Device capability reference underflow");
        if (--device->cap_refs == 0) {
            platform_device_lease_release(device);
            kfree(device);
        }
    } else if (signature == AARCH64_PCI_DEVICE_SIGNATURE) {
        aarch64_pci_device_t *device = object;
        if (!device->cap_refs)
            kpanic("PCI Device capability reference underflow");
        if (--device->cap_refs == 0) {
            int requester_quiesced = pci_aarch64_quiesce_requester(
                device->bus, device->dev, device->fn) == 0;
            if (requester_quiesced) device->bus_master_enabled = 0U;
            int dma_cleanup = aarch64_pci_detach_dma_domain(
                device, requester_quiesced);
            if (!requester_quiesced || dma_cleanup < 0) {
                kprintf("aarch64 pci: retaining released capability lease/pins for %u:%u.%u\n",
                        device->bus, device->dev, device->fn);
                return;
            }
            if (dma_cleanup > 0)
                kprintf("aarch64 pci: detached DMA tables leaked for %u:%u.%u\n",
                        device->bus, device->dev, device->fn);
            aarch64_pci_lease_release(device);
            device->signature = 0U;
            kfree(device);
        }
    }
}

int device_cap_transfer_allowed(void *object, uint64_t source_group,
                                uint64_t destination_group) {
    if (!object) return 0;
    uint32_t signature = *(uint32_t *)object;
    uint64_t owner = 0U;
    if (signature == PLATFORM_DEVICE_SIGNATURE)
        owner = ((const platform_device_t *)object)->owner_id;
    else if (signature == AARCH64_PCI_DEVICE_SIGNATURE)
        owner = ((const aarch64_pci_device_t *)object)->owner_id;
    return owner && source_group == owner && destination_group == owner;
}

#endif
