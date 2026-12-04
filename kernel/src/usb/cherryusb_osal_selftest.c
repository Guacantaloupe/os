#include <stdint.h>

#include "../kprintf.h"
#include "../sched/sched.h"
#include "../../../third_party/cherryusb/common/usb_errno.h"
#include "../../../third_party/cherryusb/common/usb_osal.h"

typedef struct {
    usb_osal_sem_t done;
    usb_osal_mutex_t mutex;
    usb_osal_mq_t queue;
    volatile int result;
    uintptr_t message;
} cherryusb_osal_check_t;

static void semaphore_worker(void *opaque) {
    cherryusb_osal_check_t *check = opaque;
    usb_osal_msleep(20);
    check->result = usb_osal_sem_give(check->done);
}

static void mutex_worker(void *opaque) {
    cherryusb_osal_check_t *check = opaque;
    int rc = usb_osal_mutex_take(check->mutex);
    check->result = rc;
    if (rc == 0 && usb_osal_mutex_give(check->mutex) != 0)
        check->result = -1;
    if (usb_osal_sem_give(check->done) != 0) check->result = -1;
}

static void queue_worker(void *opaque) {
    cherryusb_osal_check_t *check = opaque;
    check->result = usb_osal_mq_recv(check->queue, &check->message, 1000);
    if (usb_osal_sem_give(check->done) != 0) check->result = -1;
}

int cherryusb_osal_selftest(void) {
    cherryusb_osal_check_t check = {0};
    check.done = usb_osal_sem_create(0);
    check.mutex = usb_osal_mutex_create();
    check.queue = usb_osal_mq_create(2);
    if (!check.done || !check.mutex || !check.queue) goto fail;

    if (usb_osal_sem_take(check.done, 0) != -USB_ERR_TIMEOUT) goto fail;
    usb_osal_thread_t thread = usb_osal_thread_create(
        "usb-sem-check", 0, 0, semaphore_worker, &check);
    if (!thread || usb_osal_sem_take(check.done, 1000) != 0) goto fail;
    usb_osal_thread_delete(thread);
    if (check.result != 0) goto fail;

    if (usb_osal_mutex_take(check.mutex) != 0) goto fail;
    check.result = -1;
    thread = usb_osal_thread_create("usb-mutex-check", 0, 0,
                                    mutex_worker, &check);
    if (!thread) goto fail;
    /* Keep the mutex while the peer runs so its waiter is queued before the
     * owner releases it; unlock then transfers ownership directly. */
    usb_osal_msleep(20);
    if (usb_osal_mutex_give(check.mutex) != 0 ||
        usb_osal_sem_take(check.done, 1000) != 0) goto fail;
    usb_osal_thread_delete(thread);
    if (check.result != 0) goto fail;

    check.result = -1;
    check.message = 0;
    thread = usb_osal_thread_create("usb-mq-check", 0, 0,
                                    queue_worker, &check);
    if (!thread) goto fail;
    usb_osal_msleep(20);
    if (usb_osal_mq_send(check.queue, (uintptr_t)0x55425333U) != 0 ||
        usb_osal_sem_take(check.done, 1000) != 0) goto fail;
    usb_osal_thread_delete(thread);
    if (check.result != 0 || check.message != (uintptr_t)0x55425333U)
        goto fail;

    usb_osal_mq_delete(check.queue);
    usb_osal_mutex_delete(check.mutex);
    usb_osal_sem_delete(check.done);
    return 0;

fail:
    kprintf("CherryUSB OSAL startup check failed\n");
    return -1;
}
