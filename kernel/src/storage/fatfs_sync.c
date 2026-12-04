#include "../../../third_party/fatfs/include/ff.h"

#include "../kprintf.h"
#include "../mm/kmalloc.h"
#include "../sched/sched.h"
#include "../sched/thread.h"

/* FatFs reserves mutex ID FF_VOLUMES for its system-wide file-lock table. */
typedef struct {
    uint64_t owner_thread_id;
    thread_waiter_node_t *waiters;
    thread_waiter_node_t *waiters_tail;
    uint8_t locked;
    uint8_t poisoned;
} fatfs_mutex_t;

typedef struct fatfs_allocation {
    struct fatfs_allocation *next;
} fatfs_allocation_t;

static fatfs_mutex_t fatfs_mutexes[FF_VOLUMES + 1];
extern uint64_t apic_ticks(void);

static void fatfs_waiter_remove(fatfs_mutex_t *mutex,
                                thread_waiter_node_t *waiter) {
    thread_waiter_node_t **link = &mutex->waiters;
    thread_waiter_node_t *previous = 0;
    while (*link && *link != waiter) {
        previous = *link;
        link = &(*link)->next;
    }
    if (*link) {
        *link = waiter->next;
        if (mutex->waiters_tail == waiter) mutex->waiters_tail = previous;
    }
    waiter->next = 0;
    waiter->object = 0;
    waiter->kind = 0;
    waiter->granted = 0;
    waiter->queued = 0;
}

static void fatfs_waiters_fail_locked(fatfs_mutex_t *mutex) {
    while (mutex->waiters) {
        thread_waiter_node_t *waiter = mutex->waiters;
        mutex->waiters = waiter->next;
        thread_t *thread = waiter->thread;
        waiter->next = 0;
        waiter->object = 0;
        waiter->kind = 0;
        waiter->granted = 0;
        waiter->queued = 0;
        if (thread) sched_wake_locked(thread);
    }
    mutex->waiters_tail = 0;
}

void *ff_memalloc(UINT size) {
    thread_t *current = sched_current();
    if (!current || !size) return 0;
    sched_lock();
    fatfs_allocation_t *allocation = kmalloc(sizeof(*allocation) + size);
    if (allocation) {
        allocation->next = current->fatfs_allocations;
        current->fatfs_allocations = allocation;
    }
    sched_unlock();
    return allocation ? (void *)(allocation + 1) : 0;
}

void ff_memfree(void *memory) {
    if (!memory) return;
    thread_t *current = sched_current();
    if (!current) kpanic("FatFs scratch free without current thread");
    sched_lock();
    fatfs_allocation_t **link = &current->fatfs_allocations;
    while (*link && (void *)(*link + 1) != memory)
        link = &(*link)->next;
    if (!*link) {
        sched_unlock();
        kpanic("FatFs scratch allocation owner mismatch");
    }
    fatfs_allocation_t *allocation = *link;
    *link = allocation->next;
    kfree(allocation);
    sched_unlock();
}

int ff_mutex_create(int volume) {
    if (volume < 0 || volume > FF_VOLUMES) return 0;
    sched_lock();
    if (fatfs_mutexes[volume].locked || fatfs_mutexes[volume].waiters ||
        fatfs_mutexes[volume].poisoned) {
        sched_unlock();
        return 0;
    }
    fatfs_mutexes[volume] = (fatfs_mutex_t){0};
    sched_unlock();
    return 1;
}

void ff_mutex_delete(int volume) {
    if (volume < 0 || volume > FF_VOLUMES) return;
    sched_lock();
    fatfs_mutex_t *mutex = &fatfs_mutexes[volume];
    if (mutex->locked || mutex->waiters || mutex->poisoned) {
        /* Deleting a live mutex must not make an in-progress operation appear
         * complete to another thread. A poisoned volume stays unavailable
         * across unmount/remount until an explicit recovery policy exists. */
        mutex->poisoned = 1;
        fatfs_waiters_fail_locked(mutex);
    } else {
        *mutex = (fatfs_mutex_t){0};
    }
    sched_unlock();
}

int ff_mutex_take(int volume) {
    if (volume < 0 || volume > FF_VOLUMES) return 0;
    thread_t *current = sched_current();
    if (!current) return 0;
    thread_waiter_node_t *waiter = &current->fatfs_waiter;
    if (waiter->queued || waiter->object || waiter->granted)
        kpanic("FatFs thread already has a queued mutex waiter");
    uint64_t start = apic_ticks();
    for (;;) {
        sched_lock();
        fatfs_mutex_t *mutex = &fatfs_mutexes[volume];
        if (mutex->poisoned) {
            if (waiter->queued && waiter->object == mutex)
                fatfs_waiter_remove(mutex, waiter);
            else if (waiter->object == mutex) {
                waiter->next = 0;
                waiter->object = 0;
                waiter->kind = 0;
                waiter->granted = 0;
                waiter->queued = 0;
            }
            sched_unlock();
            return 0;
        }
        if (mutex->locked && mutex->owner_thread_id == current->id) {
            sched_unlock();
            return 0;
        }
        if (waiter->granted && waiter->object == mutex && waiter->kind == 1U) {
            waiter->next = 0;
            waiter->object = 0;
            waiter->kind = 0;
            waiter->granted = 0;
            waiter->queued = 0;
            sched_unlock();
            return 1;
        }
        if (!mutex->locked) {
            mutex->locked = 1;
            mutex->owner_thread_id = current->id;
            waiter->next = 0;
            waiter->object = 0;
            waiter->kind = 0;
            waiter->granted = 0;
            waiter->queued = 0;
            sched_unlock();
            return 1;
        }
        uint64_t now = apic_ticks();
        if (now - start >= FF_FS_TIMEOUT) {
            if (waiter->queued && waiter->object == mutex)
                fatfs_waiter_remove(mutex, waiter);
            sched_unlock();
            return 0;
        }
        if (!waiter->queued) {
            waiter->thread = current;
            waiter->object = mutex;
            waiter->kind = 1U;
            waiter->granted = 0;
            waiter->queued = 1;
            waiter->next = 0;
            if (mutex->waiters_tail)
                mutex->waiters_tail->next = waiter;
            else
                mutex->waiters = waiter;
            mutex->waiters_tail = waiter;
        }
        current->wake_deadline_tick = FF_FS_TIMEOUT > UINT64_MAX - start
            ? UINT64_MAX : start + FF_FS_TIMEOUT;
        current->state = THREAD_BLOCKED;
        schedule_locked();
    }
}

void ff_mutex_give(int volume) {
    if (volume < 0 || volume > FF_VOLUMES) return;
    thread_t *current = sched_current();
    if (!current) return;
    sched_lock();
    fatfs_mutex_t *mutex = &fatfs_mutexes[volume];
    if (mutex->locked && mutex->owner_thread_id == current->id) {
        thread_waiter_node_t *waiter = mutex->waiters;
        if (waiter) {
            mutex->waiters = waiter->next;
            if (!mutex->waiters) mutex->waiters_tail = 0;
            waiter->next = 0;
            waiter->queued = 0;
            waiter->granted = 1;
            mutex->owner_thread_id = waiter->thread->id;
            sched_wake_locked(waiter->thread);
        } else {
            mutex->owner_thread_id = 0;
            mutex->locked = 0;
        }
    } else {
        /* A non-owner release indicates a broken FatFs/OSAL call sequence. */
        mutex->poisoned = 1;
        fatfs_waiters_fail_locked(mutex);
    }
    sched_unlock();
}

void fatfs_mutex_thread_exit_locked(thread_t *thread) {
    if (!thread) return;
    thread_waiter_node_t *waiter = &thread->fatfs_waiter;
    if (waiter->queued && waiter->object) {
        fatfs_mutex_t *mutex = waiter->object;
        fatfs_waiter_remove(mutex, waiter);
    }
    for (uint32_t i = 0; i <= FF_VOLUMES; ++i) {
        fatfs_mutex_t *mutex = &fatfs_mutexes[i];
        if (mutex->locked && mutex->owner_thread_id == thread->id) {
            /* FatFs may have been interrupted mid-metadata update. Do not
             * unlock and expose potentially inconsistent volume state. */
            mutex->poisoned = 1;
            mutex->owner_thread_id = 0;
            mutex->locked = 0;
            fatfs_waiters_fail_locked(mutex);
        }
    }
    waiter->next = 0;
    waiter->object = 0;
    waiter->kind = 0;
    waiter->granted = 0;
    waiter->queued = 0;
    fatfs_allocation_t *allocation = thread->fatfs_allocations;
    thread->fatfs_allocations = 0;
    while (allocation) {
        fatfs_allocation_t *next = allocation->next;
        kfree(allocation);
        allocation = next;
    }
}
