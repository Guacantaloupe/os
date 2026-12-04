/* Root task: the first ring-3 program. Proves the syscall path and the
 * first user<->kernel IPC round-trip. No libc, no bss. */

#include "../include/abi/syscall.h"
#include "display_surface.h"

typedef unsigned long u64;

static inline u64 rdtsc(void) {
    unsigned int lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

void _start(void) {
    syscall1(SYS_DEBUG_LOG, (u64) "hello from ring 3");

    /* EP capability is handle 0 in our table (kernel installed it). */
    ipc_msg_t m = {0};
    m.label = 42;
    m.data[0] = 0xC0FFEE;

    u64 t0 = rdtsc();
    syscall2(SYS_EP_SEND, 0, (u64)&m);
    syscall2(SYS_EP_RECV, 0, (u64)&m);
    u64 dt = rdtsc() - t0;

    syscall2(SYS_DEBUG_U64, (u64) "reply label", m.label);
    syscall2(SYS_DEBUG_U64, (u64) "reply data0", m.data[0]);
    syscall2(SYS_DEBUG_U64, (u64) "ipc roundtrip cycles (2 syscalls + 2 ctx switches, qemu tcg)", dt);

    /* ---- M6: shared memory + interrupt-as-message ---- */

    /* map the MemoryObject (cap handle 2) at 0x600000 and write a pattern */
    u64 rc_map = syscall3(SYS_MEMOBJ_MAP, 2, 0x600000, 1);
    syscall2(SYS_DEBUG_U64, (u64) "memobj map rc", rc_map);
    *(volatile u64 *)0x600000 = 0xDEADBEEFCAFEULL;

    /* bind IRQ0 (PIT) to the endpoint behind cap handle 1 */
    u64 rc_bind = syscall2(SYS_IRQ_BIND, 3, 1);
    syscall2(SYS_DEBUG_U64, (u64) "irq bind rc", rc_bind);

    /* block until the hardware interrupt arrives as a message */
    ipc_msg_t im = {0};
    syscall2(SYS_EP_RECV, 1, (u64)&im);
    syscall2(SYS_DEBUG_U64, (u64) "irq message: line", im.label);
    syscall2(SYS_IRQ_ACK, 3, 0);

    /* tell the kernel service to verify the shared memory (label 77) */
    m.label = 77;
    syscall2(SYS_EP_SEND, 0, (u64)&m);
    syscall2(SYS_EP_RECV, 0, (u64)&m);
    syscall2(SYS_DEBUG_U64, (u64) "memobj ack label", m.label);
    u64 rc_unmap = syscall2(SYS_MEMOBJ_UNMAP, 2, 0x600000);
    syscall2(SYS_DEBUG_U64, (u64) "memobj unmap rc", rc_unmap);

    /* ---- x86-64 2 MiB MemoryObject mapping ---- */
    u64 huge_cap = syscall3(SYS_MEMOBJ_CREATE_ALIGNED, 4, 512, 512);
    if ((long)huge_cap < 0) {
        syscall2(SYS_DEBUG_U64, (u64) "huge memobj allocation failed",
                 huge_cap);
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }
    u64 huge_map_rc = syscall3(SYS_MEMOBJ_MAP, huge_cap, 0x200000,
                               MEMOBJ_MAP_WRITE | MEMOBJ_MAP_HUGE);
    if ((long)huge_map_rc != 0) {
        syscall2(SYS_DEBUG_U64, (u64) "huge memobj map failed", huge_map_rc);
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }
    volatile u64 *huge_base = (volatile u64 *)0x200000;
    volatile u64 *huge_last = (volatile u64 *)(0x200000 + 0x200000 - 8);
    *huge_base = 0x2A2A5A5AA5A55A5AULL;
    *huge_last = 0x19B37D4E6C8FA205ULL;
    if (*huge_base != 0x2A2A5A5AA5A55A5AULL ||
        *huge_last != 0x19B37D4E6C8FA205ULL) {
        syscall2(SYS_DEBUG_U64, (u64) "huge memobj data check failed",
                 *huge_last);
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }
    u64 huge_unmap_rc = syscall2(SYS_MEMOBJ_UNMAP, huge_cap, 0x200000);
    if ((long)huge_unmap_rc != 0) {
        syscall2(SYS_DEBUG_U64, (u64) "huge memobj unmap failed",
                 huge_unmap_rc);
        syscall1(SYS_THREAD_EXIT, 0);
        for (;;) __asm__ volatile("pause");
    }
    syscall1(SYS_DEBUG_LOG, (u64) "2 MiB MemoryObject map/unmap PASS");

    display_surface_t display = {0};
    if (display_surface_open(&display, 5, 0x70000000) == 0) {
        int draw_rc = display_surface_fill_rect(
            &display, 0, 0, 2, 2, 255, 0, 0);
        int unmap_rc = display_surface_close(&display);
        if (draw_rc == 0 && unmap_rc == 0)
            syscall1(SYS_DEBUG_LOG, (u64) "user framebuffer capability PASS");
        else
            syscall1(SYS_DEBUG_LOG, (u64) "user framebuffer unmap failed");
    } else {
        syscall1(SYS_DEBUG_LOG, (u64) "user framebuffer capability unavailable");
    }

    /* ---- M8: pointer validation + synchronous RPC ---- */

    u64 bad1 = syscall2(SYS_EP_SEND, 0, 0x123);
    syscall2(SYS_DEBUG_U64, (u64) "bad msg ptr rc (expect -1)", bad1);
    u64 bad2 = syscall2(SYS_DEBUG_LOG, 0xFFFFFFFFFFFFFFFFULL, 0);
    syscall2(SYS_DEBUG_U64, (u64) "bad str ptr rc (expect -1)", bad2);

    m.label = 200;
    u64 c0 = rdtsc();
    syscall2(SYS_EP_CALL, 0, (u64)&m);
    u64 call_dt = rdtsc() - c0;
    syscall2(SYS_DEBUG_U64, (u64) "ep_call reply label", m.label);
    syscall2(SYS_DEBUG_U64, (u64) "ep_call roundtrip cycles (qemu tcg)", call_dt);

    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}
