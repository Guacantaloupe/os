#ifndef KERNEL_ABI_LINUX_IPC_H
#define KERNEL_ABI_LINUX_IPC_H

#include "ipc.h"

/* Capability-gated OS IPC extensions for Linux ABI processes. These syscall
 * numbers are outside the upstream Linux syscall tables. An operation can
 * only access endpoint capabilities already present in the calling process. */
#define OS_LINUX_SYS_ENDPOINT_CREATE    0x7fff0010UL
#define OS_LINUX_SYS_ENDPOINT_SEND      0x7fff0011UL
#define OS_LINUX_SYS_ENDPOINT_RECV      0x7fff0012UL
#define OS_LINUX_SYS_ENDPOINT_TRY_RECV  0x7fff0013UL
#define OS_LINUX_SYS_ENDPOINT_CALL      0x7fff0014UL
#define OS_LINUX_SYS_ENDPOINT_REPLY     0x7fff0015UL
#define OS_LINUX_SYS_ENDPOINT_CALL_WRITE 0x7fff0016UL
#define OS_LINUX_SYS_ENDPOINT_CALL_TIMEOUT 0x7fff0017UL
#define OS_LINUX_SYS_MEMOBJ_CREATE      0x7fff0020UL
#define OS_LINUX_SYS_MEMOBJ_MAP         0x7fff0021UL
#define OS_LINUX_SYS_MEMOBJ_UNMAP       0x7fff0022UL
#define OS_LINUX_SYS_CAP_REVOKE         0x7fff0023UL
#define OS_LINUX_SYS_MEMOBJ_GET_PAGES   0x7fff0024UL
#define OS_LINUX_MEMOBJ_MAP_BASE        0x0000700000000000ULL
#define OS_LINUX_ENDPOINT_CALL_TIMEOUT_MAX_TICKS 6000ULL

enum {
    OS_LINUX_CAP_READ = 1,
    OS_LINUX_CAP_WRITE = 2,
    OS_LINUX_CAP_GRANT = 4,
    OS_LINUX_CAP_HANDLE_LIMIT = 32,
    OS_LINUX_MEMOBJ_MAP_WRITE = 1,
    OS_LINUX_IPC_CAP_PRESENT = 1,
    OS_LINUX_IPC_CAP_MOVE = 2,
};

/* ENDPOINT_CREATE() -> endpoint capability handle.
 * SEND/RECV/TRY_RECV/CALL/REPLY(endpoint_handle, ipc_msg_t *).
 * SEND and CALL_WRITE need CAP_WRITE; RECV/TRY_RECV need CAP_READ; CALL and
 * CALL_TIMEOUT need both because the caller receives a reply. CALL_TIMEOUT
 * takes a finite tick deadline as its third argument.
 * MEMOBJ_CREATE(broker_handle, pages) -> MemoryObject capability handle.
 * MEMOBJ_MAP/UNMAP(memobj_handle, OS_LINUX_MEMOBJ_MAP_BASE[, map_flags]).
 * MEMOBJ_GET_PAGES(memobj_handle) returns the authorized object's page count.
 * CAP_REVOKE(handle, rights) revokes rights from a local capability.
 * TRY_RECV returns -EAGAIN when the endpoint has no pending message. */

#endif
