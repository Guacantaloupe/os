#include "addrspace.h"

#include "../mm/kmalloc.h"
#include "../mm/vmm.h"
#include "../kprintf.h"
#include "memobj.h"
#include "cap.h"
#include "../sync.h"

#define ADDRSPACE_OWNER_GROUP_SLOTS 64U

typedef struct {
    uint64_t group_id;
    uint32_t address_spaces;
} addrspace_group_usage_t;

static spinlock_t addrspace_owner_lock = SPINLOCK_INIT;
static addrspace_group_usage_t addrspace_groups[ADDRSPACE_OWNER_GROUP_SLOTS];

static int addrspace_group_reserve(uint64_t group_id) {
    if (!group_id) return -1;
    uint64_t flags = spin_lock_irqsave(&addrspace_owner_lock);
    addrspace_group_usage_t *empty = 0;
    for (uint32_t i = 0; i < ADDRSPACE_OWNER_GROUP_SLOTS; ++i) {
        addrspace_group_usage_t *usage = &addrspace_groups[i];
        if (usage->group_id == group_id) {
            if (usage->address_spaces >= ADDRSPACE_GROUP_LIMIT) {
                spin_unlock_irqrestore(&addrspace_owner_lock, flags);
                return -1;
            }
            usage->address_spaces++;
            spin_unlock_irqrestore(&addrspace_owner_lock, flags);
            return 0;
        }
        if (!usage->group_id && !empty) empty = usage;
    }
    if (!empty) {
        spin_unlock_irqrestore(&addrspace_owner_lock, flags);
        return -1;
    }
    empty->group_id = group_id;
    empty->address_spaces = 1;
    spin_unlock_irqrestore(&addrspace_owner_lock, flags);
    return 0;
}

static void addrspace_group_release(uint64_t group_id) {
    uint64_t flags = spin_lock_irqsave(&addrspace_owner_lock);
    for (uint32_t i = 0; i < ADDRSPACE_OWNER_GROUP_SLOTS; ++i) {
        addrspace_group_usage_t *usage = &addrspace_groups[i];
        if (usage->group_id != group_id) continue;
        if (!usage->address_spaces)
            kpanic("addrspace group accounting underflow");
        if (--usage->address_spaces == 0) usage->group_id = 0;
        spin_unlock_irqrestore(&addrspace_owner_lock, flags);
        return;
    }
    spin_unlock_irqrestore(&addrspace_owner_lock, flags);
    kpanic("addrspace group owner missing on release");
}

addrspace_t *addrspace_create(uint64_t owner_group_id) {
    if (addrspace_group_reserve(owner_group_id) != 0) return 0;
    uint64_t root = vmm_create_addrspace();
    if (!root) {
        addrspace_group_release(owner_group_id);
        return 0;
    }
    addrspace_t *as = kmalloc(sizeof(*as));
    if (!as) {
        vmm_destroy_addrspace(root);
        addrspace_group_release(owner_group_id);
        return 0;
    }
    as->root = root;
    as->owner_group_id = owner_group_id;
    as->linux_cwd[0] = '/';
    as->linux_cwd[1] = '\0';
    as->refs = 1; /* temporary creator reference */
    as->map_count = 0;
    as->mapped_pages = 0;
    as->active_map_count = 0;
    as->active_mapped_pages = 0;
    as->thread_maps = 0;
    for (uint32_t i = 0; i < ADDRSPACE_MEMOBJ_MAP_LIMIT; ++i)
        as->maps[i] = 0;
    return as;
}

addrspace_t *addrspace_wrap_root(uint64_t owner_group_id, uint64_t root) {
    if (!root || root == vmm_kernel_pml4() ||
        addrspace_group_reserve(owner_group_id) != 0) return 0;
    addrspace_t *as = kmalloc(sizeof(*as));
    if (!as) {
        addrspace_group_release(owner_group_id);
        return 0;
    }
    as->root = root;
    as->owner_group_id = owner_group_id;
    as->linux_cwd[0] = '/';
    as->linux_cwd[1] = '\0';
    as->refs = 1; /* Initial thread's address-space ownership. */
    as->map_count = 0;
    as->mapped_pages = 0;
    as->active_map_count = 0;
    as->active_mapped_pages = 0;
    as->thread_maps = 0;
    for (uint32_t i = 0; i < ADDRSPACE_MEMOBJ_MAP_LIMIT; ++i)
        as->maps[i] = 0;
    return as;
}

int addrspace_cap_transfer_allowed(void *object, uint64_t source_group,
                                   uint64_t destination_group) {
    addrspace_t *as = object;
    return addrspace_owned_by_group(as, source_group) &&
           addrspace_owned_by_group(as, destination_group);
}

int addrspace_owned_by_group(const addrspace_t *as, uint64_t group_id) {
    return as && as->owner_group_id != 0 &&
           group_id == as->owner_group_id;
}

void addrspace_cap_acquire(uint8_t type, void *object) {
    if (type != OBJ_ADDRSPACE || !object) return;
    addrspace_t *as = object;
    if (as->refs == UINT32_MAX) kpanic("addrspace reference overflow");
    as->refs++;
}

void addrspace_cap_release(uint8_t type, void *object) {
    if (type != OBJ_ADDRSPACE || !object) return;
    addrspace_t *as = object;
    if (as->refs == 0) kpanic("addrspace reference underflow");
    if (--as->refs != 0) return;
    memobj_release_addrspace_mappings((struct addrspace *)as);
    if (as->active_map_count || as->active_mapped_pages || as->thread_maps)
        kpanic("address space released with active user mappings");
    uint64_t owner_group_id = as->owner_group_id;
    vmm_destroy_addrspace(as->root);
    kfree(as);
    addrspace_group_release(owner_group_id);
}

void addrspace_cap_revoke(struct cap *authority, uint8_t rights) {
    if (!authority || authority->type != OBJ_ADDRSPACE ||
        !(rights & CAP_WRITE)) return;
    memobj_addrspace_cap_revoke(authority, rights);
}

void addrspace_cap_move(struct cap *authority) {
    if (!authority || authority->type != OBJ_ADDRSPACE) return;
    memobj_addrspace_cap_move(authority);
}
