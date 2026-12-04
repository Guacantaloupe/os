#ifndef OS_ABI_OS_APP_H
#define OS_ABI_OS_APP_H

#include <abi/syscall.h>

#define OS_APP_ABI_PREVIEW_VERSION 1U
#define OS_APP_START_SYMBOL "_os_app_start"

/* The OS-owned start object calls this function with the process arguments
 * decoded from the initial ELF stack. Returning ends the complete process
 * group and preserves main's signed 32-bit status for the App Manager. */
typedef int (*os_app_main_fn)(int argc, char **argv);

static inline int os_app_log(const char *message) {
    return (int)syscall1(SYS_DEBUG_LOG, (uint64_t)(uintptr_t)message);
}

static inline void os_app_yield(void) {
    (void)syscall0(SYS_YIELD);
}

/* Create a private IPC endpoint. The returned handle has read, write, and
 * grant rights; pass a narrower rights set when delegating it to another
 * component. Returns -1 when the kernel object/capability limit is reached. */
static inline int os_app_endpoint_create(void) {
    return (int)(int64_t)syscall0(SYS_EP_CREATE);
}

__attribute__((noreturn)) static inline void os_app_exit(void) {
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0);
    for (;;) os_app_yield();
}

#endif
