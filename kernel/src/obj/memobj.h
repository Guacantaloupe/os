#ifndef KERNEL_MEMOBJ_H
#define KERNEL_MEMOBJ_H

#include <stdint.h>

struct thread;
struct cap;
struct addrspace;
struct memobj_mapping;
struct memobj_quota;
struct thread_linux_process;

/* MemoryObject: a bundle of physical frames that can be mapped into
 * address spaces. The zero-copy primitive (docs/design.md §5): bulk data
 * never travels through IPC, only MemoryObject grants do. */

typedef struct memobj {
    uint64_t phys;
    uint64_t pages;
    uint64_t alignment_pages;
    uint32_t refs;
    uint32_t writable_mappings;
    uint32_t executable_mappings;
    uint32_t user_mappings;
    uint32_t dma_mappings;
    /* Subset of dma_mappings that opted into coherent CPU/device sharing. */
    uint32_t shared_dma_mappings;
    uint32_t readonly_snapshot_leases;
    uint64_t dma_owner_group_id;
    /* User mappings are reverse-indexed for system-wide revocation. The list
     * is mutated only while holding the scheduler lock. */
    struct memobj_mapping *mapping_records;
    struct memobj_quota *quota;
    uint8_t external_pages;
    /* Monotonic object-wide write seal. Writable CPU aliases and device-write
     * DMA mappings are permanently rejected once set. */
    uint8_t writes_sealed;
    /* Kernel-created input blobs can be permanently data-only. */
    uint8_t executable_allowed;
    uint8_t user_mappings_blocked;
    /* Present only on immutable manifest-installed firmware_blob objects.
     * Metadata is stored with the MemoryObject so it follows valid capability
     * moves and disappears with the final object reference. */
    uint8_t firmware_metadata_valid;
    uint32_t firmware_id;
    uint64_t firmware_size_bytes;
    uint8_t firmware_sha256[32];
} memobj_t;

#define MEMOBJ_MAX_OBJECT_PAGES 32768U /* 128 MiB per contiguous object */
#define MEMOBJ_MAX_SYSTEM_PAGES 131072U /* 512 MiB shared broker budget */
#define MEMOBJ_DEFAULT_BROKER_PAGES 1024U
#define MEMOBJ_MAX_BROKER_PAGES 131072U /* explicit per-broker upper bound */
#define MEMOBJ_MAX_ALIGNMENT_PAGES 512U

memobj_t *memobj_create(uint64_t pages);
memobj_t *memobj_create_data_only(uint64_t pages);
memobj_t *memobj_create_from_broker(struct memobj_quota *quota,
                                    uint64_t pages);
memobj_t *memobj_create_from_broker_aligned(struct memobj_quota *quota,
                                            uint64_t pages,
                                            uint64_t alignment_pages);
memobj_t *memobj_wrap_framebuffer(uint64_t phys, uint64_t pages);
void memobj_retain(memobj_t *mo);
void memobj_release(memobj_t *mo);
/* User/address-space mapping leases enforce W^X. While DMA is active, CPU maps
 * are allowed in the DMA lease's owning driver group; executable aliases remain
 * excluded. A DMA mapping explicitly marked shared additionally allows
 * non-executable CPU mappings from the object's other holder groups. New
 * non-shared DMA maps require all tracked user mappings removed and bind the
 * object to one group; a shared DMA map may coexist with user mappings and
 * record splits retain that state until every shared fragment is released. */
int memobj_mapping_acquire(memobj_t *mo, uint64_t group_id,
                           int writable, int executable);
void memobj_mapping_release(memobj_t *mo, int writable, int executable);
/* Returns 1 for a new DMA lease, 0 only when retaining a split record for an
 * existing lease, and -1 if user mappings, another DMA map, or limits block it. */
int memobj_dma_mapping_acquire(memobj_t *mo, uint64_t owner_group_id,
                              int device_writes, int allow_existing,
                              int shared);
void memobj_dma_mapping_release(memobj_t *mo, int device_writes, int shared);
/* Permanently seal a broker-backed MemoryObject after its owning driver group
 * has installed a DMA lease and removed every writable mapping. */
int memobj_seal_writes(memobj_t *mo, uint64_t owner_group_id);
/* Pin an object's frames for a read-only content snapshot. Acquisition
 * succeeds only when no writable CPU or DMA mapping exists, and it blocks
 * new writable CPU mappings and all new DMA mappings until the matching
 * release. Existing read-only CPU mappings and additional snapshot leases
 * may coexist. */
int memobj_readonly_snapshot_acquire(memobj_t *mo);
void memobj_readonly_snapshot_release(memobj_t *mo);
void memobj_cap_acquire(uint8_t type, void *object);
void memobj_cap_release(uint8_t type, void *object);
void memobj_cap_revoke(struct cap *authority, uint8_t rights);
void memobj_cap_move(struct cap *authority);
void memobj_release_thread_mappings(struct thread *t);

/* Bootstrap-only authority grant for the user-space Memory Broker. */
int memobj_broker_install(struct thread *t, uint64_t quota_pages);
/* Driver managers retain one quota across driver restarts so exported
 * MemoryObjects remain charged against the same manifest budget. */
struct memobj_quota *memobj_broker_create(uint64_t quota_pages);
void memobj_broker_release(struct memobj_quota *quota);
int memobj_broker_install_existing(struct thread *t,
                                   struct memobj_quota *quota);
/* Manifest-only variant: CAP_GRANT is explicit authority for passing the
 * same quota into child threads in the owning driver group. */
int memobj_broker_install_existing_rights(struct thread *t,
                                         struct memobj_quota *quota,
                                         uint8_t rights);
/* Map `pages` of the memobj into `t`'s address space at `virt` (user RW). */
int memobj_map_into(struct thread *t, memobj_t *mo, uint64_t virt,
                    uint32_t map_flags, struct cap *authority);
int memobj_unmap_from(struct thread *t, memobj_t *mo, uint64_t virt,
                      struct cap *authority);
/* Kernel-brokered Linux mapping for the single validated boot framebuffer.
 * These helpers never accept ordinary MemoryObjects or arbitrary physical
 * ranges and are paired with the Linux process lifetime. */
int memobj_map_framebuffer_user(uint64_t root, memobj_t *mo, uint64_t virt,
                               struct thread_linux_process *process);
int memobj_unmap_framebuffer_user(uint64_t root, memobj_t *mo, uint64_t virt);
/* Block/re-enable future CPU mappings. The framebuffer handoff path first
 * blocks maps, waits for writers, then calls the revoke function with the
 * scheduler lock held so mapping and page-table lifetimes stay serialized. */
int memobj_block_user_mappings(memobj_t *mo);
int memobj_unblock_user_mappings(memobj_t *mo);
int memobj_revoke_all_user_mappings_locked(memobj_t *mo);
int memobj_map_into_addrspace(struct addrspace *as, struct cap *as_authority,
                              memobj_t *mo, struct cap *memobj_authority,
                              uint64_t virt, uint32_t map_flags);
int memobj_unmap_from_addrspace(struct addrspace *as,
                                struct cap *as_authority, memobj_t *mo,
                                struct cap *memobj_authority, uint64_t virt);
void memobj_addrspace_cap_revoke(struct cap *authority, uint8_t rights);
void memobj_addrspace_cap_move(struct cap *authority);
void memobj_release_addrspace_mappings(struct addrspace *as);

#endif
