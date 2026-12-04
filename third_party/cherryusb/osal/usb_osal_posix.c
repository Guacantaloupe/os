/* POSIX OSAL for user-mode CherryUSB services on OS. */
#include "usb_osal.h"
#include "usb_errno.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    pthread_t thread;
} posix_thread_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_cond_t drained;
    uint32_t count;
    uint32_t maximum;
    uint32_t waiters;
    bool closing;
} posix_sem_t;

typedef struct {
    pthread_mutex_t lock;
} posix_mutex_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t readable;
    uintptr_t *values;
    uint32_t capacity;
    uint32_t count;
    uint32_t waiters;
    uint32_t head;
    uint32_t tail;
    bool closing;
} posix_mq_t;

typedef struct {
    struct usb_osal_timer api;
    pthread_t worker;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool active;
    bool terminate;
    bool free_on_exit;
    uint64_t generation;
} posix_timer_t;

typedef struct {
    usb_thread_entry_t entry;
    void *argument;
} posix_thread_start_t;

static pthread_mutex_t critical_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local size_t critical_depth;
static _Thread_local int critical_cancel_state = PTHREAD_CANCEL_ENABLE;

static void deadline_after_ms(struct timespec *deadline, uint32_t timeout_ms)
{
    clock_gettime(CLOCK_MONOTONIC, deadline);
    uint64_t nsec = (uint64_t)deadline->tv_nsec +
                    (uint64_t)timeout_ms * 1000000ULL;
    deadline->tv_sec += (time_t)(nsec / 1000000000ULL);
    deadline->tv_nsec = (long)(nsec % 1000000000ULL);
}

static int monotonic_cond_init(pthread_cond_t *condition)
{
    pthread_condattr_t attributes;
    int rc = pthread_condattr_init(&attributes);
    if (rc != 0) return rc;
    rc = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
    if (rc == 0) rc = pthread_cond_init(condition, &attributes);
    (void)pthread_condattr_destroy(&attributes);
    return rc;
}

static void mutex_unlock_cleanup(void *mutex)
{
    (void)pthread_mutex_unlock((pthread_mutex_t *)mutex);
}

typedef struct {
    pthread_cond_t *drained;
    uint32_t *waiters;
    bool *closing;
} posix_waiter_cleanup_t;

/* pthread_cond_wait reacquires the owning mutex before running cleanup. */
static void waiter_count_cleanup(void *opaque)
{
    posix_waiter_cleanup_t *state = opaque;
    if (*state->waiters) --*state->waiters;
    if (*state->closing && !*state->waiters)
        (void)pthread_cond_broadcast(state->drained);
}

static void *posix_thread_entry(void *opaque)
{
    posix_thread_start_t *start = opaque;
    usb_thread_entry_t entry = start->entry;
    void *argument = start->argument;
    free(start);
    entry(argument);
    return NULL;
}

usb_osal_thread_t usb_osal_thread_create(const char *name,
                                         uint32_t stack_size,
                                         uint32_t priority,
                                         usb_thread_entry_t entry,
                                         void *argument)
{
    (void)name;
    (void)priority;
    if (!entry) return NULL;

    posix_thread_t *thread = calloc(1, sizeof(*thread));
    posix_thread_start_t *start = malloc(sizeof(*start));
    if (!thread || !start) {
        free(thread);
        free(start);
        return NULL;
    }
    start->entry = entry;
    start->argument = argument;

    pthread_attr_t attributes;
    int rc = pthread_attr_init(&attributes);
    if (rc != 0) {
        free(start);
        free(thread);
        return NULL;
    }
    if (stack_size >= (uint32_t)PTHREAD_STACK_MIN)
        rc = pthread_attr_setstacksize(&attributes, stack_size);
    if (rc == 0)
        rc = pthread_create(&thread->thread, &attributes,
                            posix_thread_entry, start);
    (void)pthread_attr_destroy(&attributes);
    if (rc != 0) {
        free(start);
        free(thread);
        return NULL;
    }
    return thread;
}

void usb_osal_thread_delete(usb_osal_thread_t opaque)
{
    if (!opaque) {
        pthread_exit(NULL);
    }
    posix_thread_t *thread = opaque;
    if (pthread_equal(thread->thread, pthread_self())) {
        (void)pthread_detach(thread->thread);
        free(thread);
        pthread_exit(NULL);
    }
    (void)pthread_cancel(thread->thread);
    (void)pthread_join(thread->thread, NULL);
    free(thread);
}

void usb_osal_thread_schedule_other(void)
{
    (void)sched_yield();
}

usb_osal_sem_t usb_osal_sem_create_counting(uint32_t maximum_count)
{
    if (!maximum_count) return NULL;
    posix_sem_t *sem = calloc(1, sizeof(*sem));
    if (!sem) return NULL;
    if (pthread_mutex_init(&sem->lock, NULL) != 0) {
        free(sem);
        return NULL;
    }
    if (monotonic_cond_init(&sem->changed) != 0) {
        (void)pthread_mutex_destroy(&sem->lock);
        free(sem);
        return NULL;
    }
    if (monotonic_cond_init(&sem->drained) != 0) {
        (void)pthread_cond_destroy(&sem->changed);
        (void)pthread_mutex_destroy(&sem->lock);
        free(sem);
        return NULL;
    }
    sem->maximum = maximum_count;
    return sem;
}

usb_osal_sem_t usb_osal_sem_create(uint32_t initial_count)
{
    posix_sem_t *sem = usb_osal_sem_create_counting(1);
    if (sem && initial_count > 1) {
        usb_osal_sem_delete(sem);
        return NULL;
    }
    if (sem) sem->count = initial_count;
    return sem;
}

void usb_osal_sem_delete(usb_osal_sem_t opaque)
{
    if (!opaque) return;
    posix_sem_t *sem = opaque;
    (void)pthread_mutex_lock(&sem->lock);
    sem->closing = true;
    (void)pthread_cond_broadcast(&sem->changed);
    while (sem->waiters)
        (void)pthread_cond_wait(&sem->drained, &sem->lock);
    (void)pthread_mutex_unlock(&sem->lock);
    (void)pthread_cond_destroy(&sem->changed);
    (void)pthread_cond_destroy(&sem->drained);
    (void)pthread_mutex_destroy(&sem->lock);
    free(sem);
}

int usb_osal_sem_take(usb_osal_sem_t opaque, uint32_t timeout)
{
    if (!opaque) return -USB_ERR_INVAL;
    posix_sem_t *sem = opaque;
    struct timespec deadline;
    if (timeout != USB_OSAL_WAITING_FOREVER)
        deadline_after_ms(&deadline, timeout);

    (void)pthread_mutex_lock(&sem->lock);
    int rc = 0;
    pthread_cleanup_push(mutex_unlock_cleanup, &sem->lock);
    while (!sem->count && !sem->closing) {
        if (timeout == 0) {
            rc = ETIMEDOUT;
            break;
        }
        ++sem->waiters;
        posix_waiter_cleanup_t waiter_state = {
            &sem->drained, &sem->waiters, &sem->closing
        };
        pthread_cleanup_push(waiter_count_cleanup, &waiter_state);
        if (timeout == USB_OSAL_WAITING_FOREVER)
            rc = pthread_cond_wait(&sem->changed, &sem->lock);
        else
            rc = pthread_cond_timedwait(&sem->changed, &sem->lock, &deadline);
        pthread_cleanup_pop(0);
        --sem->waiters;
        if (sem->closing && !sem->waiters)
            (void)pthread_cond_signal(&sem->drained);
        if (rc != 0) break;
    }
    if (sem->closing) rc = ECANCELED;
    else if (rc == 0) --sem->count;
    pthread_cleanup_pop(1);
    if (rc == 0) return 0;
    return rc == ECANCELED ? -USB_ERR_INVAL : -USB_ERR_TIMEOUT;
}

int usb_osal_sem_give(usb_osal_sem_t opaque)
{
    if (!opaque) return -USB_ERR_INVAL;
    posix_sem_t *sem = opaque;
    (void)pthread_mutex_lock(&sem->lock);
    if (sem->closing) {
        (void)pthread_mutex_unlock(&sem->lock);
        return -USB_ERR_INVAL;
    }
    if (sem->count == sem->maximum) {
        (void)pthread_mutex_unlock(&sem->lock);
        return -USB_ERR_INVAL;
    }
    ++sem->count;
    (void)pthread_cond_signal(&sem->changed);
    (void)pthread_mutex_unlock(&sem->lock);
    return 0;
}

void usb_osal_sem_reset(usb_osal_sem_t opaque)
{
    if (!opaque) return;
    posix_sem_t *sem = opaque;
    (void)pthread_mutex_lock(&sem->lock);
    if (!sem->closing) sem->count = 0;
    (void)pthread_mutex_unlock(&sem->lock);
}

usb_osal_mutex_t usb_osal_mutex_create(void)
{
    posix_mutex_t *mutex = calloc(1, sizeof(*mutex));
    if (!mutex) return NULL;
    if (pthread_mutex_init(&mutex->lock, NULL) != 0) {
        free(mutex);
        return NULL;
    }
    return mutex;
}

void usb_osal_mutex_delete(usb_osal_mutex_t opaque)
{
    if (!opaque) return;
    posix_mutex_t *mutex = opaque;
    (void)pthread_mutex_destroy(&mutex->lock);
    free(mutex);
}

int usb_osal_mutex_take(usb_osal_mutex_t opaque)
{
    if (!opaque) return -USB_ERR_INVAL;
    return pthread_mutex_lock(&((posix_mutex_t *)opaque)->lock) == 0
               ? 0 : -USB_ERR_INVAL;
}

int usb_osal_mutex_give(usb_osal_mutex_t opaque)
{
    if (!opaque) return -USB_ERR_INVAL;
    return pthread_mutex_unlock(&((posix_mutex_t *)opaque)->lock) == 0
               ? 0 : -USB_ERR_INVAL;
}

usb_osal_mq_t usb_osal_mq_create(uint32_t maximum_messages)
{
    if (!maximum_messages) return NULL;
    size_t allocation_size = (size_t)maximum_messages * sizeof(uintptr_t);
    if (allocation_size / sizeof(uintptr_t) != maximum_messages) return NULL;
    posix_mq_t *queue = calloc(1, sizeof(*queue));
    if (!queue) return NULL;
    queue->values = calloc(1, allocation_size);
    if (!queue->values) {
        free(queue);
        return NULL;
    }
    if (pthread_mutex_init(&queue->lock, NULL) != 0) {
        free(queue->values);
        free(queue);
        return NULL;
    }
    if (monotonic_cond_init(&queue->readable) != 0) {
        (void)pthread_mutex_destroy(&queue->lock);
        free(queue->values);
        free(queue);
        return NULL;
    }
    queue->capacity = maximum_messages;
    return queue;
}

void usb_osal_mq_delete(usb_osal_mq_t opaque)
{
    if (!opaque) return;
    posix_mq_t *queue = opaque;
    (void)pthread_mutex_lock(&queue->lock);
    queue->closing = true;
    (void)pthread_cond_broadcast(&queue->readable);
    while (queue->waiters)
        (void)pthread_cond_wait(&queue->readable, &queue->lock);
    (void)pthread_mutex_unlock(&queue->lock);
    (void)pthread_cond_destroy(&queue->readable);
    (void)pthread_mutex_destroy(&queue->lock);
    free(queue->values);
    free(queue);
}

int usb_osal_mq_send(usb_osal_mq_t opaque, uintptr_t value)
{
    if (!opaque) return -USB_ERR_INVAL;
    posix_mq_t *queue = opaque;
    (void)pthread_mutex_lock(&queue->lock);
    if (queue->closing) {
        (void)pthread_mutex_unlock(&queue->lock);
        return -USB_ERR_INVAL;
    }
    if (queue->count == queue->capacity) {
        (void)pthread_mutex_unlock(&queue->lock);
        return -USB_ERR_TIMEOUT;
    }
    queue->values[queue->head] = value;
    queue->head = (queue->head + 1U) % queue->capacity;
    ++queue->count;
    (void)pthread_cond_signal(&queue->readable);
    (void)pthread_mutex_unlock(&queue->lock);
    return 0;
}

int usb_osal_mq_recv(usb_osal_mq_t opaque, uintptr_t *value,
                     uint32_t timeout)
{
    if (!opaque || !value) return -USB_ERR_INVAL;
    posix_mq_t *queue = opaque;
    struct timespec deadline;
    if (timeout != USB_OSAL_WAITING_FOREVER)
        deadline_after_ms(&deadline, timeout);

    (void)pthread_mutex_lock(&queue->lock);
    int rc = 0;
    pthread_cleanup_push(mutex_unlock_cleanup, &queue->lock);
    while (!queue->count && !queue->closing) {
        if (timeout == 0) {
            rc = ETIMEDOUT;
            break;
        }
        ++queue->waiters;
        posix_waiter_cleanup_t waiter_state = {
            &queue->readable, &queue->waiters, &queue->closing
        };
        pthread_cleanup_push(waiter_count_cleanup, &waiter_state);
        if (timeout == USB_OSAL_WAITING_FOREVER)
            rc = pthread_cond_wait(&queue->readable, &queue->lock);
        else
            rc = pthread_cond_timedwait(&queue->readable, &queue->lock,
                                        &deadline);
        pthread_cleanup_pop(0);
        --queue->waiters;
        if (queue->closing && !queue->waiters)
            (void)pthread_cond_broadcast(&queue->readable);
        if (rc != 0) break;
    }
    if (queue->closing) rc = ECANCELED;
    if (rc == 0) {
        *value = queue->values[queue->tail];
        queue->tail = (queue->tail + 1U) % queue->capacity;
        --queue->count;
    }
    pthread_cleanup_pop(1);
    if (rc == 0) return 0;
    return rc == ECANCELED ? -USB_ERR_INVAL : -USB_ERR_TIMEOUT;
}

static void *posix_timer_worker(void *opaque)
{
    posix_timer_t *timer = opaque;
    (void)pthread_mutex_lock(&timer->lock);
    while (!timer->terminate) {
        while (!timer->active && !timer->terminate)
            (void)pthread_cond_wait(&timer->changed, &timer->lock);
        if (timer->terminate) break;

        uint64_t generation = timer->generation;
        struct timespec deadline;
        uint32_t timeout = timer->api.timeout_ms ? timer->api.timeout_ms : 1;
        deadline_after_ms(&deadline, timeout);
        int rc = 0;
        while (timer->active && !timer->terminate &&
               timer->generation == generation && rc == 0)
            rc = pthread_cond_timedwait(&timer->changed, &timer->lock,
                                        &deadline);
        if (timer->terminate) break;
        if (!timer->active || timer->generation != generation ||
            rc != ETIMEDOUT) continue;

        usb_timer_handler_t handler = timer->api.handler;
        void *argument = timer->api.argument;
        if (!timer->api.is_period) timer->active = false;
        (void)pthread_mutex_unlock(&timer->lock);
        if (handler) handler(argument);
        (void)pthread_mutex_lock(&timer->lock);
    }
    bool free_on_exit = timer->free_on_exit;
    (void)pthread_mutex_unlock(&timer->lock);
    if (free_on_exit) {
        (void)pthread_cond_destroy(&timer->changed);
        (void)pthread_mutex_destroy(&timer->lock);
        free(timer);
    }
    return NULL;
}

struct usb_osal_timer *usb_osal_timer_create(const char *name,
                                             uint32_t timeout_ms,
                                             usb_timer_handler_t handler,
                                             void *argument, bool is_period)
{
    (void)name;
    if (!handler) return NULL;
    posix_timer_t *timer = calloc(1, sizeof(*timer));
    if (!timer) return NULL;
    timer->api.handler = handler;
    timer->api.argument = argument;
    timer->api.is_period = is_period;
    timer->api.timeout_ms = timeout_ms;
    timer->api.timer = timer;
    if (pthread_mutex_init(&timer->lock, NULL) != 0) {
        free(timer);
        return NULL;
    }
    if (monotonic_cond_init(&timer->changed) != 0) {
        (void)pthread_mutex_destroy(&timer->lock);
        free(timer);
        return NULL;
    }
    if (pthread_create(&timer->worker, NULL, posix_timer_worker, timer) != 0) {
        (void)pthread_cond_destroy(&timer->changed);
        (void)pthread_mutex_destroy(&timer->lock);
        free(timer);
        return NULL;
    }
    return &timer->api;
}

void usb_osal_timer_delete(struct usb_osal_timer *api)
{
    if (!api || !api->timer) return;
    posix_timer_t *timer = api->timer;
    (void)pthread_mutex_lock(&timer->lock);
    timer->terminate = true;
    timer->active = false;
    ++timer->generation;
    bool self = pthread_equal(timer->worker, pthread_self()) != 0;
    if (self) timer->free_on_exit = true;
    (void)pthread_cond_broadcast(&timer->changed);
    (void)pthread_mutex_unlock(&timer->lock);
    if (self) return;
    (void)pthread_join(timer->worker, NULL);
    (void)pthread_cond_destroy(&timer->changed);
    (void)pthread_mutex_destroy(&timer->lock);
    free(timer);
}

void usb_osal_timer_start(struct usb_osal_timer *api)
{
    if (!api || !api->timer) return;
    posix_timer_t *timer = api->timer;
    (void)pthread_mutex_lock(&timer->lock);
    if (!timer->terminate) {
        timer->active = true;
        ++timer->generation;
        (void)pthread_cond_signal(&timer->changed);
    }
    (void)pthread_mutex_unlock(&timer->lock);
}

void usb_osal_timer_stop(struct usb_osal_timer *api)
{
    if (!api || !api->timer) return;
    posix_timer_t *timer = api->timer;
    (void)pthread_mutex_lock(&timer->lock);
    timer->active = false;
    ++timer->generation;
    (void)pthread_cond_signal(&timer->changed);
    (void)pthread_mutex_unlock(&timer->lock);
}

size_t usb_osal_enter_critical_section(void)
{
    size_t previous = critical_depth;
    if (!previous) {
        int old_cancel_state;
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE,
                                   &old_cancel_state) != 0)
            return previous;
        if (pthread_mutex_lock(&critical_lock) != 0) {
            (void)pthread_setcancelstate(old_cancel_state, NULL);
            return previous;
        }
        critical_cancel_state = old_cancel_state;
    }
    critical_depth = previous + 1;
    return previous;
}

void usb_osal_leave_critical_section(size_t previous)
{
    if (critical_depth <= previous) return;
    critical_depth = previous;
    if (!previous) {
        (void)pthread_mutex_unlock(&critical_lock);
        (void)pthread_setcancelstate(critical_cancel_state, NULL);
    }
}

void usb_osal_msleep(uint32_t delay)
{
    struct timespec request = {
        .tv_sec = (time_t)(delay / 1000U),
        .tv_nsec = (long)(delay % 1000U) * 1000000L,
    };
    while (nanosleep(&request, &request) != 0 && errno == EINTR) {
    }
}

void *usb_osal_malloc(size_t size)
{
    return malloc(size);
}

void usb_osal_free(void *pointer)
{
    free(pointer);
}
