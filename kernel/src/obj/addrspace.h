#ifndef KERNEL_ADDRSPACE_H
#define KERNEL_ADDRSPACE_H

#include <stdint.h>

#define ADDRSPACE_MEMOBJ_MAP_LIMIT 64U
#define ADDRSPACE_MEMOBJ_PAGE_LIMIT 32768U
#define ADDRSPACE_TOTAL_MAP_LIMIT 64U
#define ADDRSPACE_TOTAL_PAGE_LIMIT 32768U
#define ADDRSPACE_GROUP_LIMIT 8U

struct cap;
struct memobj_mapping;

typedef struct addrspace {
    uint64_t root;
    uint64_t owner_group_id;
    char linux_cwd[4096];
    uint32_t refs;
    uint32_t map_count;
    uint32_t mapped_pages;
    uint32_t active_map_count;
    uint32_t active_mapped_pages;
    struct memobj_mapping *maps[ADDRSPACE_MEMOBJ_MAP_LIMIT];
    struct memobj_mapping *thread_maps;
} addrspace_t;

addrspace_t *addrspace_create(uint64_t owner_group_id);
/* Wrap an existing root page table in managed ownership. On failure, caller
 * retains ownership of `root`; on success the returned object owns it. */
addrspace_t *addrspace_wrap_root(uint64_t owner_group_id, uint64_t root);
int addrspace_owned_by_group(const addrspace_t *as, uint64_t group_id);
int addrspace_cap_transfer_allowed(void *object, uint64_t source_group,
                                   uint64_t destination_group);
void addrspace_cap_acquire(uint8_t type, void *object);
void addrspace_cap_release(uint8_t type, void *object);
void addrspace_cap_revoke(struct cap *authority, uint8_t rights);
void addrspace_cap_move(struct cap *authority);

#endif
