#ifndef OS_ABI_IPC_H
#define OS_ABI_IPC_H

#include <stddef.h>
#include <stdint.h>

/* Fixed-width, native-endian message layout shared by kernel IPC and user
 * clients. Supported OS ISAs currently use little-endian execution. Bulk
 * payloads are transferred through MemoryObject capabilities. If cap_flags is
 * zero, cap_handle is ignored and normalized to -1 by the endpoint; otherwise
 * it must contain only the public IPC_CAP_* flags. reserved must be zero.
 * sender_group_id is kernel output and is overwritten on every delivery. */
typedef struct {
    uint64_t label;
    uint64_t data[3];
    int32_t cap_handle;
    uint8_t cap_rights;
    uint8_t cap_flags;
    uint16_t reserved;
    /* Written by the kernel on delivery; callers cannot spoof this field. */
    uint64_t sender_group_id;
} ipc_msg_t;

_Static_assert(sizeof(ipc_msg_t) == 48, "IPC message wire size changed");
_Static_assert(offsetof(ipc_msg_t, cap_handle) == 32,
               "IPC capability field offset changed");
_Static_assert(offsetof(ipc_msg_t, sender_group_id) == 40,
               "IPC sender identity offset changed");

#endif
