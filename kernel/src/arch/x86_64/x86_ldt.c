#include "x86_ldt.h"

#include "gdt.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/thread.h"
#include "../../smp.h"
#include "../../string.h"

#define X86_EINVAL 22
#define X86_EFAULT 14
#define X86_ENOMEM 12
#define X86_ENOSYS 38

#define X86_LDT_CONTENTS_DATA 0U
#define X86_LDT_CONTENTS_STACK 1U
#define X86_LDT_CONTENTS_CODE 2U

typedef struct {
    uint32_t entry_number;
    uint32_t base_addr;
    uint32_t limit;
    uint32_t flags;
} x86_ldt_user_desc_t;

_Static_assert(sizeof(x86_ldt_user_desc_t) == 16,
               "i386 user_desc must be 16 bytes");

typedef struct {
    uint32_t seg_32bit : 1;
    uint32_t contents : 2;
    uint32_t read_exec_only : 1;
    uint32_t limit_in_pages : 1;
    uint32_t seg_not_present : 1;
    uint32_t useable : 1;
    uint32_t lm : 1;
    uint32_t reserved : 24;
} x86_ldt_user_flags_t;

_Static_assert(sizeof(x86_ldt_user_flags_t) == 4,
               "i386 user_desc flag word must be 4 bytes");

static int ldt_user_range(thread_t *thread, uint64_t address, uint64_t length,
                          int write) {
    if (!thread || !address || !length) return 0;
    return vmm_user_range_ok(thread->pml4, address, length, write) != 0;
}

static int ldt_copy_from_user(thread_t *thread, void *destination,
                              uint64_t source, uint64_t length) {
    if (!destination || !ldt_user_range(thread, source, length, 0)) return -1;
    int smap = percpu_self()->smap_enabled != 0;
    if (smap) __asm__ volatile("stac" ::: "memory");
    memcpy(destination, (const void *)(uintptr_t)source, (size_t)length);
    if (smap) __asm__ volatile("clac" ::: "memory");
    return 0;
}

static int ldt_copy_to_user(thread_t *thread, uint64_t destination,
                            const void *source, uint64_t length) {
    if (!source || !ldt_user_range(thread, destination, length, 1)) return -1;
    int smap = percpu_self()->smap_enabled != 0;
    if (smap) __asm__ volatile("stac" ::: "memory");
    memcpy((void *)(uintptr_t)destination, source, (size_t)length);
    if (smap) __asm__ volatile("clac" ::: "memory");
    return 0;
}

void x86_ldt_activate_process(thread_linux_process_t *process) {
    if (process && process->ldt_phys)
        gdt_set_ldt(pmm_phys_to_virt(process->ldt_phys));
    else
        gdt_set_ldt(0);
}

void x86_ldt_free_process(thread_linux_process_t *process) {
    if (!process || !process->ldt_phys) return;
    pmm_free_frames(process->ldt_phys, process->ldt_pages);
    process->ldt_phys = 0;
    process->ldt_pages = 0;
}

/* Caller serializes the parent's LDT writers (process->lock). */
int x86_ldt_copy_process(thread_linux_process_t *child,
                         thread_linux_process_t *parent) {
    if (!child || !parent) return -1;
    if (!parent->ldt_phys) return 0;
    uint64_t phys = pmm_alloc_frames(X86_LDT_PAGES);
    if (!phys) return -1;
    memcpy((void *)pmm_phys_to_virt(phys),
           (const void *)pmm_phys_to_virt(parent->ldt_phys), X86_LDT_BYTES);
    child->ldt_phys = phys;
    child->ldt_pages = X86_LDT_PAGES;
    return 0;
}

static int ldt_ensure_locked(thread_linux_process_t *process) {
    if (process->ldt_phys) return 0;
    uint64_t phys = pmm_alloc_frames(X86_LDT_PAGES);
    if (!phys) return -X86_ENOMEM;
    memset((void *)pmm_phys_to_virt(phys), 0, X86_LDT_BYTES);
    process->ldt_phys = phys;
    process->ldt_pages = X86_LDT_PAGES;
    return 0;
}

static int ldt_fill_descriptor(const x86_ldt_user_desc_t *info, int oldmode,
                               uint64_t *descriptor_out) {
    if (!info || !descriptor_out) return -X86_EINVAL;
    x86_ldt_user_flags_t flags;
    memcpy(&flags, &info->flags, sizeof(flags));
    uint32_t contents = flags.contents;
    if (contents > X86_LDT_CONTENTS_CODE) {
        /* Linux permits contents=3 only in the new mode for a not-present
         * descriptor; it is not a normal code/data selector. */
        if (contents != 3U || oldmode || !flags.seg_not_present)
            return -X86_EINVAL;
    }
    int empty = !info->base_addr && !info->limit &&
                contents == X86_LDT_CONTENTS_DATA &&
                flags.read_exec_only && !flags.seg_32bit &&
                !flags.limit_in_pages && flags.seg_not_present &&
                !flags.useable;
    if ((oldmode && !info->base_addr && !info->limit) || empty) {
        *descriptor_out = 0;
        return 0;
    }
    /* This OS does not implement 16-bit segments (Linux CONFIG_X86_16BIT);
     * Wine's WoW64 descriptors are all 32-bit D/B segments. */
    if (!flags.seg_32bit) return -X86_EINVAL;
    uint8_t type = (uint8_t)(((flags.read_exec_only ^ 1U) << 1) |
                             (contents << 2) | 1U); /* accessed */
    uint8_t access = (uint8_t)(0x80U | 0x60U | 0x10U | type); /* P|DPL3|S */
    if (flags.seg_not_present) access &= (uint8_t)~0x80U;
    uint8_t dflags = (uint8_t)((flags.limit_in_pages ? 8U : 0U) |
                               (flags.seg_32bit ? 4U : 0U) |
                               (flags.useable ? 1U : 0U));
    if (oldmode) dflags &= (uint8_t)~1U; /* legacy mode clears AVL */
    *descriptor_out = gdt_encode_descriptor(info->base_addr, info->limit,
                                            access, dflags);
    return 0;
}

static int64_t ldt_read(thread_t *thread, thread_linux_process_t *process,
                        uint64_t user_ptr, uint64_t bytecount) {
    if (bytecount > X86_LDT_BYTES) bytecount = X86_LDT_BYTES;
    if (!bytecount) return 0;
    uint64_t flags = spin_lock_irqsave(&process->lock);
    if (!process->ldt_phys) {
        spin_unlock_irqrestore(&process->lock, flags);
        return 0; /* Linux returns 0 when no LDT exists. */
    }
    const uint8_t *table =
        (const uint8_t *)pmm_phys_to_virt(process->ldt_phys);
    if (!ldt_user_range(thread, user_ptr, bytecount, 1)) {
        spin_unlock_irqrestore(&process->lock, flags);
        return -X86_EFAULT;
    }
    int rc = ldt_copy_to_user(thread, user_ptr, table, bytecount);
    spin_unlock_irqrestore(&process->lock, flags);
    return rc == 0 ? (int64_t)bytecount : -X86_EFAULT;
}

static int64_t ldt_read_default(thread_t *thread, uint64_t user_ptr,
                                uint64_t bytecount) {
    /* Linux's default LDT on x86-64 is 128 zero bytes. */
    static const uint8_t default_ldt[128];
    if (bytecount > sizeof(default_ldt)) bytecount = sizeof(default_ldt);
    if (!bytecount) return 0;
    if (ldt_copy_to_user(thread, user_ptr, default_ldt, bytecount) != 0)
        return -X86_EFAULT;
    return (int64_t)bytecount;
}

static int64_t ldt_write(thread_t *thread, thread_linux_process_t *process,
                         uint64_t user_ptr, uint64_t bytecount,
                         int oldmode) {
    if (bytecount != sizeof(x86_ldt_user_desc_t)) return -X86_EINVAL;
    x86_ldt_user_desc_t info;
    if (ldt_copy_from_user(thread, &info, user_ptr, sizeof(info)) != 0)
        return -X86_EFAULT;
    if (info.entry_number >= X86_LDT_ENTRIES) return -X86_EINVAL;
    uint64_t descriptor = 0;
    int fill_rc = ldt_fill_descriptor(&info, oldmode, &descriptor);
    if (fill_rc != 0) return fill_rc;

    uint64_t flags = spin_lock_irqsave(&process->lock);
    int64_t result = ldt_ensure_locked(process);
    if (result == 0) {
        uint64_t *table = (uint64_t *)pmm_phys_to_virt(process->ldt_phys);
        table[info.entry_number] = descriptor;
        x86_ldt_activate_process(process);
    }
    spin_unlock_irqrestore(&process->lock, flags);
    return result;
}

int64_t x86_modify_ldt(struct thread *opaque_thread, uint32_t func,
                       uint64_t user_ptr, uint64_t bytecount) {
    if (!opaque_thread) return -X86_EINVAL;
    thread_t *thread = (thread_t *)opaque_thread;
    thread_linux_process_t *process = thread->linux_process;
    if (!process) return -X86_EINVAL;
    switch (func) {
    case 0:
        return ldt_read(thread, process, user_ptr, bytecount);
    case 1:
        return ldt_write(thread, process, user_ptr, bytecount, 1);
    case 2:
        return ldt_read_default(thread, user_ptr, bytecount);
    case 0x11:
        return ldt_write(thread, process, user_ptr, bytecount, 0);
    default:
        return -X86_ENOSYS;
    }
}
