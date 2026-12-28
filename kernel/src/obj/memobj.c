#include "memobj.h"

#include "cap.h"
#include "device.h"
#include "addrspace.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../sched/thread.h"
#include "../string.h"
#include "../sync.h"
#include "../kprintf.h"

static spinlock_t memobj_lock = SPINLOCK_INIT;
static uint64_t memobj_system_pages;

typedef struct memobj_quota {
    uint64_t limit_pages;
    uint64_t used_pages;
    uint32_t refs;
} memobj_quota_t;

typedef struct memobj_mapping {
    memobj_t *object;
    struct thread *thread;
    struct thread_linux_process *linux_process;
    addrspace_t *addrspace;
    addrspace_t *accounting_addrspace;
    struct cap *authority;
    struct cap *addrspace_authority;
    struct memobj_mapping *next_object;
    struct memobj_mapping *next_authority;
    struct memobj_mapping *next_addrspace_authority;
    struct memobj_mapping *next_thread_as_mapping;
    uint64_t root;
    uint64_t virt;
    uint32_t pages;
    uint8_t writable;
    uint8_t executable;
    uint8_t huge;
    uint8_t linux_framebuffer;
} memobj_mapping_t;

static int memobj_unmap_record(memobj_mapping_t *mapping);

static int memobj_map_vmm(uint64_t root, uint64_t virt, uint64_t phys,
                          uint64_t pages, int writable, int huge) {
#if defined(__x86_64__)
    if (huge)
        return vmm_map_user_huge_range(root, virt, phys, pages, writable);
#else
    if (huge) return -1;
#endif
    return vmm_map_user_range(root, virt, phys, pages, writable);
}

static int memobj_unmap_vmm(uint64_t root, uint64_t virt, uint64_t pages,
                            int huge) {
#if defined(__x86_64__)
    if (huge) return vmm_unmap_user_huge_range(root, virt, pages);
#else
    if (huge) return -1;
#endif
    return vmm_unmap_user_range(root, virt, pages);
}

/* Mapping records follow the same scheduler-lock lifetime as their owning
 * thread/address-space and capability lists. This makes a global revoke a
 * stable traversal without taking cap_lock or a per-process lock. */
static void memobj_mapping_link_object(memobj_mapping_t *mapping) {
    if (!mapping || !mapping->object) kpanic("invalid memobj map record");
    mapping->next_object =
        (memobj_mapping_t *)mapping->object->mapping_records;
    mapping->object->mapping_records = (struct memobj_mapping *)mapping;
}

static void memobj_mapping_unlink_object(memobj_mapping_t *mapping) {
    if (!mapping || !mapping->object) kpanic("invalid memobj map record");
    struct memobj_mapping **link = &mapping->object->mapping_records;
    while (*link && *link != (struct memobj_mapping *)mapping)
        link = &((memobj_mapping_t *)*link)->next_object;
    if (*link != (struct memobj_mapping *)mapping)
        kpanic("memobj mapping missing from object reverse list");
    *link = mapping->next_object;
    mapping->next_object = 0;
}

static void memobj_quota_release_locked(memobj_quota_t *quota) {
    if (!quota || quota->refs == 0) kpanic("memobj quota reference underflow");
    quota->refs--;
    if (quota->refs == 0 && quota->used_pages != 0)
        kpanic("memobj quota freed with charged pages");
}

static void memobj_uncharge(uint64_t pages, memobj_quota_t *quota) {
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (memobj_system_pages < pages)
        kpanic("memobj system page accounting underflow");
    memobj_system_pages -= pages;
    int destroy_quota = 0;
    if (quota) {
        if (quota->used_pages < pages)
            kpanic("memobj broker page accounting underflow");
        quota->used_pages -= pages;
        memobj_quota_release_locked(quota);
        destroy_quota = quota->refs == 0;
    }
    spin_unlock_irqrestore(&memobj_lock, flags);
    if (destroy_quota) kfree(quota);
}

static memobj_t *memobj_create_internal(memobj_quota_t *quota,
                                        uint64_t pages,
                                        uint64_t alignment_pages) {
    if (pages == 0 || pages > MEMOBJ_MAX_OBJECT_PAGES ||
        pages > UINT64_MAX / PAGE_SIZE || !alignment_pages ||
        alignment_pages > MEMOBJ_MAX_ALIGNMENT_PAGES ||
        (alignment_pages & (alignment_pages - 1)) != 0 ||
        (alignment_pages > 1 && pages % alignment_pages != 0)) {
        return 0;
    }
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (memobj_system_pages > MEMOBJ_MAX_SYSTEM_PAGES - pages ||
        (quota && (quota->used_pages > quota->limit_pages ||
                   pages > quota->limit_pages - quota->used_pages))) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return 0;
    }
    memobj_system_pages += pages;
    if (quota) {
        quota->used_pages += pages;
        if (quota->refs == UINT32_MAX)
            kpanic("memobj quota reference overflow");
        quota->refs++; /* object lifetime owns one quota reference */
    }
    spin_unlock_irqrestore(&memobj_lock, flags);

    uint64_t phys = quota
        ? pmm_alloc_user_frames_aligned(pages, alignment_pages)
        : (alignment_pages == 1 ? pmm_alloc_frames(pages) : 0);
    if (phys == 0) {
        memobj_uncharge(pages, quota);
        return 0;
    }
    /* Broker-backed pages are cleared by the user-frame allocator. Kernel
     * created objects use the regular pool but can still be mapped to EL0. */
    if (!quota)
        memset((void *)pmm_phys_to_virt(phys), 0, pages * PAGE_SIZE);
    memobj_t *mo = kmalloc(sizeof(memobj_t));
    if (!mo) {
        pmm_free_frames(phys, pages);
        memobj_uncharge(pages, quota);
        return 0;
    }
    mo->phys = phys;
    mo->pages = pages;
    mo->alignment_pages = alignment_pages;
    mo->refs = 1; /* creator reference; cap installation consumes a new one */
    mo->writable_mappings = 0;
    mo->executable_mappings = 0;
    mo->user_mappings = 0;
    mo->dma_mappings = 0;
    mo->shared_dma_mappings = 0;
    mo->readonly_snapshot_leases = 0;
    mo->dma_owner_group_id = 0;
    mo->mapping_records = 0;
    mo->quota = (struct memobj_quota *)quota;
    mo->external_pages = 0;
    mo->writes_sealed = 0;
    mo->executable_allowed = 1;
    mo->user_mappings_blocked = 0;
    mo->firmware_metadata_valid = 0;
    mo->firmware_id = 0;
    mo->firmware_size_bytes = 0;
    memset(mo->firmware_sha256, 0, sizeof(mo->firmware_sha256));
    return mo;
}

memobj_t *memobj_create_data_only(uint64_t pages) {
    memobj_t *object = memobj_create(pages);
    if (object) object->executable_allowed = 0;
    return object;
}

memobj_t *memobj_wrap_framebuffer(uint64_t phys, uint64_t pages) {
    if (!pages || pages > MEMOBJ_MAX_OBJECT_PAGES ||
        (phys & (PAGE_SIZE - 1U)) ||
        !pmm_phys_range_is_framebuffer(phys, pages)) return 0;
    memobj_t *mo = kmalloc(sizeof(*mo));
    if (!mo) return 0;
    mo->phys = phys;
    mo->pages = pages;
    mo->alignment_pages = 1;
    mo->refs = 1;
    mo->writable_mappings = 0;
    mo->executable_mappings = 0;
    mo->user_mappings = 0;
    mo->dma_mappings = 0;
    mo->shared_dma_mappings = 0;
    mo->readonly_snapshot_leases = 0;
    mo->dma_owner_group_id = 0;
    mo->mapping_records = 0;
    mo->quota = 0;
    mo->external_pages = 1;
    mo->writes_sealed = 0;
    mo->executable_allowed = 0;
    mo->user_mappings_blocked = 0;
    mo->firmware_metadata_valid = 0;
    mo->firmware_id = 0;
    mo->firmware_size_bytes = 0;
    memset(mo->firmware_sha256, 0, sizeof(mo->firmware_sha256));
    return mo;
}

memobj_t *memobj_create(uint64_t pages) {
    return memobj_create_internal(0, pages, 1);
}

memobj_t *memobj_create_from_broker(struct memobj_quota *quota,
                                    uint64_t pages) {
    if (!quota) return 0;
    return memobj_create_internal((memobj_quota_t *)quota, pages, 1);
}

memobj_t *memobj_create_from_broker_aligned(struct memobj_quota *quota,
                                            uint64_t pages,
                                            uint64_t alignment_pages) {
    if (!quota) return 0;
    return memobj_create_internal((memobj_quota_t *)quota, pages,
                                  alignment_pages);
}

int memobj_broker_install(struct thread *t, uint64_t quota_pages) {
    if (!t) return -1;
    memobj_quota_t *quota =
        (memobj_quota_t *)memobj_broker_create(quota_pages);
    if (!quota) return -1;
    int handle = memobj_broker_install_existing(t,
                                               (struct memobj_quota *)quota);
    memobj_broker_release((struct memobj_quota *)quota);
    return handle;
}

struct memobj_quota *memobj_broker_create(uint64_t quota_pages) {
    if (quota_pages > MEMOBJ_MAX_BROKER_PAGES) return 0;
    if (quota_pages == 0) quota_pages = MEMOBJ_DEFAULT_BROKER_PAGES;
    memobj_quota_t *quota = kmalloc(sizeof(*quota));
    if (!quota) return 0;
    quota->limit_pages = quota_pages;
    quota->used_pages = 0;
    quota->refs = 1; /* manager or temporary creator reference */
    return (struct memobj_quota *)quota;
}

void memobj_broker_release(struct memobj_quota *opaque) {
    if (!opaque) return;
    memobj_quota_t *quota = (memobj_quota_t *)opaque;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    memobj_quota_release_locked(quota);
    int destroy = quota->refs == 0;
    spin_unlock_irqrestore(&memobj_lock, flags);
    if (destroy) kfree(quota);
}

int memobj_broker_install_existing(struct thread *t,
                                   struct memobj_quota *opaque) {
    return memobj_broker_install_existing_rights(t, opaque, CAP_WRITE);
}

int memobj_broker_install_existing_rights(struct thread *t,
                                          struct memobj_quota *opaque,
                                          uint8_t rights) {
    if (!t || !opaque) return -1;
    if ((rights & CAP_WRITE) == 0 ||
        (rights & (uint8_t)~(CAP_WRITE | CAP_GRANT)) != 0)
        return -1;
    memobj_quota_t *quota = (memobj_quota_t *)opaque;
    int handle = cap_install(t, OBJ_MEM_BROKER, quota, rights);
    return handle;
}

void memobj_retain(memobj_t *mo) {
    if (!mo) return;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (mo->refs == UINT32_MAX) kpanic("memobj reference overflow");
    mo->refs++;
    spin_unlock_irqrestore(&memobj_lock, flags);
}

static void memobj_release_internal(memobj_t *mo, int writable,
                                    int executable, int cpu_mapping,
                                    int dma_mapping, int readonly_snapshot,
                                    int shared_dma) {
    if (!mo) return;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (readonly_snapshot) {
        if (!mo->readonly_snapshot_leases)
            kpanic("memobj read-only snapshot accounting underflow");
        mo->readonly_snapshot_leases--;
    }
    if (writable) {
        if (!mo->writable_mappings)
            kpanic("memobj writable-mapping accounting underflow");
        mo->writable_mappings--;
    }
    if (executable) {
        if (!mo->executable_mappings)
            kpanic("memobj executable-mapping accounting underflow");
        mo->executable_mappings--;
    }
    if (cpu_mapping) {
        if (!mo->user_mappings)
            kpanic("memobj user-mapping accounting underflow");
        mo->user_mappings--;
    }
    if (dma_mapping) {
        if (!mo->dma_mappings)
            kpanic("memobj DMA-mapping accounting underflow");
        mo->dma_mappings--;
        if (!mo->dma_mappings) mo->dma_owner_group_id = 0;
    }
    if (shared_dma) {
        if (!mo->shared_dma_mappings)
            kpanic("memobj shared DMA-mapping accounting underflow");
        mo->shared_dma_mappings--;
    }
    if (mo->refs == 0) kpanic("memobj reference underflow");
    int destroy = --mo->refs == 0;
    int destroy_quota = 0;
    memobj_quota_t *quota = (memobj_quota_t *)mo->quota;
    if (destroy) {
        if (mo->writable_mappings || mo->executable_mappings ||
            mo->user_mappings || mo->dma_mappings ||
            mo->shared_dma_mappings ||
            mo->readonly_snapshot_leases || mo->mapping_records)
            kpanic("memobj destroyed with active mapping leases");
        if (!mo->external_pages) {
            if (memobj_system_pages < mo->pages)
                kpanic("memobj system page accounting underflow");
            memobj_system_pages -= mo->pages;
        }
        if (quota) {
            if (quota->used_pages < mo->pages)
                kpanic("memobj broker page accounting underflow");
            quota->used_pages -= mo->pages;
            memobj_quota_release_locked(quota);
            destroy_quota = quota->refs == 0;
        }
    }
    spin_unlock_irqrestore(&memobj_lock, flags);
    if (destroy) {
        if (!mo->external_pages) pmm_free_frames(mo->phys, mo->pages);
        kfree(mo);
    }
    if (destroy_quota) kfree(quota);
}

void memobj_release(memobj_t *mo) {
    memobj_release_internal(mo, 0, 0, 0, 0, 0, 0);
}

int memobj_mapping_acquire(memobj_t *mo, uint64_t group_id,
                           int writable, int executable) {
    if (!mo || (writable && executable)) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (!mo->refs || mo->user_mappings_blocked ||
        (mo->dma_mappings &&
         (!group_id || executable ||
          (group_id != mo->dma_owner_group_id &&
           !mo->shared_dma_mappings))) ||
        mo->user_mappings == UINT32_MAX ||
        (writable && (mo->writes_sealed || mo->executable_mappings ||
                      mo->readonly_snapshot_leases)) ||
        (executable && mo->writable_mappings) ||
        (writable && mo->writable_mappings == UINT32_MAX) ||
        (executable && mo->executable_mappings == UINT32_MAX) ||
        mo->refs == UINT32_MAX) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    mo->refs++;
    mo->user_mappings++;
    if (writable) mo->writable_mappings++;
    if (executable) mo->executable_mappings++;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return 0;
}

void memobj_mapping_release(memobj_t *mo, int writable, int executable) {
    memobj_release_internal(mo, writable, executable, 1, 0, 0, 0);
}

int memobj_block_user_mappings(memobj_t *mo) {
    if (!mo) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (!mo->refs) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    mo->user_mappings_blocked = 1U;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return 0;
}

int memobj_unblock_user_mappings(memobj_t *mo) {
    if (!mo) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    /* Caller holds sched_lock, which serializes the reverse-list check with
     * every map/unmap operation. Never reopen a partially revoked object. */
    if (!mo->refs || mo->mapping_records || mo->user_mappings) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    mo->user_mappings_blocked = 0U;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return 0;
}

int memobj_dma_mapping_acquire(memobj_t *mo, uint64_t owner_group_id,
                               int device_writes, int allow_existing,
                               int shared) {
    if (!mo || !owner_group_id ||
        (device_writes != 0 && device_writes != 1) ||
        (allow_existing != 0 && allow_existing != 1) ||
        (shared != 0 && shared != 1)) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (!mo->refs || mo->readonly_snapshot_leases ||
        (!shared && mo->user_mappings) ||
        (device_writes && mo->writes_sealed) ||
        (mo->dma_mappings &&
         (!allow_existing || mo->dma_owner_group_id != owner_group_id)) ||
        (device_writes && mo->executable_mappings) ||
        mo->dma_mappings == UINT32_MAX ||
        (shared && mo->shared_dma_mappings == UINT32_MAX) ||
        (device_writes && mo->writable_mappings == UINT32_MAX) ||
        mo->refs == UINT32_MAX) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    int first_dma_mapping = mo->dma_mappings == 0;
    if (first_dma_mapping) mo->dma_owner_group_id = owner_group_id;
    mo->refs++;
    mo->dma_mappings++;
    if (shared) mo->shared_dma_mappings++;
    if (device_writes) mo->writable_mappings++;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return first_dma_mapping;
}

void memobj_dma_mapping_release(memobj_t *mo, int device_writes, int shared) {
    memobj_release_internal(mo, device_writes, 0, 0, 1, 0, shared);
}

int memobj_seal_writes(memobj_t *mo, uint64_t owner_group_id) {
    if (!mo || !owner_group_id) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (!mo->refs || !mo->quota || mo->external_pages ||
        !mo->dma_mappings || mo->dma_owner_group_id != owner_group_id ||
        mo->writable_mappings) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    mo->writes_sealed = 1U;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return 0;
}

int memobj_readonly_snapshot_acquire(memobj_t *mo) {
    if (!mo) return -1;
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    if (!mo->refs || mo->writable_mappings || mo->dma_mappings ||
        mo->readonly_snapshot_leases == UINT32_MAX ||
        mo->refs == UINT32_MAX) {
        spin_unlock_irqrestore(&memobj_lock, flags);
        return -1;
    }
    mo->readonly_snapshot_leases++;
    mo->refs++;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return 0;
}

void memobj_readonly_snapshot_release(memobj_t *mo) {
    memobj_release_internal(mo, 0, 0, 0, 0, 1, 0);
}

void memobj_cap_acquire(uint8_t type, void *object) {
    if (type == OBJ_MEMOBJ) memobj_retain(object);
    if (type == OBJ_MEM_BROKER && object) {
        memobj_quota_t *quota = object;
        uint64_t flags = spin_lock_irqsave(&memobj_lock);
        if (quota->refs == UINT32_MAX)
            kpanic("memobj quota reference overflow");
        quota->refs++;
        spin_unlock_irqrestore(&memobj_lock, flags);
    }
}

void memobj_cap_release(uint8_t type, void *object) {
    if (type == OBJ_MEMOBJ) memobj_release(object);
    if (type == OBJ_MEM_BROKER && object) {
        memobj_quota_t *quota = object;
        uint64_t flags = spin_lock_irqsave(&memobj_lock);
        memobj_quota_release_locked(quota);
        int destroy = quota->refs == 0;
        spin_unlock_irqrestore(&memobj_lock, flags);
        if (destroy) kfree(quota);
    }
}

int memobj_map_into(struct thread *t, memobj_t *mo, uint64_t virt,
                    uint32_t map_flags, struct cap *authority) {
    const uint32_t map_write = MEMOBJ_MAP_WRITE;
    const uint32_t map_huge = MEMOBJ_MAP_HUGE;
    const uint32_t map_exec = MEMOBJ_MAP_EXEC;
    if ((map_flags & ~(map_write | map_huge | map_exec)) ||
        (map_flags & (map_write | map_exec)) == (map_write | map_exec))
        return -1;
    int writable = (map_flags & map_write) != 0;
    int executable = (map_flags & map_exec) != 0;
    int huge = (map_flags & map_huge) != 0;
#if !defined(__x86_64__)
    if (huge) return -1;
#endif
    if (huge && (executable || !mo || mo->alignment_pages < 512 ||
                 mo->pages % 512 ||
                 (virt & ((1ULL << 21) - 1)))) return -1;
    addrspace_t *accounting_as = t ? t->address_space : 0;
    if (!t || !mo || !mo->pages ||
        !authority || authority->type != OBJ_MEMOBJ || authority->obj != mo ||
        !(authority->rights & CAP_READ) ||
        (writable && !(authority->rights & CAP_WRITE)) ||
        (executable && ((authority->rights & CAP_WRITE) || mo->external_pages ||
                        !mo->executable_allowed)) ||
        t->memobj_map_count >= THREAD_MEMOBJ_MAP_LIMIT ||
        t->memobj_mapped_pages > THREAD_MEMOBJ_PAGE_LIMIT ||
        mo->pages > THREAD_MEMOBJ_PAGE_LIMIT - t->memobj_mapped_pages ||
        (accounting_as &&
         (accounting_as->active_map_count >= ADDRSPACE_TOTAL_MAP_LIMIT ||
          accounting_as->active_mapped_pages > ADDRSPACE_TOTAL_PAGE_LIMIT ||
          mo->pages > ADDRSPACE_TOTAL_PAGE_LIMIT -
                          accounting_as->active_mapped_pages)))
        return -1;
    if (writable && accounting_as) {
        for (uint32_t i = 0; i < accounting_as->map_count; ++i) {
            memobj_mapping_t *existing =
                (memobj_mapping_t *)accounting_as->maps[i];
            if (existing->object == mo && existing->executable) return -1;
        }
    }
    uint64_t group_id = t->group_id ? t->group_id : t->id;
    if (memobj_mapping_acquire(mo, group_id, writable, executable) != 0)
        return -1;
    int rc = executable
        ? vmm_map_user_exec_range(t->pml4, virt, mo->phys, mo->pages)
        : memobj_map_vmm(t->pml4, virt, mo->phys, mo->pages,
                         writable, huge);
    if (rc != 0) {
        memobj_mapping_release(mo, writable, executable);
        return rc;
    }
    memobj_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        (void)memobj_unmap_vmm(t->pml4, virt, mo->pages, huge);
        memobj_mapping_release(mo, writable, executable);
        return -1;
    }
    mapping->object = mo;
    mapping->thread = t;
    mapping->linux_process = 0;
    mapping->addrspace = 0;
    mapping->accounting_addrspace = accounting_as;
    mapping->authority = authority;
    mapping->addrspace_authority = 0;
    mapping->root = t->pml4;
    mapping->linux_framebuffer = 0;
    mapping->next_authority = authority->memobj_mappings;
    mapping->next_addrspace_authority = 0;
    mapping->next_thread_as_mapping = accounting_as
        ? (memobj_mapping_t *)accounting_as->thread_maps : 0;
    mapping->virt = virt;
    mapping->pages = (uint32_t)mo->pages;
    mapping->writable = (uint8_t)(writable != 0);
    mapping->executable = (uint8_t)(executable != 0);
    mapping->huge = (uint8_t)(huge != 0);
    memobj_mapping_link_object(mapping);
    authority->memobj_mappings = (struct memobj_mapping *)mapping;
    t->memobj_maps[t->memobj_map_count++] = (struct memobj_mapping *)mapping;
    t->memobj_mapped_pages += (uint32_t)mo->pages;
    if (accounting_as) {
        accounting_as->thread_maps = (struct memobj_mapping *)mapping;
        accounting_as->active_map_count++;
        accounting_as->active_mapped_pages += (uint32_t)mo->pages;
    }
    return 0;
}

int memobj_map_framebuffer_user(uint64_t root, memobj_t *mo, uint64_t virt,
                               struct thread_linux_process *process) {
    if (!root || !mo || !mo->external_pages || !mo->pages ||
        mo->pages > MEMOBJ_MAX_OBJECT_PAGES ||
        (virt & (PAGE_SIZE - 1U)) ||
        !pmm_phys_range_is_framebuffer(mo->phys, mo->pages))
        return -1;
    memobj_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) return -1;
    if (memobj_mapping_acquire(mo, 0, 1, 0) != 0) {
        kfree(mapping);
        return -1;
    }
    if (memobj_map_vmm(root, virt, mo->phys, mo->pages, 1, 0) != 0) {
        memobj_mapping_release(mo, 1, 0);
        kfree(mapping);
        return -1;
    }
    *mapping = (memobj_mapping_t){
        .object = mo,
        .linux_process = process,
        .root = root,
        .virt = virt,
        .pages = (uint32_t)mo->pages,
        .writable = 1U,
        .linux_framebuffer = 1U,
    };
    memobj_mapping_link_object(mapping);
    return 0;
}

int memobj_unmap_framebuffer_user(uint64_t root, memobj_t *mo,
                                  uint64_t virt) {
    if (!root || !mo || !mo->external_pages || !mo->pages ||
        (virt & (PAGE_SIZE - 1U)) ||
        !pmm_phys_range_is_framebuffer(mo->phys, mo->pages)) return -1;
    for (memobj_mapping_t *mapping = (memobj_mapping_t *)mo->mapping_records;
         mapping; mapping = mapping->next_object) {
        if (mapping->linux_framebuffer && mapping->root == root &&
            mapping->virt == virt)
            return memobj_unmap_record(mapping);
    }
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    int already_revoked = mo->user_mappings_blocked;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return already_revoked ? 0 : -1;
}

int memobj_map_into_addrspace(struct addrspace *raw_as,
                              struct cap *as_authority, memobj_t *mo,
                              struct cap *authority, uint64_t virt,
                              uint32_t map_flags) {
    const uint32_t map_write = ADDRSPACE_MAP_WRITE;
    const uint32_t map_exec = ADDRSPACE_MAP_EXEC;
    const uint32_t map_huge = ADDRSPACE_MAP_HUGE;
    if ((map_flags & ~(map_write | map_exec | map_huge)) ||
        (map_flags & (map_write | map_exec)) == (map_write | map_exec))
        return -1;
    int writable = (map_flags & map_write) != 0;
    int executable = (map_flags & map_exec) != 0;
    int huge = (map_flags & map_huge) != 0;
#if !defined(__x86_64__)
    if (huge) return -1;
#endif
    if (huge && (!mo || executable || mo->alignment_pages < 512 ||
                 mo->pages % 512 || (virt & ((1ULL << 21) - 1)))) return -1;
    addrspace_t *as = (addrspace_t *)raw_as;
    if (!as || !mo || !mo->pages || !as_authority ||
        (executable && (mo->external_pages || !mo->executable_allowed)) ||
        as_authority->type != OBJ_ADDRSPACE || as_authority->obj != as ||
        !(as_authority->rights & CAP_WRITE) || !authority ||
        authority->type != OBJ_MEMOBJ || authority->obj != mo ||
        !(authority->rights & CAP_READ) ||
        (writable && !(authority->rights & CAP_WRITE)) ||
        (executable && (authority->rights & CAP_WRITE)) ||
        as->map_count >= ADDRSPACE_MEMOBJ_MAP_LIMIT ||
        as->mapped_pages > ADDRSPACE_MEMOBJ_PAGE_LIMIT ||
        mo->pages > ADDRSPACE_MEMOBJ_PAGE_LIMIT - as->mapped_pages)
        return -1;
    if (as->active_map_count >= ADDRSPACE_TOTAL_MAP_LIMIT ||
        as->active_mapped_pages > ADDRSPACE_TOTAL_PAGE_LIMIT ||
        mo->pages > ADDRSPACE_TOTAL_PAGE_LIMIT - as->active_mapped_pages)
        return -1;
    for (uint32_t i = 0; i < as->map_count; ++i) {
        memobj_mapping_t *existing = (memobj_mapping_t *)as->maps[i];
        if (existing->object == mo &&
            ((writable && existing->executable) ||
             (executable && existing->writable))) return -1;
    }
    for (memobj_mapping_t *existing = (memobj_mapping_t *)as->thread_maps;
         existing; existing = existing->next_thread_as_mapping) {
        if (existing->object == mo &&
            ((writable && existing->executable) ||
             (executable && existing->writable))) return -1;
    }
    if (memobj_mapping_acquire(mo, as->owner_group_id, writable,
                               executable) != 0)
        return -1;
    int map_result = executable
        ? vmm_map_user_exec_range(as->root, virt, mo->phys, mo->pages)
        : memobj_map_vmm(as->root, virt, mo->phys, mo->pages,
                         writable, huge);
    if (map_result != 0) {
        memobj_mapping_release(mo, writable, executable);
        return -1;
    }
    memobj_mapping_t *mapping = kmalloc(sizeof(*mapping));
    if (!mapping) {
        (void)memobj_unmap_vmm(as->root, virt, mo->pages, huge);
        memobj_mapping_release(mo, writable, executable);
        return -1;
    }
    mapping->object = mo;
    mapping->thread = 0;
    mapping->linux_process = 0;
    mapping->addrspace = as;
    mapping->accounting_addrspace = as;
    mapping->authority = authority;
    mapping->addrspace_authority = as_authority;
    mapping->root = as->root;
    mapping->linux_framebuffer = 0;
    mapping->next_authority = authority->memobj_mappings;
    mapping->next_addrspace_authority = as_authority->addrspace_mappings;
    mapping->next_thread_as_mapping = 0;
    mapping->virt = virt;
    mapping->pages = (uint32_t)mo->pages;
    mapping->writable = (uint8_t)(writable != 0);
    mapping->executable = (uint8_t)(executable != 0);
    mapping->huge = (uint8_t)(huge != 0);
    memobj_mapping_link_object(mapping);
    authority->memobj_mappings = (struct memobj_mapping *)mapping;
    as_authority->addrspace_mappings = (struct memobj_mapping *)mapping;
    as->maps[as->map_count++] = (struct memobj_mapping *)mapping;
    as->mapped_pages += (uint32_t)mo->pages;
    as->active_map_count++;
    as->active_mapped_pages += (uint32_t)mo->pages;
    return 0;
}

int memobj_unmap_from_addrspace(struct addrspace *raw_as,
                                struct cap *as_authority, memobj_t *mo,
                                struct cap *authority, uint64_t virt) {
    addrspace_t *as = (addrspace_t *)raw_as;
    if (!as || !as_authority || !authority || !mo) return -1;
    for (uint32_t i = 0; i < as->map_count; ++i) {
        memobj_mapping_t *mapping = (memobj_mapping_t *)as->maps[i];
        if (mapping->object == mo && mapping->virt == virt &&
            mapping->authority == authority &&
            mapping->addrspace_authority == as_authority)
            return memobj_unmap_record(mapping);
    }
    return -1;
}

static int memobj_unmap_record(memobj_mapping_t *mapping) {
    struct thread *t = mapping->thread;
    struct memobj_mapping **link;
    uint64_t root = mapping->root;
    if (!root) return -1;
    int rc = memobj_unmap_vmm(root, mapping->virt, mapping->pages,
                              mapping->huge);
    if (rc != 0)
        return -1;

    if (mapping->authority) {
        link = &mapping->authority->memobj_mappings;
        while (*link && *link != (struct memobj_mapping *)mapping)
            link = &(*link)->next_authority;
        if (*link != (struct memobj_mapping *)mapping)
            kpanic("memobj mapping missing from authority list");
        *link = mapping->next_authority;
    }

    if (mapping->addrspace_authority) {
        link = (struct memobj_mapping **)&mapping->addrspace_authority->addrspace_mappings;
        while (*link && *link != (struct memobj_mapping *)mapping)
            link = &(*link)->next_addrspace_authority;
        if (*link != (struct memobj_mapping *)mapping)
            kpanic("memobj mapping missing from address-space authority list");
        *link = mapping->next_addrspace_authority;
    }

    if (t) {
        uint32_t slot = t->memobj_map_count;
        for (uint32_t i = 0; i < t->memobj_map_count; ++i) {
            if (t->memobj_maps[i] == (struct memobj_mapping *)mapping) {
                slot = i;
                break;
            }
        }
        if (slot == t->memobj_map_count)
            kpanic("memobj mapping missing from thread list");
        t->memobj_mapped_pages -= mapping->pages;
        for (uint32_t j = slot + 1; j < t->memobj_map_count; ++j)
            t->memobj_maps[j - 1] = t->memobj_maps[j];
        t->memobj_maps[--t->memobj_map_count] = 0;
        if (mapping->accounting_addrspace) {
            memobj_mapping_t **as_link = (memobj_mapping_t **)
                &mapping->accounting_addrspace->thread_maps;
            while (*as_link && *as_link != mapping)
                as_link = &(*as_link)->next_thread_as_mapping;
            if (*as_link != mapping)
                kpanic("memobj mapping missing from shared address space");
            *as_link = mapping->next_thread_as_mapping;
        }
    } else if (mapping->addrspace) {
        addrspace_t *as = mapping->addrspace;
        uint32_t slot = as->map_count;
        for (uint32_t i = 0; i < as->map_count; ++i) {
            if (as->maps[i] == (struct memobj_mapping *)mapping) {
                slot = i;
                break;
            }
        }
        if (slot == as->map_count)
            kpanic("memobj mapping missing from address-space list");
        as->mapped_pages -= mapping->pages;
        for (uint32_t j = slot + 1; j < as->map_count; ++j)
            as->maps[j - 1] = as->maps[j];
        as->maps[--as->map_count] = 0;
    } else if (!mapping->linux_framebuffer) {
        kpanic("memobj mapping has no page-table owner");
    }
    if (mapping->accounting_addrspace) {
        addrspace_t *as = mapping->accounting_addrspace;
        if (!as->active_map_count || as->active_mapped_pages < mapping->pages)
            kpanic("address-space mapping budget underflow");
        as->active_map_count--;
        as->active_mapped_pages -= mapping->pages;
    }
    memobj_mapping_unlink_object(mapping);
    if (mapping->linux_process) {
        __atomic_store_n(&mapping->linux_process->display_mapped, 0U,
                         __ATOMIC_RELEASE);
        __atomic_store_n(&mapping->linux_process->display_mapping_base, 0U,
                         __ATOMIC_RELEASE);
    }
    memobj_mapping_release(mapping->object, mapping->writable,
                           mapping->executable);
    kfree(mapping);
    return 0;
}

/* Caller holds sched_lock. The framebuffer remains blocked on partial
 * failure; a later task-context retry can continue from the remaining list. */
int memobj_revoke_all_user_mappings_locked(memobj_t *mo) {
    if (!mo || !mo->external_pages || !mo->pages ||
        !pmm_phys_range_is_framebuffer(mo->phys, mo->pages)) return -1;
    while (mo->mapping_records) {
        memobj_mapping_t *mapping =
            (memobj_mapping_t *)mo->mapping_records;
        if (memobj_unmap_record(mapping) != 0) return -1;
    }
    uint64_t flags = spin_lock_irqsave(&memobj_lock);
    int drained = mo->user_mappings == 0;
    spin_unlock_irqrestore(&memobj_lock, flags);
    return drained ? 0 : -1;
}

int memobj_unmap_from(struct thread *t, memobj_t *mo, uint64_t virt,
                      struct cap *authority) {
    if (!t || !mo || !authority) return -1;
    for (uint32_t i = 0; i < t->memobj_map_count; ++i) {
        memobj_mapping_t *mapping = (memobj_mapping_t *)t->memobj_maps[i];
        if (mapping->object == mo && mapping->virt == virt &&
            mapping->authority == authority)
            return memobj_unmap_record(mapping);
    }
    return -1;
}

void memobj_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority) return;
    device_memobj_cap_revoke(authority, rights);
    memobj_mapping_t *mapping =
        (memobj_mapping_t *)authority->memobj_mappings;
    while (mapping) {
        memobj_mapping_t *next = mapping->next_authority;
        if ((rights & CAP_READ) ||
            ((rights & CAP_WRITE) && mapping->writable)) {
            if (memobj_unmap_record(mapping) != 0)
                kpanic("failed to revoke active MemoryObject mapping");
        }
        mapping = next;
    }
}

void memobj_cap_move(struct cap *authority) {
    if (!authority) return;
    while (authority->memobj_mappings) {
        memobj_mapping_t *mapping =
            (memobj_mapping_t *)authority->memobj_mappings;
        if (memobj_unmap_record(mapping) != 0)
            kpanic("failed to move mapped MemoryObject capability");
    }
}

void memobj_addrspace_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority || !(rights & CAP_WRITE)) return;
    while (authority->addrspace_mappings) {
        memobj_mapping_t *mapping =
            (memobj_mapping_t *)authority->addrspace_mappings;
        if (memobj_unmap_record(mapping) != 0)
            kpanic("failed to revoke address-space mapping");
    }
}

void memobj_addrspace_cap_move(struct cap *authority) {
    if (!authority) return;
    while (authority->addrspace_mappings) {
        memobj_mapping_t *mapping =
            (memobj_mapping_t *)authority->addrspace_mappings;
        if (memobj_unmap_record(mapping) != 0)
            kpanic("failed to move address-space capability");
    }
}

void memobj_release_addrspace_mappings(struct addrspace *raw_as) {
    addrspace_t *as = (addrspace_t *)raw_as;
    if (!as) return;
    while (as->map_count) {
        memobj_mapping_t *mapping = (memobj_mapping_t *)as->maps[0];
        if (memobj_unmap_record(mapping) != 0)
            kpanic("failed to release address-space mappings");
    }
}

void memobj_release_thread_mappings(struct thread *t) {
    if (!t) return;
    while (t->memobj_map_count) {
        memobj_mapping_t *mapping =
            (memobj_mapping_t *)t->memobj_maps[0];
        if (memobj_unmap_record(mapping) != 0)
            kpanic("failed to release thread MemoryObject mapping");
    }
}
