#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

#include "usb_errno.h"
#include "usb_osal.h"

static usb_osal_sem_t g_sem;
static usb_osal_sem_t g_close_sem;
static usb_osal_sem_t g_mq_done;
static usb_osal_sem_t g_mutex_done;
static usb_osal_sem_t g_timer_done;
static usb_osal_mq_t g_mq;
static usb_osal_mutex_t g_mutex;
static _Atomic uint32_t g_waiter_ready;
static _Atomic uint32_t g_sem_result;
static _Atomic uint32_t g_mq_wait_ready;
static _Atomic uint32_t g_mq_result;
static _Atomic uint32_t g_mutex_stage;
static _Atomic uint32_t g_timer_fires;

static void sem_giver(void *opaque)
{
	(void)opaque;
	usb_osal_msleep(20);
	(void)usb_osal_sem_give(g_sem);
	atomic_store_explicit(&g_waiter_ready, 1, memory_order_release);
	int rc = usb_osal_sem_take(g_close_sem, USB_OSAL_WAITING_FOREVER);
	atomic_store_explicit(&g_sem_result, (uint32_t)rc, memory_order_release);
	uintptr_t value = 0;
	atomic_store_explicit(&g_mq_wait_ready, 1, memory_order_release);
	rc = usb_osal_mq_recv(g_mq, &value, USB_OSAL_WAITING_FOREVER);
	uint32_t mq_ok = rc == 0 && value == (uintptr_t)0xfeed1234U;
	atomic_store_explicit(&g_mq_result, mq_ok, memory_order_release);
	(void)usb_osal_sem_give(g_mq_done);
	atomic_store_explicit(&g_mutex_stage, 1, memory_order_release);
	if (usb_osal_mutex_take(g_mutex) != 0) return;
	atomic_store_explicit(&g_mutex_stage, 2, memory_order_release);
	(void)usb_osal_mutex_give(g_mutex);
	(void)usb_osal_sem_give(g_mutex_done);
}

static void timer_fire(void *opaque)
{
	(void)opaque;
	atomic_fetch_add_explicit(&g_timer_fires, 1, memory_order_release);
	(void)usb_osal_sem_give(g_timer_done);
}

static int wait_for_flag(_Atomic uint32_t *flag)
{
	for (uint32_t i = 0; i < 1000; ++i) {
		if (atomic_load_explicit(flag, memory_order_acquire)) return 0;
		usb_osal_msleep(1);
	}
	return -1;
}

static int check(int condition, const char *message)
{
	if (condition) return 0;
	fprintf(stderr, "CherryUSB POSIX OSAL smoke failed: %s\n", message);
	return -1;
}

int main(void)
{
	usb_osal_sem_t sem = usb_osal_sem_create(0);
	g_close_sem = usb_osal_sem_create(0);
	g_mq_done = usb_osal_sem_create(0);
	g_mutex_done = usb_osal_sem_create(0);
	g_timer_done = usb_osal_sem_create(0);
	g_mq = usb_osal_mq_create(1);
	g_mutex = usb_osal_mutex_create();
	if (check(sem != NULL && g_close_sem != NULL && g_mq_done != NULL &&
	          g_mutex_done != NULL && g_timer_done != NULL && g_mq != NULL &&
	          g_mutex != NULL,
	          "semaphore allocation") != 0) return 1;
	if (check(usb_osal_sem_take(sem, 0) == -USB_ERR_TIMEOUT,
	          "zero-timeout semaphore") != 0) return 2;
	if (check(usb_osal_sem_take(sem, 40) == -USB_ERR_TIMEOUT,
	          "finite semaphore timeout") != 0) return 23;
	if (check(usb_osal_mq_send(g_mq, (uintptr_t)0x11U) == 0 &&
	          usb_osal_mq_send(g_mq, (uintptr_t)0x22U) ==
	              -USB_ERR_TIMEOUT,
	          "bounded message queue full behavior") != 0) return 3;
	uintptr_t value = 0;
	if (check(usb_osal_mq_recv(g_mq, &value, 0) == 0 && value == 0x11U,
	          "message queue FIFO") != 0) return 4;
	if (check(usb_osal_mutex_take(g_mutex) == 0,
	          "mutex owner acquire") != 0) return 5;
	g_sem = sem;
	usb_osal_thread_t producer = usb_osal_thread_create(
		"usb-sem-giver", 65536, 10, sem_giver, NULL);
	if (check(producer != NULL, "OSAL worker thread") != 0) return 6;
	if (check(usb_osal_sem_take(sem, 1000) == 0,
	          "timed semaphore wakeup") != 0) return 7;
	if (check(wait_for_flag(&g_waiter_ready) == 0,
	          "semaphore worker enters close wait") != 0) return 8;
	usb_osal_msleep(10);
	usb_osal_sem_delete(g_close_sem);
	g_close_sem = NULL;
	if (check((int32_t)atomic_load_explicit(&g_sem_result,
	                                      memory_order_acquire) ==
	          -USB_ERR_INVAL, "semaphore close wakes and drains waiter") != 0)
		return 9;
	if (check(wait_for_flag(&g_mq_wait_ready) == 0,
	          "worker enters message queue wait") != 0) return 10;
	usb_osal_msleep(10);
	if (check(usb_osal_mq_send(g_mq, (uintptr_t)0xfeed1234U) == 0,
	          "message receiver wakeup send") != 0) return 11;
	int mq_wait_rc = usb_osal_sem_take(g_mq_done, 1000);
	uint32_t mq_result = atomic_load_explicit(&g_mq_result,
	                                         memory_order_acquire);
	if (check(mq_wait_rc == 0 && mq_result == 1,
	          "blocked message receiver payload") != 0) return 12;
	if (check(atomic_load_explicit(&g_mutex_stage, memory_order_acquire) == 1,
	          "mutex contender blocks while owned") != 0) return 13;
	if (check(usb_osal_mutex_give(g_mutex) == 0,
	          "mutex owner release") != 0) return 14;
	int mutex_wait_rc = usb_osal_sem_take(g_mutex_done, 1000);
	if (check(mutex_wait_rc == 0 &&
	          atomic_load_explicit(&g_mutex_stage, memory_order_acquire) == 2,
	          "mutex waiter acquires after owner release") != 0) return 15;
	usb_osal_thread_delete(producer);
	if (check(usb_osal_sem_give(sem) == 0 &&
	          usb_osal_sem_give(sem) == -USB_ERR_INVAL,
	          "binary semaphore maximum") != 0) return 16;
	if (check(usb_osal_sem_take(sem, 0) == 0,
	          "consume binary semaphore token") != 0) return 17;
	usb_osal_sem_delete(sem);
	usb_osal_sem_delete(g_mq_done);
	usb_osal_sem_delete(g_mutex_done);
	usb_osal_mq_delete(g_mq);
	usb_osal_mutex_delete(g_mutex);

	struct usb_osal_timer *timer = usb_osal_timer_create(
		"usb-restart", 40, timer_fire, NULL, false);
	if (check(timer != NULL, "timer allocation") != 0) return 20;
	usb_osal_timer_start(timer);
	usb_osal_msleep(10);
	usb_osal_timer_start(timer);
	usb_osal_msleep(20);
	if (check(atomic_load_explicit(&g_timer_fires, memory_order_acquire) == 0,
	          "timer restart invalidates old deadline") != 0) return 21;
	int timer_wait_rc = usb_osal_sem_take(g_timer_done, 1000);
	usb_osal_timer_delete(timer);
	usb_osal_sem_delete(g_timer_done);
	if (check(timer_wait_rc == 0 &&
	          atomic_load_explicit(&g_timer_fires, memory_order_acquire) == 1,
	          "restarted one-shot timer fires once") != 0) return 22;

	size_t outer = usb_osal_enter_critical_section();
	size_t inner = usb_osal_enter_critical_section();
	usb_osal_leave_critical_section(inner);
	usb_osal_leave_critical_section(outer);
	puts("CherryUSB POSIX OSAL thread/semaphore/mutex/mq/timer PASS");
	return 0;
}
