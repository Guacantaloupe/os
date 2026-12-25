#include "block.h"

#include <stddef.h>
#include <stdint.h>

#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../obj/cap.h"
#include "../obj/endpoint.h"
#include "../obj/memobj.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../kprintf.h"
#include "../string.h"
#include "../sync.h"
#include "../../include/abi/block.h"

#ifndef BLOCK_IO_DIAG
#define BLOCK_IO_DIAG 0
#endif
#if BLOCK_IO_DIAG
extern uint64_t apic_ticks(void);
#define BLOCK_IO_DIAG_MAX_LOGS 16U
#define BLOCK_IO_DIAG_SLOW_TICKS 50U
static uint32_t block_io_diag_logs;
#endif

#define BLOCK_SNAPSHOT_MAX_BYTES (4ULL * 1024 * 1024)
#define BLOCK_RPC_MAX_BYTES (1ULL * 1024 * 1024)
/* Leave room for a driver to hit its own device timeout and still reply with
 * an I/O error before the caller's endpoint rendezvous expires. */
#define BLOCK_RPC_TIMEOUT_TICKS 2000U
#define GPT_MAX_ENTRIES 128U
#define GPT_MAX_ENTRY_SIZE 512U
#define GPT_MAX_TABLE_BYTES (GPT_MAX_ENTRIES * GPT_MAX_ENTRY_SIZE)

typedef struct {
    uint8_t *bytes;
    uint64_t byte_count;
} block_snapshot_t;

typedef struct {
    endpoint_t *endpoint;
    uint64_t service_thread_id;
    uint32_t sector_size;
    uint8_t online;
} block_endpoint_service_t;

static block_device_t devices[BLOCK_DEVICE_MAX];
static uint32_t device_count;
static spinlock_t device_registry_lock = SPINLOCK_INIT;

typedef struct {
    uint32_t parent_id;
    uint64_t first_sector;
    uint64_t sector_count;
    uint8_t read_only;
    uint8_t active;
} block_partition_t;

static block_partition_t partitions[BLOCK_DEVICE_MAX];

static uint32_t block_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t block_le64(const uint8_t *p) {
    return (uint64_t)block_le32(p) | ((uint64_t)block_le32(p + 4) << 32);
}

static uint32_t block_crc32(const uint8_t *bytes, size_t length) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (uint32_t bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

static int partition_read(void *opaque, uint64_t first, uint32_t count,
                          void *buffer) {
    block_partition_t *partition = opaque;
    if (!partition || !partition->active || !buffer || !count ||
        first >= partition->sector_count ||
        (uint64_t)count > partition->sector_count - first ||
        first > UINT64_MAX - partition->first_sector)
        return -1;
    return block_device_read(partition->parent_id,
                             partition->first_sector + first, count, buffer);
}

static int partition_write(void *opaque, uint64_t first, uint32_t count,
                           const void *buffer) {
    block_partition_t *partition = opaque;
    if (!partition || !partition->active || partition->read_only || !buffer ||
        !count || first >= partition->sector_count ||
        (uint64_t)count > partition->sector_count - first ||
        first > UINT64_MAX - partition->first_sector)
        return -1;
    return block_device_write(partition->parent_id,
                              partition->first_sector + first, count, buffer);
}

static int partition_flush(void *opaque) {
    block_partition_t *partition = opaque;
    if (!partition || !partition->active || partition->read_only) return -1;
    return block_device_flush(partition->parent_id);
}

static int block_endpoint_rpc(block_endpoint_service_t *service,
                              uint64_t operation, uint64_t first,
                              uint32_t count, void *buffer) {
    if (!service || (!count && operation != BLOCK_DRIVER_FLUSH)) return -1;
    uint64_t bytes = 0;
    uint64_t pages = 0;
    memobj_t *object = 0;
    int object_handle = -1;
    thread_t *caller = sched_current();
    if (!caller) return -1;
#if BLOCK_IO_DIAG
    uint64_t diag_start = apic_ticks();
    uint64_t diag_send = 0, diag_ack = 0, diag_revoked = 0, diag_done = 0;
#endif

    if (operation == BLOCK_DRIVER_READ || operation == BLOCK_DRIVER_WRITE) {
        if (!buffer || count > BLOCK_RPC_MAX_BYTES / service->sector_size)
            return -1;
        bytes = (uint64_t)count * service->sector_size;
        pages = (bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
        object = memobj_create(pages);
        if (!object) return -1;
        if (operation == BLOCK_DRIVER_WRITE)
            memcpy((void *)pmm_phys_to_virt(object->phys), buffer,
                   (size_t)bytes);
        sched_lock();
        object_handle = cap_install(caller, OBJ_MEMOBJ, object,
                                    CAP_READ | CAP_WRITE | CAP_GRANT);
        if (object_handle >= 0) {
            if (caller->block_rpc_object)
                kpanic("block RPC nested on one thread");
            caller->block_rpc_object = object;
            caller->block_rpc_cap_handle = object_handle;
        }
        sched_unlock();
        if (object_handle < 0) {
            memobj_release(object);
            return -1;
        }
    } else if (operation != BLOCK_DRIVER_FLUSH || first || count) {
        return -1;
    }

    sched_lock();
    endpoint_t *endpoint = service->online ? service->endpoint : 0;
    if (endpoint) endpoint_hold(endpoint);
    sched_unlock();
    if (!endpoint) {
        if (object) {
            sched_lock();
            caller->block_rpc_object = 0;
            caller->block_rpc_cap_handle = -1;
            (void)cap_revoke(caller, object_handle,
                             CAP_READ | CAP_WRITE | CAP_GRANT);
            sched_unlock();
            memobj_release(object);
        }
        return -1;
    }

    ipc_msg_t message = {
        .label = BLOCK_DRIVER_REQUEST_LABEL,
        .data = {operation, first, count},
        .cap_handle = object_handle,
        .cap_rights = object ? (CAP_READ | CAP_WRITE) : 0,
        .cap_flags = object ? IPC_CAP_PRESENT : 0,
        .reserved = 0,
    };
#if BLOCK_IO_DIAG
    diag_send = apic_ticks();
#endif
    int rc = endpoint_call_object_timeout(caller, endpoint, &message,
                                          BLOCK_RPC_TIMEOUT_TICKS);
#if BLOCK_IO_DIAG
    diag_ack = apic_ticks();
#endif
    sched_lock();
    endpoint_release(endpoint);
    sched_unlock();

    /* Revoking the root grant synchronously revokes any driver CPU mappings
     * and IOMMU DMA leases before the kernel consumes or releases the data. */
    if (object) {
        sched_lock();
        caller->block_rpc_object = 0;
        caller->block_rpc_cap_handle = -1;
        (void)cap_revoke(caller, object_handle,
                         CAP_READ | CAP_WRITE | CAP_GRANT);
        sched_unlock();
    }
#if BLOCK_IO_DIAG
    diag_revoked = apic_ticks();
#endif
    int success = rc == 0 && message.label == BLOCK_DRIVER_REPLY_LABEL &&
                  message.data[0] == 0;
    if (success && operation == BLOCK_DRIVER_READ)
        memcpy(buffer, (const void *)pmm_phys_to_virt(object->phys),
               (size_t)bytes);
    if (object) memobj_release(object);
#if BLOCK_IO_DIAG
    diag_done = apic_ticks();
    if (diag_done - diag_start >= BLOCK_IO_DIAG_SLOW_TICKS &&
        block_io_diag_logs < BLOCK_IO_DIAG_MAX_LOGS) {
        block_io_diag_logs++;
        kprintf("BLOCKIO n=%u op=%lu first=%lu count=%u send=%lu ack=%lu "
                "setup=%lu wait=%lu cleanup=%lu copy=%lu total=%lu rc=%d "
                "reply=%lu\n",
                (unsigned)block_io_diag_logs, operation, first,
                (unsigned)count, diag_send, diag_ack,
                diag_send - diag_start, diag_ack - diag_send,
                diag_revoked - diag_ack, diag_done - diag_revoked,
                diag_done - diag_start, rc, message.data[0]);
    }
#endif
    return success ? 0 : -1;
}

static int block_endpoint_read(void *opaque, uint64_t first, uint32_t count,
                               void *buffer) {
    return block_endpoint_rpc((block_endpoint_service_t *)opaque,
                               BLOCK_DRIVER_READ, first, count, buffer);
}

static int block_endpoint_write(void *opaque, uint64_t first, uint32_t count,
                                const void *buffer) {
    return block_endpoint_rpc((block_endpoint_service_t *)opaque,
                               BLOCK_DRIVER_WRITE, first, count,
                               (void *)buffer);
}

static int block_endpoint_flush(void *opaque) {
    return block_endpoint_rpc((block_endpoint_service_t *)opaque,
                               BLOCK_DRIVER_FLUSH, 0, 0, 0);
}

static int block_snapshot_read(void *context, uint64_t first,
                               uint32_t count, void *buffer) {
    block_snapshot_t *snapshot = context;
    if (!snapshot || !snapshot->bytes || !buffer || !count ||
        first > snapshot->byte_count / 512U ||
        (uint64_t)count > snapshot->byte_count / 512U - first)
        return -1;
    uint64_t offset = first * 512U;
    uint64_t bytes = (uint64_t)count * 512U;
    memcpy(buffer, snapshot->bytes + offset, (size_t)bytes);
    return 0;
}

int block_device_register(const block_device_t *device) {
    if (!device || device->id >= BLOCK_DEVICE_MAX ||
        !device->sector_count || device->sector_size < 512 ||
        device->sector_size > 4096 ||
        (device->sector_size & (device->sector_size - 1)) != 0 ||
        !device->read) return -1;
    if (device->write && !device->flush) return -1;

    uint64_t flags = spin_lock_irqsave(&device_registry_lock);
    if (device_count >= BLOCK_DEVICE_MAX) {
        spin_unlock_irqrestore(&device_registry_lock, flags);
        return -1;
    }
    for (uint32_t i = 0; i < device_count; ++i) {
        if (devices[i].id == device->id) {
            spin_unlock_irqrestore(&device_registry_lock, flags);
            return -1;
        }
    }
    /* Publish the slot only after its full descriptor is initialized. Slots
     * are immutable for the kernel lifetime, so returned pointers stay valid. */
    devices[device_count++] = *device;
    spin_unlock_irqrestore(&device_registry_lock, flags);
    return 0;
}

const block_device_t *block_device_get(uint32_t id) {
    uint64_t flags = spin_lock_irqsave(&device_registry_lock);
    const block_device_t *result = NULL;
    for (uint32_t i = 0; i < device_count; ++i) {
        if (devices[i].id == id) {
            result = &devices[i];
            break;
        }
    }
    spin_unlock_irqrestore(&device_registry_lock, flags);
    return result;
}

static int valid_range(const block_device_t *device, uint64_t first,
                       uint32_t count) {
    return device && count && first < device->sector_count &&
           (uint64_t)count <= device->sector_count - first;
}

int block_device_read(uint32_t id, uint64_t first, uint32_t count,
                      void *buffer) {
    const block_device_t *device = block_device_get(id);
    if (!buffer || !valid_range(device, first, count)) return -1;
    return device->read(device->context, first, count, buffer);
}

int block_device_write(uint32_t id, uint64_t first, uint32_t count,
                       const void *buffer) {
    const block_device_t *device = block_device_get(id);
    if (!buffer || !valid_range(device, first, count) || !device->write)
        return -1;
    return device->write(device->context, first, count, buffer);
}

int block_device_flush(uint32_t id) {
    const block_device_t *device = block_device_get(id);
    if (!device || !device->flush) return -1;
    return device->flush(device->context);
}

int block_device_discover_gpt(uint32_t parent_id, uint32_t first_child_id,
                              uint32_t max_children, int force_read_only,
                              const uint8_t *writable_type_guid,
                              uint32_t *writable_child_id,
                              uint32_t *child_ids) {
    if (writable_child_id) *writable_child_id = 0;
    const block_device_t *parent = block_device_get(parent_id);
    if (!parent || !parent->read || !child_ids ||
        !max_children ||
        parent->sector_size < 512U || parent->sector_size > 4096U ||
        first_child_id >= BLOCK_DEVICE_MAX ||
        max_children > BLOCK_DEVICE_MAX - first_child_id)
        return -1;
    if (parent->sector_count < 3U) return 0;

    uint8_t sector[4096];
    memset(sector, 0, sizeof(sector));
    if (block_device_read(parent_id, 0, 1, sector) != 0) return -1;
    if (sector[510] != 0x55 || sector[511] != 0xAA)
        return 0;
    int protective = 0;
    for (uint32_t i = 0; i < 4; ++i)
        if (sector[446U + i * 16U + 4U] == 0xEE) protective = 1;
    if (!protective) return 0;

    memset(sector, 0, sizeof(sector));
    if (block_device_read(parent_id, 1, 1, sector) != 0 ||
        memcmp(sector, "EFI PART", 8) != 0)
        return -1;
    uint32_t header_size = block_le32(sector + 12);
    uint32_t header_crc = block_le32(sector + 16);
    uint64_t current_lba = block_le64(sector + 24);
    uint64_t backup_lba = block_le64(sector + 32);
    uint64_t first_usable = block_le64(sector + 40);
    uint64_t last_usable = block_le64(sector + 48);
    uint64_t entries_lba = block_le64(sector + 72);
    uint32_t entry_count = block_le32(sector + 80);
    uint32_t entry_size = block_le32(sector + 84);
    uint32_t entries_crc = block_le32(sector + 88);
    if (header_size < 92U || header_size > parent->sector_size ||
        current_lba != 1U || backup_lba < 2U ||
        backup_lba != parent->sector_count - 1U ||
        backup_lba == current_lba || first_usable < 2U ||
        first_usable > last_usable || last_usable >= parent->sector_count ||
        entries_lba < 2U || entries_lba >= parent->sector_count ||
        !entry_count || entry_count > GPT_MAX_ENTRIES ||
        entry_size < 128U || entry_size > GPT_MAX_ENTRY_SIZE ||
        (entry_size & 7U) != 0)
        return -1;

    uint8_t saved_crc[4];
    memcpy(saved_crc, sector + 16, sizeof(saved_crc));
    memset(sector + 16, 0, sizeof(saved_crc));
    uint32_t calculated_header_crc = block_crc32(sector, header_size);
    memcpy(sector + 16, saved_crc, sizeof(saved_crc));
    if (calculated_header_crc != header_crc) return -1;

    uint8_t primary_disk_guid[16];
    memcpy(primary_disk_guid, sector + 56, sizeof(primary_disk_guid));
    if (block_device_read(parent_id, backup_lba, 1, sector) != 0 ||
        memcmp(sector, "EFI PART", 8) != 0)
        return -1;
    uint32_t backup_header_size = block_le32(sector + 12);
    uint32_t backup_header_crc = block_le32(sector + 16);
    uint64_t backup_current_lba = block_le64(sector + 24);
    uint64_t backup_alternate_lba = block_le64(sector + 32);
    uint64_t backup_first_usable = block_le64(sector + 40);
    uint64_t backup_last_usable = block_le64(sector + 48);
    uint64_t backup_entries_lba = block_le64(sector + 72);
    uint32_t backup_entry_count = block_le32(sector + 80);
    uint32_t backup_entry_size = block_le32(sector + 84);
    uint32_t backup_entries_crc = block_le32(sector + 88);
    if (backup_header_size < 92U ||
        backup_header_size > parent->sector_size ||
        backup_current_lba != backup_lba || backup_alternate_lba != 1U ||
        backup_first_usable != first_usable ||
        backup_last_usable != last_usable ||
        backup_entry_count != entry_count || backup_entry_size != entry_size ||
        backup_entries_crc != entries_crc ||
        memcmp(sector + 56, primary_disk_guid, sizeof(primary_disk_guid)) != 0)
        return -1;
    memcpy(saved_crc, sector + 16, sizeof(saved_crc));
    memset(sector + 16, 0, sizeof(saved_crc));
    calculated_header_crc = block_crc32(sector, backup_header_size);
    memcpy(sector + 16, saved_crc, sizeof(saved_crc));
    if (calculated_header_crc != backup_header_crc) return -1;

    uint64_t table_bytes = (uint64_t)entry_count * entry_size;
    if (!table_bytes || table_bytes > GPT_MAX_TABLE_BYTES) return -1;
    uint64_t table_sectors =
        (table_bytes + parent->sector_size - 1U) / parent->sector_size;
    if (!table_sectors || table_sectors > UINT32_MAX ||
        entries_lba > parent->sector_count ||
        table_sectors > parent->sector_count - entries_lba ||
        entries_lba + table_sectors > first_usable ||
        backup_entries_lba <= last_usable ||
        backup_entries_lba > parent->sector_count ||
        table_sectors > parent->sector_count - backup_entries_lba ||
        backup_entries_lba + table_sectors > backup_lba)
        return -1;
    uint64_t allocation_bytes = table_sectors * parent->sector_size;
    if (allocation_bytes > SIZE_MAX) return -1;
    uint8_t *table = kmalloc((size_t)allocation_bytes);
    if (!table) return -1;
    uint8_t *backup_table = kmalloc((size_t)allocation_bytes);
    if (!backup_table) {
        kfree(table);
        return -1;
    }
    int rc = -1;
    if (block_device_read(parent_id, entries_lba, (uint32_t)table_sectors,
                          table) != 0 ||
        block_crc32(table, (size_t)table_bytes) != entries_crc ||
        block_device_read(parent_id, backup_entries_lba,
                          (uint32_t)table_sectors, backup_table) != 0 ||
        block_crc32(backup_table, (size_t)table_bytes) != entries_crc ||
        memcmp(table, backup_table, (size_t)table_bytes) != 0)
        goto out;

    uint64_t starts[GPT_MAX_ENTRIES];
    uint64_t ends[GPT_MAX_ENTRIES];
    uint32_t used = 0;
    uint32_t writable_match_count = 0;
    uint32_t writable_match_index = UINT32_MAX;
    for (uint32_t i = 0; i < entry_count; ++i) {
        const uint8_t *entry = table + (size_t)i * entry_size;
        uint8_t type_nonzero = 0;
        for (uint32_t b = 0; b < 16; ++b) type_nonzero |= entry[b];
        if (!type_nonzero) continue;
        uint64_t first = block_le64(entry + 32);
        uint64_t last = block_le64(entry + 40);
        if (first < first_usable || last > last_usable || first > last) {
            goto out;
        }
        for (uint32_t j = 0; j < used; ++j)
            if (first <= ends[j] && starts[j] <= last) goto out;
        starts[used] = first;
        ends[used] = last;
        ++used;
        if (writable_type_guid &&
            memcmp(entry, writable_type_guid, 16U) == 0) {
            ++writable_match_count;
            writable_match_index = i;
        }
    }
    /* A valid protective MBR must never make an empty or unusable GPT look
     * like a superfloppy, which would allow the caller's whole-disk fallback. */
    if (!used) goto out;

    rc = 0;
    uint32_t registered = 0;
    for (uint32_t i = 0; i < entry_count && registered < max_children; ++i) {
        const uint8_t *entry = table + (size_t)i * entry_size;
        uint8_t type_nonzero = 0;
        for (uint32_t b = 0; b < 16; ++b) type_nonzero |= entry[b];
        if (!type_nonzero) continue;
        uint64_t first = block_le64(entry + 32);
        uint64_t last = block_le64(entry + 40);
        uint32_t id = first_child_id + registered;
        if (block_device_get(id) || partitions[id].active) {
            rc = registered ? (int)registered : -1;
            break;
        }
        int writable = !force_read_only && writable_child_id &&
            writable_type_guid && writable_match_count == 1U &&
            writable_match_index == i && parent->write && parent->flush;
        block_partition_t *partition = &partitions[id];
        *partition = (block_partition_t){
            .parent_id = parent_id,
            .first_sector = first,
            .sector_count = last - first + 1U,
            .read_only = !writable,
            .active = 1,
        };
        block_device_t child = {
            .id = id,
            .context = partition,
            .sector_count = partition->sector_count,
            .sector_size = parent->sector_size,
            .read = partition_read,
            .write = partition_write,
            .flush = partition_flush,
        };
        if (block_device_register(&child) != 0) {
            memset(partition, 0, sizeof(*partition));
            rc = registered ? (int)registered : -1;
            break;
        }
        child_ids[registered++] = id;
        if (writable) *writable_child_id = id;
    }
    if (rc == 0) rc = (int)registered;
out:
    kfree(backup_table);
    kfree(table);
    return rc;
}

int block_device_register_memobj_snapshot(struct thread *caller,
                                          int memobj_handle,
                                          uint32_t device_id,
                                          uint32_t sector_size,
                                          uint64_t sector_count) {
    if (!caller || memobj_handle < 0 || sector_size != 512U ||
        device_id < 2U || device_id >= BLOCK_DEVICE_MAX || !sector_count ||
        sector_count > BLOCK_SNAPSHOT_MAX_BYTES / 512U)
        return -1;
    uint64_t byte_count = sector_count * sector_size;

    sched_lock();
    memobj_t *object = cap_resolve_rights(caller, memobj_handle, OBJ_MEMOBJ,
                                          CAP_READ);
    if (object) memobj_retain(object);
    sched_unlock();
    if (!object || object->pages > UINT64_MAX / PAGE_SIZE ||
        byte_count > object->pages * PAGE_SIZE) {
        if (object) memobj_release(object);
        return -1;
    }

    block_snapshot_t *snapshot = kmalloc(sizeof(*snapshot));
    uint8_t *copy = kmalloc((size_t)byte_count);
    if (!snapshot || !copy) {
        if (snapshot) kfree(snapshot);
        if (copy) kfree(copy);
        memobj_release(object);
        return -1;
    }
    memcpy(copy, (const void *)pmm_phys_to_virt(object->phys),
           (size_t)byte_count);
    memobj_release(object);

    *snapshot = (block_snapshot_t){ .bytes = copy, .byte_count = byte_count };
    block_device_t device = {
        .id = device_id,
        .context = snapshot,
        .sector_count = sector_count,
        .sector_size = sector_size,
        .read = block_snapshot_read,
        .write = 0,
        .flush = 0,
    };
    if (block_device_register(&device) != 0) {
        kfree(copy);
        kfree(snapshot);
        return -1;
    }
    return 0;
}

int block_device_register_endpoint(struct thread *caller,
                                   int authority_handle,
                                   int endpoint_handle,
                                   uint32_t sector_size,
                                   uint64_t sector_count) {
    if (!caller || authority_handle < 0 || endpoint_handle < 0 ||
        sector_size < 512U || sector_size > 4096U ||
        (sector_size & (sector_size - 1U)) != 0 || !sector_count ||
        sector_count > UINT64_MAX / sector_size)
        return -1;

    block_endpoint_service_t *service = kmalloc(sizeof(*service));
    if (!service) return -1;
    memset(service, 0, sizeof(*service));

    sched_lock();
    block_snapshot_authority_t *authority = cap_resolve_rights(
        caller, authority_handle, OBJ_BLOCK_SNAPSHOT, CAP_WRITE);
    endpoint_t *endpoint = cap_resolve_rights(
        caller, endpoint_handle, OBJ_ENDPOINT, CAP_READ | CAP_WRITE);
    uint32_t device_id = authority ? authority->device_id : UINT32_MAX;
    if (!authority || !endpoint || device_id < 2U ||
        device_id >= BLOCK_DEVICE_MAX) {
        sched_unlock();
        kfree(service);
        return -1;
    }

    endpoint_hold(endpoint); /* the block registry retains this pointer */
    service->endpoint = endpoint;
    service->service_thread_id = caller->id;
    service->sector_size = sector_size;
    service->online = 1;
    block_device_t device = {
        .id = device_id,
        .context = service,
        .sector_count = sector_count,
        .sector_size = sector_size,
        .read = block_endpoint_read,
        .write = block_endpoint_write,
        .flush = block_endpoint_flush,
    };
    int rc = -1;
    int service_record_installed = 0;
    endpoint_t *retired_endpoint = 0;
    uint64_t flags = spin_lock_irqsave(&device_registry_lock);
    block_device_t *existing = 0;
    for (uint32_t i = 0; i < device_count; ++i) {
        if (devices[i].id == device_id) {
            existing = &devices[i];
            break;
        }
    }
    if (existing) {
        if (existing->read == block_endpoint_read && existing->context &&
            existing->sector_size == sector_size &&
            existing->sector_count == sector_count) {
            block_endpoint_service_t *registered = existing->context;
            if (!registered->online) {
                retired_endpoint = registered->endpoint;
                registered->endpoint = endpoint;
                registered->service_thread_id = caller->id;
                registered->online = 1;
                rc = 0;
            }
        }
    } else if (device_count < BLOCK_DEVICE_MAX) {
        /* Publish the slot only after its full descriptor is initialized. */
        devices[device_count++] = device;
        service_record_installed = 1;
        rc = 0;
    }
    spin_unlock_irqrestore(&device_registry_lock, flags);
    if (retired_endpoint) endpoint_release(retired_endpoint);
    sched_unlock();
    if (rc != 0) {
        endpoint_release(endpoint);
        kfree(service);
    } else if (!service_record_installed) {
        /* Rebind reused the immutable registry slot and its service record. */
        kfree(service);
    }
    return rc;
}

void block_device_thread_exit_locked(struct thread *thread) {
    if (!thread) return;
    if (thread->block_rpc_object) {
        memobj_t *object = thread->block_rpc_object;
        int handle = thread->block_rpc_cap_handle;
        thread->block_rpc_object = 0;
        thread->block_rpc_cap_handle = -1;
        if (handle >= 0)
            (void)cap_revoke(thread, handle,
                             CAP_READ | CAP_WRITE | CAP_GRANT);
        memobj_release(object);
    }
    uint64_t flags = spin_lock_irqsave(&device_registry_lock);
    for (uint32_t i = 0; i < device_count; ++i) {
        block_device_t *device = &devices[i];
        if (!device->read || device->read != block_endpoint_read ||
            !device->context)
            continue;
        block_endpoint_service_t *service = device->context;
        if (service->service_thread_id != thread->id || !service->online)
            continue;
        service->online = 0;
        endpoint_close_locked(service->endpoint);
    }
    spin_unlock_irqrestore(&device_registry_lock, flags);
}
