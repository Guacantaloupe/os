#include "mmio.h"

#include "cap.h"
#include "addrspace.h"
#include "device.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../kprintf.h"
#include "../sched/thread.h"
#include "../sync.h"

#define MMIO_MAX_OBJECT_PAGES 4096U
#define MMIO_PROTECTED_RANGE_LIMIT 32U

typedef struct {
    uint64_t start;
    uint64_t end;
} mmio_protected_range_t;

static mmio_protected_range_t protected_ranges[MMIO_PROTECTED_RANGE_LIMIT];
static uint32_t protected_range_count;
static spinlock_t protected_range_lock = SPINLOCK_INIT;

typedef struct mmio_object {
    uint64_t phys;
    uint64_t pages;
    uint32_t refs;
    uint32_t writable_mappings;
    void *device_owner;
    struct mmio_object *next;
} mmio_object_t;

static spinlock_t mmio_lock = SPINLOCK_INIT;
static mmio_object_t *mmio_objects;

#define MMIO_KERNEL_BAR_PAGE_PIN_LIMIT 64U
typedef struct {
    uint64_t phys;
    uint64_t virt;
    void *device_owner;
    mmio_object_t *pin;
    uint8_t writable;
} mmio_kernel_bar_page_pin_t;

/* vmm_map_mmio_try() installs permanent supervisor kernel mappings. Keep the
 * corresponding MMIO-object pin for the lifetime of those mappings so a later
 * protected-range registration cannot race or invalidate their classification. */
static mmio_kernel_bar_page_pin_t
    mmio_kernel_bar_page_pins[MMIO_KERNEL_BAR_PAGE_PIN_LIMIT];
static spinlock_t mmio_kernel_bar_page_lock = SPINLOCK_INIT;

int mmio_protect_phys_range(uint64_t phys, uint64_t pages) {
    if (!pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return -1;
    uint64_t start = phys;
    uint64_t end = phys + pages * PAGE_SIZE;
    uint64_t flags = spin_lock_irqsave(&protected_range_lock);
    /* Protect atomically against an already-issued user MMIO capability.
     * mmio_create takes the same locks in this order before publishing. */
    uint64_t mmio_flags = spin_lock_irqsave(&mmio_lock);
    for (mmio_object_t *active = mmio_objects; active; active = active->next) {
        uint64_t active_end = active->phys + active->pages * PAGE_SIZE;
        if (start < active_end && active->phys < end) {
            spin_unlock_irqrestore(&mmio_lock, mmio_flags);
            spin_unlock_irqrestore(&protected_range_lock, flags);
            return -1;
        }
    }
    spin_unlock_irqrestore(&mmio_lock, mmio_flags);
    /* Merge transitively: a new range can bridge ranges registered earlier.
     * Keep this table canonical so fragmented firmware mappings cannot
     * exhaust the fixed protection-range limit. */
    for (uint32_t i = 0; i < protected_range_count;) {
        mmio_protected_range_t *range = &protected_ranges[i];
        if (start <= range->end && range->start <= end) {
            if (range->start < start) start = range->start;
            if (range->end > end) end = range->end;
            protected_ranges[i] = protected_ranges[--protected_range_count];
            i = 0; /* Expanded bounds may now overlap an earlier range. */
            continue;
        }
        ++i;
    }
    if (protected_range_count >= MMIO_PROTECTED_RANGE_LIMIT) {
        spin_unlock_irqrestore(&protected_range_lock, flags);
        return -1;
    }
    protected_ranges[protected_range_count].start = start;
    protected_ranges[protected_range_count].end = end;
    protected_range_count++;
    spin_unlock_irqrestore(&protected_range_lock, flags);
    return 0;
}

static int mmio_range_is_protected(uint64_t phys, uint64_t pages) {
    uint64_t end = phys + pages * PAGE_SIZE;
    int protected = 0;
    uint64_t flags = spin_lock_irqsave(&protected_range_lock);
    for (uint32_t i = 0; i < protected_range_count; ++i) {
        if (phys < protected_ranges[i].end &&
            protected_ranges[i].start < end) {
            protected = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&protected_range_lock, flags);
    return protected;
}

typedef struct mmio_mapping {
    mmio_object_t *object;
    struct thread *thread;
    struct addrspace *accounting_addrspace;
    struct cap *authority;
    struct mmio_mapping *next_authority;
    uint64_t virt;
    uint64_t offset_pages;
    uint32_t pages;
    uint8_t writable;
} mmio_mapping_t;

static void mmio_retain(mmio_object_t *object) {
    uint64_t flags = spin_lock_irqsave(&mmio_lock);
    if (object->refs == UINT32_MAX) kpanic("MMIO reference overflow");
    object->refs++;
    spin_unlock_irqrestore(&mmio_lock, flags);
}

static void mmio_release(mmio_object_t *object) {
    if (!object) return;
    uint64_t flags = spin_lock_irqsave(&mmio_lock);
    if (!object->refs) kpanic("MMIO reference underflow");
    int destroy = --object->refs == 0;
    if (destroy) {
        mmio_object_t **link = &mmio_objects;
        while (*link && *link != object) link = &(*link)->next;
        if (*link != object) kpanic("MMIO object missing from lease list");
        *link = object->next;
        object->next = 0;
    }
    spin_unlock_irqrestore(&mmio_lock, flags);
    if (destroy) kfree(object);
}

static mmio_object_t *mmio_create(uint64_t phys, uint64_t pages,
                                  uint8_t rights, void *device_owner,
                                  int allow_protected_platform_range) {
    const uint8_t valid_rights = CAP_READ | CAP_WRITE | CAP_GRANT;
    if (!(rights & CAP_READ) || (rights & ~valid_rights) || !pages ||
        pages > MMIO_MAX_OBJECT_PAGES || (phys & (PAGE_SIZE - 1)) ||
        phys < 0x100000ULL ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) {
        kprintf("MMIO: rejected invalid request phys=%lx pages=%lu rights=%x\n",
                phys, pages, (uint64_t)rights);
        return 0;
    }
    if (!allow_protected_platform_range &&
        mmio_range_is_protected(phys, pages)) {
        kprintf("MMIO: rejected protected range %lx pages=%lu\n", phys,
                pages);
        return 0;
    }
    /* PCI BARs can occupy an unclassified firmware aperture rather than a
     * Limine RESERVED entry. The caller is the trusted driver manager and
     * must first validate the exact PCI BAR or platform-device range. Keep
     * rejecting ranges that overlap RAM or another non-MMIO memmap region. */
    if (!pmm_phys_range_is_reserved(phys, pages) &&
        !pmm_phys_range_is_device_mmio(phys, pages)) {
        kprintf("MMIO: rejected RAM/firmware range %lx pages=%lu\n", phys,
                pages);
        return 0;
    }

    mmio_object_t *object = kmalloc(sizeof(*object));
    if (!object) {
        kprintf("MMIO: object allocation failed phys=%lx pages=%lu\n",
                phys, pages);
        return 0;
    }
    object->phys = phys;
    object->pages = pages;
    object->refs = 1;
    object->writable_mappings = 0U;
    object->device_owner = device_owner;
    object->next = 0;

    uint64_t protected_flags =
        spin_lock_irqsave(&protected_range_lock);
    uint64_t end = phys + pages * PAGE_SIZE;
    for (uint32_t i = 0; i < protected_range_count; ++i) {
        if (!allow_protected_platform_range &&
            phys < protected_ranges[i].end &&
            protected_ranges[i].start < end) {
            kprintf("MMIO: range became protected before publish phys=%lx pages=%lu protected=%lx..%lx\n",
                    phys, pages, protected_ranges[i].start,
                    protected_ranges[i].end);
            spin_unlock_irqrestore(&protected_range_lock, protected_flags);
            kfree(object);
            return 0;
        }
    }
    uint64_t flags = spin_lock_irqsave(&mmio_lock);
    for (mmio_object_t *active = mmio_objects; active;
         active = active->next) {
        uint64_t active_end = active->phys + active->pages * PAGE_SIZE;
        if (active->device_owner != device_owner && phys < active_end &&
            active->phys < end) {
            kprintf("MMIO: active device lease overlap phys=%lx pages=%lu active=%lx pages=%lu\n",
                    phys, pages, active->phys, active->pages);
            spin_unlock_irqrestore(&mmio_lock, flags);
            spin_unlock_irqrestore(&protected_range_lock, protected_flags);
            kfree(object);
            return 0;
        }
    }
    object->next = mmio_objects;
    mmio_objects = object;
    spin_unlock_irqrestore(&mmio_lock, flags);
    spin_unlock_irqrestore(&protected_range_lock, protected_flags);
    return object;
}

uint64_t mmio_kernel_map_device_bar_page(void *device_owner,
                                         uint64_t phys_page, int writable) {
    if (!device_owner || phys_page < 0x100000ULL ||
        (phys_page & (PAGE_SIZE - 1U)) ||
        phys_page > UINT64_MAX - PAGE_SIZE ||
        (writable != 0 && writable != 1))
        return 0U;

    uint64_t flags = spin_lock_irqsave(&mmio_kernel_bar_page_lock);
    uint32_t free_slot = MMIO_KERNEL_BAR_PAGE_PIN_LIMIT;
    for (uint32_t i = 0U; i < MMIO_KERNEL_BAR_PAGE_PIN_LIMIT; ++i) {
        mmio_kernel_bar_page_pin_t *pin = &mmio_kernel_bar_page_pins[i];
        if (!pin->pin) {
            if (free_slot == MMIO_KERNEL_BAR_PAGE_PIN_LIMIT) free_slot = i;
            continue;
        }
        const uint64_t pin_end = pin->phys + PAGE_SIZE;
        const uint64_t page_end = phys_page + PAGE_SIZE;
        if (phys_page < pin_end && pin->phys < page_end) {
            if (pin->phys == phys_page &&
                pin->device_owner == device_owner &&
                pin->writable == (uint8_t)writable) {
                const uint64_t virt = pin->virt;
                spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
                return virt;
            }
            spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
            return 0U;
        }
    }
    if (free_slot == MMIO_KERNEL_BAR_PAGE_PIN_LIMIT) {
        spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
        return 0U;
    }

    /* mmio_create() atomically checks the PMM map and protected MMIO ranges,
     * then publishes a pin that prevents a later protected-range race. */
    mmio_object_t *pin = mmio_create(phys_page, 1U, CAP_READ,
                                     device_owner, 0);
    if (!pin) {
        spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
        return 0U;
    }
#if defined(__x86_64__)
    const uint64_t virt = writable
        ? vmm_map_mmio_try(phys_page, PAGE_SIZE)
        : vmm_map_mmio_readonly_try(phys_page, PAGE_SIZE);
#else
    /* AArch64 currently has no read-only kernel-MMIO mapper. The mapping
     * remains supervisor-only and is never exposed through a user cap. */
    const uint64_t virt = vmm_map_mmio_try(phys_page, PAGE_SIZE);
#endif
    if (!virt) {
        mmio_release(pin);
        spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
        return 0U;
    }
    mmio_kernel_bar_page_pins[free_slot] = (mmio_kernel_bar_page_pin_t){
        .phys = phys_page,
        .virt = virt,
        .device_owner = device_owner,
        .pin = pin,
        .writable = (uint8_t)writable,
    };
    spin_unlock_irqrestore(&mmio_kernel_bar_page_lock, flags);
    return virt;
}

static int mmio_cap_install_internal(struct thread *t, int device_handle,
                                     uint64_t phys, uint64_t pages,
                                     uint8_t rights,
                                     int allow_protected_platform_range) {
    if (!t || device_handle < 0 ||
        device_handle >= (int)CAP_TABLE_SIZE) return -1;
    void *device_owner = cap_resolve_rights(
        t, device_handle, OBJ_DEVICE, CAP_READ | CAP_WRITE | CAP_GRANT);
    kprintf("MMIO: install parent=%d phys=%lx pages=%lu platform-exception=%u owner=%lx group=%lu thread=%lu\n",
            device_handle, phys, pages,
            (uint64_t)(allow_protected_platform_range != 0),
            (uint64_t)(uintptr_t)device_owner,
            t->group_id, t->id);
    if (!device_owner ||
        !device_cap_transfer_allowed(device_owner, t->group_id,
                                     t->group_id)) {
        kprintf("MMIO: parent Device authority invalid handle=%d phys=%lx\n",
                device_handle, phys);
        return -1;
    }
    kprintf("MMIO: Device authority accepted phys=%lx\n", phys);
    mmio_object_t *object = mmio_create(phys, pages, rights, device_owner,
                                        allow_protected_platform_range);
    if (!object) {
        kprintf("MMIO: object creation failed phys=%lx\n", phys);
        return -1;
    }
    kprintf("MMIO: object created phys=%lx\n", phys);
    int handle = cap_install_derived(t, device_handle, OBJ_MMIO, object, rights,
                                     OBJ_DEVICE,
                                     CAP_READ | CAP_WRITE | CAP_GRANT);
    if (handle < 0)
        kprintf("MMIO: derived capability install failed parent=%d phys=%lx pages=%lu rights=%x\n",
                device_handle, phys, pages, (uint64_t)rights);
    mmio_release(object);
    kprintf("MMIO: install finished parent=%d phys=%lx handle=%d\n",
            device_handle, phys, handle);
    return handle;
}

int mmio_cap_install_for_device(struct thread *t, int device_handle,
                                uint64_t phys, uint64_t pages,
                                uint8_t rights) {
    return mmio_cap_install_internal(t, device_handle, phys, pages, rights,
                                     0);
}

int mmio_cap_install_for_platform_device(struct thread *t, int device_handle,
                                         uint64_t phys, uint64_t pages,
                                         uint8_t rights) {
    if (device_platform_mmio_range_authorized(t, device_handle, phys,
                                              pages) != 0)
        return -1;
    return mmio_cap_install_internal(t, device_handle, phys, pages, rights,
                                     1);
}

void mmio_cap_acquire(uint8_t type, void *object) {
    if (type == OBJ_MMIO) mmio_retain(object);
}

void mmio_cap_release(uint8_t type, void *object) {
    if (type == OBJ_MMIO) mmio_release(object);
}

int mmio_cap_transfer_allowed(void *raw_object, uint64_t source_group,
                              uint64_t destination_group) {
    if (!raw_object) return 0;
    mmio_object_t *object = raw_object;
    return device_cap_transfer_allowed(object->device_owner, source_group,
                                       destination_group);
}

static int mmio_unmap_record(mmio_mapping_t *mapping) {
    struct thread *t = mapping->thread;
    if (vmm_unmap_user_range(t->pml4, mapping->virt, mapping->pages) != 0)
        return -1;

    struct mmio_mapping **link = &mapping->authority->mmio_mappings;
    while (*link && *link != (struct mmio_mapping *)mapping)
        link = &(*link)->next_authority;
    if (*link != (struct mmio_mapping *)mapping)
        kpanic("MMIO mapping missing from authority list");
    *link = mapping->next_authority;

    uint32_t slot = t->mmio_map_count;
    for (uint32_t i = 0; i < t->mmio_map_count; ++i) {
        if (t->mmio_maps[i] == (struct mmio_mapping *)mapping) {
            slot = i;
            break;
        }
    }
    if (slot == t->mmio_map_count)
        kpanic("MMIO mapping missing from thread list");
    t->mmio_mapped_pages -= mapping->pages;
    for (uint32_t j = slot + 1; j < t->mmio_map_count; ++j)
        t->mmio_maps[j - 1] = t->mmio_maps[j];
    t->mmio_maps[--t->mmio_map_count] = 0;
    if (mapping->accounting_addrspace) {
        struct addrspace *as = mapping->accounting_addrspace;
        if (!as->active_map_count || as->active_mapped_pages < mapping->pages)
            kpanic("address-space MMIO budget underflow");
        as->active_map_count--;
        as->active_mapped_pages -= mapping->pages;
    }
    if (mapping->writable) {
        uint64_t flags = spin_lock_irqsave(&mmio_lock);
        if (!mapping->object->writable_mappings)
            kpanic("MMIO writable mapping count underflow");
        mapping->object->writable_mappings--;
        spin_unlock_irqrestore(&mmio_lock, flags);
    }
    mmio_release(mapping->object);
    kfree(mapping);
    return 0;
}

int mmio_device_has_writable_mappings(void *device_owner) {
    if (!device_owner) return 1;
    int found = 0;
    uint64_t flags = spin_lock_irqsave(&mmio_lock);
    for (mmio_object_t *object = mmio_objects; object;
         object = object->next) {
        if (object->device_owner == device_owner &&
            object->writable_mappings) {
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&mmio_lock, flags);
    return found;
}

int mmio_map_into(struct thread *t, void *raw_object, struct cap *authority,
                  uint64_t virt, uint64_t offset_pages, uint64_t pages,
                  int writable) {
    mmio_object_t *object = raw_object;
    struct addrspace *accounting_as = t ? t->address_space : 0;
    if (!t || !object || !authority || authority->type != OBJ_MMIO ||
        authority->obj != object || !(authority->rights & CAP_READ) ||
        !device_cap_transfer_allowed(object->device_owner, t->group_id,
                                     t->group_id) ||
        !device_mmio_user_mapping_allowed(object->device_owner, writable) ||
        (writable && !(authority->rights & CAP_WRITE)) || !pages ||
        offset_pages > object->pages || pages > object->pages - offset_pages ||
        pages > UINT32_MAX || t->mmio_map_count >= THREAD_MMIO_MAP_LIMIT ||
        t->mmio_mapped_pages > THREAD_MMIO_PAGE_LIMIT ||
        pages > THREAD_MMIO_PAGE_LIMIT - t->mmio_mapped_pages ||
        (accounting_as &&
         (accounting_as->active_map_count >= ADDRSPACE_TOTAL_MAP_LIMIT ||
          accounting_as->active_mapped_pages > ADDRSPACE_TOTAL_PAGE_LIMIT ||
          pages > ADDRSPACE_TOTAL_PAGE_LIMIT -
                      accounting_as->active_mapped_pages))) return -1;

    int rc = vmm_map_user_mmio_range(t->pml4, virt,
                                     object->phys + offset_pages * PAGE_SIZE,
                                     pages, writable);
    if (rc != 0) return rc;
    mmio_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        (void)vmm_unmap_user_range(t->pml4, virt, pages);
        return -1;
    }
    mapping->object = object;
    mapping->thread = t;
    mapping->accounting_addrspace = accounting_as;
    mapping->authority = authority;
    mapping->next_authority = authority->mmio_mappings;
    mapping->virt = virt;
    mapping->offset_pages = offset_pages;
    mapping->pages = (uint32_t)pages;
    mapping->writable = (uint8_t)(writable != 0);
    if (mapping->writable) {
        uint64_t flags = spin_lock_irqsave(&mmio_lock);
        if (object->writable_mappings == UINT32_MAX) {
            spin_unlock_irqrestore(&mmio_lock, flags);
            (void)vmm_unmap_user_range(t->pml4, virt, pages);
            kfree(mapping);
            return -1;
        }
        object->writable_mappings++;
        spin_unlock_irqrestore(&mmio_lock, flags);
    }
    authority->mmio_mappings = (struct mmio_mapping *)mapping;
    mmio_retain(object);
    t->mmio_maps[t->mmio_map_count++] = (struct mmio_mapping *)mapping;
    t->mmio_mapped_pages += (uint32_t)pages;
    if (accounting_as) {
        accounting_as->active_map_count++;
        accounting_as->active_mapped_pages += (uint32_t)pages;
    }
    return 0;
}

int mmio_unmap_from(struct thread *t, void *raw_object, struct cap *authority,
                    uint64_t virt) {
    mmio_object_t *object = raw_object;
    if (!t || !object || !authority) return -1;
    for (uint32_t i = 0; i < t->mmio_map_count; ++i) {
        mmio_mapping_t *mapping = (mmio_mapping_t *)t->mmio_maps[i];
        if (mapping->object == object && mapping->authority == authority &&
            mapping->virt == virt) return mmio_unmap_record(mapping);
    }
    return -1;
}

void mmio_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority) return;
    mmio_mapping_t *mapping = (mmio_mapping_t *)authority->mmio_mappings;
    while (mapping) {
        mmio_mapping_t *next = mapping->next_authority;
        if ((rights & CAP_READ) ||
            ((rights & CAP_WRITE) && mapping->writable)) {
            if (mmio_unmap_record(mapping) != 0)
                kpanic("failed to revoke active MMIO mapping");
        }
        mapping = next;
    }
}

void mmio_cap_move(struct cap *authority) {
    if (!authority) return;
    while (authority->mmio_mappings) {
        mmio_mapping_t *mapping =
            (mmio_mapping_t *)authority->mmio_mappings;
        if (mmio_unmap_record(mapping) != 0)
            kpanic("failed to move mapped MMIO capability");
    }
}

void mmio_release_thread_mappings(struct thread *t) {
    if (!t) return;
    if (t->address_space) {
        while (t->mmio_map_count) {
            mmio_mapping_t *mapping =
                (mmio_mapping_t *)t->mmio_maps[0];
            if (mmio_unmap_record(mapping) != 0)
                kpanic("failed to release shared-address-space MMIO mapping");
        }
        return;
    }
    for (uint32_t i = 0; i < t->mmio_map_count; ++i) {
        mmio_mapping_t *mapping = (mmio_mapping_t *)t->mmio_maps[i];
        struct mmio_mapping **link = &mapping->authority->mmio_mappings;
        while (*link && *link != (struct mmio_mapping *)mapping)
            link = &(*link)->next_authority;
        if (*link == (struct mmio_mapping *)mapping)
            *link = mapping->next_authority;
        if (mapping->writable) {
            uint64_t flags = spin_lock_irqsave(&mmio_lock);
            if (!mapping->object->writable_mappings)
                kpanic("MMIO writable mapping count underflow");
            mapping->object->writable_mappings--;
            spin_unlock_irqrestore(&mmio_lock, flags);
        }
        mmio_release(mapping->object);
        kfree(mapping);
        t->mmio_maps[i] = 0;
    }
    t->mmio_map_count = 0;
    t->mmio_mapped_pages = 0;
}
