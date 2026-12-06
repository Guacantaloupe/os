#ifndef KERNEL_ENDPOINT_H
#define KERNEL_ENDPOINT_H

#include "../sched/thread.h"

#define ENDPOINT_ASYNC_CAPACITY 32

/* Rendezvous IPC endpoint: synchronous message hand-off.
 * - send blocks until a receiver takes the message
 * - recv blocks until a sender offers one
 * Messages are small and passed by value; bulk data moves through
 * MemoryObject grants (zero-copy rule, docs/design.md §5). */

struct irq_obj;

typedef struct endpoint {
    uint32_t refs; /* creator, capability, IRQ, and kernel-service references */
    uint8_t closed; /* permanent until a trusted manager reopens the service */
    thread_t *send_waiters; /* FIFO via thread->wait_next */
    thread_t *recv_waiters;
    struct irq_obj *irq; /* bound interrupt source, if any */
    ipc_msg_t async_msgs[ENDPOINT_ASYNC_CAPACITY];
    uint8_t async_head;
    uint8_t async_count;
    uint8_t user_group_exit_retry_pending;
    uint32_t async_dropped;
} endpoint_t;

endpoint_t *endpoint_create(void);
/* Retain/release a stable kernel reference. The creator owns one reference
 * from endpoint_create; capability holders and external registries own their
 * own references. */
void endpoint_hold(endpoint_t *ep);
void endpoint_release(endpoint_t *ep);
void endpoint_cap_acquire(void *object);
void endpoint_cap_release(void *object);
/* Cancel an operation which is using the capability being revoked. Caller
 * holds the scheduler and capability locks, in that order. */
void endpoint_cap_revoke_locked(struct cap *authority, uint8_t removed_rights);

/* Handle-based API (used by both kernel threads and syscalls).
 * `t` is the calling thread, `handle` a capability in its table. */
int endpoint_send(thread_t *t, int handle, const ipc_msg_t *msg);
int endpoint_recv(thread_t *t, int handle, ipc_msg_t *out);
int endpoint_try_recv(thread_t *t, int handle, ipc_msg_t *out);

/* Non-blocking delivery for ISR context: hands the message to a waiting
 * receiver if there is one. Returns 1 on delivery, 0 otherwise. */
int endpoint_try_deliver(endpoint_t *ep, const ipc_msg_t *msg);
int endpoint_try_deliver_locked(endpoint_t *ep, const ipc_msg_t *msg);
/* Detach an IRQ and fail blocked receivers. Scheduler lock must be held. */
void endpoint_irq_unbind_locked(endpoint_t *ep, struct irq_obj *irq);
/* Fail an RPC if its receiver exits. Scheduler lock must be held. */
void endpoint_thread_exit_locked(thread_t *t);
/* Fail every queued synchronous caller. Scheduler lock must be held. */
/* Close a dead service endpoint and wake all queued senders/receivers.
 * Caller holds the scheduler lock. */
void endpoint_close_locked(endpoint_t *ep);
/* Nonblocking kernel notification; queues a bounded message if no receiver. */
int endpoint_notify_locked(endpoint_t *ep, const ipc_msg_t *msg);
/* Queue one trusted group-exit event per endpoint/group pair. Repeated calls
 * coalesce while queued. If the async queue is full, the App Manager retries
 * when this endpoint next frees a queue slot. Caller holds sched lock. */
int endpoint_notify_user_group_exit_locked(endpoint_t *ep,
                                           uint64_t group_id);
/* Permanently reject new endpoint operations and deliver one trusted control
 * event to the receiver, failing queued senders. Caller holds scheduler lock. */
int endpoint_shutdown_locked(endpoint_t *ep, const ipc_msg_t *msg);
/* Reopen only a fully drained endpoint after the old service group quiesced. */
int endpoint_reopen_locked(endpoint_t *ep);

/* Synchronous RPC. call blocks the caller until the receiver replies;
 * the reply lands back in `msg`. reply answers the thread that called
 * this receiver (t->caller). With a waiting receiver, the CPU is donated
 * to it immediately (scheduling handoff). */
int endpoint_call(thread_t *t, int handle, ipc_msg_t *msg);
/* Bounded capability-aware RPC. Non-moved caps are revoked from the receiver
 * if the call times out before a reply arrives. Timed calls reject moved caps
 * and received CAP_GRANT so the receiver cannot move a timed capability away
 * from the tracked handle before timeout revocation. */
int endpoint_call_timeout(thread_t *t, int handle, ipc_msg_t *msg,
                          uint64_t timeout_ticks);
/* WRITE-only RPC for capability-scoped request services. */
int endpoint_call_write(thread_t *t, int handle, ipc_msg_t *msg);
/* Kernel service path for an endpoint whose lifetime is held by the caller.
 * Uses the same blocking rendezvous and reply tracking as endpoint_call. */
int endpoint_call_object(thread_t *t, endpoint_t *ep, ipc_msg_t *msg);
/* Bounded kernel-service RPC. Timeout is in global scheduler ticks. It has
 * the same non-moved/non-delegable capability restrictions as timed calls. */
int endpoint_call_object_timeout(thread_t *t, endpoint_t *ep, ipc_msg_t *msg,
                                 uint64_t timeout_ticks);
/* Scheduler timeout hook. Caller holds the scheduler lock. */
void endpoint_timeout_locked(thread_t *t);
int endpoint_reply(thread_t *t, int handle, const ipc_msg_t *msg);

#endif
