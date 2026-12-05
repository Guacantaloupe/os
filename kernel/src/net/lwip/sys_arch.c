#include <stdint.h>
#include <stddef.h>

#include "arch/sys_arch.h"
#include "../../sched/sched.h"
#include "../../sched/thread.h"
#include "../../mm/kmalloc.h"
#include "../../sync.h"
#include "../../kprintf.h"
#include "../../rng.h"
#include <lwip/err.h>
#include <lwip/sys.h>

#define LWIP_SYS_DEFAULT_MBOX_SIZE 64
#define LWIP_SYS_MAX_MBOX_SIZE 4096
#define LWIP_SYS_TICK_MS 10U

typedef thread_waiter_node_t lwip_sys_waiter_t;

extern uint64_t apic_ticks(void);

struct lwip_sys_sem {
    spinlock_t lock;
    uint32_t count;
    uint32_t grants;
    lwip_sys_waiter_t *waiters;
    lwip_sys_waiter_t *waiters_tail;
};

struct lwip_sys_mutex {
    spinlock_t lock;
    volatile uint32_t locked;
    volatile uint64_t owner;
    lwip_sys_waiter_t *waiters;
    lwip_sys_waiter_t *waiters_tail;
    struct lwip_sys_mutex *global_next;
};

struct lwip_sys_mbox {
    spinlock_t lock;
    uint32_t capacity;
    uint32_t count;
    uint32_t head;
    uint32_t tail;
    lwip_sys_waiter_t *waiters;
    lwip_sys_waiter_t *waiters_tail;
    lwip_sys_waiter_t *space_waiters;
    lwip_sys_waiter_t *space_waiters_tail;
    void *messages[];
};

enum {
    LWIP_WAIT_NONE = 0,
    LWIP_WAIT_SEM = 1,
    LWIP_WAIT_MUTEX = 2,
    LWIP_WAIT_MBOX_RECV = 3,
    LWIP_WAIT_MBOX_SEND = 4,
};

static struct lwip_sys_mutex *lwip_mutexes;

typedef struct {
    lwip_thread_fn function;
    void *argument;
} lwip_thread_start_t;

static uint64_t ms_to_ticks(uint32_t ms) {
    uint64_t ticks = ((uint64_t)ms + LWIP_SYS_TICK_MS - 1U) /
                     LWIP_SYS_TICK_MS;
    return ticks ? ticks : 1;
}

int *lwip_errno_location(void) {
    thread_t *current = sched_current();
    static int fallback_errno;
    return current ? &current->lwip_errno : &fallback_errno;
}

uint32_t lwip_random(void) {
    uint32_t value = 0;
    if (kernel_rng_bytes(&value, sizeof(value)) != 0)
        kpanic("network requested random data while kernel RNG was unavailable");
    return value;
}

u32_t sys_now(void) {
    return (u32_t)(apic_ticks() * LWIP_SYS_TICK_MS);
}

u32_t sys_jiffies(void) {
    return (u32_t)apic_ticks();
}

void sys_init(void) {}

err_t sys_sem_new(sys_sem_t *sem, u8_t count) {
    if (!sem || count > 1) return ERR_ARG;
    *sem = kmalloc(sizeof(**sem));
    if (!*sem) return ERR_MEM;
    (*sem)->lock = (spinlock_t)SPINLOCK_INIT;
    (*sem)->count = count;
    (*sem)->grants = 0;
    (*sem)->waiters = NULL;
    (*sem)->waiters_tail = NULL;
    return ERR_OK;
}

void sys_sem_signal(sys_sem_t *sem) {
    if (!sem || !*sem) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&(*sem)->lock);
    if ((*sem)->count || (*sem)->grants) {
        /* A binary lwIP semaphore saturates while a token is available or
         * already reserved for a woken waiter. */
    } else if ((*sem)->waiters) {
        lwip_sys_waiter_t *waiter = (*sem)->waiters;
        (*sem)->waiters = waiter->next;
        if (!(*sem)->waiters) (*sem)->waiters_tail = NULL;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->granted = 1;
        waiter->object = *sem;
        waiter->kind = LWIP_WAIT_SEM;
        if ((*sem)->grants == UINT32_MAX) {
            spin_unlock_irqrestore(&(*sem)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            kpanic("lwIP semaphore grant count overflow");
        }
        ++(*sem)->grants;
        sched_wake_locked(waiter->thread);
    } else {
        ++(*sem)->count;
    }
    spin_unlock_irqrestore(&(*sem)->lock, flags);
    sched_unlock_irqrestore(sched_flags);
}

static void waiter_remove(lwip_sys_waiter_t **head,
                          lwip_sys_waiter_t **tail,
                          lwip_sys_waiter_t *waiter) {
    lwip_sys_waiter_t **link = head;
    lwip_sys_waiter_t *previous = NULL;
    while (*link && *link != waiter) {
        previous = *link;
        link = &(*link)->next;
    }
    if (*link) {
        *link = waiter->next;
        if (*tail == waiter) *tail = previous;
    }
    waiter->next = NULL;
    waiter->queued = 0;
}

static void waiter_append(lwip_sys_waiter_t **head,
                          lwip_sys_waiter_t **tail,
                          lwip_sys_waiter_t *waiter) {
    waiter->next = NULL;
    if (*tail) (*tail)->next = waiter;
    else *head = waiter;
    *tail = waiter;
}

static void waiter_clear(lwip_sys_waiter_t *waiter) {
    waiter->next = NULL;
    waiter->object = NULL;
    waiter->kind = LWIP_WAIT_NONE;
    waiter->granted = 0;
    waiter->queued = 0;
}

static void mutex_release_owner_locked(struct lwip_sys_mutex *mutex) {
    lwip_sys_waiter_t *waiter = mutex->waiters;
    while (waiter && waiter->thread->state == THREAD_DEAD) {
        mutex->waiters = waiter->next;
        if (!mutex->waiters) mutex->waiters_tail = NULL;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->object = NULL;
        waiter->kind = LWIP_WAIT_NONE;
        waiter->granted = 0;
        waiter = mutex->waiters;
    }
    if (waiter) {
        mutex->waiters = waiter->next;
        if (!mutex->waiters) mutex->waiters_tail = NULL;
        waiter->next = NULL;
        waiter->queued = 0;
        waiter->granted = 1;
        mutex->owner = waiter->thread->id;
        sched_wake_locked(waiter->thread);
    } else {
        mutex->owner = 0;
        mutex->locked = 0;
    }
}

/* Called with the scheduler lock held before a user thread is marked dead.
 * All queued nodes are thread-owned, and mutex ownership is handed off so a
 * killed syscall cannot strand a lock needed by the remaining process. */
void lwip_sys_thread_exit_locked(thread_t *thread) {
    if (!thread) return;
    lwip_sys_waiter_t *waiter = &thread->lwip_waiter;
    if (waiter->granted && waiter->kind == LWIP_WAIT_SEM &&
        waiter->object) {
        struct lwip_sys_sem *sem = waiter->object;
        uint64_t flags = spin_lock_irqsave(&sem->lock);
        if (!sem->grants) {
            spin_unlock_irqrestore(&sem->lock, flags);
            kpanic("lwIP semaphore grant accounting underflow");
        }
        --sem->grants;
        if (sem->waiters) {
            lwip_sys_waiter_t *next = sem->waiters;
            sem->waiters = next->next;
            if (!sem->waiters) sem->waiters_tail = NULL;
            next->next = NULL;
            next->queued = 0;
            next->granted = 1;
            next->object = sem;
            next->kind = LWIP_WAIT_SEM;
            if (sem->grants == UINT32_MAX) {
                spin_unlock_irqrestore(&sem->lock, flags);
                kpanic("lwIP semaphore grant count overflow");
            }
            ++sem->grants;
            sched_wake_locked(next->thread);
        } else {
            sem->count = 1U;
        }
        spin_unlock_irqrestore(&sem->lock, flags);
    }
    if (waiter->queued && waiter->object) {
        uint64_t flags;
        switch (waiter->kind) {
        case LWIP_WAIT_SEM: {
            struct lwip_sys_sem *sem = waiter->object;
            flags = spin_lock_irqsave(&sem->lock);
            waiter_remove(&sem->waiters, &sem->waiters_tail, waiter);
            if (sem->count && sem->waiters)
                sched_wake_locked(sem->waiters->thread);
            spin_unlock_irqrestore(&sem->lock, flags);
            break;
        }
        case LWIP_WAIT_MUTEX: {
            struct lwip_sys_mutex *mutex = waiter->object;
            flags = spin_lock_irqsave(&mutex->lock);
            waiter_remove(&mutex->waiters, &mutex->waiters_tail, waiter);
            spin_unlock_irqrestore(&mutex->lock, flags);
            break;
        }
        case LWIP_WAIT_MBOX_RECV: {
            struct lwip_sys_mbox *mbox = waiter->object;
            flags = spin_lock_irqsave(&mbox->lock);
            waiter_remove(&mbox->waiters, &mbox->waiters_tail, waiter);
            if (mbox->count && mbox->waiters)
                sched_wake_locked(mbox->waiters->thread);
            spin_unlock_irqrestore(&mbox->lock, flags);
            break;
        }
        case LWIP_WAIT_MBOX_SEND: {
            struct lwip_sys_mbox *mbox = waiter->object;
            flags = spin_lock_irqsave(&mbox->lock);
            waiter_remove(&mbox->space_waiters,
                          &mbox->space_waiters_tail, waiter);
            if (mbox->count < mbox->capacity && mbox->space_waiters)
                sched_wake_locked(mbox->space_waiters->thread);
            spin_unlock_irqrestore(&mbox->lock, flags);
            break;
        }
        default:
            break;
        }
    }
    waiter_clear(waiter);

    /* A thread may have been terminated after receiving a mutex handoff or
     * while executing in a critical section. Find and transfer every lock. */
    for (struct lwip_sys_mutex *mutex = lwip_mutexes; mutex;
         mutex = mutex->global_next) {
        uint64_t flags = spin_lock_irqsave(&mutex->lock);
        if (mutex->locked && mutex->owner == thread->id)
            mutex_release_owner_locked(mutex);
        spin_unlock_irqrestore(&mutex->lock, flags);
    }
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout_ms) {
    if (!sem || !*sem) return SYS_ARCH_TIMEOUT;
    thread_t *current = sched_current();
    if (!current) return SYS_ARCH_TIMEOUT;
    uint64_t start = apic_ticks();
    uint64_t timeout = timeout_ms ? ms_to_ticks(timeout_ms) : UINT64_MAX;
    lwip_sys_waiter_t *waiter = &current->lwip_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&(*sem)->lock);
        if (waiter->granted && waiter->kind == LWIP_WAIT_SEM &&
            waiter->object == *sem) {
            if (!(*sem)->grants) {
                spin_unlock_irqrestore(&(*sem)->lock, flags);
                sched_unlock_irqrestore(sched_flags);
                kpanic("lwIP semaphore grant accounting underflow");
            }
            --(*sem)->grants;
            waiter_clear(waiter);
            spin_unlock_irqrestore(&(*sem)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            uint64_t elapsed = apic_ticks() - start;
            return elapsed > UINT32_MAX / LWIP_SYS_TICK_MS
                ? UINT32_MAX - 1U
                : (u32_t)(elapsed * LWIP_SYS_TICK_MS);
        }
        if ((*sem)->count) {
            --(*sem)->count;
            if (queued) waiter_remove(&(*sem)->waiters,
                                      &(*sem)->waiters_tail, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&(*sem)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            uint64_t elapsed = apic_ticks() - start;
            return elapsed > UINT32_MAX / LWIP_SYS_TICK_MS
                ? UINT32_MAX - 1U
                : (u32_t)(elapsed * LWIP_SYS_TICK_MS);
        }
        uint64_t now = apic_ticks();
        if (timeout_ms && now - start >= timeout) {
            if (queued) waiter_remove(&(*sem)->waiters,
                                      &(*sem)->waiters_tail, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&(*sem)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return SYS_ARCH_TIMEOUT;
        }
        if (!queued) {
            waiter_append(&(*sem)->waiters, &(*sem)->waiters_tail, waiter);
            waiter->object = *sem;
            waiter->kind = LWIP_WAIT_SEM;
            waiter->queued = 1;
            queued = 1;
        }
        current->wake_deadline_tick = timeout_ms
            ? (timeout > UINT64_MAX - start ? UINT64_MAX : start + timeout)
            : 0;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&(*sem)->lock, flags);
        schedule_locked();
    }
}

void sys_sem_free(sys_sem_t *sem) {
    if (!sem || !*sem) return;
    uint64_t sched_flags = sched_lock_irqsave();
    sys_sem_t old = *sem;
    uint64_t flags = spin_lock_irqsave(&old->lock);
    if (old->waiters || old->grants) {
        spin_unlock_irqrestore(&old->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        kpanic("freeing lwIP semaphore with waiters");
    }
    spin_unlock_irqrestore(&old->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    kfree(old);
    *sem = NULL;
}

int sys_sem_valid(sys_sem_t *sem) {
    return sem && *sem;
}

void sys_sem_set_invalid(sys_sem_t *sem) {
    if (sem) *sem = NULL;
}

err_t sys_mutex_new(sys_mutex_t *mutex) {
    if (!mutex) return ERR_ARG;
    *mutex = kmalloc(sizeof(**mutex));
    if (!*mutex) return ERR_MEM;
    __atomic_store_n(&(*mutex)->locked, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&(*mutex)->owner, 0, __ATOMIC_RELAXED);
    (*mutex)->lock = (spinlock_t)SPINLOCK_INIT;
    (*mutex)->waiters = NULL;
    (*mutex)->waiters_tail = NULL;
    uint64_t sched_flags = sched_lock_irqsave();
    (*mutex)->global_next = lwip_mutexes;
    lwip_mutexes = *mutex;
    sched_unlock_irqrestore(sched_flags);
    return ERR_OK;
}

void sys_mutex_lock(sys_mutex_t *mutex) {
    thread_t *current = sched_current();
    if (!mutex || !*mutex || !current) kpanic("lwIP mutex lock without thread");
    lwip_sys_waiter_t *waiter = &current->lwip_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&(*mutex)->lock);
        if (waiter->granted) {
            spin_unlock_irqrestore(&(*mutex)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            waiter_clear(waiter);
            return;
        }
        if (!(*mutex)->locked && !(*mutex)->waiters) {
            (*mutex)->locked = 1;
            (*mutex)->owner = current->id;
            spin_unlock_irqrestore(&(*mutex)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            waiter_clear(waiter);
            return;
        }
        if (!queued) {
            waiter_append(&(*mutex)->waiters, &(*mutex)->waiters_tail,
                          waiter);
            waiter->object = *mutex;
            waiter->kind = LWIP_WAIT_MUTEX;
            waiter->queued = 1;
            queued = 1;
        }
        current->wake_deadline_tick = 0;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&(*mutex)->lock, flags);
        schedule_locked();
    }
}

void sys_mutex_unlock(sys_mutex_t *mutex) {
    thread_t *current = sched_current();
    if (!mutex || !*mutex || !current)
        kpanic("lwIP mutex unlocked without thread");
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&(*mutex)->lock);
    if (!(*mutex)->locked || (*mutex)->owner != current->id) {
        spin_unlock_irqrestore(&(*mutex)->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        kpanic("lwIP mutex unlocked by non-owner");
    }
    mutex_release_owner_locked(*mutex);
    spin_unlock_irqrestore(&(*mutex)->lock, flags);
    sched_unlock_irqrestore(sched_flags);
}

void sys_mutex_free(sys_mutex_t *mutex) {
    if (!mutex || !*mutex) return;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&(*mutex)->lock);
    if ((*mutex)->locked || (*mutex)->waiters) {
        spin_unlock_irqrestore(&(*mutex)->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        kpanic("freeing locked lwIP mutex");
    }
    struct lwip_sys_mutex **link = &lwip_mutexes;
    while (*link && *link != *mutex) link = &(*link)->global_next;
    if (*link) *link = (*mutex)->global_next;
    spin_unlock_irqrestore(&(*mutex)->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    kfree(*mutex);
    *mutex = NULL;
}

int sys_mutex_valid(sys_mutex_t *mutex) {
    return mutex && *mutex;
}

void sys_mutex_set_invalid(sys_mutex_t *mutex) {
    if (mutex) *mutex = NULL;
}

err_t sys_mbox_new(sys_mbox_t *mbox, int size) {
    if (!mbox || size < 0) return ERR_ARG;
    uint32_t capacity = size ? (uint32_t)size : LWIP_SYS_DEFAULT_MBOX_SIZE;
    if (capacity > LWIP_SYS_MAX_MBOX_SIZE) return ERR_MEM;
    size_t bytes = sizeof(**mbox) + (size_t)capacity * sizeof(void *);
    *mbox = kmalloc(bytes);
    if (!*mbox) return ERR_MEM;
    (*mbox)->lock = (spinlock_t)SPINLOCK_INIT;
    (*mbox)->capacity = capacity;
    (*mbox)->count = 0;
    (*mbox)->head = 0;
    (*mbox)->tail = 0;
    (*mbox)->waiters = NULL;
    (*mbox)->waiters_tail = NULL;
    (*mbox)->space_waiters = NULL;
    (*mbox)->space_waiters_tail = NULL;
    return ERR_OK;
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *message) {
    if (!mbox || !*mbox) return ERR_ARG;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&(*mbox)->lock);
    if ((*mbox)->count == (*mbox)->capacity) {
        spin_unlock_irqrestore(&(*mbox)->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return ERR_MEM;
    }
    (*mbox)->messages[(*mbox)->tail] = message;
    (*mbox)->tail = ((*mbox)->tail + 1U) % (*mbox)->capacity;
    ++(*mbox)->count;
    if ((*mbox)->waiters) sched_wake_locked((*mbox)->waiters->thread);
    spin_unlock_irqrestore(&(*mbox)->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return ERR_OK;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *message) {
    return sys_mbox_trypost(mbox, message);
}

void sys_mbox_post(sys_mbox_t *mbox, void *message) {
    if (!mbox || !*mbox) return;
    thread_t *current = sched_current();
    if (!current) kpanic("lwIP mailbox post without thread");
    lwip_sys_waiter_t *waiter = &current->lwip_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&(*mbox)->lock);
        if ((*mbox)->count < (*mbox)->capacity) {
            (*mbox)->messages[(*mbox)->tail] = message;
            (*mbox)->tail = ((*mbox)->tail + 1U) % (*mbox)->capacity;
            ++(*mbox)->count;
            if (queued) waiter_remove(&(*mbox)->space_waiters,
                                      &(*mbox)->space_waiters_tail, waiter);
            waiter_clear(waiter);
            if ((*mbox)->waiters)
                sched_wake_locked((*mbox)->waiters->thread);
            spin_unlock_irqrestore(&(*mbox)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return;
        }
        if (!queued) {
            waiter_append(&(*mbox)->space_waiters,
                          &(*mbox)->space_waiters_tail, waiter);
            waiter->object = *mbox;
            waiter->kind = LWIP_WAIT_MBOX_SEND;
            waiter->queued = 1;
            queued = 1;
        }
        current->wake_deadline_tick = 0;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&(*mbox)->lock, flags);
        schedule_locked();
    }
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **message,
                          u32_t timeout_ms) {
    if (!mbox || !*mbox) return SYS_ARCH_TIMEOUT;
    thread_t *current = sched_current();
    if (!current) return SYS_ARCH_TIMEOUT;
    uint64_t start = apic_ticks();
    uint64_t timeout = timeout_ms ? ms_to_ticks(timeout_ms) : UINT64_MAX;
    lwip_sys_waiter_t *waiter = &current->lwip_waiter;
    waiter->thread = current;
    int queued = 0;
    for (;;) {
        uint64_t sched_flags = sched_lock_irqsave();
        uint64_t flags = spin_lock_irqsave(&(*mbox)->lock);
        if ((*mbox)->count) {
            void *value = (*mbox)->messages[(*mbox)->head];
            (*mbox)->head = ((*mbox)->head + 1U) % (*mbox)->capacity;
            --(*mbox)->count;
            if (queued) waiter_remove(&(*mbox)->waiters,
                                      &(*mbox)->waiters_tail, waiter);
            waiter_clear(waiter);
            if ((*mbox)->space_waiters)
                sched_wake_locked((*mbox)->space_waiters->thread);
            spin_unlock_irqrestore(&(*mbox)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            if (message) *message = value;
            uint64_t elapsed = apic_ticks() - start;
            return elapsed > UINT32_MAX / LWIP_SYS_TICK_MS
                ? UINT32_MAX - 1U
                : (u32_t)(elapsed * LWIP_SYS_TICK_MS);
        }
        uint64_t now = apic_ticks();
        if (timeout_ms && now - start >= timeout) {
            if (queued) waiter_remove(&(*mbox)->waiters,
                                      &(*mbox)->waiters_tail, waiter);
            waiter_clear(waiter);
            spin_unlock_irqrestore(&(*mbox)->lock, flags);
            sched_unlock_irqrestore(sched_flags);
            return SYS_ARCH_TIMEOUT;
        }
        if (!queued) {
            waiter_append(&(*mbox)->waiters, &(*mbox)->waiters_tail,
                          waiter);
            waiter->object = *mbox;
            waiter->kind = LWIP_WAIT_MBOX_RECV;
            waiter->queued = 1;
            queued = 1;
        }
        current->wake_deadline_tick = timeout_ms
            ? (timeout > UINT64_MAX - start ? UINT64_MAX : start + timeout)
            : 0;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&(*mbox)->lock, flags);
        schedule_locked();
    }
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **message) {
    if (!mbox || !*mbox) return SYS_MBOX_EMPTY;
    uint64_t sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&(*mbox)->lock);
    if (!(*mbox)->count) {
        spin_unlock_irqrestore(&(*mbox)->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return SYS_MBOX_EMPTY;
    }
    void *value = (*mbox)->messages[(*mbox)->head];
    (*mbox)->head = ((*mbox)->head + 1U) % (*mbox)->capacity;
    --(*mbox)->count;
    if ((*mbox)->space_waiters)
        sched_wake_locked((*mbox)->space_waiters->thread);
    spin_unlock_irqrestore(&(*mbox)->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    if (message) *message = value;
    return 0;
}

void sys_mbox_free(sys_mbox_t *mbox) {
    if (!mbox || !*mbox) return;
    uint64_t sched_flags = sched_lock_irqsave();
    sys_mbox_t old = *mbox;
    uint64_t flags = spin_lock_irqsave(&old->lock);
    if (old->waiters || old->space_waiters) {
        spin_unlock_irqrestore(&old->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        kpanic("freeing lwIP mailbox with waiters");
    }
    int nonempty = old->count != 0;
    spin_unlock_irqrestore(&old->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    if (nonempty) kprintf("lwIP: freeing non-empty mailbox\n");
    kfree(old);
    *mbox = NULL;
}

int sys_mbox_valid(sys_mbox_t *mbox) {
    return mbox && *mbox;
}

void sys_mbox_set_invalid(sys_mbox_t *mbox) {
    if (mbox) *mbox = NULL;
}

static void lwip_thread_entry(void *opaque) {
    lwip_thread_start_t *start = opaque;
    lwip_thread_fn function = start->function;
    void *argument = start->argument;
    kfree(start);
    function(argument);
}

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn function,
                            void *argument, int stack_size, int priority) {
    (void)stack_size;
    (void)priority;
    if (!function) kpanic("lwIP thread without entry");
    lwip_thread_start_t *start = kmalloc(sizeof(*start));
    if (!start) kpanic("lwIP thread context allocation failed");
    start->function = function;
    start->argument = argument;
    thread_t *thread = thread_create(name ? name : "lwip", lwip_thread_entry,
                                     start);
    if (!thread || thread_start(thread) != 0)
        kpanic("lwIP thread creation failed");
    return thread;
}

void sys_msleep(u32_t ms) {
    sched_sleep_ticks(ms_to_ticks(ms));
}
