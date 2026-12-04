/* Narrow Ring 3 broker for the first-party Settings app. */

#include "../include/abi/driver_manager_service.h"
#include "../include/abi/syscall.h"

typedef unsigned long u64;

static uint64_t pack_name_chunk(const char *name, uint64_t chunk_index) {
    uint64_t packed = 0;
    uint64_t offset = chunk_index * 8U;
    for (uint64_t i = 0; i < 8U; ++i) {
        unsigned char ch = (unsigned char)name[offset + i];
        if (!ch) break;
        packed |= (uint64_t)ch << (i * 8U);
    }
    return packed;
}

void _start(void) {
    for (;;) {
        ipc_msg_t msg = {0};
        msg.cap_handle = -1;
        if ((int64_t)syscall2(SYS_EP_RECV, 0, (u64)&msg) != 0) {
            syscall2(SYS_YIELD, 0, 0);
            continue;
        }

        uint64_t operation = msg.data[0];
        int64_t result = -1;
        uint64_t reply_data1 = (uint64_t)result;
        uint64_t reply_data2 = 0;
        int valid = msg.sender_group_id != 0 &&
                    msg.label == OS_DRIVER_MANAGER_REQUEST_LABEL &&
                    msg.cap_handle < 0 &&
                    msg.cap_rights == 0 && msg.cap_flags == 0 &&
                    msg.reserved == 0;
        if (valid && msg.data[2] == 0 &&
            operation == OS_DRIVER_MANAGER_OP_ENUM) {
            os_driver_manager_entry_info_t entry = {0};
            int64_t rc = (int64_t)syscall3(SYS_DRIVER_ENUM, 1, msg.data[1],
                                           (u64)&entry);
            if (rc == 0) {
                reply_data1 = entry.manifest_id;
                reply_data2 = entry.state_flags;
            } else {
                reply_data1 = 0;
                reply_data2 = 0;
            }
        } else if (valid && operation == OS_DRIVER_MANAGER_OP_NAME_CHUNK &&
                   msg.data[2] < 4U) {
            os_driver_manager_entry_info_t entry = {0};
            int64_t rc = (int64_t)syscall3(SYS_DRIVER_ENUM, 1, msg.data[1],
                                           (u64)&entry);
            reply_data1 = (uint64_t)rc;
            reply_data2 = rc == 0
                ? pack_name_chunk(entry.name, msg.data[2]) : 0;
        } else if (valid && msg.data[1] != 0 && msg.data[2] == 0) {
            if (operation == OS_DRIVER_MANAGER_OP_START) {
                result = (int64_t)syscall2(SYS_DRIVER_START, 1, msg.data[1]);
            } else if (operation == OS_DRIVER_MANAGER_OP_STOP) {
                result = (int64_t)syscall2(SYS_DRIVER_STOP, 1, msg.data[1]);
            }
            reply_data1 = (uint64_t)result;
        }

        msg.label = OS_DRIVER_MANAGER_REPLY_LABEL;
        msg.data[0] = operation;
        msg.data[1] = reply_data1;
        msg.data[2] = reply_data2;
        msg.cap_handle = -1;
        msg.cap_rights = 0;
        msg.cap_flags = 0;
        msg.reserved = 0;
        if ((int64_t)syscall2(SYS_EP_REPLY, 0, (u64)&msg) != 0)
            syscall2(SYS_YIELD, 0, 0);
    }
}
