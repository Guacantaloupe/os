#include "cap.h"

#include "../kprintf.h"
#include "../sched/thread.h"
#include "../sync.h"
#include "device.h"
#include "irq.h"
#include "mmio.h"
#include "memobj.h"
#include "addrspace.h"
#include "endpoint.h"

static spinlock_t cap_lock = SPINLOCK_INIT;

#define CAP_RIGHTS_ALL \
    (CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT)

static int cap_rights_valid(obj_type_t type, uint8_t rights) {
    return rights && !(rights & (uint8_t)~CAP_RIGHTS_ALL) &&
           /* IRQ ownership is tied to the driver thread watched by the
            * storm/deadline policy. Do not let IPC transfer split that
            * accountability from the hardware authority. */
           (!(type == OBJ_IRQ && (rights & CAP_GRANT))) &&
           (!(rights & CAP_INPUT) ||
            (type == OBJ_DEVICE && (rights & CAP_WRITE))) &&
           (!(type == OBJ_DEVICE && (rights & CAP_GRANT)) ||
            (rights & CAP_WRITE)) &&
           (!(rights & CAP_DMA) ||
            (type == OBJ_DEVICE && (rights & CAP_READ)));
}

typedef struct {
    cap_t *cap;
    uint8_t rights;
} cap_revoke_frame_t;

/* A capability tree can cross thread tables through IPC transfer. Keep the
 * worst-case traversal off the small per-thread kernel stack. cap_lock
 * serializes this scratch storage with every revoke/drop operation. */
#define CAP_REVOKE_STACK_CAPACITY (THREAD_TABLE_LIMIT * CAP_TABLE_SIZE)
static cap_revoke_frame_t cap_revoke_stack[CAP_REVOKE_STACK_CAPACITY];
static uint32_t cap_revoke_stack_depth;
static uint8_t cap_revoke_active;

static int cap_install_locked(struct thread *t, obj_type_t type, void *obj,
                              uint8_t rights) {
    for (uint32_t i = 0; i < CAP_TABLE_SIZE; i++) {
        if (t->cap_reserved_mask[i / 64U] & (1ULL << (i % 64U))) continue;
        if (t->caps[i].type == OBJ_NONE) {
            t->caps[i].type = (uint8_t)type;
            t->caps[i].rights = rights;
            t->caps[i].obj = obj;
            t->caps[i].owner = t;
            t->caps[i].parent = 0;
            t->caps[i].first_child = 0;
            t->caps[i].next_sibling = 0;
            t->caps[i].memobj_mappings = 0;
            t->caps[i].addrspace_mappings = 0;
            t->caps[i].mmio_mappings = 0;
            return i;
        }
    }
    return -1;
}

int cap_reserve(struct thread *t) {
    if (!t) return -1;
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    int handle = -1;
    for (uint32_t i = 0; i < CAP_TABLE_SIZE; i++) {
        uint64_t bit = 1ULL << (i % 64U);
        if ((t->cap_reserved_mask[i / 64U] & bit) ||
            t->caps[i].type != OBJ_NONE)
            continue;
        t->cap_reserved_mask[i / 64U] |= bit;
        handle = (int)i;
        break;
    }
    spin_unlock_irqrestore(&cap_lock, flags);
    return handle;
}

static void cap_unlink_locked(cap_t *c) {
    if (!c->parent) return;
    cap_t **link = &c->parent->first_child;
    while (*link && *link != c) link = &(*link)->next_sibling;
    if (*link == c) *link = c->next_sibling;
    c->parent = 0;
    c->next_sibling = 0;
}

static void cap_clear_locked(cap_t *c) {
    cap_unlink_locked(c);
    c->type = OBJ_NONE;
    c->rights = 0;
    c->obj = 0;
    c->owner = 0;
    c->parent = 0;
    c->first_child = 0;
    c->next_sibling = 0;
    c->memobj_mappings = 0;
    c->addrspace_mappings = 0;
    c->mmio_mappings = 0;
}

static void cap_revoke_tree_locked(cap_t *root, uint8_t rights) {
    if (!root) return;
    if (cap_revoke_stack_depth >= CAP_REVOKE_STACK_CAPACITY)
        kpanic("capability revoke traversal exceeds table bound");
    cap_revoke_stack[cap_revoke_stack_depth++] =
        (cap_revoke_frame_t){ root, rights };
    /* Endpoint revoke hooks can revoke a request cap while this traversal is
     * active. Queue that root for the outer loop instead of reusing the shared
     * scratch stack recursively. */
    if (cap_revoke_active) return;
    cap_revoke_active = 1U;
    while (cap_revoke_stack_depth) {
        cap_revoke_frame_t frame =
            cap_revoke_stack[--cap_revoke_stack_depth];
        cap_t *c = frame.cap;
        uint8_t removed = c->rights & frame.rights;
        /* DMA authority is independent, but a Device capability cannot keep
         * delegation/input rights after writable control is revoked, or keep
         * DMA after its required read authority is revoked. */
        if (c->type == OBJ_DEVICE && (removed & CAP_WRITE))
            removed |= c->rights & (CAP_GRANT | CAP_INPUT);
        if (c->type == OBJ_DEVICE && (removed & CAP_READ))
            removed |= c->rights & CAP_DMA;
        if (!removed) continue;

        for (cap_t *child = c->first_child; child;
             child = child->next_sibling) {
            if (cap_revoke_stack_depth >= CAP_REVOKE_STACK_CAPACITY)
                kpanic("capability revoke traversal exceeds table bound");
            cap_revoke_stack[cap_revoke_stack_depth++] =
                (cap_revoke_frame_t){ child, removed };
        }

        device_cap_revoke(c->type, c->obj, removed);
        irq_cap_revoke(c->type, c->obj, removed);
        if (c->type == OBJ_ENDPOINT)
            endpoint_cap_revoke_locked(c, removed);
        if (c->type == OBJ_MEMOBJ) memobj_cap_revoke(c, removed);
        if (c->type == OBJ_ADDRSPACE) addrspace_cap_revoke(c, removed);
        if (c->type == OBJ_MMIO) mmio_cap_revoke(c, removed);

        c->rights &= (uint8_t)~removed;
        if (c->rights == 0) {
            device_cap_release(c->type, c->obj);
            irq_cap_release(c->type, c->obj);
            if (c->type == OBJ_ENDPOINT) endpoint_cap_release(c->obj);
            memobj_cap_release(c->type, c->obj);
            addrspace_cap_release(c->type, c->obj);
            mmio_cap_release(c->type, c->obj);
            cap_clear_locked(c);
        }
    }
    cap_revoke_active = 0U;
}

int cap_install(struct thread *t, obj_type_t type, void *obj, uint8_t rights) {
    if (!t || !obj || type <= OBJ_NONE || type > OBJ_BLOCK_SNAPSHOT ||
        !cap_rights_valid(type, rights)) {
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    int handle = cap_install_locked(t, type, obj, rights);
    if (handle >= 0) {
        device_cap_acquire((uint8_t)type, obj);
        if (type == OBJ_ENDPOINT) endpoint_cap_acquire(obj);
        memobj_cap_acquire((uint8_t)type, obj);
        addrspace_cap_acquire((uint8_t)type, obj);
        mmio_cap_acquire((uint8_t)type, obj);
    }
    spin_unlock_irqrestore(&cap_lock, flags);
    return handle;
}

int cap_install_derived(struct thread *t, int parent_handle, obj_type_t type,
                        void *obj, uint8_t rights,
                        obj_type_t required_parent_type,
                        uint8_t required_parent_rights) {
    if (!t || parent_handle < 0 ||
        (uint32_t)parent_handle >= CAP_TABLE_SIZE || !obj ||
        type <= OBJ_NONE || type > OBJ_BLOCK_SNAPSHOT ||
        !cap_rights_valid(type, rights) ||
        required_parent_type <= OBJ_NONE ||
        required_parent_type > OBJ_BLOCK_SNAPSHOT ||
        !cap_rights_valid(required_parent_type, required_parent_rights))
        return -1;
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    cap_t *parent = &t->caps[parent_handle];
    if (parent->type != required_parent_type || !parent->obj ||
        (parent->rights & required_parent_rights) != required_parent_rights ||
        (rights & parent->rights) != rights) {
        spin_unlock_irqrestore(&cap_lock, flags);
        return -1;
    }
    int handle = cap_install_locked(t, type, obj, rights);
    if (handle >= 0) {
        cap_t *child = &t->caps[handle];
        child->parent = parent;
        child->next_sibling = parent->first_child;
        parent->first_child = child;
        device_cap_acquire((uint8_t)type, obj);
        if (type == OBJ_ENDPOINT) endpoint_cap_acquire(obj);
        memobj_cap_acquire((uint8_t)type, obj);
        addrspace_cap_acquire((uint8_t)type, obj);
        mmio_cap_acquire((uint8_t)type, obj);
    }
    spin_unlock_irqrestore(&cap_lock, flags);
    return handle;
}

void *cap_resolve(struct thread *t, int handle, obj_type_t expect) {
    if (!t || handle < 0 || (uint32_t)handle >= CAP_TABLE_SIZE) {
        return 0;
    }
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    cap_t *c = &t->caps[handle];
    void *obj = c->type == (uint8_t)expect ? c->obj : 0;
    spin_unlock_irqrestore(&cap_lock, flags);
    return obj;
}

void *cap_resolve_rights(struct thread *t, int handle, obj_type_t expect,
                         uint8_t required_rights) {
    if ((required_rights & (uint8_t)~CAP_RIGHTS_ALL) ||
        ((required_rights & CAP_DMA) && expect != OBJ_DEVICE) ||
        ((required_rights & CAP_INPUT) &&
         (expect != OBJ_DEVICE || !(required_rights & CAP_WRITE)))) {
        return 0;
    }
    if (!t || handle < 0 || (uint32_t)handle >= CAP_TABLE_SIZE) return 0;
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    cap_t *c = &t->caps[handle];
    void *obj = (c->type == (uint8_t)expect && c->obj &&
                 (c->rights & required_rights) == required_rights)
                    ? c->obj : 0;
    spin_unlock_irqrestore(&cap_lock, flags);
    return obj;
}

int cap_revoke(struct thread *t, int handle, uint8_t rights) {
    if (!t || handle < 0 || (uint32_t)handle >= CAP_TABLE_SIZE || rights == 0 ||
        (rights & (uint8_t)~CAP_RIGHTS_ALL) != 0) {
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    cap_t *c = &t->caps[handle];
    if (c->type == OBJ_NONE) {
        spin_unlock_irqrestore(&cap_lock, flags);
        return -1;
    }
    cap_revoke_tree_locked(c, rights);
    spin_unlock_irqrestore(&cap_lock, flags);
    return 0;
}

static int cap_revoke_derived_locked_impl(struct thread *source,
                                          int source_handle,
                                          struct thread *target,
                                          int target_handle,
                                          uint8_t rights) {
    if (!source || !target || source_handle < 0 || target_handle < 0 ||
        (uint32_t)source_handle >= CAP_TABLE_SIZE ||
        (uint32_t)target_handle >= CAP_TABLE_SIZE || !rights ||
        (rights & (uint8_t)~CAP_RIGHTS_ALL))
        return -1;
    cap_t *parent = &source->caps[source_handle];
    cap_t *child = &target->caps[target_handle];
    int matches = child->type != OBJ_NONE && child->parent == parent;
    if (matches) cap_revoke_tree_locked(child, rights);
    return matches ? 0 : -1;
}

int cap_revoke_derived(struct thread *source, int source_handle,
                       struct thread *target, int target_handle,
                       uint8_t rights) {
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    int result = cap_revoke_derived_locked_impl(
        source, source_handle, target, target_handle, rights);
    spin_unlock_irqrestore(&cap_lock, flags);
    return result;
}

int cap_revoke_derived_locked(struct thread *source, int source_handle,
                              struct thread *target, int target_handle,
                              uint8_t rights) {
    return cap_revoke_derived_locked_impl(source, source_handle, target,
                                          target_handle, rights);
}

void cap_drop_all(struct thread *t) {
    if (!t) return;
    const uint8_t all_rights = CAP_RIGHTS_ALL;
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    for (uint32_t i = 0; i < CAP_TABLE_SIZE; ++i) {
        if (t->caps[i].type != OBJ_NONE)
            cap_revoke_tree_locked(&t->caps[i], all_rights);
    }
    spin_unlock_irqrestore(&cap_lock, flags);
}

int cap_transfer(struct thread *src, struct thread *dst, int handle,
                 uint8_t rights, int move) {
    if (!src || !dst || handle < 0 || (uint32_t)handle >= CAP_TABLE_SIZE ||
        rights == 0 || (rights & (uint8_t)~CAP_RIGHTS_ALL) != 0 ||
        (move != 0 && move != 1)) {
        return -1;
    }
    uint64_t flags = spin_lock_irqsave(&cap_lock);
    cap_t *from = &src->caps[handle];
    if (from->type == OBJ_NONE || !from->obj ||
        !cap_rights_valid((obj_type_t)from->type, rights) ||
        dst->state == THREAD_DEAD ||
        (from->type == OBJ_DEVICE &&
         !device_cap_transfer_allowed(from->obj, src->group_id,
                                      dst->group_id)) ||
        (from->type == OBJ_MMIO &&
         !mmio_cap_transfer_allowed(from->obj, src->group_id,
                                    dst->group_id)) ||
        (from->type == OBJ_ADDRSPACE &&
         !addrspace_cap_transfer_allowed(from->obj, src->group_id,
                                         dst->group_id)) ||
        /* A manifest may explicitly make its Memory Broker delegable for
         * same-driver-group worker threads. Never let that quota authority
         * escape to another process group through IPC capability passing. */
        (from->type == OBJ_MEM_BROKER &&
         src->group_id != dst->group_id) ||
        (from->rights & CAP_GRANT) == 0 ||
        (rights & from->rights) != rights || (move && rights != from->rights)) {
        spin_unlock_irqrestore(&cap_lock, flags);
        return -1;
    }
    cap_t snapshot = *from;
    int new_handle = cap_install_locked(dst, (obj_type_t)snapshot.type,
                                        snapshot.obj, rights);
    if (new_handle < 0) {
        spin_unlock_irqrestore(&cap_lock, flags);
        return -1;
    }
    if (move) {
        if (snapshot.type == OBJ_MEMOBJ) memobj_cap_move(from);
        if (snapshot.type == OBJ_MEMOBJ) device_memobj_cap_move(from);
        if (snapshot.type == OBJ_MMIO) mmio_cap_move(from);
        if (snapshot.type == OBJ_ADDRSPACE) addrspace_cap_move(from);
        cap_t *to = &dst->caps[new_handle];
        to->parent = from->parent;
        to->next_sibling = from->next_sibling;
        if (from->parent) {
            cap_t **link = &from->parent->first_child;
            while (*link && *link != from) link = &(*link)->next_sibling;
            if (*link == from) *link = to;
        }
        to->first_child = from->first_child;
        to->memobj_mappings = 0;
        to->addrspace_mappings = 0;
        to->mmio_mappings = 0;
        for (cap_t *child = to->first_child; child; child = child->next_sibling)
            child->parent = to;
        from->type = OBJ_NONE;
        from->rights = 0;
        from->obj = 0;
        from->owner = 0;
        from->parent = 0;
        from->first_child = 0;
        from->next_sibling = 0;
        from->memobj_mappings = 0;
        from->addrspace_mappings = 0;
        from->mmio_mappings = 0;
    } else {
        cap_t *to = &dst->caps[new_handle];
        device_cap_acquire(to->type, to->obj);
        if (to->type == OBJ_ENDPOINT) endpoint_cap_acquire(to->obj);
        memobj_cap_acquire(to->type, to->obj);
        addrspace_cap_acquire(to->type, to->obj);
        mmio_cap_acquire(to->type, to->obj);
        to->parent = from;
        to->next_sibling = from->first_child;
        from->first_child = to;
    }
    spin_unlock_irqrestore(&cap_lock, flags);
    return new_handle;
}
