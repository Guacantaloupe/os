/* Native x86-64 Ring 3 OSAL for CherryUSB.
 *
 * This is a bounded, freestanding service-side implementation. It uses the
 * OS capability syscall ABI, a fixed child-thread/stack pool, a coalescing
 * heap, and yielding synchronization. It is not the kernel OSAL and does not
 * grant hardware authority unless the caller explicitly arms the one-shot
 * DMA-capability transfer.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/abi/syscall.h"
#include "../../third_party/cherryusb/common/usb_errno.h"
#include "../../third_party/cherryusb/common/usb_osal.h"
#include "cherryusb_ring3_osal.h"

#define RING3_OSAL_THREAD_LIMIT 8U
#define RING3_OSAL_STACK_BYTES (16U * 1024U)
#define RING3_OSAL_HEAP_BYTES (512U * 1024U)
#define RING3_OSAL_TICKS_PER_SECOND 100U
#define RING3_OSAL_ALIGN 16U
#define RING3_OSAL_HEAP_MAGIC 0x43555342U

typedef struct {
    volatile uint32_t value;
} ring3_lock_t;

typedef struct __attribute__((aligned(RING3_OSAL_ALIGN))) ring3_heap_block {
    size_t size;
    uint32_t free;
    uint32_t magic;
    struct ring3_heap_block *next;
} ring3_heap_block_t;

typedef struct {
    uint32_t state; /* 0 free, 1 reserved/running, 2 exited, 3 reaping. */
    uint32_t auto_reap;
    uint32_t entry_exited;
    uint32_t has_device_caps;
    uint64_t kernel_id;
    usb_thread_entry_t entry;
    void *argument;
    uint64_t device_source_cap;
    uint64_t device_child_cap;
    uint64_t broker_source_cap;
    uint64_t broker_child_cap;
} ring3_thread_slot_t;

typedef struct {
    volatile uint32_t count;
    uint32_t maximum;
} ring3_sem_t;

typedef struct {
    volatile uint32_t locked;
    volatile uint64_t owner;
} ring3_mutex_t;

typedef struct {
    volatile uint32_t lock;
    uint32_t capacity;
    uint32_t count;
    uint32_t head;
    uint32_t tail;
    uintptr_t values[];
} ring3_mq_t;

typedef struct {
    struct usb_osal_timer public_timer;
    volatile uint32_t active;
    volatile uint32_t terminate;
    volatile uint32_t generation;
    uint64_t timeout_ticks;
    usb_osal_thread_t worker;
} ring3_timer_t;

static unsigned char g_heap[RING3_OSAL_HEAP_BYTES]
    __attribute__((aligned(RING3_OSAL_ALIGN)));
static ring3_heap_block_t *g_heap_head;
static ring3_lock_t g_heap_lock;
static ring3_lock_t g_slot_lock;
static ring3_thread_slot_t g_thread_slots[RING3_OSAL_THREAD_LIMIT];
static unsigned char g_thread_stacks[RING3_OSAL_THREAD_LIMIT]
                                    [RING3_OSAL_STACK_BYTES]
    __attribute__((aligned(4096)));
static uint32_t g_heap_initialized;
static uint32_t g_critical_depth;
static uint64_t g_critical_owner;
static uint32_t g_dma_transfer_pending;
static uint32_t g_dma_transfer_inflight;
static uint64_t g_dma_device_source;
static uint64_t g_dma_broker_source;

static void ring3_yield(void) {
    (void)syscall0(SYS_YIELD);
}

static uint64_t ring3_ticks(void) {
    return syscall0(SYS_CLOCK_TICKS);
}

static uint64_t ring3_timeout_ticks(uint32_t milliseconds) {
    uint64_t ticks = ((uint64_t)milliseconds *
                      RING3_OSAL_TICKS_PER_SECOND + 999ULL) / 1000ULL;
    return ticks ? ticks : 1ULL;
}

static void ring3_lock(ring3_lock_t *lock) {
    while (__atomic_exchange_n(&lock->value, 1U, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lock->value, __ATOMIC_RELAXED))
            ring3_yield();
    }
}

static void ring3_unlock(ring3_lock_t *lock) {
    __atomic_store_n(&lock->value, 0U, __ATOMIC_RELEASE);
}

static uintptr_t ring3_current_stack_pointer(void) {
    uintptr_t stack_pointer;
#if defined(__x86_64__)
    __asm__ volatile("movq %%rsp, %0" : "=r"(stack_pointer));
#elif defined(__aarch64__)
    __asm__ volatile("mov %0, sp" : "=r"(stack_pointer));
#else
#error "CherryUSB Ring 3 OSAL requires x86-64 or AArch64"
#endif
    return stack_pointer;
}

static ring3_thread_slot_t *ring3_slot_for_current_thread(void) {
    uintptr_t stack_pointer = ring3_current_stack_pointer();
    for (uint32_t i = 0; i < RING3_OSAL_THREAD_LIMIT; ++i) {
        uintptr_t base = (uintptr_t)&g_thread_stacks[i][0];
        if (stack_pointer >= base &&
            stack_pointer < base + RING3_OSAL_STACK_BYTES)
            return &g_thread_slots[i];
    }
    return NULL;
}

static uint64_t ring3_current_thread_key(void) {
    ring3_thread_slot_t *slot = ring3_slot_for_current_thread();
    if (!slot) return 1ULL; /* Initial service thread. */
    return 2ULL + (uint64_t)(slot - g_thread_slots);
}

static const char ring3_mutex_wait_lock_log[] = "CherryUSB mutex wait lock";
static const char ring3_mutex_wait_owner_log[] = "CherryUSB mutex wait owner";
static const char ring3_mutex_wait_self_log[] = "CherryUSB mutex wait self";
static const char ring3_sem_wait_begin_log[] = "CherryUSB long sem begin";
static const char ring3_sem_wait_acquired_log[] = "CherryUSB long sem acquired";
static const char ring3_sem_wait_pending_log[] = "CherryUSB long sem pending";
static const char ring3_sem_wait_count_log[] = "CherryUSB long sem count";
static uint32_t ring3_sem_wait_diag_count;

static void ring3_debug_log(const char *message) {
    if (message) (void)syscall1(SYS_DEBUG_LOG,
                                (uint64_t)(uintptr_t)message);
}

static int ring3_slot_index(const ring3_thread_slot_t *slot) {
    if (!slot || slot < &g_thread_slots[0] ||
        slot >= &g_thread_slots[RING3_OSAL_THREAD_LIMIT])
        return -1;
    return (int)(slot - g_thread_slots);
}

static void ring3_heap_initialize_locked(void) {
    if (g_heap_initialized) return;
    g_heap_head = (ring3_heap_block_t *)(void *)g_heap;
    g_heap_head->size = sizeof(g_heap) - sizeof(*g_heap_head);
    g_heap_head->free = 1;
    g_heap_head->magic = RING3_OSAL_HEAP_MAGIC;
    g_heap_head->next = NULL;
    g_heap_initialized = 1;
}

void *usb_osal_malloc(size_t size) {
    if (!size || size > SIZE_MAX - (RING3_OSAL_ALIGN - 1U)) return NULL;
    size = (size + (RING3_OSAL_ALIGN - 1U)) &
           ~(size_t)(RING3_OSAL_ALIGN - 1U);
    ring3_lock(&g_heap_lock);
    ring3_heap_initialize_locked();

    ring3_heap_block_t *block = g_heap_head;
    while (block) {
        if (block->magic == RING3_OSAL_HEAP_MAGIC && block->free &&
            block->size >= size) {
            size_t remaining = block->size - size;
            if (remaining >= sizeof(*block) + RING3_OSAL_ALIGN) {
                ring3_heap_block_t *split =
                    (ring3_heap_block_t *)(void *)(
                        (unsigned char *)(block + 1) + size);
                split->size = remaining - sizeof(*split);
                split->free = 1;
                split->magic = RING3_OSAL_HEAP_MAGIC;
                split->next = block->next;
                block->next = split;
                block->size = size;
            }
            block->free = 0;
            ring3_unlock(&g_heap_lock);
            return block + 1;
        }
        block = block->next;
    }
    ring3_unlock(&g_heap_lock);
    return NULL;
}

void usb_osal_free(void *pointer) {
    if (!pointer) return;
    uintptr_t address = (uintptr_t)pointer;
    uintptr_t heap_start = (uintptr_t)&g_heap[0];
    uintptr_t heap_end = heap_start + sizeof(g_heap);
    if (address < heap_start + sizeof(ring3_heap_block_t) ||
        address >= heap_end || (address & (RING3_OSAL_ALIGN - 1U)))
        return;

    ring3_lock(&g_heap_lock);
    ring3_heap_initialize_locked();
    ring3_heap_block_t *target =
        (ring3_heap_block_t *)pointer - 1;
    if ((uintptr_t)target < heap_start ||
        (uintptr_t)target + sizeof(*target) > heap_end ||
        target->magic != RING3_OSAL_HEAP_MAGIC || target->free) {
        ring3_unlock(&g_heap_lock);
        return;
    }
    target->free = 1;
    for (ring3_heap_block_t *block = g_heap_head; block && block->next;) {
        ring3_heap_block_t *next = block->next;
        if (block->magic == RING3_OSAL_HEAP_MAGIC && block->free &&
            next->magic == RING3_OSAL_HEAP_MAGIC && next->free &&
            (unsigned char *)(block + 1) + block->size ==
                (unsigned char *)next) {
            block->size += sizeof(*next) + next->size;
            block->next = next->next;
            continue;
        }
        block = block->next;
    }
    ring3_unlock(&g_heap_lock);
}

static void ring3_clear_slot_locked(ring3_thread_slot_t *slot) {
    *slot = (ring3_thread_slot_t){0};
}

static ring3_thread_slot_t *ring3_reserve_slot(void) {
    ring3_thread_slot_t *reap = NULL;
    uint64_t reap_id = 0;
    ring3_lock(&g_slot_lock);
    for (uint32_t i = 0; i < RING3_OSAL_THREAD_LIMIT; ++i) {
        ring3_thread_slot_t *slot = &g_thread_slots[i];
        if (slot->state == 0) {
            slot->state = 1;
            ring3_unlock(&g_slot_lock);
            return slot;
        }
        if (slot->state == 2 && slot->auto_reap) {
            slot->state = 3;
            reap = slot;
            reap_id = slot->kernel_id;
            break;
        }
    }
    ring3_unlock(&g_slot_lock);
    if (!reap) return NULL;

    if (syscall1(SYS_THREAD_WAIT_QUIESCED, reap_id) != 0) {
        ring3_lock(&g_slot_lock);
        reap->state = 2;
        ring3_unlock(&g_slot_lock);
        return NULL;
    }
    ring3_lock(&g_slot_lock);
    ring3_clear_slot_locked(reap);
    reap->state = 1;
    ring3_unlock(&g_slot_lock);
    return reap;
}

static void ring3_release_unstarted_thread(ring3_thread_slot_t *slot,
                                           uint64_t child_id) {
    (void)syscall1(SYS_THREAD_STOP, child_id);
    (void)syscall1(SYS_THREAD_WAIT_QUIESCED, child_id);
    ring3_lock(&g_slot_lock);
    ring3_clear_slot_locked(slot);
    ring3_unlock(&g_slot_lock);
}

_Noreturn void ring3_thread_dispatch(uint32_t index) {
    if (index >= RING3_OSAL_THREAD_LIMIT) {
        (void)syscall0(SYS_THREAD_EXIT_SELF);
        for (;;) ring3_yield();
    }
    ring3_thread_slot_t *slot = &g_thread_slots[index];
    usb_thread_entry_t entry = slot->entry;
    void *argument = slot->argument;
    if (entry) entry(argument);

    ring3_lock(&g_slot_lock);
    slot->entry_exited = 1;
    slot->state = 2;
    ring3_unlock(&g_slot_lock);
    (void)syscall0(SYS_THREAD_EXIT_SELF);
    for (;;) ring3_yield();
}

#if defined(__x86_64__)
#define RING3_DEFINE_TRAMPOLINE(index)                                      \
    __attribute__((naked, noreturn)) static void                           \
    ring3_thread_trampoline_##index(void) {                                 \
        __asm__ volatile("movl $" #index ", %edi\n\t"                      \
                         "call ring3_thread_dispatch\n\t"                   \
                         "ud2\n\t");                                        \
    }
#elif defined(__aarch64__)
#define RING3_DEFINE_TRAMPOLINE(index)                                      \
    __attribute__((naked, noreturn)) static void                           \
    ring3_thread_trampoline_##index(void) {                                 \
        __asm__ volatile("mov w0, #" #index "\n\t"                         \
                         "b ring3_thread_dispatch\n\t"                      \
                         "brk #0\n\t");                                     \
    }
#else
#error "CherryUSB Ring 3 OSAL requires x86-64 or AArch64"
#endif

RING3_DEFINE_TRAMPOLINE(0)
RING3_DEFINE_TRAMPOLINE(1)
RING3_DEFINE_TRAMPOLINE(2)
RING3_DEFINE_TRAMPOLINE(3)
RING3_DEFINE_TRAMPOLINE(4)
RING3_DEFINE_TRAMPOLINE(5)
RING3_DEFINE_TRAMPOLINE(6)
RING3_DEFINE_TRAMPOLINE(7)

static void (*const g_thread_trampolines[RING3_OSAL_THREAD_LIMIT])(void) = {
    ring3_thread_trampoline_0, ring3_thread_trampoline_1,
    ring3_thread_trampoline_2, ring3_thread_trampoline_3,
    ring3_thread_trampoline_4, ring3_thread_trampoline_5,
    ring3_thread_trampoline_6, ring3_thread_trampoline_7,
};

static int ring3_transfer_device_capabilities(ring3_thread_slot_t *slot,
                                               uint64_t child_id,
                                               uint64_t device_source,
                                               uint64_t broker_source) {
    uint64_t device_child = syscall4(
        SYS_THREAD_CAP_TRANSFER, device_source, child_id,
        CAP_READ | CAP_WRITE | CAP_DMA | CAP_INPUT, 0);
    if (device_child == UINT64_MAX) return -1;
    uint64_t broker_child = syscall4(
        SYS_THREAD_CAP_TRANSFER, broker_source, child_id, CAP_WRITE, 0);
    if (broker_child == UINT64_MAX) return -1;

    slot->has_device_caps = 1;
    slot->device_source_cap = device_source;
    slot->device_child_cap = device_child;
    slot->broker_source_cap = broker_source;
    slot->broker_child_cap = broker_child;
    return 0;
}

int cherryusb_ring3_osal_grant_input_dma_to_next_thread(
    uint64_t device_cap, uint64_t broker_cap) {
    if (device_cap >= CAP_HANDLE_LIMIT || broker_cap >= CAP_HANDLE_LIMIT ||
        device_cap == broker_cap || ring3_slot_for_current_thread())
        return -1;
    ring3_lock(&g_slot_lock);
    if (g_dma_transfer_pending || g_dma_transfer_inflight) {
        ring3_unlock(&g_slot_lock);
        return -1;
    }
    g_dma_device_source = device_cap;
    g_dma_broker_source = broker_cap;
    g_dma_transfer_pending = 1;
    ring3_unlock(&g_slot_lock);
    return 0;
}

uint64_t cherryusb_ring3_osal_cap_for_current_thread(uint64_t parent_cap) {
    ring3_thread_slot_t *slot = ring3_slot_for_current_thread();
    if (!slot) return parent_cap;
    if (!slot->has_device_caps) return UINT64_MAX;
    if (parent_cap == slot->device_source_cap)
        return slot->device_child_cap;
    if (parent_cap == slot->broker_source_cap)
        return slot->broker_child_cap;
    return UINT64_MAX;
}

usb_osal_thread_t usb_osal_thread_create(const char *name,
                                         uint32_t stack_size,
                                         uint32_t priority,
                                         usb_thread_entry_t entry,
                                         void *argument) {
    (void)name;     /* The kernel currently assigns a generic child name. */
    (void)priority; /* Native child threads currently use equal priority. */
    if (!entry || stack_size > RING3_OSAL_STACK_BYTES) return NULL;

    ring3_thread_slot_t *slot = ring3_reserve_slot();
    if (!slot) {
        ring3_debug_log("CherryUSB OSAL child reserve failed");
        return NULL;
    }
    int index = ring3_slot_index(slot);
    if (index < 0) {
        ring3_debug_log("CherryUSB OSAL child slot index invalid");
        return NULL;
    }
    ring3_debug_log("CherryUSB OSAL child slot reserved");
    slot->entry = entry;
    slot->argument = argument;

    uint64_t addrspace = syscall0(SYS_ADDRSPACE_SELF);
    uintptr_t stack_top =
        (uintptr_t)&g_thread_stacks[index][RING3_OSAL_STACK_BYTES];
    uint64_t child_id = syscall3(
        SYS_THREAD_CREATE, addrspace,
        (uint64_t)(uintptr_t)g_thread_trampolines[index],
        (uint64_t)stack_top);
    if (child_id == UINT64_MAX) {
        ring3_debug_log("CherryUSB OSAL kernel child creation failed");
        ring3_lock(&g_slot_lock);
        ring3_clear_slot_locked(slot);
        ring3_unlock(&g_slot_lock);
        return NULL;
    }
    ring3_debug_log("CherryUSB OSAL kernel child created");
    slot->kernel_id = child_id;

    uint32_t transfer_caps = 0;
    uint64_t device_source = 0;
    uint64_t broker_source = 0;
    ring3_lock(&g_slot_lock);
    if (g_dma_transfer_pending && !g_dma_transfer_inflight) {
        g_dma_transfer_inflight = 1;
        transfer_caps = 1;
        device_source = g_dma_device_source;
        broker_source = g_dma_broker_source;
    }
    ring3_unlock(&g_slot_lock);

    if (transfer_caps &&
        ring3_transfer_device_capabilities(slot, child_id, device_source,
                                           broker_source) != 0) {
        ring3_debug_log("CherryUSB OSAL child capability transfer failed");
        ring3_lock(&g_slot_lock);
        g_dma_transfer_inflight = 0;
        ring3_unlock(&g_slot_lock);
        ring3_release_unstarted_thread(slot, child_id);
        return NULL;
    }
    if (syscall1(SYS_THREAD_START, child_id) != 0) {
        ring3_debug_log("CherryUSB OSAL kernel child start failed");
        ring3_lock(&g_slot_lock);
        if (transfer_caps) g_dma_transfer_inflight = 0;
        ring3_unlock(&g_slot_lock);
        ring3_release_unstarted_thread(slot, child_id);
        return NULL;
    }
    if (transfer_caps) {
        ring3_lock(&g_slot_lock);
        g_dma_transfer_pending = 0;
        g_dma_transfer_inflight = 0;
        ring3_unlock(&g_slot_lock);
    }
    ring3_debug_log("CherryUSB OSAL child started");
    return slot;
}

void usb_osal_thread_delete(usb_osal_thread_t handle) {
    if (!handle) {
        ring3_thread_slot_t *self = ring3_slot_for_current_thread();
        if (self) {
            ring3_lock(&g_slot_lock);
            self->auto_reap = 1;
            self->entry_exited = 1;
            self->state = 2;
            ring3_unlock(&g_slot_lock);
        }
        (void)syscall0(SYS_THREAD_EXIT_SELF);
        for (;;) ring3_yield();
    }

    ring3_thread_slot_t *slot = (ring3_thread_slot_t *)handle;
    int index = ring3_slot_index(slot);
    if (index < 0) return;
    if (ring3_slot_for_current_thread() == slot) {
        ring3_lock(&g_slot_lock);
        slot->auto_reap = 1;
        slot->entry_exited = 1;
        slot->state = 2;
        ring3_unlock(&g_slot_lock);
        (void)syscall0(SYS_THREAD_EXIT_SELF);
        for (;;) ring3_yield();
    }

    ring3_lock(&g_slot_lock);
    if (!slot->state || slot->state == 3) {
        ring3_unlock(&g_slot_lock);
        return;
    }
    slot->state = 3;
    uint64_t child_id = slot->kernel_id;
    ring3_unlock(&g_slot_lock);
    (void)syscall1(SYS_THREAD_WAIT_QUIESCED, child_id);
    ring3_lock(&g_slot_lock);
    ring3_clear_slot_locked(slot);
    ring3_unlock(&g_slot_lock);
}

void usb_osal_thread_schedule_other(void) {
    ring3_yield();
}

usb_osal_sem_t usb_osal_sem_create_counting(uint32_t maximum_count) {
    if (!maximum_count) return NULL;
    ring3_sem_t *sem = usb_osal_malloc(sizeof(*sem));
    if (!sem) return NULL;
    sem->count = 0;
    sem->maximum = maximum_count;
    return sem;
}

usb_osal_sem_t usb_osal_sem_create(uint32_t initial_count) {
    if (initial_count > 1) return NULL;
    ring3_sem_t *sem = usb_osal_sem_create_counting(1);
    if (sem) sem->count = initial_count;
    return sem;
}

void usb_osal_sem_delete(usb_osal_sem_t opaque) {
    usb_osal_free(opaque);
}

int usb_osal_sem_take(usb_osal_sem_t opaque, uint32_t timeout) {
    ring3_sem_t *sem = opaque;
    if (!sem) return -USB_ERR_INVAL;
    bool diagnose = false;
    if (timeout >= 1000U) {
        uint32_t diag = __atomic_fetch_add(&ring3_sem_wait_diag_count, 1U,
                                           __ATOMIC_RELAXED);
        diagnose = diag < 4U;
    }
    if (diagnose)
        (void)syscall2(SYS_DEBUG_U64,
                       (uint64_t)(uintptr_t)ring3_sem_wait_begin_log,
                       (uint64_t)(uintptr_t)sem);
    uint64_t start = ring3_ticks();
    uint64_t limit = timeout == USB_OSAL_WAITING_FOREVER
        ? UINT64_MAX : (timeout ? ring3_timeout_ticks(timeout) : 0);
    uint32_t wait_loops = 0;
    for (;;) {
        uint32_t count = __atomic_load_n(&sem->count, __ATOMIC_ACQUIRE);
        while (count) {
            if (__atomic_compare_exchange_n(&sem->count, &count, count - 1,
                                            false, __ATOMIC_ACQ_REL,
                                            __ATOMIC_ACQUIRE)) {
                if (diagnose)
                    (void)syscall2(SYS_DEBUG_U64,
                                   (uint64_t)(uintptr_t)ring3_sem_wait_acquired_log,
                                   (uint64_t)(uintptr_t)sem);
                return 0;
            }
        }
        if (diagnose && ++wait_loops == 8192U) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)(uintptr_t)ring3_sem_wait_pending_log,
                           (uint64_t)(uintptr_t)sem);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)(uintptr_t)ring3_sem_wait_count_log,
                           __atomic_load_n(&sem->count, __ATOMIC_ACQUIRE));
        }
        if (timeout != USB_OSAL_WAITING_FOREVER &&
            ring3_ticks() - start >= limit)
            return -USB_ERR_TIMEOUT;
        ring3_yield();
    }
}

int usb_osal_sem_give(usb_osal_sem_t opaque) {
    ring3_sem_t *sem = opaque;
    if (!sem) return -USB_ERR_INVAL;
    uint32_t count = __atomic_load_n(&sem->count, __ATOMIC_ACQUIRE);
    for (;;) {
        if (count >= sem->maximum) return -USB_ERR_BUSY;
        if (__atomic_compare_exchange_n(&sem->count, &count, count + 1,
                                        false, __ATOMIC_RELEASE,
                                        __ATOMIC_ACQUIRE))
            return 0;
    }
}

void usb_osal_sem_reset(usb_osal_sem_t opaque) {
    ring3_sem_t *sem = opaque;
    if (sem) __atomic_store_n(&sem->count, 0U, __ATOMIC_RELEASE);
}

usb_osal_mutex_t usb_osal_mutex_create(void) {
    ring3_mutex_t *mutex = usb_osal_malloc(sizeof(*mutex));
    if (!mutex) return NULL;
    mutex->locked = 0;
    mutex->owner = 0;
    return mutex;
}

void usb_osal_mutex_delete(usb_osal_mutex_t opaque) {
    ring3_mutex_t *mutex = opaque;
    if (mutex && !__atomic_load_n(&mutex->locked, __ATOMIC_ACQUIRE))
        usb_osal_free(mutex);
}

int usb_osal_mutex_take(usb_osal_mutex_t opaque) {
    ring3_mutex_t *mutex = opaque;
    if (!mutex) return -USB_ERR_INVAL;
    uint64_t owner = ring3_current_thread_key();
    uint32_t wait_loops = 0;
    bool wait_reported = false;
    for (;;) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&mutex->locked, &expected, 1U,
                                        false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            __atomic_store_n(&mutex->owner, owner, __ATOMIC_RELEASE);
            return 0;
        }
        if (__atomic_load_n(&mutex->owner, __ATOMIC_ACQUIRE) == owner)
            return -USB_ERR_BUSY;
        if (!wait_reported && ++wait_loops == 8192U) {
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)(uintptr_t)ring3_mutex_wait_lock_log,
                           (uint64_t)(uintptr_t)mutex);
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)(uintptr_t)ring3_mutex_wait_owner_log,
                           __atomic_load_n(&mutex->owner, __ATOMIC_ACQUIRE));
            (void)syscall2(SYS_DEBUG_U64,
                           (uint64_t)(uintptr_t)ring3_mutex_wait_self_log,
                           owner);
            wait_reported = true;
        }
        ring3_yield();
    }
}

int usb_osal_mutex_give(usb_osal_mutex_t opaque) {
    ring3_mutex_t *mutex = opaque;
    if (!mutex) return -USB_ERR_INVAL;
    if (!__atomic_load_n(&mutex->locked, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&mutex->owner, __ATOMIC_ACQUIRE) !=
            ring3_current_thread_key())
        return -USB_ERR_INVAL;
    __atomic_store_n(&mutex->owner, 0ULL, __ATOMIC_RELAXED);
    __atomic_store_n(&mutex->locked, 0U, __ATOMIC_RELEASE);
    return 0;
}

usb_osal_mq_t usb_osal_mq_create(uint32_t maximum_messages) {
    if (!maximum_messages || maximum_messages > 4096U)
        return NULL;
    size_t bytes = sizeof(ring3_mq_t) +
                   (size_t)maximum_messages * sizeof(uintptr_t);
    ring3_mq_t *queue = usb_osal_malloc(bytes);
    if (!queue) return NULL;
    queue->lock = 0;
    queue->capacity = maximum_messages;
    queue->count = queue->head = queue->tail = 0;
    return queue;
}

void usb_osal_mq_delete(usb_osal_mq_t opaque) {
    usb_osal_free(opaque);
}

int usb_osal_mq_send(usb_osal_mq_t opaque, uintptr_t value) {
    ring3_mq_t *queue = opaque;
    if (!queue) return -USB_ERR_INVAL;
    while (__atomic_exchange_n(&queue->lock, 1U, __ATOMIC_ACQUIRE))
        ring3_yield();
    if (queue->count == queue->capacity) {
        __atomic_store_n(&queue->lock, 0U, __ATOMIC_RELEASE);
        return -USB_ERR_TIMEOUT;
    }
    queue->values[queue->tail] = value;
    queue->tail = (queue->tail + 1U) % queue->capacity;
    ++queue->count;
    __atomic_store_n(&queue->lock, 0U, __ATOMIC_RELEASE);
    return 0;
}

int usb_osal_mq_recv(usb_osal_mq_t opaque, uintptr_t *value,
                     uint32_t timeout) {
    ring3_mq_t *queue = opaque;
    if (!queue || !value) return -USB_ERR_INVAL;
    uint64_t start = ring3_ticks();
    uint64_t limit = timeout == USB_OSAL_WAITING_FOREVER
        ? UINT64_MAX : (timeout ? ring3_timeout_ticks(timeout) : 0);
    for (;;) {
        while (__atomic_exchange_n(&queue->lock, 1U, __ATOMIC_ACQUIRE))
            ring3_yield();
        if (queue->count) {
            *value = queue->values[queue->head];
            queue->head = (queue->head + 1U) % queue->capacity;
            --queue->count;
            __atomic_store_n(&queue->lock, 0U, __ATOMIC_RELEASE);
            return 0;
        }
        __atomic_store_n(&queue->lock, 0U, __ATOMIC_RELEASE);
        if (timeout != USB_OSAL_WAITING_FOREVER &&
            ring3_ticks() - start >= limit)
            return -USB_ERR_TIMEOUT;
        ring3_yield();
    }
}

static void ring3_timer_worker(void *opaque) {
    ring3_timer_t *timer = opaque;
    while (!__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE)) {
        if (!__atomic_load_n(&timer->active, __ATOMIC_ACQUIRE)) {
            usb_osal_msleep(1);
            continue;
        }
        uint32_t generation =
            __atomic_load_n(&timer->generation, __ATOMIC_ACQUIRE);
        uint64_t deadline = ring3_ticks() + timer->timeout_ticks;
        while (!__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE) &&
               __atomic_load_n(&timer->active, __ATOMIC_ACQUIRE) &&
               __atomic_load_n(&timer->generation, __ATOMIC_ACQUIRE) ==
                   generation &&
               ring3_ticks() < deadline)
            ring3_yield();
        if (__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE) ||
            !__atomic_load_n(&timer->active, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&timer->generation, __ATOMIC_ACQUIRE) !=
                generation)
            continue;
        if (!timer->public_timer.is_period)
            __atomic_store_n(&timer->active, 0U, __ATOMIC_RELEASE);
        timer->public_timer.handler(timer->public_timer.argument);
    }
}

struct usb_osal_timer *usb_osal_timer_create(const char *name,
                                             uint32_t timeout_ms,
                                             usb_timer_handler_t handler,
                                             void *argument,
                                             bool is_period) {
    if (!handler) return NULL;
    ring3_timer_t *timer = usb_osal_malloc(sizeof(*timer));
    if (!timer) return NULL;
    timer->public_timer.handler = handler;
    timer->public_timer.argument = argument;
    timer->public_timer.is_period = is_period;
    timer->public_timer.timeout_ms = timeout_ms;
    timer->public_timer.timer = timer;
    timer->active = 0;
    timer->terminate = 0;
    timer->generation = 0;
    timer->timeout_ticks = ring3_timeout_ticks(timeout_ms);
    timer->worker = usb_osal_thread_create(name, 0, 0,
                                           ring3_timer_worker, timer);
    if (!timer->worker) {
        usb_osal_free(timer);
        return NULL;
    }
    return &timer->public_timer;
}

static ring3_timer_t *ring3_timer_from_public(struct usb_osal_timer *timer) {
    return timer ? (ring3_timer_t *)timer->timer : NULL;
}

void usb_osal_timer_delete(struct usb_osal_timer *opaque) {
    ring3_timer_t *timer = ring3_timer_from_public(opaque);
    if (!timer) return;
    __atomic_store_n(&timer->terminate, 1U, __ATOMIC_RELEASE);
    __atomic_add_fetch(&timer->generation, 1U, __ATOMIC_ACQ_REL);
    if (ring3_slot_for_current_thread() == timer->worker) {
        usb_osal_free(timer);
        usb_osal_thread_delete(NULL);
        return;
    }
    usb_osal_thread_delete(timer->worker);
    usb_osal_free(timer);
}

void usb_osal_timer_start(struct usb_osal_timer *opaque) {
    ring3_timer_t *timer = ring3_timer_from_public(opaque);
    if (!timer || __atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE))
        return;
    __atomic_add_fetch(&timer->generation, 1U, __ATOMIC_ACQ_REL);
    __atomic_store_n(&timer->active, 1U, __ATOMIC_RELEASE);
}

void usb_osal_timer_stop(struct usb_osal_timer *opaque) {
    ring3_timer_t *timer = ring3_timer_from_public(opaque);
    if (!timer) return;
    __atomic_store_n(&timer->active, 0U, __ATOMIC_RELEASE);
    __atomic_add_fetch(&timer->generation, 1U, __ATOMIC_ACQ_REL);
}

size_t usb_osal_enter_critical_section(void) {
    uint64_t owner = ring3_current_thread_key();
    for (;;) {
        uint64_t held_by = __atomic_load_n(&g_critical_owner,
                                            __ATOMIC_ACQUIRE);
        if (held_by == owner) {
            size_t previous = g_critical_depth;
            ++g_critical_depth;
            return previous;
        }
        if (held_by == 0 &&
            __atomic_compare_exchange_n(&g_critical_owner, &held_by, owner,
                                        false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE)) {
            g_critical_depth = 1;
            return 0;
        }
        ring3_yield();
    }
}

void usb_osal_leave_critical_section(size_t previous_depth) {
    uint64_t owner = ring3_current_thread_key();
    if (__atomic_load_n(&g_critical_owner, __ATOMIC_ACQUIRE) != owner ||
        g_critical_depth <= previous_depth)
        return;
    g_critical_depth = (uint32_t)previous_depth;
    if (!previous_depth)
        __atomic_store_n(&g_critical_owner, 0ULL, __ATOMIC_RELEASE);
}

void usb_osal_msleep(uint32_t milliseconds) {
    if (!milliseconds) {
        ring3_yield();
        return;
    }
    uint64_t start = ring3_ticks();
    uint64_t ticks = ring3_timeout_ticks(milliseconds);
    while (ring3_ticks() - start < ticks) ring3_yield();
}
