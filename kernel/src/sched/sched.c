#include "sched.h"
#include "../net/netdev_endpoint.h"

#include "../app_manager.h"
#include "../../include/abi/win64_process.h"

#if defined(__x86_64__)
#include "../arch/x86_64/gdt.h"
#include "../arch/x86_64/x86_ldt.h"
#endif
#include "../io.h"
#include "../kprintf.h"
#include "../mm/kmalloc.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../obj/endpoint.h"
#include "../obj/addrspace.h"
#include "../obj/memobj.h"
#include "../obj/mmio.h"
#include "../storage/lwext4_vfs.h"
#include "../storage/fatfs_sync.h"
#include "../storage/block.h"
#include "../smp.h"
#include "../string.h"
#include "../sync.h"
#if defined(__x86_64__)
#include "../arch/x86_64/apic.h"
#else
extern uint64_t apic_ticks(void);
#endif
#include "../syscall/syscall.h"

_Static_assert(THREAD_TABLE_INITIAL_CAPACITY <= THREAD_TABLE_LIMIT,
               "initial thread table must fit the maximum capacity");
_Static_assert(THREAD_USER_TABLE_LIMIT + THREAD_KERNEL_THREAD_RESERVE ==
                   THREAD_TABLE_LIMIT,
               "user thread quota must preserve kernel reserve slots");
_Static_assert(THREAD_KERNEL_THREAD_RESERVE > 0U &&
                   THREAD_KERNEL_THREAD_RESERVE < THREAD_TABLE_LIMIT,
               "kernel thread reserve must leave user capacity");
_Static_assert(THREAD_USER_GROUP_LIMIT <= THREAD_USER_TABLE_LIMIT,
               "per-process thread quota cannot exceed system user quota");
#if defined(__aarch64__)
#define KERNEL_STACK_SIZE (64 * 1024)
#else
#define KERNEL_STACK_SIZE (64 * 1024)
#endif
#define QUANTUM_TICKS 5 /* 50 ms at 100 Hz */
#define MAX_CONSECUTIVE_DONATIONS 1
#define USER_GROUP_EXIT_TRACK_LIMIT THREAD_USER_TABLE_LIMIT

#define USER_CS 0x33 /* GDT user code (64-bit) | RPL3 */
#define USER_SS 0x2B /* GDT user data | RPL3 */

static thread_t **threads;
static uint32_t thread_table_capacity;
static int thread_count;
/* Scratch is shared only while scheduler_lock is held. Avoid placing a
 * thread-table-sized process list on the small kernel stack. */
static uint64_t user_group_scratch[THREAD_TABLE_LIMIT];
static uint64_t user_tree_id_scratch[THREAD_TABLE_LIMIT];
static uint64_t next_id = 1; /* Zero is reserved as an invalid thread ID. */
static thread_t *handoff_target;
static uint32_t consecutive_donated_switches;
static thread_t *zombies; /* dead threads awaiting safe reaping */
static thread_t *reaper_thread;
static int reaper_waiting;
typedef struct {
    uint64_t group_id;
    int32_t exit_status;
    uint8_t exited;
    uint8_t exit_status_valid;
} user_group_exit_record_t;
static user_group_exit_record_t user_group_exit_history[
    USER_GROUP_EXIT_TRACK_LIMIT];

/* Global scheduler lock. Held across context_switch; released by the
 * switched-in thread (or by the fresh thread's trampoline). */
static spinlock_t scheduler_lock = SPINLOCK_INIT;

extern void context_switch(thread_t *from, thread_t *to);
extern void usermode_enter(thread_t *t); /* context.S: iretq via frame */
#if defined(__aarch64__)
extern void aarch64_usermode_enter_on_stack(thread_t *t, uint64_t kstack_top);
extern void aarch64_usermode_enter_linux_clone(
    uint64_t kstack_top, const thread_linux_aarch64_clone_frame_t *frame,
    uint64_t user_stack);
#endif
#if defined(__x86_64__)
extern void usermode_enter_linux_clone(
    thread_t *t, const thread_linux_clone_context_t *context);
extern void usermode_enter_compat32(thread_t *t);
#endif
static _Noreturn void thread_trampoline(void);
static _Noreturn void idle_loop(void *arg);
static _Noreturn void reaper_loop(void *arg);
static void sched_notify_user_group_quiesced_locked(uint64_t group_id);

void sched_lock(void) {
    spin_lock_irqsave(&scheduler_lock);
}

void sched_unlock(void) {
    spin_unlock_irq_on(&scheduler_lock);
}

uint64_t sched_lock_irqsave(void) {
    return spin_lock_irqsave(&scheduler_lock);
}

void sched_unlock_irqrestore(uint64_t flags) {
    spin_unlock_irqrestore(&scheduler_lock, flags);
}

/* Caller holds scheduler_lock. The array grows geometrically and never moves
 * after a slot is handed out in a way visible outside the scheduler lock. */
static int thread_table_reserve_locked(uint32_t needed) {
    if (needed > THREAD_TABLE_LIMIT) return -1;
    if (needed <= thread_table_capacity) return 0;

    uint32_t capacity = thread_table_capacity
        ? thread_table_capacity : THREAD_TABLE_INITIAL_CAPACITY;
    while (capacity < needed) {
        if (capacity > THREAD_TABLE_LIMIT / 2U) {
            capacity = THREAD_TABLE_LIMIT;
            break;
        }
        capacity *= 2U;
    }
    if ((uint64_t)capacity > UINT64_MAX / sizeof(*threads)) return -1;
    thread_t **replacement = kmalloc((size_t)capacity * sizeof(*threads));
    if (!replacement) return -1;
    if (thread_count > 0)
        memcpy(replacement, threads,
               (size_t)thread_count * sizeof(*threads));
    thread_t **previous = threads;
    threads = replacement;
    thread_table_capacity = capacity;
    if (previous) kfree(previous);
    return 0;
}

/* Caller holds scheduler_lock. Memory exhaustion is reported as lack of a
 * slot; the thread allocator has not run yet in the creation paths. */
static int thread_table_slot_available_locked(void) {
    if (thread_count < 0 || (uint32_t)thread_count >= THREAD_TABLE_LIMIT)
        return -1;
    return thread_table_reserve_locked((uint32_t)thread_count + 1U);
}

static _Noreturn void idle_loop(void *arg) {
    (void)arg;
    for (;;) {
        cpu_halt();
    }
}

static void fabricate_context(thread_t *t) {
#if defined(__aarch64__)
    uint64_t *sp = (uint64_t *)((uint64_t)t->stack_base + t->stack_size) - 12;
    sp[0] = 0; /* x29 */
    sp[1] = (uint64_t)thread_trampoline; /* x30, ret target */
    for (int i = 2; i < 12; ++i) sp[i] = 0; /* x27..x19 */
    t->rsp = (uint64_t)sp;
#else
    /* Layout matches context_switch's pop sequence, with one padding slot
     * so the trampoline enters 16-byte aligned. */
    uint64_t *sp = (uint64_t *)((uint64_t)t->stack_base + t->stack_size);
    *--sp = 0; /* alignment padding */
    *--sp = (uint64_t)thread_trampoline; /* ret target */
    *--sp = 0; /* rbp */
    *--sp = 0; /* rbx */
    *--sp = 0; /* r12 */
    *--sp = 0; /* r13 */
    *--sp = 0; /* r14 */
    *--sp = 0; /* r15 */
    t->rsp = (uint64_t)sp;
#endif
}

static thread_t *thread_alloc(const char *name) {
    thread_t *t = kmalloc(sizeof(thread_t));
    uint64_t *stack = vmm_kernel_stack_alloc(KERNEL_STACK_SIZE);
    if (!t || !stack) {
        if (stack) vmm_kernel_stack_free(stack, KERNEL_STACK_SIZE);
        if (t) kfree(t);
        return 0;
    }
    memset(t, 0, sizeof(*t));
#if defined(__x86_64__)
    /* Architectural reset values for x87 control and MXCSR. */
    t->fp_state[0] = 0x7F;
    t->fp_state[1] = 0x03;
    t->fp_state[24] = 0x80;
    t->fp_state[25] = 0x1F;
#endif
    t->id = next_id++;
    t->group_id = t->id;
    t->cpu_affinity_mask = UINT64_MAX;
#if defined(__x86_64__)
    /* New user contexts start with the normal base-zero user data selector;
     * a later i386 set_thread_area may replace it with a TLS selector. */
    t->x86_fs_selector = GDT_USER_DATA_SELECTOR;
#endif
    t->name = name;
    t->linux_prctl_dumpable = 1;
    t->state = THREAD_BLOCKED;
    t->stack_base = stack;
    t->stack_size = KERNEL_STACK_SIZE;
    t->kstack_top = (uint64_t)stack + KERNEL_STACK_SIZE;
    t->pml4 = vmm_kernel_pml4();
    fabricate_context(t);
    /* fabricate_context writes the new stack on this CPU. Clear its local
     * translation so a later remote first-run cannot leave stale TLB state. */
    vmm_kernel_stack_invalidate_local(stack, KERNEL_STACK_SIZE);
    return t;
}

void sched_init(void) {
    percpu_t *pc = percpu_self();

    /* Adopt the boot context as thread 0. */
    if (thread_table_reserve_locked(1) != 0)
        kpanic("sched: cannot allocate initial thread table");
    thread_t *t0 = thread_alloc("boot");
    if (!t0) kpanic("sched: cannot allocate boot thread");
    t0->state = THREAD_RUNNING;
    /* The bootstrap array has room before APs or reaper scheduling begin. */
    threads[thread_count++] = t0;
    pc->current = t0;
    pc->kstack = 0;

    /* The BSP's idle thread starts via the normal trampoline path. */
    thread_t *idle = &pc->idle_thread;
    memset(idle, 0, sizeof(*idle));
    idle->name = "idle";
    idle->state = THREAD_READY;
    idle->stack_base = pc->idle_stack_base;
    idle->stack_size = IDLE_STACK_SIZE;
    idle->kstack_top = pc->idle_stack_top;
    idle->pml4 = vmm_kernel_pml4();
    idle->entry = idle_loop;
    fabricate_context(idle);

    reaper_thread = thread_create("thread-reaper", reaper_loop, 0);
    if (!reaper_thread || thread_start(reaper_thread) != 0)
        kpanic("sched: cannot start thread reaper");
}

thread_t *sched_current(void) {
    return percpu_self()->current;
}

uint16_t sched_user_process_count(void) {
    uint32_t count = 0;
    sched_lock();
    for (int i = 0; i < thread_count; ++i) {
        thread_t *thread = threads[i];
        if (!thread->user_rip || thread->state == THREAD_DEAD) continue;
        uint64_t group = thread->group_id ? thread->group_id : thread->id;
        uint32_t slot = 0;
        while (slot < count && user_group_scratch[slot] != group) ++slot;
        if (slot == count && count < THREAD_TABLE_LIMIT)
            user_group_scratch[count++] = group;
    }
    sched_unlock();
    return count > UINT16_MAX ? UINT16_MAX : (uint16_t)count;
}

static uint64_t sched_online_cpu_mask(void) {
    int count = smp_cpu_count();
    if (count <= 0) return 0;
    if (count >= 64) return UINT64_MAX;
    return (1ULL << (uint32_t)count) - 1ULL;
}

static int sched_thread_allowed_on_cpu(const thread_t *thread,
                                       uint32_t cpu_index) {
    return thread && cpu_index < 64 &&
           (thread->cpu_affinity_mask & (1ULL << cpu_index)) != 0;
}

static thread_t *sched_linux_affinity_target_locked(thread_t *caller,
                                                     int32_t pid,
                                                     int *error_out) {
    if (error_out) *error_out = -3; /* ESRCH */
    if (!caller || !caller->linux_process) {
        if (error_out) *error_out = -1; /* EPERM */
        return NULL;
    }
    if (pid < 0) {
        if (error_out) *error_out = -22; /* EINVAL */
        return NULL;
    }
    if (!pid) return caller;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        if (candidate->id != (uint32_t)pid || !candidate->user_rip ||
            candidate->state == THREAD_DEAD)
            continue;
        if (candidate->linux_process != caller->linux_process) {
            if (error_out) *error_out = -1; /* EPERM */
            return NULL;
        }
        return candidate;
    }
    return NULL;
}

int sched_linux_get_affinity(thread_t *caller, int32_t pid,
                             uint64_t *mask_out) {
    if (!mask_out) return -14; /* EFAULT */
    sched_lock();
    int error = -3;
    thread_t *target = sched_linux_affinity_target_locked(caller, pid,
                                                           &error);
    if (!target) {
        sched_unlock();
        return error;
    }
    *mask_out = target->cpu_affinity_mask & sched_online_cpu_mask();
    sched_unlock();
    return 0;
}

int sched_linux_set_affinity(thread_t *caller, int32_t pid,
                             uint64_t requested_mask) {
    uint64_t mask = requested_mask & sched_online_cpu_mask();
    if (!mask) return -22; /* EINVAL */
    sched_lock();
    int error = -3;
    thread_t *target = sched_linux_affinity_target_locked(caller, pid,
                                                           &error);
    if (!target) {
        sched_unlock();
        return error;
    }
    target->cpu_affinity_mask = mask;
    smp_reschedule_thread(target);
    percpu_t *pc = percpu_self();
    int yield_current = target == pc->current &&
                        !sched_thread_allowed_on_cpu(target, pc->cpu_index);
    sched_unlock();
    if (yield_current) sched_yield();
    return 0;
}

thread_t *thread_create(const char *name, void (*entry)(void *), void *arg) {
    sched_lock();
    if (thread_table_slot_available_locked() != 0) {
        sched_unlock();
        return NULL;
    }
    thread_t *t = thread_alloc(name);
    if (!t) {
        sched_unlock();
        return NULL;
    }
    t->entry = entry;
    t->arg = arg;
    threads[thread_count++] = t;
    sched_unlock();
    return t;
}

int thread_start(thread_t *t) {
    if (!t) return -1;
    sched_lock();
    if (t->state != THREAD_BLOCKED || t->on_cpu) {
        sched_unlock();
        return -1;
    }
    t->state = THREAD_READY;
    sched_unlock();
    return 0;
}

int thread_set_linux_x86_64_abi(thread_t *t) {
#if defined(__x86_64__)
    if (!t) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->address_space) {
        sched_unlock();
        return -1;
    }
    if (t->linux_process || t->syscall_personality != THREAD_SYSCALL_NATIVE) {
        sched_unlock();
        return -1;
    }
    thread_linux_process_t *process = kmalloc(sizeof(*process));
    if (!process) {
        sched_unlock();
        return -1;
    }
    memset(process, 0, sizeof(*process));
    process->pml4 = t->pml4;
    process->refs = 1;
    process->mmap_next_address = 0x0000000100000000ULL;
    process->cwd[0] = '/';
    process->cwd[1] = '\0';
    process->stdio_open_mask = 0x7;
    process->vfs_rights = 0; /* VFS authority is granted by kernel policy. */
    t->linux_process = process;
    t->syscall_personality = THREAD_SYSCALL_LINUX_X86_64;
    t->fs_base = 0;
    sched_unlock();
    return 0;
#else
    (void)t;
    return -1;
#endif
}

int thread_set_linux_exec_path(thread_t *t, const char *path) {
    if (!t || !path || path[0] != '/') return -1;
    size_t length = 0;
    while (length < 4096U && path[length]) ++length;
    if (!length || length >= 4096U) return -1;
    sched_lock();
    if (!t->linux_process) {
        sched_unlock();
        return -1;
    }
    memcpy(t->linux_process->exec_path, path, length + 1U);
    sched_unlock();
    return 0;
}

int thread_set_linux_aarch64_abi(thread_t *t) {
#if defined(__aarch64__)
    if (!t) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->address_space || t->linux_process ||
        t->syscall_personality != THREAD_SYSCALL_NATIVE) {
        sched_unlock();
        return -1;
    }
    thread_linux_process_t *process = kmalloc(sizeof(*process));
    if (!process) {
        sched_unlock();
        return -1;
    }
    memset(process, 0, sizeof(*process));
    process->pml4 = t->pml4;
    process->refs = 1;
    process->mmap_next_address = 0x0000000100000000ULL;
    process->cwd[0] = '/';
    process->cwd[1] = '\0';
    process->stdio_open_mask = 0x7;
    process->brk_base = 0x02000000ULL;
    process->brk_current = process->brk_base;
    process->brk_limit = process->brk_base + 16ULL * 1024 * 1024;
    t->linux_process = process;
    t->syscall_personality = THREAD_SYSCALL_LINUX_AARCH64;
    sched_unlock();
    return 0;
#else
    (void)t;
    return -1;
#endif
}

int thread_set_linux_aarch64_brk(thread_t *t, uint64_t base,
                                 uint64_t limit) {
#if defined(__aarch64__)
    const uint64_t maximum = 16ULL * 1024 * 1024;
    if (!t || !base || base >= limit || (base & (PAGE_SIZE - 1)) ||
        (limit & (PAGE_SIZE - 1)) || limit - base > maximum ||
        limit >= 0x100000000ULL)
        return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64 ||
        !t->linux_process || t->linux_process->brk_pages) {
        sched_unlock();
        return -1;
    }
    t->linux_process->brk_base = base;
    t->linux_process->brk_current = base;
    t->linux_process->brk_limit = limit;
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)base;
    (void)limit;
    return -1;
#endif
}

static int sched_linux_vfs_root_length(const char *root,
                                      size_t *length_out) {
    if (!root || !length_out || root[0] != '/') return -1;
    size_t length = 0;
    while (length < THREAD_LINUX_VFS_ROOT_MAX && root[length]) ++length;
    if (length < 2U || length >= THREAD_LINUX_VFS_ROOT_MAX ||
        root[length - 1U] == '/')
        return -1;

    size_t component_start = 1U;
    for (size_t index = 1U; index <= length; ++index) {
        if (index < length &&
            ((unsigned char)root[index] == (unsigned char)'\\' ||
             (unsigned char)root[index] < 0x20U))
            return -1;
        if (index != length && root[index] != '/') continue;
        size_t component_length = index - component_start;
        if (!component_length ||
            (component_length == 1U && root[component_start] == '.') ||
            (component_length == 2U && root[component_start] == '.' &&
             root[component_start + 1U] == '.'))
            return -1;
        component_start = index + 1U;
    }
    *length_out = length;
    return 0;
}

static int sched_linux_vfs_root_within(const char *root,
                                       const char *parent) {
    if (!root || !parent) return 0;
    size_t root_length = 0, parent_length = 0;
    if (sched_linux_vfs_root_length(root, &root_length) != 0 ||
        sched_linux_vfs_root_length(parent, &parent_length) != 0 ||
        root_length < parent_length ||
        memcmp(root, parent, parent_length) != 0)
        return 0;
    return root_length == parent_length || root[parent_length] == '/';
}

static int sched_linux_vfs_root_list_valid(
    const char *const *roots, uint32_t count) {
    if (count > THREAD_LINUX_VFS_SCOPED_ROOT_COUNT || (count && !roots))
        return 0;
    for (uint32_t i = 0; i < count; ++i) {
        size_t ignored = 0;
        if (sched_linux_vfs_root_length(roots[i], &ignored) != 0) return 0;
        for (uint32_t j = 0; j < i; ++j)
            if (strcmp(roots[i], roots[j]) == 0) return 0;
    }
    return 1;
}

static int sched_linux_vfs_roots_contained(
    const char *const *roots, uint32_t count,
    const char *const *read_roots, uint32_t read_count) {
    for (uint32_t i = 0; i < count; ++i) {
        int contained = 0;
        for (uint32_t j = 0; j < read_count; ++j)
            if (sched_linux_vfs_root_within(roots[i], read_roots[j])) {
                contained = 1;
                break;
            }
        if (!contained) return 0;
    }
    return 1;
}

int thread_set_linux_vfs_scoped_roots(
    thread_t *t, const char *const *read_roots, uint32_t read_count,
    const char *const *exec_roots, uint32_t exec_count,
    const char *const *write_roots, uint32_t write_count) {
    if (!t || !sched_linux_vfs_root_list_valid(read_roots, read_count) ||
        !sched_linux_vfs_root_list_valid(exec_roots, exec_count) ||
        !sched_linux_vfs_root_list_valid(write_roots, write_count) ||
        !sched_linux_vfs_roots_contained(exec_roots, exec_count,
                                         read_roots, read_count) ||
        !sched_linux_vfs_roots_contained(write_roots, write_count,
                                         read_roots, read_count))
        return -1;

    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    thread_linux_process_t *process = t->linux_process;
    memset(process->vfs_read_roots, 0, sizeof(process->vfs_read_roots));
    memset(process->vfs_exec_roots, 0, sizeof(process->vfs_exec_roots));
    memset(process->vfs_write_roots, 0, sizeof(process->vfs_write_roots));
    for (uint32_t i = 0; i < read_count; ++i)
        memcpy(process->vfs_read_roots[i], read_roots[i],
               strlen(read_roots[i]) + 1U);
    for (uint32_t i = 0; i < exec_count; ++i)
        memcpy(process->vfs_exec_roots[i], exec_roots[i],
               strlen(exec_roots[i]) + 1U);
    for (uint32_t i = 0; i < write_count; ++i)
        memcpy(process->vfs_write_roots[i], write_roots[i],
               strlen(write_roots[i]) + 1U);
    process->vfs_read_root_count = (uint8_t)read_count;
    process->vfs_exec_root_count = (uint8_t)exec_count;
    process->vfs_write_root_count = (uint8_t)write_count;
    process->vfs_scoped_roots_enabled = 1U;
    process->vfs_rights = read_count ? THREAD_LINUX_VFS_READ : 0U;
    if (write_count) process->vfs_rights |= THREAD_LINUX_VFS_WRITE;
    sched_unlock();
    return 0;
}

int thread_set_linux_aarch64_vfs_path_root(thread_t *t, const char *root) {
#if defined(__aarch64__)
    size_t length = 0;
    if (!t || sched_linux_vfs_root_length(root, &length) != 0)
        return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64 ||
        !t->linux_process) {
        sched_unlock();
        return -1;
    }
    memset(t->linux_process->vfs_path_root, 0,
           sizeof(t->linux_process->vfs_path_root));
    memcpy(t->linux_process->vfs_path_root, root, length);
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)root;
    return -1;
#endif
}

int thread_set_linux_x86_64_vfs_path_root(thread_t *t, const char *root) {
#if defined(__x86_64__)
    size_t length = 0;
    if (!t || sched_linux_vfs_root_length(root, &length) != 0)
        return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 ||
        !t->linux_process) {
        sched_unlock();
        return -1;
    }
    memset(t->linux_process->vfs_path_root, 0,
           sizeof(t->linux_process->vfs_path_root));
    memcpy(t->linux_process->vfs_path_root, root, length);
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)root;
    return -1;
#endif
}

int thread_set_linux_vfs_data_root(thread_t *t, uint32_t slot,
                                   const char *root) {
    size_t length = 0;
    if (!t || slot >= THREAD_LINUX_VFS_DATA_ROOT_COUNT ||
        sched_linux_vfs_root_length(root, &length) != 0)
        return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    memset(t->linux_process->vfs_path_data_roots[slot], 0,
           sizeof(t->linux_process->vfs_path_data_roots[slot]));
    memcpy(t->linux_process->vfs_path_data_roots[slot], root, length);
    sched_unlock();
    return 0;
}

int thread_set_linux_aarch64_vfs_rights(thread_t *t, uint8_t rights) {
#if defined(__aarch64__)
    const uint8_t valid = THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE;
    if (!t || (rights & ~valid)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64 ||
        !t->linux_process) {
        sched_unlock();
        return -1;
    }
    t->linux_process->vfs_rights = rights;
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)rights;
    return -1;
#endif
}

int thread_set_linux_x86_64_vfs_rights(thread_t *t, uint8_t rights) {
#if defined(__x86_64__)
    const uint8_t valid = THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE;
    if (!t || (rights & ~valid)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64) {
        sched_unlock();
        return -1;
    }
    if (!t->linux_process) {
        sched_unlock();
        return -1;
    }
    t->linux_process->vfs_rights = rights;
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)rights;
    return -1;
#endif
}

int thread_set_linux_display_access(thread_t *t, int allowed) {
    if (!t || (allowed != 0 && allowed != 1)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    t->linux_process->display_allowed = (uint8_t)allowed;
    sched_unlock();
    return 0;
}

int thread_set_linux_input_access(thread_t *t, int allowed) {
    if (!t || (allowed != 0 && allowed != 1)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    t->linux_process->input_allowed = (uint8_t)allowed;
    sched_unlock();
    return 0;
}

int thread_set_linux_session_credential_access(thread_t *t, int allowed) {
    if (!t || (allowed != 0 && allowed != 1)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    t->linux_process->session_credential_allowed = (uint8_t)allowed;
    sched_unlock();
    return 0;
}

int thread_set_linux_wayland_socket_rights(thread_t *t, uint8_t rights) {
    if (!t || (rights & ~(THREAD_LINUX_WAYLAND_CONNECT |
                          THREAD_LINUX_WAYLAND_BIND))) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    t->linux_process->wayland_socket_rights = rights;
    sched_unlock();
    return 0;
}

int thread_set_linux_network_rights(thread_t *t, uint8_t rights) {
    if (!t || (rights & ~(THREAD_LINUX_NETWORK_CONNECT |
                          THREAD_LINUX_NETWORK_LISTEN))) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        !t->linux_process ||
        (t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64 &&
         t->syscall_personality != THREAD_SYSCALL_LINUX_AARCH64)) {
        sched_unlock();
        return -1;
    }
    t->linux_process->network_rights = rights;
    sched_unlock();
    return 0;
}

int thread_set_windows_x64_vfs_rights(thread_t *t, uint8_t rights) {
#if defined(__x86_64__)
    if (!t || (rights & ~(THREAD_WINDOWS_VFS_READ |
                          THREAD_WINDOWS_VFS_WRITE))) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64) {
        sched_unlock();
        return -1;
    }
    t->windows_vfs_rights = rights;
    if (!(rights & THREAD_WINDOWS_VFS_READ))
        memset(t->windows_vfs_read_root, 0,
               sizeof(t->windows_vfs_read_root));
    if (!(rights & THREAD_WINDOWS_VFS_WRITE))
        memset(t->windows_vfs_write_root, 0,
               sizeof(t->windows_vfs_write_root));
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)rights;
    return -1;
#endif
}

#if defined(__x86_64__)
static int windows_vfs_root_valid(const char *root) {
    if (!root) return 1;
    size_t length = 0;
    while (length < THREAD_WINDOWS_VFS_ROOT_MAX && root[length]) ++length;
    if (!length || length >= THREAD_WINDOWS_VFS_ROOT_MAX || root[0] != '/')
        return 0;
    if (length > 1 && root[length - 1] == '/') return 0;
    for (size_t i = 0; i < length; ++i) {
        if (root[i] == '\\' || root[i] < 0x20) return 0;
        if (root[i] == '/' && i + 1 < length && root[i + 1] == '/') return 0;
        if (root[i] == '.' && (i == 0 || root[i - 1] == '/') &&
            (i + 1 == length || root[i + 1] == '/' || root[i + 1] == '.'))
            return 0;
    }
    return 1;
}
#endif

int thread_set_windows_x64_vfs_scope(thread_t *t, const char *read_root,
                                     const char *write_root) {
#if defined(__x86_64__)
    if (!t || !windows_vfs_root_valid(read_root) ||
        !windows_vfs_root_valid(write_root)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64 ||
        (read_root && !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_READ)) ||
        (write_root && !(t->windows_vfs_rights & THREAD_WINDOWS_VFS_WRITE))) {
        sched_unlock();
        return -1;
    }
    memset(t->windows_vfs_read_root, 0, sizeof(t->windows_vfs_read_root));
    memset(t->windows_vfs_write_root, 0, sizeof(t->windows_vfs_write_root));
    if (read_root) memcpy(t->windows_vfs_read_root, read_root,
                          strlen(read_root) + 1U);
    if (write_root) memcpy(t->windows_vfs_write_root, write_root,
                           strlen(write_root) + 1U);
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)read_root;
    (void)write_root;
    return -1;
#endif
}

int thread_set_windows_x64_device_rights(thread_t *t, uint8_t rights) {
#if defined(__x86_64__)
    if (!t || (rights & ~THREAD_WINDOWS_DEVICE_NULL)) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_WINDOWS_X64) {
        sched_unlock();
        return -1;
    }
    t->windows_device_rights = rights;
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)rights;
    return -1;
#endif
}

int thread_set_linux_x86_64_brk(thread_t *t, uint64_t base, uint64_t limit) {
#if defined(__x86_64__)
    if (!t || base < 0x10000 || (base & (PAGE_SIZE - 1)) ||
        (limit & (PAGE_SIZE - 1)) || base >= limit ||
        limit > 0x0000800000000000ULL) return -1;
    sched_lock();
    if (!t->user_rip || t->state != THREAD_BLOCKED || t->on_cpu ||
        t->syscall_personality != THREAD_SYSCALL_LINUX_X86_64) {
        sched_unlock();
        return -1;
    }
    if (!t->linux_process) {
        sched_unlock();
        return -1;
    }
    t->linux_process->brk_base = base;
    t->linux_process->brk_current = base;
    t->linux_process->brk_limit = limit;
    t->linux_process->brk_pages = 0;
    sched_unlock();
    return 0;
#else
    (void)t;
    (void)base;
    (void)limit;
    return -1;
#endif
}

static thread_t *thread_create_user_with_personality(
    const char *name, uint64_t user_rip, uint64_t user_rsp, uint64_t pml4,
    uint16_t io_port_base, uint16_t io_port_count,
    thread_syscall_personality_t personality, int user_compat32) {
    uint64_t required_rsp_mod = personality == THREAD_SYSCALL_WINDOWS_X64
                                    ? 8U : 0U;
    if (!name || !user_rip || !user_rsp || !pml4 ||
        ((user_rsp & 15u) != required_rsp_mod) ||
        (uint32_t)io_port_base + io_port_count > 65536u ||
        io_port_count > THREAD_IO_PORT_LIMIT) return NULL;
#if defined(__x86_64__)
    /* A compatibility-mode context can only address the low 4 GiB. */
    if (user_compat32 && (user_rip > UINT32_MAX || user_rsp > UINT32_MAX))
        return NULL;
#else
    (void)user_compat32;
#endif
#if defined(__aarch64__)
    if ((user_rip & 3u) != 0 || io_port_count != 0) return NULL;
#endif
    sched_lock();
    /* Validate the initial user context while mapping syscalls are excluded.
     * A misconfigured driver must never start at a writable/NX page or with
     * a stack outside its own writable user mappings. */
    if (pml4 == vmm_kernel_pml4() ||
        !vmm_user_exec_ok(pml4, user_rip) ||
        !vmm_user_range_ok(pml4, user_rsp - 1, 1, 1)) {
        sched_unlock();
        return NULL;
    }
    uint32_t user_slots = 0;
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i]->user_rip && threads[i]->state != THREAD_DEAD)
            ++user_slots;
    }
    if (user_slots >= THREAD_USER_TABLE_LIMIT) {
        sched_unlock();
        return NULL;
    }
    if (thread_table_slot_available_locked() != 0) {
        sched_unlock();
        return NULL;
    }
    thread_t *t = thread_alloc(name);
    if (!t) {
        sched_unlock();
        return NULL;
    }
    t->pml4 = pml4;
    t->group_id = t->id;
    t->user_rip = user_rip;
    t->user_rsp = user_rsp;
    t->io_port_base = io_port_base;
    t->io_port_count = io_port_count;
    t->syscall_personality = personality;
#if defined(__x86_64__)
    t->user_compat32 = user_compat32 ? 1U : 0U;
#endif
#if defined(__x86_64__)
    t->user_rflags = 0x202;
#endif
    threads[thread_count++] = t;
    sched_unlock();
    return t;
}

thread_t *thread_create_user(const char *name, uint64_t user_rip,
                             uint64_t user_rsp, uint64_t pml4,
                             uint16_t io_port_base, uint16_t io_port_count) {
    return thread_create_user_with_personality(
        name, user_rip, user_rsp, pml4, io_port_base, io_port_count,
        THREAD_SYSCALL_NATIVE, 0);
}

thread_t *thread_create_user_compat32(const char *name, uint64_t user_rip,
                                      uint64_t user_rsp, uint64_t pml4,
                                      uint16_t io_port_base,
                                      uint16_t io_port_count) {
#if defined(__x86_64__)
    return thread_create_user_with_personality(
        name, user_rip, user_rsp, pml4, io_port_base, io_port_count,
        THREAD_SYSCALL_NATIVE, 1);
#else
    (void)name; (void)user_rip; (void)user_rsp; (void)pml4;
    (void)io_port_base; (void)io_port_count;
    return NULL;
#endif
}

#if defined(__x86_64__)
static int win64_map_loader_data(uint64_t pml4, uint64_t address,
                                 const win64_loaded_image_t *modules,
                                 uint32_t module_count,
                                 uint64_t *loader_address_out,
                                 uint64_t *loader_pages_out) {
    if (!pml4 || !modules || !module_count ||
        module_count > WIN64_LOADER_MODULE_LIMIT || !loader_address_out ||
        !loader_pages_out)
        return -1;

    const uint64_t entries_offset =
        (sizeof(win64_ldr_data_t) + 7U) & ~7ULL;
    const uint64_t names_offset = entries_offset +
        (uint64_t)module_count * sizeof(win64_ldr_data_table_entry_t);
    const uint64_t name_slot_bytes = 260U * sizeof(uint16_t);
    if (module_count > (UINT64_MAX - names_offset) / name_slot_bytes)
        return -1;
    uint64_t bytes = names_offset + (uint64_t)module_count * name_slot_bytes;
    uint64_t pages = (bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
    if (!pages || pages > UINT32_MAX || pages > address / PAGE_SIZE)
        return -1;
    uint64_t base = address - pages * PAGE_SIZE;

    win64_ldr_data_t *ldr = kmalloc((size_t)bytes);
    uint64_t *frames = kmalloc((size_t)pages * sizeof(*frames));
    if (!ldr || !frames) {
        if (ldr) kfree(ldr);
        if (frames) kfree(frames);
        return -1;
    }
    memset(ldr, 0, (size_t)bytes);
    uint8_t *storage = (uint8_t *)ldr;
    win64_ldr_data_table_entry_t *entries =
        (win64_ldr_data_table_entry_t *)(storage + entries_offset);
    uint32_t initialization_indices[WIN64_LOADER_MODULE_LIMIT];
    uint32_t initialization_count = 0;
    uint32_t mapped = 0;
    int rc = -1;
    for (uint32_t i = 0; i < module_count; ++i) {
        if (!modules[i].name || !modules[i].image_base ||
            !modules[i].image_size ||
            modules[i].image_base > UINT64_MAX - modules[i].image_size)
            goto done;
        size_t length = 0;
        while (length < 260U && modules[i].name[length]) {
            unsigned char ch = (unsigned char)modules[i].name[length];
            if (ch < 0x21U || ch > 0x7EU) goto done;
            ++length;
        }
        if (!length || length == 260U || length > UINT16_MAX / 2U - 1U)
            goto done;
        uint16_t *name = (uint16_t *)(storage + names_offset +
                                      (uint64_t)i * name_slot_bytes);
        for (size_t c = 0; c < length; ++c)
            name[c] = (uint8_t)modules[i].name[c];
        name[length] = 0;

        uint64_t entry_address = base + entries_offset +
            (uint64_t)i * sizeof(*entries);
        uint64_t name_address = base + names_offset +
            (uint64_t)i * name_slot_bytes;
        uint16_t name_bytes = (uint16_t)(length * sizeof(uint16_t));
        entries[i].dll_base = modules[i].image_base;
        entries[i].entry_point = modules[i].entry_point;
        entries[i].size_of_image = modules[i].image_size;
        entries[i].full_dll_name = (win64_unicode_string_t){
            .length = name_bytes,
            .maximum_length = (uint16_t)(name_bytes + sizeof(uint16_t)),
            .buffer = name_address,
        };
        entries[i].base_dll_name = entries[i].full_dll_name;
        entries[i].load_count = 1;
        entries[i].in_load_order_links = (win64_list_entry_t){
            .flink = i + 1U < module_count
                ? entry_address + sizeof(*entries) +
                      offsetof(win64_ldr_data_table_entry_t,
                               in_load_order_links)
                : base + 0x10U,
            .blink = i ? entry_address - sizeof(*entries) +
                             offsetof(win64_ldr_data_table_entry_t,
                                      in_load_order_links)
                       : base + 0x18U,
        };
        entries[i].in_memory_order_links = (win64_list_entry_t){
            .flink = i + 1U < module_count
                ? entry_address + sizeof(*entries) +
                      offsetof(win64_ldr_data_table_entry_t,
                               in_memory_order_links)
                : base + 0x20U,
            .blink = i ? entry_address - sizeof(*entries) +
                             offsetof(win64_ldr_data_table_entry_t,
                                      in_memory_order_links)
                       : base + 0x28U,
        };
        if (modules[i].is_dll) {
            uint32_t position = initialization_count;
            while (position &&
                   modules[initialization_indices[position - 1U]]
                           .initialization_order >
                       modules[i].initialization_order) {
                initialization_indices[position] =
                    initialization_indices[position - 1U];
                --position;
            }
            initialization_indices[position] = i;
            ++initialization_count;
        }
    }

    ldr->length = sizeof(*ldr);
    ldr->initialized = 1;
    ldr->in_load_order_module_list = (win64_list_entry_t){
        .flink = base + entries_offset +
                 offsetof(win64_ldr_data_table_entry_t, in_load_order_links),
        .blink = base + entries_offset +
                 (uint64_t)(module_count - 1U) * sizeof(*entries) +
                 offsetof(win64_ldr_data_table_entry_t,
                          in_load_order_links),
    };
    ldr->in_memory_order_module_list = (win64_list_entry_t){
        .flink = base + entries_offset +
                 offsetof(win64_ldr_data_table_entry_t,
                          in_memory_order_links),
        .blink = base + entries_offset +
                 (uint64_t)(module_count - 1U) * sizeof(*entries) +
                 offsetof(win64_ldr_data_table_entry_t,
                          in_memory_order_links),
    };
    if (initialization_count) {
        for (uint32_t position = 0; position < initialization_count;
             ++position) {
            uint32_t i = initialization_indices[position];
            entries[i].in_initialization_order_links =
                (win64_list_entry_t){
                    .flink = position + 1U < initialization_count
                        ? base + entries_offset +
                              (uint64_t)initialization_indices[position + 1U] *
                                  sizeof(*entries) +
                              offsetof(win64_ldr_data_table_entry_t,
                                       in_initialization_order_links)
                        : base + 0x38U,
                    .blink = position
                        ? base + entries_offset +
                              (uint64_t)initialization_indices[position - 1U] *
                                  sizeof(*entries) +
                              offsetof(win64_ldr_data_table_entry_t,
                                       in_initialization_order_links)
                        : base + 0x30U,
                };
        }
        ldr->in_initialization_order_module_list = (win64_list_entry_t){
            .flink = base + entries_offset +
                (uint64_t)initialization_indices[0] * sizeof(*entries) +
                offsetof(win64_ldr_data_table_entry_t,
                         in_initialization_order_links),
            .blink = base + entries_offset +
                (uint64_t)initialization_indices[initialization_count - 1U] *
                    sizeof(*entries) +
                offsetof(win64_ldr_data_table_entry_t,
                         in_initialization_order_links),
        };
    } else {
        ldr->in_initialization_order_module_list = (win64_list_entry_t){
            .flink = base + 0x30U,
            .blink = base + 0x38U,
        };
    }

    for (; mapped < pages; ++mapped) {
        frames[mapped] = pmm_alloc_user_frames(1);
        if (!frames[mapped]) break;
        if (vmm_map_user_owned(pml4, base + (uint64_t)mapped * PAGE_SIZE,
                               frames[mapped], 1) != 0) {
            pmm_free_user_owned_frame(frames[mapped]);
            break;
        }
        uint64_t offset = (uint64_t)mapped * PAGE_SIZE;
        uint64_t amount = bytes - offset;
        if (amount > PAGE_SIZE) amount = PAGE_SIZE;
        memcpy((void *)(uintptr_t)pmm_phys_to_virt(frames[mapped]),
               storage + offset, (size_t)amount);
    }
    if (mapped != pages) {
        if (mapped && vmm_unmap_user_owned_pages(pml4, base, mapped) != 0)
            kpanic("failed to reclaim partial Win64 loader data");
        goto done;
    }
    *loader_address_out = base;
    *loader_pages_out = pages;
    rc = 0;

done:
    kfree(frames);
    kfree(ldr);
    return rc;
}

/* Build a tiny process entry thunk. PE DLL entry points receive the Win64
 * DllMain arguments and must run before the executable's startup routine. */
static int win64_build_startup_thunk(uint8_t *code, size_t capacity,
                                     const win64_loaded_image_t *modules,
                                     uint32_t module_count,
                                     const win64_tls_callback_t *tls_callbacks,
                                     uint32_t tls_callback_count,
                                     uint64_t executable_entry,
                                     size_t *code_size_out) {
    if (!code || !modules || module_count == 0 || !executable_entry ||
        !code_size_out) return -1;
    if (tls_callback_count > WIN64_TLS_CALLBACK_LIMIT ||
        (tls_callback_count && !tls_callbacks))
        return -1;
    size_t used = 0;
    size_t failure_jumps[WIN64_LOADER_MODULE_LIMIT];
    uint32_t jump_count = 0;
#define WIN64_EMIT_BYTE(value) do { \
        if (used >= capacity) return -1; \
        code[used++] = (uint8_t)(value); \
    } while (0)
#define WIN64_EMIT_U32(value) do { \
        uint32_t emit_value = (uint32_t)(value); \
        for (unsigned emit_i = 0; emit_i < 4; ++emit_i) \
            WIN64_EMIT_BYTE(emit_value >> (emit_i * 8U)); \
    } while (0)
#define WIN64_EMIT_U64(value) do { \
        uint64_t emit_value = (uint64_t)(value); \
        for (unsigned emit_i = 0; emit_i < 8; ++emit_i) \
            WIN64_EMIT_BYTE(emit_value >> (emit_i * 8U)); \
    } while (0)

    /* The PE loader assigns postorder ranks as recursive dependency mapping
     * completes, so ascending ranks initialize dependencies before importers. */
    for (uint32_t order = 0; order < module_count; ++order) {
        const win64_loaded_image_t *module = NULL;
        for (uint32_t i = 0; i < module_count; ++i) {
            if (modules[i].is_dll &&
                modules[i].initialization_order == order) {
                module = &modules[i];
                break;
            }
        }
        if (!module || !module->entry_point) continue;
        /* mov rax, DllMain; mov rcx, HINSTANCE; mov edx, PROCESS_ATTACH;
         * xor r8d,r8d; reserve shadow space/alignment; call rax. */
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0xB8);
        WIN64_EMIT_U64(module->entry_point);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0xB9);
        WIN64_EMIT_U64(module->image_base);
        WIN64_EMIT_BYTE(0xBA); WIN64_EMIT_U32(1U);
        WIN64_EMIT_BYTE(0x45); WIN64_EMIT_BYTE(0x31);
        WIN64_EMIT_BYTE(0xC0);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0x83);
        WIN64_EMIT_BYTE(0xEC); WIN64_EMIT_BYTE(0x28);
        WIN64_EMIT_BYTE(0xFF); WIN64_EMIT_BYTE(0xD0);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0x83);
        WIN64_EMIT_BYTE(0xC4); WIN64_EMIT_BYTE(0x28);
        WIN64_EMIT_BYTE(0x85); WIN64_EMIT_BYTE(0xC0);
        WIN64_EMIT_BYTE(0x0F); WIN64_EMIT_BYTE(0x84);
        if (jump_count >= WIN64_LOADER_MODULE_LIMIT) return -1;
        failure_jumps[jump_count++] = used;
        WIN64_EMIT_U32(0);
    }

    /* TLS callbacks use process-attach arguments and run after the DLL entry
     * points, before the executable entry. Exact per-DLL callback ordering
     * and thread attach/detach reasons are not modeled yet. */
    for (uint32_t i = 0; i < tls_callback_count; ++i) {
        if (!tls_callbacks[i].callback || !tls_callbacks[i].image_base)
            return -1;
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0xB8);
        WIN64_EMIT_U64(tls_callbacks[i].callback);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0xB9);
        WIN64_EMIT_U64(tls_callbacks[i].image_base);
        WIN64_EMIT_BYTE(0xBA); WIN64_EMIT_U32(1U);
        WIN64_EMIT_BYTE(0x45); WIN64_EMIT_BYTE(0x31); WIN64_EMIT_BYTE(0xC0);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0x83);
        WIN64_EMIT_BYTE(0xEC); WIN64_EMIT_BYTE(0x28);
        WIN64_EMIT_BYTE(0xFF); WIN64_EMIT_BYTE(0xD0);
        WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0x83);
        WIN64_EMIT_BYTE(0xC4); WIN64_EMIT_BYTE(0x28);
    }

    /* Tail jump preserves the original Win64 entry stack and return slot. */
    WIN64_EMIT_BYTE(0x48); WIN64_EMIT_BYTE(0xB8);
    WIN64_EMIT_U64(executable_entry);
    WIN64_EMIT_BYTE(0xFF); WIN64_EMIT_BYTE(0xE0);
    size_t failure_target = used;
    WIN64_EMIT_BYTE(0xB8); WIN64_EMIT_U32(SYS_WIN32_EXIT_PROCESS);
    WIN64_EMIT_BYTE(0xBF); WIN64_EMIT_U32(1U);
    WIN64_EMIT_BYTE(0x0F); WIN64_EMIT_BYTE(0x05);
    WIN64_EMIT_BYTE(0x0F); WIN64_EMIT_BYTE(0x0B);
    for (uint32_t i = 0; i < jump_count; ++i) {
        size_t displacement_at = failure_jumps[i];
        int64_t displacement = (int64_t)failure_target -
                               (int64_t)(displacement_at + 4U);
        if (displacement < INT32_MIN || displacement > INT32_MAX) return -1;
        uint32_t encoded = (uint32_t)(int32_t)displacement;
        for (unsigned b = 0; b < 4; ++b)
            code[displacement_at + b] = (uint8_t)(encoded >> (b * 8U));
    }
    *code_size_out = used;
#undef WIN64_EMIT_U64
#undef WIN64_EMIT_U32
#undef WIN64_EMIT_BYTE
    return 0;
}
#endif

thread_t *thread_create_windows_x64_user(const char *name, uint64_t user_rip,
                                         uint64_t user_rsp, uint64_t pml4,
                                         uint64_t image_base,
                                         const char *image_path,
                                         const win64_loaded_image_t *modules,
                                         uint32_t module_count,
                                         const win64_tls_callback_t *tls_callbacks,
                                         uint32_t tls_callback_count) {
#if defined(__x86_64__)
    const uint64_t teb_address = 0x00007FFFFF000000ULL;
    const uint64_t peb_address = teb_address - PAGE_SIZE;
    const uint64_t parameters_address = peb_address - PAGE_SIZE;
    if (user_rsp > UINT64_MAX - (PAGE_SIZE - 1U)) return NULL;
    if (!image_base || !image_path || !modules || !module_count ||
        module_count > WIN64_LOADER_MODULE_LIMIT) return NULL;
    if (tls_callback_count > WIN64_TLS_CALLBACK_LIMIT ||
        (tls_callback_count && !tls_callbacks))
        return NULL;
    size_t image_path_length = 0;
    while (image_path_length <= 260U && image_path[image_path_length]) {
        if ((unsigned char)image_path[image_path_length] < 0x20U ||
            (unsigned char)image_path[image_path_length] > 0x7EU)
            return NULL;
        ++image_path_length;
    }
    if (!image_path_length || image_path_length > 260U) return NULL;
    uint64_t stack_base = (user_rsp + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U);
    if (stack_base < PAGE_SIZE) return NULL;
    uint64_t frames[3] = {0};
    uint32_t mapped_pages = 0;
    for (; mapped_pages < 3U; ++mapped_pages) {
        frames[mapped_pages] = pmm_alloc_user_frames(1);
        if (!frames[mapped_pages]) break;
        if (vmm_map_user_owned(pml4,
                               parameters_address +
                                   (uint64_t)mapped_pages * PAGE_SIZE,
                               frames[mapped_pages], 1) != 0) {
            pmm_free_user_owned_frame(frames[mapped_pages]);
            frames[mapped_pages] = 0;
            break;
        }
    }
    if (mapped_pages != 3U) {
        if (mapped_pages &&
            vmm_unmap_user_owned_pages(pml4, parameters_address,
                                       mapped_pages) != 0)
            kpanic("failed to reclaim partial Win64 process environment");
        return NULL;
    }
    win64_teb_prefix_t *teb =
        (win64_teb_prefix_t *)pmm_phys_to_virt(frames[2]);
    win64_peb_prefix_t *peb =
        (win64_peb_prefix_t *)pmm_phys_to_virt(frames[1]);
    win64_process_parameters_t *parameters =
        (win64_process_parameters_t *)pmm_phys_to_virt(frames[0]);
    uint8_t *parameter_bytes = (uint8_t *)parameters;
    uint64_t path_buffer_address = parameters_address +
        sizeof(*parameters);
    uint16_t *path_buffer = (uint16_t *)(parameter_bytes +
                                         sizeof(*parameters));
    uint16_t *command_line = path_buffer + image_path_length + 1U;
    for (size_t i = 0; i < image_path_length; ++i) {
        path_buffer[i] = (uint8_t)image_path[i];
        command_line[i] = (uint8_t)image_path[i];
    }
    path_buffer[image_path_length] = 0;
    command_line[image_path_length] = 0;
    uint16_t *environment = command_line + image_path_length + 1U;
    /* The bounded image path leaves ample room in the parameter page for this
     * minimal Win32 environment. Values use the current OS filesystem
     * namespace; this is not a Windows drive-letter environment model. */
    static const char win32_default_environment[] =
        "PATH=/ext\0TEMP=/ext\0TMP=/ext\0USERPROFILE=/ext\0";
    for (size_t i = 0; i < sizeof(win32_default_environment); ++i)
        environment[i] = (uint8_t)win32_default_environment[i];
    *parameters = (win64_process_parameters_t){
        .maximum_length = PAGE_SIZE,
        .length = (uint32_t)sizeof(*parameters),
        .flags = 1U, /* RTL_USER_PROC_PARAMS_NORMALIZED */
        .standard_input = (uint64_t)(int64_t)-10,
        .standard_output = (uint64_t)(int64_t)-11,
        .standard_error = (uint64_t)(int64_t)-12,
        .image_path_name = {
            .length = (uint16_t)(image_path_length * sizeof(uint16_t)),
            .maximum_length = (uint16_t)((image_path_length + 1U) *
                                         sizeof(uint16_t)),
            .buffer = path_buffer_address,
        },
        .command_line = {
            .length = (uint16_t)(image_path_length * sizeof(uint16_t)),
            .maximum_length = (uint16_t)((image_path_length + 1U) *
                                         sizeof(uint16_t)),
            .buffer = path_buffer_address +
                (image_path_length + 1U) * sizeof(uint16_t),
        },
        .environment = path_buffer_address +
            (image_path_length + 1U) * 2U * sizeof(uint16_t),
    };
    *peb = (win64_peb_prefix_t){
        .image_base_address = image_base,
        .process_parameters = parameters_address,
        .process_heap = 1U, /* kernel32 shim's process-local heap handle */
    };
    uint64_t loader_address = 0;
    uint64_t loader_pages = 0;
    if (win64_map_loader_data(pml4, parameters_address, modules,
                              module_count, &loader_address,
                              &loader_pages) != 0) {
        if (vmm_unmap_user_owned_pages(pml4, parameters_address, 3) != 0)
            kpanic("failed to reclaim Win64 environment after loader failure");
        return NULL;
    }
    peb->loader_data = loader_address;
    uint64_t startup_thunk_address = 0;
    uint64_t startup_thunk_frame = 0;
    uint8_t startup_code[PAGE_SIZE];
    size_t startup_code_size = 0;
    if (win64_build_startup_thunk(startup_code, sizeof(startup_code),
                                  modules, module_count,
                                  tls_callbacks, tls_callback_count, user_rip,
                                  &startup_code_size) != 0) {
        (void)vmm_unmap_user_owned_pages(pml4, loader_address, loader_pages);
        (void)vmm_unmap_user_owned_pages(pml4, parameters_address, 3);
        return NULL;
    }
    /* Place the bootstrap below loader data, probing downward to avoid any
     * image or stack mapping already owned by this address space. */
    uint64_t candidate = loader_address;
    for (unsigned attempt = 0; attempt < 1024U && candidate >= PAGE_SIZE;
         ++attempt) {
        candidate -= PAGE_SIZE;
        startup_thunk_frame = pmm_alloc_user_frames(1);
        if (!startup_thunk_frame) break;
        if (vmm_map_user_owned(pml4, candidate, startup_thunk_frame, 1) == 0) {
            startup_thunk_address = candidate;
            break;
        }
        pmm_free_user_owned_frame(startup_thunk_frame);
        startup_thunk_frame = 0;
    }
    if (!startup_thunk_address) {
        (void)vmm_unmap_user_owned_pages(pml4, loader_address, loader_pages);
        (void)vmm_unmap_user_owned_pages(pml4, parameters_address, 3);
        return NULL;
    }
    memcpy((void *)(uintptr_t)pmm_phys_to_virt(startup_thunk_frame),
           startup_code, startup_code_size);
    if (vmm_protect_user_owned_range(pml4, startup_thunk_address, 1, 0, 1,
                                     1) != 0) {
        (void)vmm_unmap_user_owned_pages(pml4, startup_thunk_address, 1);
        (void)vmm_unmap_user_owned_pages(pml4, loader_address, loader_pages);
        (void)vmm_unmap_user_owned_pages(pml4, parameters_address, 3);
        return NULL;
    }
    *teb = (win64_teb_prefix_t){
        .exception_list = UINT64_MAX,
        .stack_base = stack_base,
        .stack_limit = stack_base - PAGE_SIZE,
        .self = teb_address,
        .peb = peb_address,
    };
    thread_t *t = thread_create_user_with_personality(
        name, startup_thunk_address, user_rsp, pml4, 0, 0,
        THREAD_SYSCALL_WINDOWS_X64, 0);
    if (!t) {
        if (vmm_unmap_user_owned_pages(pml4, startup_thunk_address, 1) != 0)
            kpanic("failed to reclaim Win64 startup thunk");
        if (vmm_unmap_user_owned_pages(pml4, loader_address,
                                       loader_pages) != 0)
            kpanic("failed to reclaim Win64 loader data after thread failure");
        if (vmm_unmap_user_owned_pages(pml4, parameters_address, 3) != 0)
            kpanic("failed to reclaim Win64 process environment");
        return NULL;
    }
    t->gs_base = teb_address;
    teb->process_id = t->group_id;
    teb->thread_id = t->id;
    return t;
#else
    (void)name; (void)user_rip; (void)user_rsp; (void)pml4;
    (void)image_base; (void)image_path; (void)modules; (void)module_count;
    (void)tls_callbacks; (void)tls_callback_count;
    return NULL;
#endif
}

thread_t *thread_create_linux_clone_locked(
    thread_t *parent, const thread_linux_clone_context_t *context,
    uint64_t user_stack, uint64_t fs_base) {
#if defined(__x86_64__)
    if (!parent || !context || !parent->linux_process ||
        parent->address_space || !user_stack || (user_stack & 15U) != 0 ||
        parent->linux_process->refs == UINT32_MAX ||
        thread_table_slot_available_locked() != 0 ||
        !vmm_user_exec_ok(parent->pml4, context->rip) ||
        !vmm_user_range_ok(parent->pml4, user_stack - 1, 1, 1)) return 0;
    uint32_t user_slots = 0;
    uint32_t group_threads = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip || member->state == THREAD_DEAD) continue;
        ++user_slots;
        if (member->group_id == parent->group_id) ++group_threads;
    }
    if (user_slots >= THREAD_USER_TABLE_LIMIT ||
        group_threads >= THREAD_USER_GROUP_LIMIT) return 0;
    thread_t *child = thread_alloc("linux-clone");
    if (!child) return 0;
    child->pml4 = parent->pml4;
    child->group_id = parent->group_id ? parent->group_id : parent->id;
    child->cpu_affinity_mask = parent->cpu_affinity_mask;
    child->group_vruntime = parent->group_vruntime;
    child->parent_id = 0; /* Linux thread exit is not parent-child teardown. */
    child->user_rip = context->rip;
    child->user_rsp = user_stack;
    child->user_rflags = context->rflags | 2U;
    child->fs_base = fs_base;
    child->syscall_personality = THREAD_SYSCALL_LINUX_X86_64;
    child->linux_process = parent->linux_process;
    ++child->linux_process->refs;
    child->linux_clone_context = *context;
    child->linux_clone_context.rsp = user_stack;
    child->linux_clone_context.rflags |= 2U;
    child->linux_clone_resume = 1;
    memcpy(child->linux_prctl_name, parent->linux_prctl_name,
           sizeof(child->linux_prctl_name));
    child->linux_prctl_name_set = parent->linux_prctl_name_set;
    child->linux_prctl_dumpable = parent->linux_prctl_dumpable;
    child->linux_prctl_no_new_privs = parent->linux_prctl_no_new_privs;
    memcpy(child->fp_state, parent->fp_state, sizeof(child->fp_state));
    threads[thread_count++] = child;
    return child;
#else
    (void)parent; (void)context; (void)user_stack; (void)fs_base;
    return 0;
#endif
}

#if defined(__x86_64__)
/* Fork creates a new thread group in a private address space. The caller has
 * already cloned the Linux process resources and supplied a one-reference
 * process object whose pml4 is the child address space. Linux children keep
 * running if their parent exits, so the scheduler's parent_id ownership tree
 * deliberately remains empty here; wait4 bookkeeping lives in the syscall
 * layer keyed by the child's pid (its thread-group id). */
thread_t *thread_create_linux_fork_locked(
    thread_t *parent, const thread_linux_clone_context_t *context,
    uint64_t fs_base, thread_linux_process_t *child_process) {
    if (!parent || !context || !parent->linux_process || !child_process ||
        parent->address_space || !child_process->pml4 ||
        child_process->pml4 == vmm_kernel_pml4() ||
        child_process->refs != 1 || !context->rip ||
        !context->rsp || !vmm_user_exec_ok(child_process->pml4, context->rip) ||
        !vmm_user_range_ok(child_process->pml4, context->rsp - 1, 1, 1))
        return 0;
    uint32_t user_slots = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip || member->state == THREAD_DEAD) continue;
        ++user_slots;
    }
    if (user_slots >= THREAD_USER_TABLE_LIMIT ||
        thread_table_slot_available_locked() != 0) return 0;
    thread_t *child = thread_alloc("linux-fork");
    if (!child) return 0;
    child->pml4 = child_process->pml4;
    child->group_id = child->id;
    child->cpu_affinity_mask = parent->cpu_affinity_mask;
    child->group_vruntime = parent->group_vruntime;
    child->parent_id = 0;
    child->user_rip = context->rip;
    child->user_rsp = context->rsp;
    child->user_rflags = context->rflags | 2U;
    child->fs_base = fs_base;
    child->gs_base = parent->gs_base;
    child->syscall_personality = THREAD_SYSCALL_LINUX_X86_64;
    child->linux_process = child_process;
    child->linux_clone_context = *context;
    child->linux_clone_context.rflags |= 2U;
    child->linux_clone_resume = 1;
    memcpy(child->linux_prctl_name, parent->linux_prctl_name,
           sizeof(child->linux_prctl_name));
    child->linux_prctl_name_set = parent->linux_prctl_name_set;
    child->linux_prctl_dumpable = parent->linux_prctl_dumpable;
    child->linux_prctl_no_new_privs = parent->linux_prctl_no_new_privs;
    memcpy(child->fp_state, parent->fp_state, sizeof(child->fp_state));
    child->linux_signal_mask = parent->linux_signal_mask;
#if defined(__x86_64__)
    child->linux_altstack_sp = parent->linux_altstack_sp;
    child->linux_altstack_size = parent->linux_altstack_size;
    child->linux_altstack_flags = parent->linux_altstack_flags;
    child->linux_altstack_on = parent->linux_altstack_on;
#endif
    threads[thread_count++] = child;
    return child;
}
#endif

#if defined(__aarch64__)
thread_t *thread_create_linux_aarch64_clone_locked(
    thread_t *parent, const thread_linux_aarch64_clone_frame_t *frame,
    uint64_t user_stack, uint64_t tls_base) {
    if (!parent || !frame || !parent->linux_process || parent->address_space ||
        !user_stack || (user_stack & 15U) ||
        parent->linux_process->refs == UINT32_MAX ||
        thread_table_slot_available_locked() != 0 ||
        frame->elr >= (1ULL << 48) ||
        !vmm_user_exec_ok(parent->pml4, frame->elr) ||
        !vmm_user_range_ok(parent->pml4, user_stack - 1, 1, 1) ||
        (tls_base && !vmm_user_range_ok(parent->pml4, tls_base, 1, 1)))
        return 0;
    uint32_t user_slots = 0;
    uint32_t group_threads = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip || member->state == THREAD_DEAD) continue;
        ++user_slots;
        if (member->group_id == parent->group_id) ++group_threads;
    }
    if (user_slots >= THREAD_USER_TABLE_LIMIT ||
        group_threads >= THREAD_USER_GROUP_LIMIT) return 0;
    thread_t *child = thread_alloc("linux-clone-aarch64");
    if (!child) return 0;
    child->pml4 = parent->pml4;
    child->group_id = parent->group_id ? parent->group_id : parent->id;
    child->cpu_affinity_mask = parent->cpu_affinity_mask;
    child->group_vruntime = parent->group_vruntime;
    child->parent_id = 0;
    child->user_rip = frame->elr;
    child->user_rsp = user_stack;
    child->user_rflags = frame->spsr;
    child->tpidr_el0 = tls_base ? tls_base : parent->tpidr_el0;
    child->syscall_personality = THREAD_SYSCALL_LINUX_AARCH64;
    child->linux_process = parent->linux_process;
    ++child->linux_process->refs;
    child->linux_aarch64_clone_frame = *frame;
    child->linux_aarch64_clone_frame.x[0] = 0;
    child->linux_aarch64_clone_resume = 1;
    memcpy(child->linux_prctl_name, parent->linux_prctl_name,
           sizeof(child->linux_prctl_name));
    child->linux_prctl_name_set = parent->linux_prctl_name_set;
    child->linux_prctl_dumpable = parent->linux_prctl_dumpable;
    child->linux_prctl_no_new_privs = parent->linux_prctl_no_new_privs;
    memcpy(child->fp_state, parent->fp_state, sizeof(child->fp_state));
    child->linux_signal_mask = parent->linux_signal_mask;
    threads[thread_count++] = child;
    return child;
}
#endif

thread_t *thread_create_user_in_addrspace_locked(
    thread_t *parent, struct addrspace *as, uint64_t user_rip,
    uint64_t user_rsp) {
    if (!parent || !as || !user_rip || !user_rsp ||
        ((user_rsp & 15u) != 0) ||
        thread_table_slot_available_locked() != 0 ||
        as->root == vmm_kernel_pml4() ||
        !vmm_user_exec_ok(as->root, user_rip) ||
        !vmm_user_range_ok(as->root, user_rsp - 1, 1, 1)) return 0;
    uint32_t user_slots = 0;
    for (int i = 0; i < thread_count; ++i)
        if (threads[i]->user_rip && threads[i]->state != THREAD_DEAD)
            user_slots++;
    if (user_slots >= THREAD_USER_TABLE_LIMIT) return 0;
    uint64_t group_id = parent->group_id ? parent->group_id : parent->id;
    uint32_t group_threads = 0;
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i]->user_rip && threads[i]->group_id == group_id &&
            threads[i]->state != THREAD_DEAD) group_threads++;
    }
    if (group_threads >= THREAD_USER_GROUP_LIMIT) return 0;
#if defined(__aarch64__)
    if ((user_rip & 3u) != 0) return 0;
#endif
    thread_t *child = thread_alloc("user-child");
    if (!child) return 0;
    child->pml4 = as->root;
    child->address_space = as;
    child->parent_id = parent->id;
    child->group_id = group_id;
    child->group_vruntime = parent->group_vruntime;
    child->user_startable = 1;
    child->user_rip = user_rip;
    child->user_rsp = user_rsp;
    /* Shared address space and capability delegation do not convey the
     * parent's TSS I/O bitmap grant. Port I/O is per-thread authority. */
    child->io_port_base = 0;
    child->io_port_count = 0;
#if defined(__x86_64__)
    child->user_rflags = 0x202;
#endif
    addrspace_cap_acquire(OBJ_ADDRSPACE, as);
    threads[thread_count++] = child;
    return child;
}

thread_t *sched_find_child_locked(thread_t *parent, uint64_t child_id) {
    if (!parent) return 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        if (candidate->id == child_id && candidate->parent_id == parent->id &&
            candidate->user_rip && candidate->state != THREAD_DEAD)
            return candidate;
    }
    return 0;
}

thread_t *sched_find_group_member_locked(thread_t *caller, uint64_t thread_id) {
    if (!caller || !caller->group_id || !thread_id) return 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        if (candidate->id == thread_id && candidate->user_rip &&
            candidate->group_id == caller->group_id &&
            candidate->state != THREAD_DEAD)
            return candidate;
    }
    return 0;
}

#if defined(__x86_64__)
thread_t *sched_linux_find_thread_locked(uint64_t tgid, uint64_t tid) {
    if (!tgid) return NULL;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        uint64_t group = candidate->group_id
            ? candidate->group_id : candidate->id;
        if (!candidate->user_rip || candidate->state == THREAD_DEAD ||
            group != tgid || (tid && candidate->id != tid))
            continue;
        return candidate;
    }
    return NULL;
}

uint32_t sched_linux_group_thread_count_locked(uint64_t tgid) {
    if (!tgid) return 0;
    uint32_t count = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        uint64_t group = candidate->group_id
            ? candidate->group_id : candidate->id;
        if (candidate->user_rip && candidate->state != THREAD_DEAD &&
            group == tgid)
            ++count;
    }
    return count;
}

static int sched_debug_path_contains(const char *path, const char *needle) {
    if (!path || !needle || !*needle) return 0;
    for (; *path; ++path) {
        const char *a = path, *b = needle;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b) return 1;
    }
    return 0;
}

/* Debug-only all-thread view for the stalled Krita GUI. The per-CPU sampler
 * only sees the thread each CPU happens to be running, so a futex-sleeping
 * or otherwise blocked Krita thread is invisible there. This dump reports
 * every live Krita thread (READY/RUNNING/BLOCKED), its user RIP and, when it
 * is inside a Linux syscall, the syscall number and how long it has been in
 * that syscall. The trace launcher invokes it through debug syscall 501.
 * State is snapshotted under the scheduler lock but printed after unlocking,
 * so a slow serial console cannot stall the scheduler. */
#define SCHED_DEBUG_THREAD_LIMIT 256U
typedef struct {
    uint64_t id;
    uint64_t group;
    uint64_t rip;
    uint64_t clear_tid;
    uint64_t sysage;
    uint32_t state;
    uint32_t on_cpu;
    uint32_t syscall_number;
    char name[16];
} sched_debug_thread_record_t;
static sched_debug_thread_record_t
    sched_debug_thread_snapshot[SCHED_DEBUG_THREAD_LIMIT];

void sched_debug_threads(void) {
    uint64_t now = apic_ticks();
    uint32_t count = 0;
    uint32_t printed = 0;
    sched_lock();
    for (int i = 0; i < thread_count; ++i) {
        thread_t *t = threads[i];
        if (!t || t->state == THREAD_DEAD || !t->linux_process) continue;
        if (!sched_debug_path_contains(t->linux_process->exec_path,
                                       "/data/krita/") &&
            !sched_debug_path_contains(t->linux_process->exec_path,
                                       "/data/vscode/"))
            continue;
        count++;
        if (count > SCHED_DEBUG_THREAD_LIMIT) continue;
        sched_debug_thread_record_t *record =
            &sched_debug_thread_snapshot[printed++];
        record->id = t->id;
        record->group = t->group_id ? t->group_id : t->id;
        record->rip = t->user_rip;
        record->clear_tid = t->linux_clear_tid_address;
        record->state = (uint32_t)t->state;
        record->on_cpu = t->on_cpu ? 1U : 0U;
        record->syscall_number = t->debug_in_syscall
            ? t->debug_syscall_number : 0xffffffffU;
        record->sysage = t->debug_in_syscall
            ? now - t->debug_syscall_tick : 0;
        size_t name_length = 0;
        while (name_length + 1 < sizeof(record->name) && t->name &&
               t->name[name_length]) {
            record->name[name_length] = t->name[name_length];
            name_length++;
        }
        record->name[name_length] = 0;
    }
    sched_unlock();
    for (uint32_t i = 0; i < printed; ++i) {
        sched_debug_thread_record_t *record =
            &sched_debug_thread_snapshot[i];
        kprintf("KRITA-THREAD tid=%lu group=%lu name=%s state=%u on_cpu=%u "
                "rip=%lx sys=%u sysage=%lu clear=%lx\n",
                record->id, record->group, record->name, record->state,
                record->on_cpu, record->rip, record->syscall_number,
                record->sysage, record->clear_tid);
    }
    kprintf("KRITA-THREAD-COUNT n=%lu printed=%lu ticks=%lu\n",
            (uint64_t)count, (uint64_t)printed, now);
}

thread_t *sched_linux_wake_signal_target_locked(uint64_t tgid,
                                                uint64_t signal_bit,
                                                int ignore_mask) {
    if (!tgid) return NULL;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        uint64_t group = candidate->group_id
            ? candidate->group_id : candidate->id;
        if (!candidate->user_rip || candidate->state != THREAD_BLOCKED ||
            group != tgid)
            continue;
        if (!ignore_mask && signal_bit &&
            (candidate->linux_signal_mask & signal_bit))
            continue;
        sched_wake_locked(candidate);
        return candidate;
    }
    return NULL;
}
#endif

int sched_user_group_metrics_locked(uint64_t group_id,
                                    sched_user_group_metrics_t *out) {
    if (!group_id || !out) return -1;
    memset(out, 0, sizeof(*out));
    int found = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip) continue;
        uint64_t group = member->group_id ? member->group_id : member->id;
        if (group != group_id) continue;
        found = 1;
        /* All members of a group share the propagated total. */
        out->cpu_ticks = member->group_vruntime;
        if (member->state == THREAD_DEAD) continue;
        out->thread_count++;
        if (member->state == THREAD_RUNNING) out->running_threads++;
        else if (member->state == THREAD_READY) out->ready_threads++;
        else if (member->state == THREAD_BLOCKED) out->blocked_threads++;
        if (!out->pml4) out->pml4 = member->pml4;
    }
    return found ? 0 : -1;
}

uint32_t sched_user_group_thread_metrics_locked(
    uint64_t group_id, sched_user_thread_metrics_t *out, uint32_t capacity) {
    if (!group_id) return 0;
    uint32_t total = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip) continue;
        uint64_t group = member->group_id ? member->group_id : member->id;
        if (group != group_id || member->state == THREAD_DEAD) continue;
        if (out && total < capacity) {
            out[total].thread_id = member->id;
            out[total].cpu_ticks = member->cpu_ticks;
            out[total].state = (uint32_t)member->state;
        }
        total++;
    }
    return total;
}

int sched_grant_child_io_locked(thread_t *parent, uint64_t child_id,
                                uint16_t first_port, uint16_t port_count) {
#if defined(__aarch64__)
    (void)parent; (void)child_id; (void)first_port; (void)port_count;
    return -1;
#else
    thread_t *child = sched_find_child_locked(parent, child_id);
    if (!parent || !parent->user_rip || !child ||
        child->group_id != parent->group_id || !child->user_startable ||
        child->state != THREAD_BLOCKED || child->on_cpu ||
        !parent->io_port_count) return -1;
    if (!port_count) {
        if (first_port != 0) return -1;
        child->io_port_base = 0;
        child->io_port_count = 0;
        return 0;
    }
    if (port_count > THREAD_IO_PORT_LIMIT ||
        (uint32_t)first_port + port_count > 65536U) return -1;
    uint32_t requested_end = (uint32_t)first_port + port_count;
    uint32_t parent_end = (uint32_t)parent->io_port_base +
                          parent->io_port_count;
    if (first_port < parent->io_port_base || requested_end > parent_end)
        return -1;
    child->io_port_base = first_port;
    child->io_port_count = port_count;
    return 0;
#endif
}

int sched_start_child_locked(thread_t *parent, uint64_t child_id) {
    thread_t *child = sched_find_child_locked(parent, child_id);
    if (!child || !child->user_startable ||
        child->state != THREAD_BLOCKED || child->on_cpu ||
        !vmm_user_exec_ok(child->pml4, child->user_rip) ||
        !child->user_rsp || (child->user_rsp & 15u) != 0 ||
        !vmm_user_range_ok(child->pml4, child->user_rsp - 1, 1, 1)) return -1;
    child->user_startable = 0;
    child->state = THREAD_READY;
    return 0;
}

int sched_stop_child_locked(thread_t *parent, uint64_t child_id) {
    thread_t *child = sched_find_child_locked(parent, child_id);
    if (!child) return -1;
    return sched_kill_user_thread_locked(child->id);
}

/* Switch-out completion: the outgoing thread's context is now fully saved
 * and it may become claimable. Runs on the switched-in thread, lock held. */
static void switch_complete(percpu_t *pc) {
    thread_t *f = pc->switching_from;
    if (!f) return;
    /* This runs on the switched-in thread's stack. Invalidate the outgoing
     * stack locally before another CPU can claim or reap that thread. */
    vmm_kernel_stack_invalidate_local(f->stack_base, f->stack_size);
    pc->switching_from = 0;
    pc->dbg_sc++;
    f->on_cpu = 0;
    if (f->state == THREAD_DEAD && f->exit_cleanup_deferred) {
        /* A remotely terminated thread may still be inside a filesystem
         * operation until its CPU takes the reschedule interrupt. */
        lwext4_vfs_thread_exit_locked(f);
        syscall_vfs_thread_exit_locked(f);
        f->exit_cleanup_deferred = 0;
    }
    if (f->state == THREAD_DEAD && f->user_rip) {
        uint64_t group_id = f->group_id ? f->group_id : f->id;
        sched_notify_user_group_quiesced_locked(group_id);
    }
    if (f->state == THREAD_DEAD && f->stack_base && f != &pc->idle_thread) {
        /* Only now is f's stack truly unused; reap it in a later
         * schedule(). Setting the zombie earlier would let another CPU
         * free the stack while context_switch still reads it. */
        f->reap_next = zombies;
        zombies = f;
        return;
    }
    if (f->state == THREAD_RUNNING) {
        f->state = THREAD_READY; /* yielded or preempted */
    } else if (f->wake_pending) {
        f->wake_pending = 0;
        if (f->state == THREAD_BLOCKED) {
            f->state = THREAD_READY; /* woken during switch-out */
        }
    }
}

static _Noreturn void thread_trampoline(void) {
    /* We inherit the scheduler lock from the CPU that switched to us, and
     * the outgoing thread's completion is ours to finish. */
    percpu_t *pc = percpu_self();
    switch_complete(pc);
    spin_unlock_irq_on(&scheduler_lock);
    thread_t *t = pc->current;
    if (t->user_rip) {
#if defined(__x86_64__)
        if (t->linux_clone_resume)
            usermode_enter_linux_clone(t, &t->linux_clone_context);
        if (t->user_compat32)
            usermode_enter_compat32(t);
#elif defined(__aarch64__)
        if (t->linux_aarch64_clone_resume)
            aarch64_usermode_enter_linux_clone(
                t->kstack_top, &t->linux_aarch64_clone_frame, t->user_rsp);
        aarch64_usermode_enter_on_stack(t, t->kstack_top);
#endif
        usermode_enter(t); /* iretqs to ring 3, never returns here */
    }
    t->entry(t->arg);
    thread_exit();
}

/* The worker performs potentially blocking resource cleanup outside the
 * scheduler lock. */
static _Noreturn void reaper_loop(void *arg) {
    (void)arg;
    for (;;) {
        sched_lock();
        if (!zombies) {
            reaper_waiting = 1;
            sched_current()->state = THREAD_BLOCKED;
            schedule_locked();
            reaper_waiting = 0;
            continue;
        }

        thread_t *dead = zombies;
        zombies = dead->reap_next;
        dead->reap_next = 0;
        int linux_process_release = 0;
        if (!dead->reap_prepared) {
            linux_process_release =
                syscall_cleanup_thread_resources_locked(dead);
            dead->reap_linux_process_release =
                (uint8_t)linux_process_release;
            dead->reap_prepared = 1;
        } else {
            linux_process_release = dead->reap_linux_process_release;
        }
        sched_unlock();

        int vfs_cleanup = syscall_cleanup_thread_vfs_resources(dead);
        if (vfs_cleanup < 0) {
            /* Keep the damaged filesystem closed, but reclaim the dead
             * thread's address space and non-VFS resources. A retained Linux
             * process here means its framebuffer mapping could not be safely
             * detached yet; keep the page table alive and retry later. */
            syscall_abandon_thread_vfs_resources(dead);
            vfs_cleanup = (dead->reap_linux_process ||
                           dead->linux_exec_reap_process) ? 0 : 1;
        }
        if (vfs_cleanup <= 0) {
            sched_lock();
            dead->reap_next = zombies;
            zombies = dead;
            sched_unlock();
            sched_sleep_ticks(vfs_cleanup == 0 ? 1 : 100);
            continue;
        }

        sched_lock();
        /* Keep deferred-cleanup zombies in the bounded thread table until
         * their address space and kernel stack are actually reclaimed. If a
         * live VFS owner delays this worker, removing entries here would let
         * user processes create an unbounded queue of unreaped thread stacks
         * outside THREAD_TABLE_LIMIT. */
        int table_index = -1;
        for (int i = 0; i < thread_count; ++i) {
            if (threads[i] == dead) {
                table_index = i;
                break;
            }
        }
        if (table_index < 0)
            kpanic("thread reaper: dead thread missing from scheduler table");
        threads[table_index] = threads[--thread_count];
        memobj_release_thread_mappings(dead);
        mmio_release_thread_mappings(dead);
        if (dead->address_space) {
            addrspace_cap_release(OBJ_ADDRSPACE, dead->address_space);
        } else if (linux_process_release != 1) {
            linux_mm_release_pml4(dead->pml4);
        }
        vmm_kernel_stack_free(dead->stack_base, dead->stack_size);
        kfree(dead);
        sched_unlock();
    }
}

/* Called with the scheduler lock held; just wake the dedicated worker. */
static void reap_zombies(void) {
    if (zombies && reaper_thread && reaper_waiting) {
        reaper_waiting = 0;
        sched_wake_locked(reaper_thread);
    }
}

/* Pick from the least-served runnable group; rotate within ties so a group
 * cannot gain CPU share merely by creating more threads. */
static thread_t *pick_ready(thread_t *prev, uint32_t cpu_index) {
    int start = 0;
    for (int i = 0; i < thread_count; i++) {
        if (threads[i] == prev) {
            start = i;
            break;
        }
    }
    thread_t *best = 0;
    for (int n = 1; n <= thread_count; n++) {
        thread_t *cand = threads[(start + n) % thread_count];
        if (cand->state != THREAD_READY ||
            !sched_thread_allowed_on_cpu(cand, cpu_index)) continue;
        if (!best || cand->group_vruntime < best->group_vruntime)
            best = cand;
    }
    return best;
}

static void charge_group_tick(thread_t *current) {
    /* Saturate instead of wrapping a long-running driver's service debt back
     * to zero, which would otherwise let it jump ahead of peer groups. Once
     * every group reaches the cap, the existing rotating tie-break stays fair. */
    uint64_t next = current->group_vruntime == UINT64_MAX
        ? UINT64_MAX : current->group_vruntime + 1;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (member->group_id == current->group_id)
            member->group_vruntime = next;
    }
    if (current->cpu_ticks != UINT64_MAX)
        current->cpu_ticks++;
}

static void schedule_locked_internal(uint64_t irq_flags,
                                    int restore_irq_state) {
    percpu_t *pc = percpu_self();

    /* Self-heal: if a previous switch-out on this CPU never got its
     * completion (any exotic resume path), run it now before starting a
     * new switch, so the outgoing thread cannot be lost in limbo. */
    if (pc->switching_from) {
        switch_complete(pc);
    }
    reap_zombies();

    thread_t *prev = pc->current;
    /* A killed thread can reach a blocking path before its reschedule IPI.
     * Preserve termination if that path changed its state. */
    if (prev->exit_cleanup_deferred) prev->state = THREAD_DEAD;

    thread_t *next = NULL;
    if (handoff_target && handoff_target->state == THREAD_READY &&
        sched_thread_allowed_on_cpu(handoff_target, pc->cpu_index) &&
        consecutive_donated_switches < MAX_CONSECUTIVE_DONATIONS) {
        next = handoff_target; /* bounded scheduling donation (ep_call) */
        consecutive_donated_switches++;
    } else {
        /* A client/server pair must not turn repeated RPC donation into
         * unbounded priority. Return to round-robin after one forced switch. */
        consecutive_donated_switches = 0;
        next = pick_ready(prev, pc->cpu_index);
    }
    handoff_target = 0;
    if (!next) {
        next = &pc->idle_thread; /* per-CPU idle always exists */
    }
    if (next == prev) {
        if (restore_irq_state)
            spin_unlock_irqrestore(&scheduler_lock, irq_flags);
        else
            spin_unlock_irq_on(&scheduler_lock);
        return;
    }

    /* prev stays in its (unclaimable) state until its context is fully
     * saved; the completion block below makes it claimable. */
    pc->switching_from = prev;
    pc->dbg_sw++;
    prev->on_cpu = 1;

    next->state = THREAD_RUNNING;
    next->on_cpu = 1;
    next->quantum = QUANTUM_TICKS;
    pc->current = next;
    pc->kstack = next->kstack_top;
#if defined(__x86_64__)
    tss_set_rsp0(next->kstack_top);
    tss_set_io_range(next->io_port_base, next->io_port_count);
    /* Save the outgoing user FS selector before another thread can overwrite
     * the CPU's selector. The kernel never uses FS, so this is the user's. */
    uint16_t prev_fs_selector;
    __asm__ volatile("mov %%fs, %0" : "=r"(prev_fs_selector));
    prev->x86_fs_selector = prev_fs_selector;
    /* Install the incoming process's LDT and LDTR before a user selector
     * (GDT TLS or LDT) is loaded below. A missing LDT clears LDTR so a dead
     * process's table cannot remain visible on this CPU. */
    x86_ldt_activate_process(next->linux_process);
    /* Install the incoming thread's set_thread_area descriptors before any
     * segment load can reference them. */
    for (unsigned int i = 0; i < GDT_TLS_ENTRY_COUNT; ++i)
        pc->gdt[GDT_TLS_FIRST_ENTRY + i] = next->x86_tls_descriptors[i];
    /* A TLS/LDT selector restores its base from the descriptor. A null or
     * base-zero user data selector takes its base from IA32_FS_BASE. */
    __asm__ volatile("movw %0, %%fs" : : "r"(next->x86_fs_selector)
                     : "memory");
    if (next->x86_fs_selector == 0 ||
        next->x86_fs_selector == GDT_USER_DATA_SELECTOR)
        wrmsr(0xC0000100U, next->fs_base); /* 64-bit/ordinary FS base */
    wrmsr(0xC0000102U, next->gs_base); /* user GS base installed by swapgs. */
#endif
    if (next->pml4 != prev->pml4) {
        arch_set_address_space(next->pml4);
    }

    context_switch(prev, next);

    /* This scheduler frame can resume on another CPU after migration.
     * Complete the switch on the CPU currently executing it. */
    switch_complete(percpu_self());

    /* Release the lock we inherited (acquired by this CPU's scheduler). */
    if (restore_irq_state)
        spin_unlock_irqrestore(&scheduler_lock, irq_flags);
    else
        spin_unlock_irq_on(&scheduler_lock);
}

void schedule_locked(void) {
    schedule_locked_internal(0, 0);
}

static void schedule(void) {
    sched_lock();
    schedule_locked();
}

void sched_yield(void) {
    schedule();
}

void sched_block_current(void) {
    percpu_self()->current->state = THREAD_BLOCKED;
    schedule();
}

uint64_t sched_deadline_after(uint64_t ticks) {
    uint64_t now = apic_ticks();
    return ticks > UINT64_MAX - now ? UINT64_MAX : now + ticks;
}

void sched_sleep_ticks(uint64_t ticks) {
    if (!ticks) return;
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (!current || current->state != THREAD_RUNNING) {
        sched_unlock();
        return;
    }
    uint64_t now = apic_ticks();
    current->wake_deadline_tick = ticks > UINT64_MAX - now
        ? UINT64_MAX : now + ticks;
    current->state = THREAD_BLOCKED;
    schedule_locked();
}

void sched_block_handoff(thread_t *next) {
    percpu_self()->current->state = THREAD_BLOCKED;
    handoff_target = next;
    schedule();
}

void sched_donate(thread_t *next) {
    sched_lock();
    handoff_target = next;
    sched_unlock();
}

void sched_wake(thread_t *t) {
    sched_lock();
    sched_wake_locked(t);
    sched_unlock();
}

void sched_wake_locked(thread_t *t) {
    if (t->state != THREAD_BLOCKED) {
        return;
    }
    t->wake_deadline_tick = 0;
    if (t->on_cpu) {
        /* Still being switched out on some CPU: defer the wakeup. */
        t->wake_pending = 1;
    } else {
        t->state = THREAD_READY;
    }
}

static void terminate_user_thread_locked(thread_t *target) {
    block_device_thread_exit_locked(target);
    netdev_endpoint_thread_exit_locked(target);
    lwip_sys_thread_exit_locked(target);
    cherryusb_osal_thread_exit_locked(target);
    acpica_os_thread_exit_locked(target);
    if (target->on_cpu) {
        target->exit_cleanup_deferred = 1;
    } else {
        lwext4_vfs_thread_exit_locked(target);
    }
    fatfs_mutex_thread_exit_locked(target);
    syscall_thread_exit_locked(target);
#if defined(__x86_64__)
    /* A running user thread can still issue raw IN/OUT while its CPU awaits
     * the reschedule IPI. Clear the TSS bitmap first, before slow cap/DMA
     * teardown, so hardware I/O authority is revoked immediately. */
    smp_revoke_user_io(target);
#endif
    target->state = THREAD_DEAD;
    if (handoff_target == target) handoff_target = 0;
    endpoint_thread_exit_locked(target);
    cap_drop_all(target);
    smp_reschedule_thread(target);
    if (!target->on_cpu) {
        target->reap_next = zombies;
        zombies = target;
    }
}

/* User children are part of their creator's failure domain. Drivers may not
 * leave worker threads alive after the manager quarantines or restarts them. */
static void terminate_user_tree_locked(thread_t *root) {
    uint64_t *ids = user_tree_id_scratch;
    int id_count = 1;
    ids[0] = root->id;
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i] == root && root->state != THREAD_DEAD)
            terminate_user_thread_locked(root);
    }
    int changed;
    do {
        changed = 0;
        for (int i = 0; i < thread_count; ++i) {
            thread_t *candidate = threads[i];
            if (!candidate->user_rip || candidate->state == THREAD_DEAD ||
                (uint32_t)id_count >= THREAD_TABLE_LIMIT) continue;
            for (int p = 0; p < id_count; ++p) {
                if (candidate->parent_id == ids[p]) {
                    terminate_user_thread_locked(candidate);
                    ids[id_count++] = candidate->id;
                    changed = 1;
                    break;
                }
            }
        }
    } while (changed);
}

int sched_kill_user_thread_locked(uint64_t id) {
    thread_t *target = 0;
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i]->id == id) {
            target = threads[i];
            break;
        }
    }
    if (!target || !target->user_rip || target->state == THREAD_DEAD) return -1;
    terminate_user_tree_locked(target);
    return 0;
}

int sched_stop_kernel_thread(uint64_t id) {
    if (!id) return -1;
    sched_lock();
    thread_t *target = 0;
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i]->id == id) {
            target = threads[i];
            break;
        }
    }
    if (!target || target->user_rip || target->state == THREAD_DEAD ||
        target->state == THREAD_RUNNING ||
        target == percpu_self()->current) {
        sched_unlock();
        return -1;
    }
    lwip_sys_thread_exit_locked(target);
    cherryusb_osal_thread_exit_locked(target);
    acpica_os_thread_exit_locked(target);
    lwext4_vfs_thread_exit_locked(target);
    fatfs_mutex_thread_exit_locked(target);
    block_device_thread_exit_locked(target);
    netdev_endpoint_thread_exit_locked(target);
    target->state = THREAD_DEAD;
    if (handoff_target == target) handoff_target = 0;
    endpoint_thread_exit_locked(target);
    cap_drop_all(target);
    smp_reschedule_thread(target);
    if (!target->on_cpu) {
        target->reap_next = zombies;
        zombies = target;
    }
    sched_unlock();
    return 0;
}

int sched_kernel_thread_quiesced_locked(uint64_t id) {
    if (!id) return 1;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        if (candidate->id != id) continue;
        return !candidate->user_rip && candidate->state == THREAD_DEAD &&
               !candidate->on_cpu;
    }
    return 1; /* Already reaped. */
}

int sched_kill_user_group_locked(uint64_t group_id) {
    if (!group_id) return -1;
    int terminated = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip || member->group_id != group_id ||
            member->state == THREAD_DEAD) continue;
        terminate_user_thread_locked(member);
        terminated = 1;
    }
    if (terminated) sched_mark_user_group_exited_locked(group_id);
    return terminated ? 0 : -1;
}

int sched_kill_user_group_except_locked(uint64_t group_id, thread_t *keep) {
    if (!group_id || !keep || !keep->user_rip ||
        keep->group_id != group_id || keep->state == THREAD_DEAD) return -1;
    int terminated = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (member == keep || !member->user_rip ||
            member->group_id != group_id || member->state == THREAD_DEAD)
            continue;
        terminate_user_thread_locked(member);
        terminated++;
    }
    return terminated;
}

int sched_user_thread_dead_locked(uint64_t id) {
    for (int i = 0; i < thread_count; ++i) {
        if (threads[i]->id == id) return threads[i]->state == THREAD_DEAD;
    }
    return 1; /* Already reaped. */
}

int sched_user_child_quiesced_locked(thread_t *parent, uint64_t child_id) {
    if (!parent || !parent->user_rip || !child_id) return -1;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *candidate = threads[i];
        if (candidate->id != child_id) continue;
        if (candidate->parent_id != parent->id || !candidate->user_rip)
            return -1;
        return candidate->state == THREAD_DEAD && !candidate->on_cpu;
    }
    /* A child removed from the table has completed its safe reaping point. */
    return 1;
}

int sched_user_thread_quiesced_locked(uint64_t id) {
    for (int i = 0; i < thread_count; ++i) {
        thread_t *member = threads[i];
        if (!member->user_rip || member->group_id != id) continue;
        /* Root and descendants must all be dead and fully switched away.
         * The root may already have been reaped while a remote child is still
         * completing its switch, so query by stable group ID, not root pointer. */
        if (member->state != THREAD_DEAD || member->on_cpu) return 0;
    }
    return 1; /* Every member was reaped, or the group never existed. */
}

static user_group_exit_record_t *sched_find_user_group_exit_record_locked(
    uint64_t group_id) {
    if (!group_id) return NULL;
    for (uint32_t i = 0; i < USER_GROUP_EXIT_TRACK_LIMIT; ++i)
        if (user_group_exit_history[i].group_id == group_id)
            return &user_group_exit_history[i];
    return NULL;
}

/* The App Manager's first exit notification can arrive while a remote CPU is
 * still switching a killed thread out. Wake it again only when that group is
 * fully off-CPU, so completion handling can block in IPC without polling. */
static void sched_notify_user_group_quiesced_locked(uint64_t group_id) {
    user_group_exit_record_t *record =
        sched_find_user_group_exit_record_locked(group_id);
    if (!record || !record->exited ||
        !sched_user_thread_quiesced_locked(group_id))
        return;
    app_manager_notify_group_exit_locked(group_id);
}

static int sched_user_group_all_threads_dead_locked(uint64_t group_id) {
    int found = 0;
    for (int i = 0; i < thread_count; ++i) {
        thread_t *thread = threads[i];
        if (!thread || thread->group_id != group_id) continue;
        found = 1;
        if (thread->state != THREAD_DEAD) return 0;
    }
    return found;
}

int sched_track_user_group_exit_status_locked(uint64_t group_id) {
    if (!group_id) return -1;
    if (sched_find_user_group_exit_record_locked(group_id)) return 0;
    for (uint32_t i = 0; i < USER_GROUP_EXIT_TRACK_LIMIT; ++i) {
        if (user_group_exit_history[i].group_id) continue;
        user_group_exit_history[i].group_id = group_id;
        if (sched_user_thread_quiesced_locked(group_id) ||
            sched_user_group_all_threads_dead_locked(group_id))
            user_group_exit_history[i].exited = 1U;
        return 0;
    }
    return -1;
}

void sched_mark_user_group_exited_locked(uint64_t group_id) {
    user_group_exit_record_t *record =
        sched_find_user_group_exit_record_locked(group_id);
    if (record) {
        record->exited = 1;
        app_manager_notify_group_exit_locked(group_id);
    }
}

void sched_record_user_group_exit_status_locked(uint64_t group_id,
                                                int32_t exit_status) {
    user_group_exit_record_t *record =
        sched_find_user_group_exit_record_locked(group_id);
    if (!record) return;
    record->exited = 1;
    record->exit_status = exit_status;
    record->exit_status_valid = 1;
    app_manager_notify_group_exit_locked(group_id);
}

int sched_user_group_exit_status_locked(uint64_t group_id, int *exited_out,
                                        int32_t *exit_status_out) {
    if (!group_id || !exited_out || !exit_status_out) return 0;
    user_group_exit_record_t *record =
        sched_find_user_group_exit_record_locked(group_id);
    if (!record) return 0;
    *exited_out = record->exited != 0;
    *exit_status_out = record->exit_status;
    return record->exit_status_valid != 0;
}

void sched_clear_user_group_exit_status_locked(uint64_t group_id) {
    user_group_exit_record_t *record =
        sched_find_user_group_exit_record_locked(group_id);
    if (record) memset(record, 0, sizeof(*record));
}

void sched_reschedule_ipi(void) {
    percpu_t *pc = percpu_self();
    __atomic_add_fetch(&pc->reschedule_ipi_handled_count, 1,
                       __ATOMIC_RELEASE);
    uint64_t irq_flags = sched_lock_irqsave();
    thread_t *cur = pc->current;
    if (!cur) {
        sched_unlock_irqrestore(irq_flags);
        return;
    }
    if (cur->state == THREAD_DEAD || cur->exit_cleanup_deferred) {
        schedule_locked_internal(irq_flags, 1);
        return;
    }
    int work = pick_ready(cur, pc->cpu_index) != 0;
    if (work || !sched_thread_allowed_on_cpu(cur, pc->cpu_index)) {
        schedule_locked_internal(irq_flags, 1);
    } else {
        sched_unlock_irqrestore(irq_flags);
    }
}

void sched_donate_locked(thread_t *next) {
    handoff_target = next;
}

void handoff_block_locked(thread_t *next) {
    percpu_self()->current->state = THREAD_BLOCKED;
    handoff_target = next;
    schedule_locked();
}

_Noreturn void thread_exit(void) {
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (current->user_rip) {
        terminate_user_tree_locked(current);
    } else {
        block_device_thread_exit_locked(current);
        netdev_endpoint_thread_exit_locked(current);
        lwip_sys_thread_exit_locked(current);
        cherryusb_osal_thread_exit_locked(current);
        acpica_os_thread_exit_locked(current);
        lwext4_vfs_thread_exit_locked(current);
        fatfs_mutex_thread_exit_locked(current);
        current->state = THREAD_DEAD;
        endpoint_thread_exit_locked(current);
        cap_drop_all(current);
    }
    schedule_locked();
    kpanic("thread_exit: returned from schedule");
}

_Noreturn void thread_exit_linux(void) {
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (!current || !current->linux_process ||
        current->syscall_personality != THREAD_SYSCALL_LINUX_X86_64)
        kpanic("thread_exit_linux: called outside Linux user mode");
    terminate_user_thread_locked(current);
    schedule_locked();
    kpanic("thread_exit_linux: returned from schedule");
}

_Noreturn void thread_exit_user_self(void) {
    thread_t *current = percpu_self()->current;
    if (current && current->syscall_personality ==
                       THREAD_SYSCALL_LINUX_X86_64)
        thread_exit_linux();
    sched_lock();
    current = percpu_self()->current;
    if (!current || !current->user_rip)
        kpanic("thread_exit_user_self: called outside user mode");
    terminate_user_thread_locked(current);
    schedule_locked();
    kpanic("thread_exit_user_self: returned from schedule");
}

_Noreturn void thread_exit_group(void) {
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (!current || !current->user_rip)
        kpanic("thread_exit_group: called outside user mode");
    uint64_t group_id = current->group_id ? current->group_id : current->id;
    (void)sched_kill_user_group_locked(group_id);
    schedule_locked();
    kpanic("thread_exit_group: returned from schedule");
}

_Noreturn void thread_exit_group_with_status(int32_t exit_status) {
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (!current || !current->user_rip)
        kpanic("thread_exit_group_with_status: called outside user mode");
    uint64_t group_id = current->group_id ? current->group_id : current->id;
    sched_record_user_group_exit_status_locked(group_id, exit_status);
    (void)sched_kill_user_group_locked(group_id);
    schedule_locked();
    kpanic("thread_exit_group_with_status: returned from schedule");
}

_Noreturn void thread_fault_exit(void) {
    sched_lock();
    thread_t *current = percpu_self()->current;
    if (!current || !current->user_rip)
        kpanic("thread_fault_exit: called outside user mode");

    uint64_t group_id = current->group_id ? current->group_id : current->id;
    (void)sched_kill_user_group_locked(group_id);
    schedule_locked();
    kpanic("thread_fault_exit: returned from schedule");
}

void sched_tick(void) {
    percpu_t *pc = percpu_self();
    uint64_t irq_flags = sched_lock_irqsave();
    thread_t *cur = pc->current;
    if (!cur) {
        sched_unlock_irqrestore(irq_flags);
        return; /* scheduler not initialized on this CPU yet */
    }

    uint64_t now = apic_ticks();
    for (int i = 0; i < thread_count; ++i) {
        thread_t *sleeping = threads[i];
        if (sleeping->state != THREAD_BLOCKED ||
            !sleeping->wake_deadline_tick ||
            now < sleeping->wake_deadline_tick) continue;
        endpoint_timeout_locked(sleeping);
        syscall_futex_timeout_locked(sleeping);
        sleeping->wake_deadline_tick = 0;
        if (sleeping->on_cpu)
            sleeping->wake_pending = 1;
        else
            sleeping->state = THREAD_READY;
    }

    if (cur->state == THREAD_DEAD || cur->exit_cleanup_deferred) {
        schedule_locked_internal(irq_flags, 1);
        return;
    }

    if (cur == &pc->idle_thread) {
        int work = pick_ready(cur, pc->cpu_index) != 0;
        if (work) {
            schedule_locked_internal(irq_flags, 1);
        } else {
            sched_unlock_irqrestore(irq_flags);
        }
        return;
    }

    /* Scheduler lock serializes charges from all CPUs, so a group running on
     * several cores pays for each core's CPU time. */
    charge_group_tick(cur);

    if (sched_thread_allowed_on_cpu(cur, pc->cpu_index) &&
        --cur->quantum > 0) {
        sched_unlock_irqrestore(irq_flags);
        return;
    }
    cur->quantum = QUANTUM_TICKS;
    int work = pick_ready(cur, pc->cpu_index) != 0;
    if (work || !sched_thread_allowed_on_cpu(cur, pc->cpu_index)) {
        schedule_locked_internal(irq_flags, 1);
    } else {
        sched_unlock_irqrestore(irq_flags);
    }
}
