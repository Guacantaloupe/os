#include "x86_wow64_compat_selftest.h"

#include <stddef.h>
#include <stdint.h>
#include "apic.h"
#include "../../kprintf.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../string.h"
#include "../../../include/abi/linux_signal_x86_64.h"

#define WOW64_CODE_VA 0x0000000000400000ULL
#define WOW64_DATA_VA 0x0000000000500000ULL
#define WOW64_STACK_PAGE 0x00000000005ff000ULL
#define WOW64_STACK_TOP 0x0000000000600000ULL
#define WOW64_ALTSTACK_PAGE 0x00000000006ff000ULL

/* Offsets the raw 64-bit signal handler reads from the kernel ucontext. */
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, cs) == 184,
               "handler ucontext cs offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, gs) == 186,
               "handler ucontext gs offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, fs) == 188,
               "handler ucontext fs offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, ss) == 190,
               "handler ucontext ss offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, rsp) == 160,
               "handler ucontext rsp offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, rip) == 168,
               "handler ucontext rip offset");
_Static_assert(offsetof(linux_x86_64_ucontext_t, mcontext) +
                       offsetof(linux_x86_64_sigcontext_t, rax) == 144,
               "handler ucontext rax offset");

extern const uint8_t x86_wow64_compat_payload_blob[];
extern const uint8_t x86_wow64_compat_payload_blob_end[];

static void wow64_wait_quiesced(uint64_t group_id) {
    uint64_t deadline = apic_ticks() + 600U;
    int quiesced = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) return;
        sched_yield();
    }
    if (!quiesced) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("x86 compat32 LDT/signal selftest did not quiesce");
    }
}

void x86_wow64_compat_selftest(void) {
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t data = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    uint64_t altstack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !data || !stack || !altstack)
        kpanic("x86 compat32 LDT/signal selftest allocation failed");
    memset((void *)pmm_phys_to_virt(code), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(data), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(stack), 0, PAGE_SIZE);
    memset((void *)pmm_phys_to_virt(altstack), 0, PAGE_SIZE);
    size_t payload_size =
        (size_t)(x86_wow64_compat_payload_blob_end -
                 x86_wow64_compat_payload_blob);
    if (!payload_size || payload_size > PAGE_SIZE)
        kpanic("x86 compat32 LDT/signal selftest payload size invalid");
    memcpy((void *)pmm_phys_to_virt(code), x86_wow64_compat_payload_blob,
           payload_size);
    if (vmm_map_user_owned_code(pml4, WOW64_CODE_VA, code) != 0 ||
        vmm_map_user_owned(pml4, WOW64_DATA_VA, data, 1) != 0 ||
        vmm_map_user_owned(pml4, WOW64_STACK_PAGE, stack, 1) != 0 ||
        vmm_map_user_owned(pml4, WOW64_ALTSTACK_PAGE, altstack, 1) != 0)
        kpanic("x86 compat32 LDT/signal selftest mapping failed");

    thread_t *task = thread_create_user(
        "linux-wow64-compat", WOW64_CODE_VA, WOW64_STACK_TOP, pml4, 0, 0);
    if (!task) kpanic("x86 compat32 LDT/signal selftest thread failed");
    uint64_t group_id = task->group_id;
    if (thread_set_linux_x86_64_abi(task) != 0 ||
        thread_start(task) != 0) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("x86 compat32 LDT/signal selftest thread could not start");
    }
    volatile uint8_t *result =
        (volatile uint8_t *)pmm_phys_to_virt(data);
#define WOW64_D32(offset) \
    (*(volatile uint32_t *)(result + (offset)))
#define WOW64_D64(offset) \
    (*(volatile uint64_t *)(result + (offset)))
    /* Keep the user thread alive while reading the result page, so the
     * process cannot be reaped and its frames reused under us. The payload
     * publishes a completion marker and waits for the release flag. */
    uint64_t deadline = apic_ticks() + 600U;
    int done = 0;
    int quiesced = 0;
    while (apic_ticks() < deadline) {
        if (WOW64_D32(0x34) == 0xc0de00d1U) { done = 1; break; }
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) break;
        sched_yield();
    }
    if (!done) {
        kprintf("wow64 compat did not reach completion marker (done=%d quiesced=%d)\n",
                done, quiesced);
        if (!quiesced) {
            sched_lock();
            (void)sched_kill_user_group_locked(group_id);
            sched_unlock();
        }
        kpanic("x86 compat32 LDT/signal selftest did not complete");
    }
    uint32_t rt_sigaction_rc = WOW64_D32(0x1a0);
    uint32_t sigaltstack_rc = WOW64_D32(0x1a4);
    uint32_t ldt_write_rc = WOW64_D32(0x1a8);
    uint32_t ldt_read_rc = WOW64_D32(0x1ac);
    uint64_t ldt_entry0 = WOW64_D64(0x1c0);
    uint32_t fail_marker = WOW64_D32(0x1b0);
    uint32_t gs_base_rc = WOW64_D32(0x1b4);
    uint32_t handler_gs_read = WOW64_D32(0x30);
    uint32_t handler_gs_write = WOW64_D32(0x54);
    uint32_t observed_cs = WOW64_D32(0x00);
    uint32_t observed_ss = WOW64_D32(0x04);
    uint32_t observed_fs = WOW64_D32(0x08);
    uint32_t observed_gs = WOW64_D32(0x0c);
    uint32_t saved_rip = WOW64_D32(0x10);
    uint32_t saved_rsp = WOW64_D32(0x14);
    uint32_t saved_rax = WOW64_D32(0x18);
    uint32_t handler_marker = WOW64_D32(0x1c);
    uint32_t pre_signal_marker = WOW64_D32(0x20);
    uint32_t after_int3_marker = WOW64_D32(0x24);
    uint32_t restored_rax = WOW64_D32(0x28);
    uint32_t redirect_marker = WOW64_D32(0x2c);
    uint32_t fs_pre1 = WOW64_D32(0x40);
    uint32_t fs_pre2 = WOW64_D32(0x44);
    uint32_t fs_post = WOW64_D32(0x48);
    uint64_t ldt_readback = WOW64_D64(0x1c8);
    int ok = 1;
    if (rt_sigaction_rc != 0 || sigaltstack_rc != 0 ||
        ldt_write_rc != 0 || ldt_read_rc != 16U || fail_marker != 0 ||
        gs_base_rc != 0)
        ok = 0;
    if (ldt_entry0 != 0) ok = 0;
    if (handler_gs_read != 0x1234abcdU || handler_gs_write != 0x66667777U)
        ok = 0;
    if (observed_cs != 0x23U || observed_ss != 0x2bU ||
        observed_fs != 0x0fU || observed_gs != 0x2bU)
        ok = 0;
    if (saved_rip < 0x00400000U || saved_rip >= 0x00401000U ||
        saved_rsp != 0x005ff800U || saved_rax != 0x0fU)
        ok = 0;
    if (handler_marker != 0x48484848U ||
        pre_signal_marker != 0x51515151U || after_int3_marker != 0U ||
        restored_rax != 0x12345678U || redirect_marker != 0x33333333U)
        ok = 0;
    if (fs_pre1 != 0x11223344U || fs_pre2 != 0x55667788U ||
        fs_post != 0x77777777U)
        ok = 0;
    if (ldt_readback != 0x0050f35000000fffULL) ok = 0;
    if (!ok) {
        kprintf("wow64 compat results: act=%x stack=%x ldtw=%x ldtr=%x fail=%x gsbase=%x gsr=%x gsw=%x cs=%x ss=%x fs=%x gs=%x srip=%x srsp=%x srax=%x hm=%x pre=%x after=%x eax=%x redirect=%x fsp=%x fsp2=%x fspost=%x desc=%lx\n",
                rt_sigaction_rc, sigaltstack_rc, ldt_write_rc, ldt_read_rc,
                fail_marker, gs_base_rc, handler_gs_read, handler_gs_write,
                observed_cs, observed_ss, observed_fs, observed_gs, saved_rip,
                saved_rsp, saved_rax, handler_marker, pre_signal_marker,
                after_int3_marker, restored_rax, redirect_marker, fs_pre1,
                fs_pre2, fs_post, ldt_readback);
        kpanic("x86 compat32 LDT/signal selftest mismatch");
    }
    /* Let the compat thread exit through int 0x80 and wait for cleanup before
     * logging success, so a later gate cannot observe a half-torn-down test. */
    *(volatile uint32_t *)(result + 0x38) = 1U;
    wow64_wait_quiesced(group_id);
    kprintf("compat32: LDT modify_ldt int 0x80 from CS=0x33 PASS (write=0 read=16 selector=0x0f desc=%lx)\n",
            ldt_readback);
    kprintf("compat32: CS=0x23 exception to 64-bit rt_sigframe/rt_sigreturn PASS (cs=23 rip=%x rsp=%x fs=%x eax=%x)\n",
            saved_rip, saved_rsp, observed_fs, restored_rax);
#undef WOW64_D32
#undef WOW64_D64
}
