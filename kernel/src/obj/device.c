#include "device.h"

#include "cap.h"
#include "memobj.h"
#include "mmio.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../sync.h"
#include "../kprintf.h"

#if defined(__x86_64__)
#include "../arch/x86_64/pci.h"
#include "../iommu/vtd.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../string.h"

_Static_assert(PCI_BAR_PRESENT == KERNEL_DEVICE_BAR_PRESENT &&
               PCI_BAR_IO == KERNEL_DEVICE_BAR_IO &&
               PCI_BAR_PREFETCHABLE == KERNEL_DEVICE_BAR_PREFETCHABLE &&
               PCI_BAR_64BIT == KERNEL_DEVICE_BAR_64BIT,
               "PCI BAR and user ABI flags diverged");

typedef struct dma_mapping {
    memobj_t *object;
    struct cap *memobj_authority;
    uint64_t iova;
    uint64_t pages;
    uint8_t permissions;
    struct dma_mapping *next;
} dma_mapping_t;

typedef struct device {
    vtd_domain_t *domain;
    dma_mapping_t *dma_mappings;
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
    uint8_t faulted;
    uint8_t bus_master_enabled;
    uint8_t owner_quarantine_done;
} device_t;

static int device_dma_mapping_retain(memobj_t *object, uint64_t owner_group_id,
                                    uint8_t permissions, int split) {
    return memobj_dma_mapping_acquire(
        object, owner_group_id,
        (permissions & DMA_DEVICE_WRITE) != 0, split);
}

static void device_dma_mapping_release(memobj_t *object,
                                       uint8_t permissions) {
    memobj_dma_mapping_release(
        object, (permissions & DMA_DEVICE_WRITE) != 0);
}

/* A PCI function has one owner at a time. Functions in the same slot are also
 * kept under one driver owner: multifunction hardware may route peer traffic
 * internally without passing through the IOMMU. Keep each lease until the
 * last Device capability is released. */
static spinlock_t device_lease_lock = SPINLOCK_INIT;
static device_t *active_devices;
/* device_quarantine_all() is serialized by the scheduler lock. */
static uint64_t device_quarantine_owner_scratch[THREAD_TABLE_LIMIT];
/* Scheduler/capability locks serialize revocation callbacks. Keep the largest
 * supported domain batch off the small per-thread kernel stack. */
static vtd_unmap_range_t device_dma_unmap_ranges[
    VTD_DOMAIN_MAX_MAPPED_PAGES];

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

static void device_release_dma_pins(device_t *device) {
    dma_mapping_t *mapping = device->dma_mappings;
    device->dma_mappings = 0;
    while (mapping) {
        dma_mapping_t *next = mapping->next;
        device_dma_mapping_release(mapping->object, mapping->permissions);
        kfree(mapping);
        mapping = next;
    }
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
    device->faulted = 1;
    device->bus_master_enabled = 0;
    device->owner_quarantine_done = 1;
    device_quiesce_pci(device);
    /* Revoke the owner's raw I/O-port and MMIO capabilities as well as its
     * Device handle. cap_drop_all performs the usual IOMMU drain and pin drop. */
    if (sched_kill_user_group_locked(device->owner_id) != 0) {
        /* Also cover an already-dead or non-user owner whose capability was
         * delegated by trusted kernel code. */
        vtd_domain_disable(device->domain);
        device_release_dma_pins(device);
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
        ((rights & (CAP_GRANT | CAP_DMA)) && !(rights & CAP_WRITE)) ||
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
        ((class_code >> 8) & 0xFFFFFFU) != 0x0C0320U) {
        kprintf("device: input authority rejected non-EHCI BDF %u:%u.%u\n",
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
    device->faulted = 0;
    device->bus_master_enabled = 0;
    device->owner_quarantine_done = 0;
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
                                &device->msix_table_entries);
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
        device->domain = vtd_domain_create(bus, dev, fn);
        if (!device->domain) {
            kprintf("device: VT-d domain creation failed at %u:%u.%u\n",
                    bus, dev, fn);
            device_lease_release(device);
            kfree(device);
            return -1;
        }
    }
    if (device->domain) vtd_flush_caches();
    int handle = cap_install(t, OBJ_DEVICE, device, rights);
    if (handle < 0) {
        kprintf("device: PCI capability table install failed at %u:%u.%u\n",
                bus, dev, fn);
        device_lease_release(device);
        vtd_domain_destroy(device->domain);
        kfree(device);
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
        ((device->pci_class >> 8) & 0xFFFFFFU) == 0x0C0320U &&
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

static device_t *device_for_manager_thread(struct thread *t, int handle) {
    device_t *device = cap_resolve_rights(
        t, handle, OBJ_DEVICE, CAP_READ | CAP_WRITE);
    return device && t && device->owner_id == t->group_id ? device : 0;
}

static int device_enable_decode(device_t *device, int memory_space) {
    if (!device) return -1;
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
    int allowed = 0;
    if (identity_ok && pages && pages <= UINT64_MAX / PAGE_SIZE) {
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
    if (allowed && device->msix_table_entries) {
        uint64_t end = phys + pages * PAGE_SIZE;
        uint64_t bytes = (uint64_t)device->msix_table_entries * 16U;
        uint64_t table_start = device->msix_table_phys & ~(PAGE_SIZE - 1);
        uint64_t table_end = (device->msix_table_phys + bytes +
                              PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (phys < table_end && table_start < end) allowed = 0;
    }
    if (allowed && device_enable_decode(device, 1) != 0) allowed = 0;
    device_unlock_and_handoff_dead(t);
    return allowed ? 0 : -1;
}

int device_platform_mmio_range_authorized(struct thread *t, int device_handle,
                                          uint64_t phys, uint64_t pages) {
    (void)t; (void)device_handle; (void)phys; (void)pages;
    return -1;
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
    int allowed = 0;
    if (identity_ok && bar < 6 && pages &&
        pages <= UINT64_MAX / PAGE_SIZE &&
        offset_pages <= UINT64_MAX / PAGE_SIZE) {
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
    if (allowed && device->msix_table_entries) {
        uint64_t end = *phys_out + pages * PAGE_SIZE;
        uint64_t bytes = (uint64_t)device->msix_table_entries * 16U;
        uint64_t table_start = device->msix_table_phys & ~(PAGE_SIZE - 1);
        uint64_t table_end = (device->msix_table_phys + bytes +
                              PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (*phys_out < table_end && table_start < end) allowed = 0;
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
    if (irq_line >= 16) return -1;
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
    int allowed = identity_ok && line == irq_line && pin >= 1 && pin <= 4;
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
    const uint8_t valid = DMA_DEVICE_READ | DMA_DEVICE_WRITE;
    if (!permissions || (permissions & ~valid) != 0 || !pages) return -1;
    /* Serialize authorization and the hardware update against cap revocation. */
    sched_lock();
    device_t *device = device_for_dma_thread(t, device_handle);
    uint8_t required = 0;
    if (permissions & DMA_DEVICE_READ) required |= CAP_READ;
    if (permissions & DMA_DEVICE_WRITE) required |= CAP_WRITE;
    memobj_t *mo = cap_resolve_rights(t, memobj_handle, OBJ_MEMOBJ, required);
    if (!device) {
        sched_unlock();
        return -1;
    }
    /* MemoryObject alignment constrains its base, not the size of every DMA
     * subrange. A driver may map a page-aligned prefix of a 2 MiB-aligned
     * buffer; VT-d still installs ordinary 4 KiB leaves for that range. */
    if (!device->faulted && !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    if (device->faulted || !device->domain || !mo || mo->external_pages ||
        object_offset_pages > mo->pages ||
        pages > mo->pages - object_offset_pages) {
        sched_unlock();
        return -1;
    }

    if (iova_out) {
        if (address_bits < 32 || address_bits > 48) {
            sched_unlock();
            return -1;
        }
        if (!alignment_pages || alignment_pages > 512U ||
            (alignment_pages & (alignment_pages - 1U)) ||
            pages > UINT64_MAX / PAGE_SIZE) {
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
            sched_unlock();
            return -1;
        }
        if (candidate >= limit || bytes > limit - candidate) {
            sched_unlock();
            return -1;
        }
        iova = candidate;
    }

    uint8_t vtd_permissions = 0;
    if (permissions & DMA_DEVICE_READ) vtd_permissions |= VTD_DMA_READ;
    if (permissions & DMA_DEVICE_WRITE) vtd_permissions |= VTD_DMA_WRITE;
    dma_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        sched_unlock();
        return -1;
    }
    if (device_dma_mapping_retain(mo, device->owner_id, permissions, 0) < 0) {
        kfree(mapping);
        sched_unlock();
        return -1;
    }
    uint64_t phys = mo->phys + object_offset_pages * PAGE_SIZE;
    int restore_bus_master = device->bus_master_enabled;
    if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
        device_dma_mapping_release(mo, permissions);
        kfree(mapping);
        sched_unlock();
        return -1;
    }
    device->bus_master_enabled = 0;

    /* Keep the requester stopped while VT-d changes are invalidated. This
     * makes rollback safe even when a failed partial map prunes empty tables. */
    int rc = vtd_dma_map(device->domain, iova, phys, pages, vtd_permissions);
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
        vtd_flush_caches();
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
    device_t *device = device_for_dma_thread(t, device_handle);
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

        if (cut_start == map_start && cut_end == map_end) {
            *link = mapping->next;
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
    sched_lock();
    device_t *device = device_for_dma_thread(t, device_handle);
    if (device && !device->faulted &&
        !device_identity_matches(device)) {
        device_quarantine_identity_mismatch(device);
        device_unlock_and_handoff_dead(t);
        return -1;
    }
    int needs_split = 0;
    if (!device || device->faulted || !device->domain ||
        !device_dma_range_tracked(device, iova, pages, &needs_split)) {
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
    int rc = vtd_dma_unmap(device->domain, iova, pages);
    if (rc == 0) {
        device_remove_dma_records(device, iova, pages, split);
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
    if (!device) {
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
    device_t *device = cap_resolve_rights(t, device_handle, OBJ_DEVICE,
                                          CAP_READ);
    uint64_t owner_id = t->group_id ? t->group_id : t->id;
    if (!device || device->owner_id != owner_id || device->faulted ||
        !device_identity_matches(device)) return -1;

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
    if (!device || device->owner_id != owner_id || device->faulted) {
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
    if (!device || device->owner_id != owner_id || device->faulted) {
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
        vtd_domain_disable(owned->domain);
        device_release_dma_pins(owned);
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
        vtd_domain_disable(target->domain);
        device_release_dma_pins(target);
    }
}

void device_quarantine_all(void) {
    uint64_t *owners = device_quarantine_owner_scratch;
    uint32_t owner_count = 0;
    uint64_t flags = spin_lock_irqsave(&device_lease_lock);
    for (device_t *device = active_devices; device;
         device = device->next_active) {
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
    vtd_fail_closed();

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
        vtd_domain_disable(device->domain);
        device_release_dma_pins(device);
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
        uint32_t range_count = 0;
        for (dma_mapping_t *mapping = device->dma_mappings; mapping;
             mapping = mapping->next) {
            if (mapping->memobj_authority == authority &&
                (mapping->permissions & revoked_dma)) {
                if (range_count >= VTD_DOMAIN_MAX_MAPPED_PAGES)
                    kpanic("device DMA unmap batch exceeds domain page cap");
                device_dma_unmap_ranges[range_count++] =
                    (vtd_unmap_range_t){mapping->iova, mapping->pages};
            }
        }
        if (!range_count) continue;

        /* Stop new transactions before removing translations. If the PCI
         * command register cannot be cleared, detach the whole VT-d domain
         * and keep the device quarantined before releasing any pinned page. */
        if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
            device->faulted = 1;
            device->bus_master_enabled = 0;
            vtd_domain_disable(device->domain);
            device_release_dma_pins(device);
            continue;
        }
        device->bus_master_enabled = 0;

        if (vtd_dma_unmap_batch(device->domain, device_dma_unmap_ranges,
                                range_count) != 0) {
            device->faulted = 1;
            vtd_domain_disable(device->domain);
            device_release_dma_pins(device);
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
    if (pci_disable_bus_master(device->bus, device->dev, device->fn) != 0) {
        device->faulted = 1;
        device->bus_master_enabled = 0;
        vtd_domain_disable(device->domain);
        device_release_dma_pins(device);
        return;
    }
    device->bus_master_enabled = 0;
    uint32_t range_count = 0;
    for (dma_mapping_t *mapping = device->dma_mappings; mapping;
         mapping = mapping->next) {
        if (range_count >= VTD_DOMAIN_MAX_MAPPED_PAGES)
            kpanic("device DMA revoke batch exceeds domain page cap");
        device_dma_unmap_ranges[range_count++] =
            (vtd_unmap_range_t){mapping->iova, mapping->pages};
    }
    if (range_count &&
        vtd_dma_unmap_batch(device->domain, device_dma_unmap_ranges,
                            range_count) != 0) {
        device->faulted = 1;
        vtd_domain_disable(device->domain);
        device_release_dma_pins(device);
        return;
    }
    device_release_dma_pins(device);
}

void device_cap_revoke(uint8_t type, void *object, uint8_t rights) {
    if (type != OBJ_DEVICE ||
        !(rights & (CAP_WRITE | CAP_DMA)) || !object) return;
    device_t *device = object;
    device->owner_quarantine_done = 1;
    if (!(rights & CAP_WRITE)) {
        device_revoke_dma_authority(device);
        return;
    }
    /* Quarantine a still-owned requester before detaching its translation.
     * A failing PCI command update cannot expose memory: the VT-d domain is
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
    vtd_domain_disable(device->domain);
    device_release_dma_pins(device);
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
        /* Keep the requester lease until its old IOMMU context and DMA pins
         * are gone. Otherwise another driver can acquire the same BDF while
         * teardown is still detaching the previous domain. */
        vtd_domain_destroy(device->domain);
        device_release_dma_pins(device);
        device_lease_release(device);
        kfree(device);
    }
}

int device_cap_transfer_allowed(void *object, uint64_t source_group,
                                uint64_t destination_group) {
    if (!object) return 0;
    const device_t *device = object;
    return device->owner_id == source_group &&
           device->owner_id == destination_group;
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
        (permissions & DMA_DEVICE_WRITE) != 0, split);
}

static void aarch64_dma_mapping_release(memobj_t *object,
                                        uint8_t permissions) {
    memobj_dma_mapping_release(
        object, (permissions & DMA_DEVICE_WRITE) != 0);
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
        ((rights & (CAP_GRANT | CAP_DMA | CAP_INPUT)) &&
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
        ((class_register >> 8U) & 0xFFFFFFU) != 0x0C0320U)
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
        ((device->pci_class >> 8U) & 0xFFFFFFU) == 0x0C0320U &&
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
        t, device_handle, CAP_WRITE | CAP_DMA);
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
        t, device_handle, CAP_WRITE | CAP_DMA);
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
        t, device_handle, CAP_WRITE | CAP_DMA);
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
