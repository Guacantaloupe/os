#include <stdint.h>
#include <stddef.h>

#include "../io.h"
#include "../mm/kmalloc.h"
#include "../sched/sched.h"
#include "../sched/thread.h"
#include "../sync.h"
#include "../kprintf.h"
#include "../../../third_party/cherryusb/common/usb_errno.h"
#include "../../../third_party/cherryusb/common/usb_osal.h"

#define CHERRY_OS_TICKS_PER_SECOND 100U

typedef thread_waiter_node_t cherry_waiter_t;

enum {
    CHERRY_WAIT_NONE = 0,
    CHERRY_WAIT_SEM = 1,
    CHERRY_WAIT_MUTEX = 2,
    CHERRY_WAIT_MQ = 3,
};

typedef struct {
    thread_t *thread;
    uint64_t id;
    usb_thread_entry_t entry;
    void *argument;
    volatile uint32_t self_destroy;
} cherry_thread_t;

typedef struct {
    spinlock_t lock;
    volatile uint32_t count;
    uint32_t maximum;
    cherry_waiter_t *waiters;
} cherry_sem_t;

typedef struct cherry_mutex {
    spinlock_t lock;
    volatile uint32_t locked;
    volatile uint64_t owner_id;
    cherry_waiter_t *waiters;
    struct cherry_mutex *global_next;
} cherry_mutex_t;

typedef struct {
    spinlock_t lock;
    uint32_t capacity;
    uint32_t count;
    uint32_t head;
    uint32_t tail;
    cherry_waiter_t *waiters;
    uintptr_t values[];
} cherry_mq_t;

typedef struct {
    struct usb_osal_timer public_timer;
    volatile uint32_t active;
    volatile uint32_t terminate;
    volatile uint32_t free_on_exit;
    uint32_t timeout_ticks;
    usb_osal_thread_t worker;
} cherry_timer_t;

static cherry_mutex_t *cherry_mutexes;

static uint64_t timeout_ticks(uint32_t milliseconds) {
    uint64_t ticks = ((uint64_t)milliseconds *
                      CHERRY_OS_TICKS_PER_SECOND + 999ULL) / 1000ULL;
    return ticks ? ticks : 1;
}

static void waiter_remove(cherry_waiter_t **head, cherry_waiter_t *waiter) {
    cherry_waiter_t **link = head;
    while (*link && *link != waiter) link = &(*link)->next;
    if (*link) *link = waiter->next;
    waiter->next = NULL;
    waiter->queued = 0;
}

static void waiter_append(cherry_waiter_t **head, cherry_waiter_t *waiter) {
    waiter->next = NULL;
    while (*head) head = &(*head)->next;
    *head = waiter;
    waiter->queued = 1;
}

static void waiter_clear(cherry_waiter_t *waiter) {
    waiter->next = NULL;
    waiter->object = NULL;
    waiter->kind = CHERRY_WAIT_NONE;
    waiter->granted = 0;
    waiter->queued = 0;
}

static void mutex_release_owner_locked(cherry_mutex_t *mutex) {
    cherry_waiter_t *waiter = mutex->waiters;
    while (waiter && waiter->thread->state == THREAD_DEAD) {
        mutex->waiters = waiter->next;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->object = NULL;
        waiter->kind = CHERRY_WAIT_NONE;
        waiter->granted = 0;
        waiter = mutex->waiters;
    }
    if (waiter) {
        mutex->waiters = waiter->next;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->granted = 1;
        mutex->owner_id = waiter->thread->id;
        sched_wake_locked(waiter->thread);
    } else {
        mutex->owner_id = 0;
        mutex->locked = 0;
    }
}

void cherryusb_osal_thread_exit_locked(thread_t *thread) {
    if (!thread) return;
    cherry_waiter_t *waiter = &thread->cherryusb_waiter;
    if (waiter->queued && waiter->object) {
        uint64_t flags;
        switch (waiter->kind) {
        case CHERRY_WAIT_SEM: {
            cherry_sem_t *sem = waiter->object;
            flags = spin_lock_irqsave(&sem->lock);
            waiter_remove(&sem->waiters, waiter);
            if (__atomic_load_n(&sem->count, __ATOMIC_ACQUIRE) && sem->waiters)
                sched_wake_locked(sem->waiters->thread);
            spin_unlock_irqrestore(&sem->lock, flags);
            break;
        }
        case CHERRY_WAIT_MUTEX: {
            cherry_mutex_t *mutex = waiter->object;
            flags = spin_lock_irqsave(&mutex->lock);
            waiter_remove(&mutex->waiters, waiter);
            spin_unlock_irqrestore(&mutex->lock, flags);
            break;
        }
        case CHERRY_WAIT_MQ: {
            cherry_mq_t *queue = waiter->object;
            flags = spin_lock_irqsave(&queue->lock);
            waiter_remove(&queue->waiters, waiter);
            if (queue->count && queue->waiters)
                sched_wake_locked(queue->waiters->thread);
            spin_unlock_irqrestore(&queue->lock, flags);
            break;
        }
        default:
            break;
        }
    }
    waiter_clear(waiter);
    for (cherry_mutex_t *mutex = cherry_mutexes; mutex;
         mutex = mutex->global_next) {
        uint64_t flags = spin_lock_irqsave(&mutex->lock);
        if (mutex->locked && mutex->owner_id == thread->id)
            mutex_release_owner_locked(mutex);
        spin_unlock_irqrestore(&mutex->lock, flags);
    }
}

static void cherry_thread_entry(void *opaque) {
    cherry_thread_t *thread = opaque;
    thread->entry(thread->argument);
    /* A thread may delete its own OSAL handle from its callback. Defer freeing
     * the handle until the callback has returned and no longer uses it. */
    if (__atomic_load_n(&thread->self_destroy, __ATOMIC_ACQUIRE))
        kfree(thread);
}

usb_osal_thread_t usb_osal_thread_create(const char *name,
                                         uint32_t stack_size,
                                         uint32_t priority,
                                         usb_thread_entry_t entry,
                                         void *argument) {
    (void)stack_size; /* Kernel threads currently use a fixed 16 KiB stack. */
    (void)priority;   /* The scheduler currently uses equal-priority service. */
    if (!entry) return NULL;
    cherry_thread_t *control = kmalloc(sizeof(*control));
    if (!control) return NULL;
    control->entry = entry;
    control->argument = argument;
    __atomic_store_n(&control->self_destroy, 0, __ATOMIC_RELAXED);
    control->thread = thread_create(name ? name : "usb-worker",
                                    cherry_thread_entry, control);
    if (!control->thread) {
        kfree(control);
        return NULL;
    }
    control->id = control->thread->id;
    if (thread_start(control->thread) != 0) {
        (void)sched_stop_kernel_thread(control->id);
        kfree(control);
        return NULL;
    }
    return control;
}

void usb_osal_thread_delete(usb_osal_thread_t handle) {
    cherry_thread_t *thread = handle;
    if (!thread) return;
    thread_t *current = sched_current();
    if (current && current->id == thread->id) {
        __atomic_store_n(&thread->self_destroy, 1, __ATOMIC_RELEASE);
        return;
    }
    for (;;) {
        sched_lock();
        int quiesced = sched_kernel_thread_quiesced_locked(thread->id);
        sched_unlock();
        if (quiesced) break;
        /* Stop only at a safe point: never tear down a running kernel thread. */
        if (sched_stop_kernel_thread(thread->id) != 0) sched_yield();
    }
    kfree(thread);
}

void usb_osal_thread_schedule_other(void) {
    sched_yield();
}

usb_osal_sem_t usb_osal_sem_create_counting(uint32_t maximum_count) {
    if (!maximum_count) return NULL;
    cherry_sem_t *sem = kmalloc(sizeof(*sem));
    if (!sem) return NULL;
    sem->lock = (spinlock_t)SPINLOCK_INIT;
    __atomic_store_n(&sem->count, 0, __ATOMIC_RELAXED);
    sem->maximum = maximum_count;
    sem->waiters = NULL;
    return sem;
}

usb_osal_sem_t usb_osal_sem_create(uint32_t initial_count) {
    if (initial_count > 1) return NULL;
    cherry_sem_t *sem = usb_osal_sem_create_counting(1);
    if (sem)
        __atomic_store_n(&sem->count, initial_count, __ATOMIC_RELEASE);
    return sem;
}

void usb_osal_sem_delete(usb_osal_sem_t opaque) {
    cherry_sem_t *sem = opaque;
    if (!sem) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&sem->lock);
    int busy = sem->waiters != NULL;
    spin_unlock_irqrestore(&sem->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    if (busy) kpanic("deleting CherryUSB semaphore with waiters");
    kfree(sem);
}

int usb_osal_sem_take(usb_osal_sem_t opaque, uint32_t timeout) {
    cherry_sem_t *sem = opaque;
    if (!sem) return -USB_ERR_INVAL;
    thread_t *current = sched_current();
    if (!current) return -USB_ERR_INVAL;
    extern uint64_t apic_ticks(void);
    uint64_t start = apic_ticks();
    uint64_t limit = timeout == USB_OSAL_WAITING_FOREVER ? UINT64_MAX
        : (timeout ? timeout_ticks(timeout) : 0);
    cherry_waiter_t *waiter = &current->cherryusb_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&sem->lock);
        if (waiter->granted) {
            spin_unlock_irqrestore(&sem->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            waiter_clear(waiter);
            return 0;
        }
        uint32_t count = __atomic_load_n(&sem->count, __ATOMIC_ACQUIRE);
        if (count && !sem->waiters) {
            __atomic_store_n(&sem->count, count - 1, __ATOMIC_RELEASE);
            if (queued) waiter_remove(&sem->waiters, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&sem->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return 0;
        }
        uint64_t now = apic_ticks();
        if (timeout != USB_OSAL_WAITING_FOREVER && now - start >= limit) {
            if (queued) waiter_remove(&sem->waiters, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&sem->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return -USB_ERR_TIMEOUT;
        }
        if (!queued) {
            waiter_append(&sem->waiters, waiter);
            waiter->object = sem;
            waiter->kind = CHERRY_WAIT_SEM;
            queued = 1;
        }
        current->wake_deadline_tick = timeout == USB_OSAL_WAITING_FOREVER
            ? 0 : (limit > UINT64_MAX - start ? UINT64_MAX : start + limit);
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&sem->lock, flags);
        schedule_locked();
    }
}

int usb_osal_sem_give(usb_osal_sem_t opaque) {
    cherry_sem_t *sem = opaque;
    if (!sem) return -USB_ERR_INVAL;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&sem->lock);
    cherry_waiter_t *waiter = sem->waiters;
    if (waiter) {
        sem->waiters = waiter->next;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->granted = 1;
        sched_wake_locked(waiter->thread);
    } else {
        uint32_t count = __atomic_load_n(&sem->count, __ATOMIC_ACQUIRE);
        if (count >= sem->maximum) {
            spin_unlock_irqrestore(&sem->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return -USB_ERR_BUSY;
        }
        __atomic_store_n(&sem->count, count + 1, __ATOMIC_RELEASE);
    }
    spin_unlock_irqrestore(&sem->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return 0;
}

void usb_osal_sem_reset(usb_osal_sem_t opaque) {
    cherry_sem_t *sem = opaque;
    if (!sem) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&sem->lock);
    __atomic_store_n(&sem->count, 0, __ATOMIC_RELEASE);
    spin_unlock_irqrestore(&sem->lock, flags);
    sched_unlock_irqrestore(sched_flags);
}

usb_osal_mutex_t usb_osal_mutex_create(void) {
    cherry_mutex_t *mutex = kmalloc(sizeof(*mutex));
    if (mutex) {
        mutex->lock = (spinlock_t)SPINLOCK_INIT;
        __atomic_store_n(&mutex->locked, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&mutex->owner_id, 0, __ATOMIC_RELAXED);
        mutex->waiters = NULL;
        uint64_t flags = sched_lock_irqsave();
        mutex->global_next = cherry_mutexes;
        cherry_mutexes = mutex;
        sched_unlock_irqrestore(flags);
    }
    return mutex;
}

void usb_osal_mutex_delete(usb_osal_mutex_t mutex) {
    cherry_mutex_t *object = mutex;
    if (!object) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&object->lock);
    int busy = object->locked || object->waiters != NULL;
    if (!busy) {
        cherry_mutex_t **link = &cherry_mutexes;
        while (*link && *link != object) link = &(*link)->global_next;
        if (*link) *link = object->global_next;
    }
    spin_unlock_irqrestore(&object->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    if (busy) kpanic("deleting busy CherryUSB mutex");
    kfree(object);
}

int usb_osal_mutex_take(usb_osal_mutex_t opaque) {
    cherry_mutex_t *mutex = opaque;
    thread_t *current = sched_current();
    if (!mutex || !current) return -USB_ERR_INVAL;
    cherry_waiter_t *waiter = &current->cherryusb_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&mutex->lock);
        if (waiter->granted) {
            spin_unlock_irqrestore(&mutex->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            waiter_clear(waiter);
            return 0;
        }
        if (!mutex->locked && !mutex->waiters) {
            mutex->locked = 1;
            mutex->owner_id = current->id;
            spin_unlock_irqrestore(&mutex->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            waiter_clear(waiter);
            return 0;
        }
        if (!queued) {
            waiter_append(&mutex->waiters, waiter);
            waiter->object = mutex;
            waiter->kind = CHERRY_WAIT_MUTEX;
            queued = 1;
        }
        current->wake_deadline_tick = 0;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&mutex->lock, flags);
        schedule_locked();
    }
}

int usb_osal_mutex_give(usb_osal_mutex_t opaque) {
    cherry_mutex_t *mutex = opaque;
    thread_t *current = sched_current();
    if (!mutex || !current) return -USB_ERR_INVAL;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&mutex->lock);
    if (!mutex->locked || mutex->owner_id != current->id) {
        spin_unlock_irqrestore(&mutex->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return -USB_ERR_INVAL;
    }
    mutex_release_owner_locked(mutex);
    spin_unlock_irqrestore(&mutex->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return 0;
}

usb_osal_mq_t usb_osal_mq_create(uint32_t maximum_messages) {
    if (!maximum_messages || maximum_messages > 4096U) return NULL;
    size_t bytes = sizeof(cherry_mq_t) +
                   (size_t)maximum_messages * sizeof(uintptr_t);
    cherry_mq_t *queue = kmalloc(bytes);
    if (!queue) return NULL;
    queue->lock = (spinlock_t)SPINLOCK_INIT;
    queue->capacity = maximum_messages;
    queue->count = queue->head = queue->tail = 0;
    queue->waiters = NULL;
    return queue;
}

void usb_osal_mq_delete(usb_osal_mq_t opaque) {
    cherry_mq_t *queue = opaque;
    if (!queue) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&queue->lock);
    int busy = queue->waiters != NULL;
    spin_unlock_irqrestore(&queue->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    if (busy) kpanic("deleting CherryUSB queue with waiters");
    kfree(queue);
}

int usb_osal_mq_send(usb_osal_mq_t opaque, uintptr_t value) {
    cherry_mq_t *queue = opaque;
    if (!queue) return -USB_ERR_INVAL;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&queue->lock);
    if (queue->count == queue->capacity) {
        spin_unlock_irqrestore(&queue->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return -USB_ERR_TIMEOUT;
    }
    queue->values[queue->tail] = value;
    queue->tail = (queue->tail + 1) % queue->capacity;
    ++queue->count;
    if (queue->waiters) sched_wake_locked(queue->waiters->thread);
    spin_unlock_irqrestore(&queue->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return 0;
}

int usb_osal_mq_recv(usb_osal_mq_t opaque, uintptr_t *value,
                     uint32_t timeout) {
    cherry_mq_t *queue = opaque;
    if (!queue || !value) return -USB_ERR_INVAL;
    thread_t *current = sched_current();
    if (!current) return -USB_ERR_INVAL;
    extern uint64_t apic_ticks(void);
    uint64_t start = apic_ticks();
    uint64_t limit = timeout == USB_OSAL_WAITING_FOREVER ? UINT64_MAX
        : (timeout ? timeout_ticks(timeout) : 0);
    cherry_waiter_t *waiter = &current->cherryusb_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&queue->lock);
        if (queue->count) {
            *value = queue->values[queue->head];
            queue->head = (queue->head + 1) % queue->capacity;
            --queue->count;
            if (queued) waiter_remove(&queue->waiters, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&queue->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return 0;
        }
        uint64_t now = apic_ticks();
        if (timeout != USB_OSAL_WAITING_FOREVER && now - start >= limit) {
            if (queued) waiter_remove(&queue->waiters, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&queue->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return -USB_ERR_TIMEOUT;
        }
        if (!queued) {
            waiter_append(&queue->waiters, waiter);
            waiter->object = queue;
            waiter->kind = CHERRY_WAIT_MQ;
            queued = 1;
        }
        current->wake_deadline_tick = timeout == USB_OSAL_WAITING_FOREVER
            ? 0 : (limit > UINT64_MAX - start ? UINT64_MAX : start + limit);
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&queue->lock, flags);
        schedule_locked();
    }
}

static void cherry_timer_worker(void *opaque) {
    cherry_timer_t *timer = opaque;
    while (!__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE)) {
        if (!__atomic_load_n(&timer->active, __ATOMIC_ACQUIRE)) {
            sched_sleep_ticks(1);
            continue;
        }
        uint64_t left = timer->timeout_ticks;
        while (left &&
               !__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE) &&
               __atomic_load_n(&timer->active, __ATOMIC_ACQUIRE)) {
            sched_sleep_ticks(1);
            --left;
        }
        if (!left &&
            !__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&timer->active, __ATOMIC_ACQUIRE)) {
            if (!timer->public_timer.is_period)
                __atomic_store_n(&timer->active, 0, __ATOMIC_RELEASE);
            timer->public_timer.handler(timer->public_timer.argument);
            if (__atomic_load_n(&timer->terminate, __ATOMIC_ACQUIRE)) {
                if (__atomic_load_n(&timer->free_on_exit, __ATOMIC_ACQUIRE))
                    kfree(timer);
                return;
            }
        }
    }
}

struct usb_osal_timer *usb_osal_timer_create(const char *name,
                                             uint32_t timeout_ms,
                                             usb_timer_handler_t handler,
                                             void *argument,
                                             bool is_period) {
    if (!handler) return NULL;
    cherry_timer_t *timer = kmalloc(sizeof(*timer));
    if (!timer) return NULL;
    timer->public_timer.handler = handler;
    timer->public_timer.argument = argument;
    timer->public_timer.is_period = is_period;
    timer->public_timer.timeout_ms = timeout_ms;
    timer->public_timer.timer = timer;
    __atomic_store_n(&timer->active, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&timer->terminate, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&timer->free_on_exit, 0, __ATOMIC_RELAXED);
    timer->timeout_ticks = (uint32_t)timeout_ticks(timeout_ms);
    timer->worker = usb_osal_thread_create(name ? name : "usb-timer", 0, 0,
                                           cherry_timer_worker, timer);
    if (!timer->worker) {
        kfree(timer);
        return NULL;
    }
    return &timer->public_timer;
}

static cherry_timer_t *timer_from_public(struct usb_osal_timer *timer) {
    return timer ? (cherry_timer_t *)timer->timer : NULL;
}

void usb_osal_timer_delete(struct usb_osal_timer *opaque) {
    cherry_timer_t *timer = timer_from_public(opaque);
    if (!timer) return;
    __atomic_store_n(&timer->terminate, 1, __ATOMIC_RELEASE);
    thread_t *current = sched_current();
    cherry_thread_t *worker = timer->worker;
    if (current && worker && current->id == worker->id) {
        /* The handler is running on this timer's worker. The worker must own
         * final destruction to avoid freeing its state under the callback. */
        __atomic_store_n(&timer->free_on_exit, 1, __ATOMIC_RELEASE);
        usb_osal_thread_delete(timer->worker);
        return;
    }
    usb_osal_thread_delete(timer->worker);
    kfree(timer);
}

void usb_osal_timer_start(struct usb_osal_timer *opaque) {
    cherry_timer_t *timer = timer_from_public(opaque);
    if (timer) __atomic_store_n(&timer->active, 1, __ATOMIC_RELEASE);
}

void usb_osal_timer_stop(struct usb_osal_timer *opaque) {
    cherry_timer_t *timer = timer_from_public(opaque);
    if (timer) __atomic_store_n(&timer->active, 0, __ATOMIC_RELEASE);
}

size_t usb_osal_enter_critical_section(void) {
    return (size_t)arch_irq_save();
}

void usb_osal_leave_critical_section(size_t flags) {
    arch_irq_restore((uint64_t)flags);
}

void usb_osal_msleep(uint32_t milliseconds) {
    sched_sleep_ticks(timeout_ticks(milliseconds));
}

void *usb_osal_malloc(size_t size) {
    return size ? kmalloc(size) : NULL;
}

void usb_osal_free(void *pointer) {
    if (pointer) kfree(pointer);
}
