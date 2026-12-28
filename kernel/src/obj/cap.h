#ifndef KERNEL_CAP_H
#define KERNEL_CAP_H

#include <stdint.h>

#include "../../include/abi/syscall.h"

/* Capability model (see docs/design.md §2): holding a capability is the
 * only form of authority. Handles are indices into a thread's cap table. */

typedef enum {
    OBJ_NONE = 0,
    OBJ_ENDPOINT,
    OBJ_THREAD,
    OBJ_MEMOBJ,
    OBJ_IRQ,
    OBJ_ADDRSPACE,
    OBJ_DEVICE,
    OBJ_MEM_BROKER,
    OBJ_DRIVER_MANAGER,
    OBJ_MMIO,
    OBJ_BLOCK_SNAPSHOT,
} obj_type_t;

struct thread;

typedef struct cap {
    uint8_t type;  /* obj_type_t */
    uint8_t rights;
    void *obj;
    struct thread *owner;
    struct cap *parent;
    struct cap *first_child;
    struct cap *next_sibling;
    struct memobj_mapping *memobj_mappings;
    struct memobj_mapping *addrspace_mappings;
    struct mmio_mapping *mmio_mappings;
} cap_t;

#define CAP_TABLE_SIZE CAP_HANDLE_LIMIT
#define CAP_RESERVED_MASK_WORDS ((CAP_TABLE_SIZE + 63U) / 64U)

/* Install a capability into a thread's table. Returns handle or -1. */
int cap_install(struct thread *t, obj_type_t type, void *obj, uint8_t rights);
/* Reserve the next free handle index without installing authority. Later
 * cap_install calls skip reserved indices. Returns the reserved index or -1. */
int cap_reserve(struct thread *t);
/* Trusted kernel-only cross-type resource delegation. `parent_handle` must
 * carry GRANT; revoking it cascades into the installed child capability. */
int cap_install_derived(struct thread *t, int parent_handle, obj_type_t type,
                        void *obj, uint8_t rights,
                        obj_type_t required_parent_type,
                        uint8_t required_parent_rights);

/* Resolve a handle, checking the expected object type. NULL on failure.
 * The result is a borrowed object pointer: it is safe only while the caller
 * holds the scheduler lock to exclude capability revocation/transfer, or
 * after retaining the object through its type-specific retain operation
 * before dropping that lock. */
void *cap_resolve(struct thread *t, int handle, obj_type_t expect);
void *cap_resolve_rights(struct thread *t, int handle, obj_type_t expect,
                         uint8_t required_rights);

/* Caller holds the scheduler lock. Drop authority from this handle and
 * propagate the same rights revocation to every derived capability. */
int cap_revoke(struct thread *t, int handle, uint8_t rights);
/* Revoke a non-moved IPC descendant only when it still derives from the
 * supplied source capability. Caller holds the scheduler lock. */
int cap_revoke_derived(struct thread *source, int source_handle,
                       struct thread *target, int target_handle,
                       uint8_t rights);
/* Variant for endpoint revocation hooks that already hold both locks. */
int cap_revoke_derived_locked(struct thread *source, int source_handle,
                              struct thread *target, int target_handle,
                              uint8_t rights);
/* Caller holds the scheduler lock. Revoke all handles owned by a thread
 * before its storage is reclaimed. */
void cap_drop_all(struct thread *t);

/* Transfer a grantable capability to another thread with a rights subset.
 * `move` consumes the source handle; returns the destination handle. Caller
 * holds the scheduler lock so the source cannot be revoked concurrently and
 * endpoint waiter/caller state remains in the same serialization domain. */
int cap_transfer(struct thread *src, struct thread *dst, int handle,
                 uint8_t rights, int move);

#endif
