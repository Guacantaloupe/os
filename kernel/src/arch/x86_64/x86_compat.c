#include "x86_compat.h"

#include "gdt.h"
#include "x86_ldt.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../smp.h"
#include "../../string.h"

#define COMPAT_SYS_EXIT 1U
#define COMPAT_SYS_GETPID 20U
#define COMPAT_SYS_MODIFY_LDT 123U
#define COMPAT_SYS_SET_THREAD_AREA 243U
#define COMPAT_SYS_GET_THREAD_AREA 244U
#define COMPAT_ENOSYS 38
#define COMPAT_EFAULT 14
#define COMPAT_EINVAL 22
#define COMPAT_ESRCH 3

_Static_assert(offsetof(x86_compat_syscall_frame_t, r15) == 112 &&
                   offsetof(x86_compat_syscall_frame_t, rip) == 120 &&
                   offsetof(x86_compat_syscall_frame_t, cs) == 128 &&
                   offsetof(x86_compat_syscall_frame_t, rflags) == 136 &&
                   offsetof(x86_compat_syscall_frame_t, rsp) == 144 &&
                   offsetof(x86_compat_syscall_frame_t, ss) == 152 &&
                   sizeof(x86_compat_syscall_frame_t) == 160,
               "int 0x80 frame layout is consumed by syscall_entry.S");

/* i386 struct user_desc, as consumed by set_thread_area/get_thread_area. */
typedef struct x86_compat_user_desc {
    uint32_t entry_number;
    uint32_t base_addr;
    uint32_t limit;
    uint32_t flags; /* seg_32bit:1, contents:2, read_exec_only:1,
                     * limit_in_pages:1, seg_not_present:1, useable:1, lm:1 */
} x86_compat_user_desc_t;
_Static_assert(sizeof(x86_compat_user_desc_t) == 16,
               "i386 user_desc ABI is 16 bytes");

/* User copies in this path run with interrupts disabled and do not hold the
 * scheduler lock. SMAP is opened only for the bounded copy, matching the
 * Linux syscall copy helpers. */
static int compat_user_range_ok(thread_t *t, uint64_t addr, uint64_t len,
                                int write) {
    return t && vmm_user_range_ok(t->pml4, addr, len, write);
}

static int compat_copy_from_user(thread_t *t, void *dest, uint64_t source,
                                 uint64_t len) {
    if (!dest || !compat_user_range_ok(t, source, len, 0)) return -1;
    int smap = percpu_self()->smap_enabled != 0;
    if (smap) __asm__ volatile("stac" ::: "memory");
    memcpy(dest, (const void *)(uintptr_t)source, (size_t)len);
    if (smap) __asm__ volatile("clac" ::: "memory");
    return 0;
}

static int compat_copy_to_user(thread_t *t, uint64_t dest, const void *source,
                               uint64_t len) {
    if (!source || !compat_user_range_ok(t, dest, len, 1)) return -1;
    int smap = percpu_self()->smap_enabled != 0;
    if (smap) __asm__ volatile("stac" ::: "memory");
    memcpy((void *)(uintptr_t)dest, source, (size_t)len);
    if (smap) __asm__ volatile("clac" ::: "memory");
    return 0;
}

/* Linux's tls_desc_okay(): all-zero descriptors mean "no segment"; otherwise
 * only present 32-bit data/expand-down segments belong in the TLS array. */
static int compat_tls_desc_ok(const x86_compat_user_desc_t *info) {
    if (!info->base_addr && !info->limit && !(info->flags & 0x7fU)) return 1;
    uint32_t seg_32bit = info->flags & 1U;
    uint32_t contents = (info->flags >> 1) & 3U;
    uint32_t not_present = (info->flags >> 5) & 1U;
    return seg_32bit && contents <= 1U && !not_present;
}

/* Encode a user_desc the same way Linux fill_ldt() does: a DPL3 descriptor
 * whose access/flags come from user_desc. We only accept present 32-bit data
 * segments, matching tls_desc_okay(). */
static uint64_t compat_encode_tls_descriptor(
    const x86_compat_user_desc_t *info) {
    if (!info->base_addr && !info->limit && !(info->flags & 0x7fU))
        return 0; /* empty TLS slot */
    uint32_t flags = info->flags;
    uint8_t type = (uint8_t)(((flags & 8U) ? 0U : 2U) |
                             (((flags >> 1) & 3U) << 2));
    uint8_t access = (uint8_t)(0x80U | 0x60U | 0x10U | type); /* P|DPL3|S */
    uint8_t dflags = (uint8_t)((((flags >> 4) & 1U) << 3) | /* G */
                               ((flags & 1U) << 2) |         /* D/B */
                               ((flags >> 6) & 1U));         /* AVL */
    return gdt_encode_descriptor(info->base_addr, info->limit, access, dflags);
}

static void compat_fill_user_desc(x86_compat_user_desc_t *info, uint64_t desc,
                                  uint32_t entry_number) {
    memset(info, 0, sizeof(*info));
    info->entry_number = entry_number;
    if (!desc) return;
    uint32_t access = (uint32_t)((desc >> 40) & 0xffU);
    uint32_t dflags = (uint32_t)((desc >> 52) & 0xfU);
    info->base_addr = (uint32_t)((desc >> 16) & 0xffffffU) |
                      (uint32_t)((desc >> 56) << 24);
    info->limit = (uint32_t)(desc & 0xffffU) |
                  (uint32_t)(((desc >> 48) & 0xfU) << 16);
    info->flags = ((dflags >> 2) & 1U) |              /* seg_32bit */
                  (((access >> 2) & 3U) << 1) |       /* contents */
                  (((access & 2U) ? 0U : 1U) << 3) |  /* read_exec_only */
                  (((dflags >> 3) & 1U) << 4) |       /* limit_in_pages */
                  (((access & 0x80U) ? 0U : 1U) << 5) | /* seg_not_present */
                  ((dflags & 1U) << 6);               /* useable */
}

static int64_t compat_set_thread_area(thread_t *self, uint32_t address) {
    x86_compat_user_desc_t info;
    if (compat_copy_from_user(self, &info, address, sizeof(info)) != 0)
        return -COMPAT_EFAULT;
    if (!compat_tls_desc_ok(&info)) return -COMPAT_EINVAL;

    uint32_t entry = info.entry_number;
    if (entry == UINT32_MAX) {
        int slot = -1;
        for (int i = 0; i < GDT_TLS_ENTRY_COUNT; ++i) {
            if (!self->x86_tls_descriptors[i]) {
                slot = i;
                break;
            }
        }
        if (slot < 0) return -COMPAT_ESRCH;
        entry = GDT_TLS_FIRST_ENTRY + (uint32_t)slot;
    } else if (entry < GDT_TLS_FIRST_ENTRY ||
               entry >= GDT_TLS_FIRST_ENTRY + GDT_TLS_ENTRY_COUNT) {
        return -COMPAT_EINVAL;
    }
    info.entry_number = entry;
    int slot = (int)(entry - GDT_TLS_FIRST_ENTRY);
    uint64_t descriptor = compat_encode_tls_descriptor(&info);
    self->x86_tls_descriptors[slot] = descriptor;
    /* The current CPU's GDT is the live one. Install immediately so a user
     * load of this selector sees the new base; context switch installs the
     * next thread's descriptors into the same slots. */
    percpu_self()->gdt[entry] = descriptor;
    uint16_t modified = GDT_TLS_SELECTOR(entry);
    uint16_t fs_selector;
    __asm__ volatile("mov %%fs, %0" : "=r"(fs_selector));
    if (fs_selector == modified)
        __asm__ volatile("movw %0, %%fs" : : "r"(fs_selector) : "memory");
    if (compat_copy_to_user(self, address, &info, sizeof(info)) != 0)
        return -COMPAT_EFAULT;
    return 0;
}

static int64_t compat_get_thread_area(thread_t *self, uint32_t address) {
    x86_compat_user_desc_t info;
    if (compat_copy_from_user(self, &info, address, sizeof(info)) != 0)
        return -COMPAT_EFAULT;
    uint32_t entry = info.entry_number;
    if (entry == UINT32_MAX || entry < GDT_TLS_FIRST_ENTRY ||
        entry >= GDT_TLS_FIRST_ENTRY + GDT_TLS_ENTRY_COUNT)
        return -COMPAT_EINVAL;
    compat_fill_user_desc(&info,
                          self->x86_tls_descriptors[
                              entry - GDT_TLS_FIRST_ENTRY],
                          entry);
    if (compat_copy_to_user(self, address, &info, sizeof(info)) != 0)
        return -COMPAT_EFAULT;
    return 0;
}

void x86_compat_int80_dispatch(x86_compat_syscall_frame_t *frame) {
    if (!frame) return;
    thread_t *self = sched_current();
    /* Both compatibility-mode (CS=0x23) and 64-bit (CS=0x33) user code may
     * use int 0x80: new WoW64's alloc_fs_sel/modify_ldt helpers switch to a
     * low 32-bit stack and execute int 0x80 while still in 64-bit mode.
     * Anything that is not a ring-3 user context gets ENOSYS. */
    if (!self || !self->user_rip ||
        !(frame->cs == GDT_USER32_CODE_SELECTOR ||
          frame->cs == GDT_USER64_CODE_SELECTOR) ||
        frame->ss != GDT_USER_DATA_SELECTOR) {
        frame->rax = (uint32_t)COMPAT_ENOSYS;
        return;
    }

    /* This compatibility ABI intentionally exposes only the small set of
     * int-0x80 helpers above.  Signal-number syscalls (kill/tgkill,
     * rt_sigaction, rt_sigprocmask, rt_sigreturn and the real-time signal
     * operations) are not part of the 32-bit interface and fall through to
     * ENOSYS.  Do not add 32-bit signal frames here; the existing 64-bit
     * Wine/WoW64 handler path is the only signal path for CS=0x23 callers. */
    switch ((uint32_t)frame->rax) {
    case COMPAT_SYS_GETPID:
        /* The current OS has no Linux PID namespace; expose the scheduler
         * thread group id, which is nonzero and stable for the process. */
        frame->rax = self->group_id;
        break;
    case COMPAT_SYS_EXIT:
        /* i386 exit(status) terminates the whole thread group. This is
         * unreachable after the scheduler switches away. */
        thread_exit_group_with_status((int32_t)(uint32_t)frame->rbx);
        break;
    case COMPAT_SYS_MODIFY_LDT:
        frame->rax = (uint64_t)x86_modify_ldt(
            self, (uint32_t)frame->rbx, (uint32_t)frame->rcx,
            (uint32_t)frame->rdx);
        break;
    case COMPAT_SYS_SET_THREAD_AREA:
        frame->rax = (uint64_t)compat_set_thread_area(
            self, (uint32_t)frame->rbx);
        break;
    case COMPAT_SYS_GET_THREAD_AREA:
        frame->rax = (uint64_t)compat_get_thread_area(
            self, (uint32_t)frame->rbx);
        break;
    default:
        frame->rax = (uint32_t)COMPAT_ENOSYS;
        break;
    }
    linux_x86_64_compat_int80_complete(self, frame);
}
