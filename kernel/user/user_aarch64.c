#include "../include/abi/syscall.h"
#include "display_surface.h"

typedef unsigned long u64;
void _start(void) {
    syscall2(SYS_DEBUG_LOG, (u64)"hello from AArch64 EL0", 0);
    ipc_msg_t m = { .label = 42, .data = { 0xA64, 0, 0 } };
    if (syscall2(SYS_EP_CALL, 0, (u64)&m) != 0 || m.label != 43 ||
        m.data[0] != 0xA64)
        syscall2(SYS_DEBUG_LOG, (u64)"AArch64 user IPC failed", 0);
    else
        syscall2(SYS_DEBUG_LOG, (u64)"AArch64 user IPC returned", 0);

    display_surface_t display = {0};
    if (display_surface_open(&display, 2, 0x70000000ULL) == 0) {
        int draw_rc = display_surface_fill_rect(
            &display, 0, 0, 2, 2, 255, 0, 0);
        int unmap_rc = display_surface_close(&display);
        syscall2(SYS_DEBUG_LOG,
                 (u64)(draw_rc == 0 && unmap_rc == 0
                           ? "AArch64 framebuffer surface ready"
                           : "AArch64 framebuffer surface operation failed"),
                 0);
    } else {
        syscall2(SYS_DEBUG_LOG, (u64)"AArch64 framebuffer unavailable", 0);
    }
    syscall2(SYS_THREAD_EXIT, 0, 0);
    for (;;) __asm__ volatile("wfi");
}
