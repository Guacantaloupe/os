#ifndef OS_ABI_DRIVER_MANAGER_SERVICE_H
#define OS_ABI_DRIVER_MANAGER_SERVICE_H

#include <stdint.h>

/* Private RPC exposed only to the first-party Settings application. */
#define OS_DRIVER_MANAGER_REQUEST_LABEL 0x4F5344524D475231ULL
#define OS_DRIVER_MANAGER_REPLY_LABEL   0x4F5344524D475232ULL

typedef enum {
    OS_DRIVER_MANAGER_OP_START = 1,
    OS_DRIVER_MANAGER_OP_STOP = 2,
    OS_DRIVER_MANAGER_OP_ENUM = 3,
    OS_DRIVER_MANAGER_OP_NAME_CHUNK = 4,
} os_driver_manager_operation_t;

/* All requests use OS_DRIVER_MANAGER_REQUEST_LABEL. ENUM takes
 * data[1]=manifest index and returns data[1]=manifest ID, data[2]=flags;
 * data[1]=0 marks the end. NAME_CHUNK takes the same index plus a chunk
 * number in data[2] (0..3), then returns a zero-padded 8-byte name slice
 * in data[2] and signed status in data[1]. START/STOP take a manifest ID in
 * data[1] and return the signed manager result in data[1]. */

enum {
    OS_DRIVER_MANAGER_ENTRY_PRESENT = 1U << 0,
    OS_DRIVER_MANAGER_ENTRY_RUNNING = 1U << 1,
    OS_DRIVER_MANAGER_ENTRY_STARTING = 1U << 2,
    OS_DRIVER_MANAGER_ENTRY_STOPPING = 1U << 3,
};

typedef struct os_driver_manager_entry_info {
    uint64_t manifest_id;
    uint32_t state_flags;
    uint32_t reserved;
    char name[32];
} os_driver_manager_entry_info_t;

#endif
