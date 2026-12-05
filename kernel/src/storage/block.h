#ifndef KERNEL_STORAGE_BLOCK_H
#define KERNEL_STORAGE_BLOCK_H

#include <stdint.h>

struct thread;

typedef struct {
    uint32_t device_id;
} block_snapshot_authority_t;

/* Sector-addressed block-device contract shared by filesystems and drivers.
 * Callbacks return 0 on success and must reject requests outside sector_count.
 * Buffers are kernel-owned and remain valid only for the duration of a call.
 */
typedef struct block_device {
    uint32_t id;
    void *context;
    uint64_t sector_count;
    uint32_t sector_size;
    int (*read)(void *context, uint64_t first_sector, uint32_t count,
                void *buffer);
    int (*write)(void *context, uint64_t first_sector, uint32_t count,
                 const void *buffer);
    int (*flush)(void *context);
} block_device_t;

#define BLOCK_DEVICE_MAX 16

/* Device descriptors are copied into a bounded, lifetime-stable registry.
 * Registration and lookup are SMP-safe; there is intentionally no unregister
 * until mounted filesystems can release references during hot unplug. */
int block_device_register(const block_device_t *device);
const block_device_t *block_device_get(uint32_t id);
int block_device_read(uint32_t id, uint64_t first_sector, uint32_t count,
                      void *buffer);
int block_device_write(uint32_t id, uint64_t first_sector, uint32_t count,
                       const void *buffer);
int block_device_flush(uint32_t id);

/* Discover a protective-MBR GPT and register bounded child block devices for
 * its non-empty partitions. Child IDs are assigned consecutively beginning
 * at first_child_id. Returns the number registered, zero for no GPT, or -1
 * for a malformed/unsupported table. Partitions are read-only by default.
 * Exactly one partition with writable_type_guid may be writable, and only if
 * force_read_only is false and the parent has write and flush callbacks.
 * writable_child_id is set to zero unless that partition was registered. */
int block_device_discover_gpt(uint32_t parent_id, uint32_t first_child_id,
                              uint32_t max_children, int force_read_only,
                              const uint8_t *writable_type_guid,
                              uint32_t *writable_child_id,
                              uint32_t *child_ids);

/* Copy a caller-readable MemoryObject into a kernel-owned, immutable
 * read-only block snapshot. The snapshot remains registered for kernel life. */
int block_device_register_memobj_snapshot(struct thread *caller,
                                          int memobj_handle,
                                          uint32_t device_id,
                                          uint32_t sector_size,
                                          uint64_t sector_count);

/* Register an endpoint-backed driver for a block device selected by a
 * manifest-issued authority. The registration stays reserved if its service
 * thread exits; a replacement may rebind it only with matching geometry. */
int block_device_register_endpoint(struct thread *caller,
                                   int authority_handle,
                                   int endpoint_handle,
                                   uint32_t sector_size,
                                   uint64_t sector_count);
/* Scheduler teardown hook; caller holds the scheduler lock. */
void block_device_thread_exit_locked(struct thread *thread);

#endif
