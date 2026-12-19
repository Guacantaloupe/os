#include "endpoint.h"

#include "../../include/abi/driver_control.h"
#include "../app_manager.h"
#include "../mm/kmalloc.h"
#include "../sched/sched.h"
#include "../string.h"
#include "../kprintf.h"
#include "cap.h"
#include "irq.h"

#define ENDPOINT_OBJECT_LIMIT 512U

static spinlock_t endpoint_count_lock = SPINLOCK_INIT;
static uint32_t endpoint_object_count;

endpoint_t *endpoint_create(void) {
    uint64_t flags = spin_lock_irqsave(&endpoint_count_lock);
    if (endpoint_object_count >= ENDPOINT_OBJECT_LIMIT) {
        spin_unlock_irqrestore(&endpoint_count_lock, flags);
        return 0;
    }
    endpoint_object_count++;
    spin_unlock_irqrestore(&endpoint_count_lock, flags);

    endpoint_t *ep = kmalloc(sizeof(endpoint_t));
    if (!ep) {
        flags = spin_lock_irqsave(&endpoint_count_lock);
        endpoint_object_count--;
        spin_unlock_irqrestore(&endpoint_count_lock, flags);
        return 0;
    }
    memset(ep, 0, sizeof(*ep));
    ep->refs = 1; /* creator reference */
    return ep;
}

void endpoint_hold(endpoint_t *ep) {
    if (!ep) return;
    uint32_t refs = __atomic_load_n(&ep->refs, __ATOMIC_RELAXED);
    for (;;) {
        if (refs == 0 || refs == UINT32_MAX)
            kpanic("endpoint reference count is invalid");
        if (__atomic_compare_exchange_n(&ep->refs, &refs, refs + 1, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return;
    }
}

void endpoint_release(endpoint_t *ep) {
    if (!ep) return;
    uint32_t previous = __atomic_fetch_sub(&ep->refs, 1, __ATOMIC_ACQ_REL);
    if (previous == 0) kpanic("endpoint reference underflow");
    if (previous != 1) return;
    if (ep->send_waiters || ep->recv_waiters || ep->irq)
        kpanic("endpoint released while it still has waiters or an IRQ");
    kfree(ep);
    uint64_t flags = spin_lock_irqsave(&endpoint_count_lock);
    if (endpoint_object_count == 0)
        kpanic("endpoint object count underflow");
    endpoint_object_count--;
    spin_unlock_irqrestore(&endpoint_count_lock, flags);
}

void endpoint_cap_acquire(void *object) {
    endpoint_hold((endpoint_t *)object);
}

void endpoint_cap_release(void *object) {
    endpoint_release((endpoint_t *)object);
}

/* Wait queues are guarded by the global scheduler lock: blocking and
 * waking must be atomic with respect to each other across CPUs. */

static thread_t *queue_pop(thread_t **head) {
    thread_t *t = *head;
    if (t) {
        *head = t->wait_next;
        t->wait_next = 0;
        t->wait_endpoint = 0;
        t->wait_cap_handle = -1;
        t->wait_kind = 0;
    }
    return t;
}

enum { WAIT_SEND = 1, WAIT_RECV = 2 };

static void queue_push(thread_t **head, thread_t *t, endpoint_t *ep,
                       uint8_t wait_kind, int cap_handle) {
    t->wait_next = 0;
    t->wait_endpoint = ep;
    t->wait_cap_handle = cap_handle;
    t->wait_kind = wait_kind;
    thread_t **p = head;
    while (*p) {
        p = &(*p)->wait_next;
    }
    *p = t;
}

static void endpoint_retry_group_exit_notifications_locked(endpoint_t *ep) {
    if (!ep || !ep->user_group_exit_retry_pending) return;
    ep->user_group_exit_retry_pending = 0U;
    app_manager_retry_group_exit_notifications_locked();
}

static void endpoint_remove_waiter_locked(endpoint_t *ep, thread_t *t);

/* ep_call can only be delivered to a receiver which can both consume the
 * request and reply through the endpoint. Read-only receivers remain queued
 * for ordinary one-way messages. Scheduler lock is held by the caller. */
static thread_t *queue_find_rpc_receiver(endpoint_t *ep,
                                         int32_t *receiver_cap_handle) {
    thread_t **link = &ep->recv_waiters;
    while (*link) {
        thread_t *candidate = *link;
        int handle = candidate->wait_cap_handle;
        if (handle >= 0 &&
            cap_resolve_rights(candidate, handle, OBJ_ENDPOINT,
                               CAP_READ | CAP_WRITE) == ep) {
            if (receiver_cap_handle) *receiver_cap_handle = handle;
            return candidate;
        }
        link = &candidate->wait_next;
    }
    return 0;
}

static int deliver_message_caps(thread_t *src, thread_t *dst, ipc_msg_t *msg) {
    if (!src || !dst || !msg) return -1;
    msg->sender_group_id = src->group_id;
    if (msg->cap_flags == 0) {
        msg->cap_handle = -1;
        msg->cap_rights = 0;
        msg->reserved = 0;
        return 0;
    }
    if ((msg->cap_flags & IPC_CAP_PRESENT) == 0 ||
        (msg->cap_flags & ~(IPC_CAP_PRESENT | IPC_CAP_MOVE)) != 0) {
        return -1;
    }
    int moved = (msg->cap_flags & IPC_CAP_MOVE) != 0;
    int handle = cap_transfer(src, dst, msg->cap_handle, msg->cap_rights, moved);
    if (handle < 0) {
        return -1;
    }
    msg->cap_handle = handle;
    msg->cap_flags = IPC_CAP_PRESENT;
    msg->reserved = 0;
    return 0;
}

int endpoint_send(thread_t *t, int handle, const ipc_msg_t *msg) {
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT, CAP_WRITE);
    if (!ep || ep->closed) {
        sched_unlock();
        return -1;
    }

    thread_t *receiver = ep->recv_waiters;
    if (receiver) {
        ipc_msg_t delivered = *msg;
        if (deliver_message_caps(t, receiver, &delivered) != 0) {
            sched_unlock();
            return -1;
        }
        endpoint_remove_waiter_locked(ep, receiver);
        receiver->msg_buf = delivered;
        receiver->ipc_result = 0;
        sched_wake_locked(receiver);
        sched_unlock();
        return 0;
    }

    /* No receiver waiting: block until one takes our message. */
    t->msg_buf = *msg;
    t->ipc_result = 0;
    queue_push(&ep->send_waiters, t, ep, WAIT_SEND, handle);
    t->state = THREAD_BLOCKED;
    schedule_locked(); /* releases the lock via handoff */
    return t->ipc_result;
}

int endpoint_recv(thread_t *t, int handle, ipc_msg_t *out) {
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT, CAP_READ);
    if (!ep || (ep->closed && !ep->async_count)) {
        sched_unlock();
        return -1;
    }
    if (t->caller && t->caller_endpoint == ep) {
        sched_unlock();
        return -1; /* one outstanding RPC per receiver */
    }

    thread_t *sender = ep->closed ? 0 : ep->send_waiters;
    if (sender) {
        if (sender->awaiting_reply &&
            !cap_resolve_rights(t, handle, OBJ_ENDPOINT,
                                CAP_READ | CAP_WRITE)) {
            sched_unlock();
            return -1;
        }
        if (t->caller) {
            sched_unlock();
            return -1; /* do not accept a second RPC while owing a reply */
        }
        ipc_msg_t delivered = sender->msg_buf;
        if (deliver_message_caps(sender, t, &delivered) != 0) {
            (void)queue_pop(&ep->send_waiters);
            sender->ipc_result = -1;
            if (sender->awaiting_reply) {
                sender->awaiting_reply = 0;
                sender->wake_deadline_tick = 0;
                sender->reply_server = 0;
                sender->reply_endpoint = 0;
                sender->reply_endpoint_cap_handle = -1;
                sender->reply_source_cap_handle = -1;
                sender->reply_received_cap_handle = -1;
                sender->msg_buf.cap_handle = -1;
                sender->msg_buf.cap_rights = sender->msg_buf.cap_flags = 0;
            }
            sched_wake_locked(sender);
            sched_unlock();
            return -1;
        }
        (void)queue_pop(&ep->send_waiters);
        *out = delivered;
        if (sender->awaiting_reply) {
            /* A caller: it stays blocked; we owe it a reply. */
            t->caller = sender;
            t->caller_endpoint = ep;
            t->caller_endpoint_cap_handle = handle;
            sender->reply_server = t;
            sender->reply_received_cap_handle =
                (delivered.cap_flags & IPC_CAP_PRESENT)
                    ? delivered.cap_handle : -1;
        } else {
            sender->ipc_result = 0;
            sched_wake_locked(sender);
        }
        sched_unlock();
        return 0;
    }

    /* Drain interrupts that fired while nobody was listening. */
    if (!ep->closed && ep->irq && ep->irq->pending > 0) {
        ep->irq->delivered = 1;
        out->label = ep->irq->line;
        out->data[0] = out->data[1] = 0;
        out->data[2] = IRQ_MSG_EVENT_TAG;
        out->cap_handle = -1;
        out->cap_rights = out->cap_flags = 0;
        out->reserved = 0;
        out->sender_group_id = 0;
        sched_unlock();
        return 0;
    }

    if (ep->async_count) {
        *out = ep->async_msgs[ep->async_head];
        ep->async_head = (uint8_t)((ep->async_head + 1) %
                                   ENDPOINT_ASYNC_CAPACITY);
        ep->async_count--;
        endpoint_retry_group_exit_notifications_locked(ep);
        sched_unlock();
        return 0;
    }

    t->ipc_result = 0;
    queue_push(&ep->recv_waiters, t, ep, WAIT_RECV, handle);
    t->state = THREAD_BLOCKED;
    schedule_locked();
    if (t->ipc_result != 0) return t->ipc_result;
    *out = t->msg_buf;
    return 0;
}

int endpoint_try_recv(thread_t *t, int handle, ipc_msg_t *out) {
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT, CAP_READ);
    if (!ep || !out || (ep->closed && !ep->async_count) ||
        (t->caller && t->caller_endpoint == ep)) {
        sched_unlock();
        return -1;
    }
    thread_t *sender = ep->closed ? 0 : ep->send_waiters;
    if (sender) {
        if (sender->awaiting_reply &&
            !cap_resolve_rights(t, handle, OBJ_ENDPOINT,
                                CAP_READ | CAP_WRITE)) {
            sched_unlock();
            return -1;
        }
        if (t->caller) {
            sched_unlock();
            return -1;
        }
        ipc_msg_t delivered = sender->msg_buf;
        if (deliver_message_caps(sender, t, &delivered) != 0) {
            (void)queue_pop(&ep->send_waiters);
            sender->ipc_result = -1;
            if (sender->awaiting_reply) {
                sender->awaiting_reply = 0;
                sender->wake_deadline_tick = 0;
                sender->reply_server = 0;
                sender->reply_endpoint = 0;
                sender->reply_endpoint_cap_handle = -1;
                sender->reply_source_cap_handle = -1;
                sender->reply_received_cap_handle = -1;
                sender->msg_buf.cap_handle = -1;
                sender->msg_buf.cap_rights = sender->msg_buf.cap_flags = 0;
            }
            sched_wake_locked(sender);
            sched_unlock();
            return -1;
        }
        (void)queue_pop(&ep->send_waiters);
        *out = delivered;
        if (sender->awaiting_reply) {
            t->caller = sender;
            t->caller_endpoint = ep;
            t->caller_endpoint_cap_handle = handle;
            sender->reply_server = t;
            sender->reply_received_cap_handle =
                (delivered.cap_flags & IPC_CAP_PRESENT)
                    ? delivered.cap_handle : -1;
        } else {
            sender->ipc_result = 0;
            sched_wake_locked(sender);
        }
        sched_unlock();
        return 0;
    }
    if (!ep->closed && ep->irq && ep->irq->pending > 0) {
        ep->irq->delivered = 1;
        out->label = ep->irq->line;
        out->data[0] = out->data[1] = 0;
        out->data[2] = IRQ_MSG_EVENT_TAG;
        out->cap_handle = -1;
        out->cap_rights = out->cap_flags = 0;
        out->reserved = 0;
        out->sender_group_id = 0;
        sched_unlock();
        return 0;
    }
    if (ep->async_count) {
        *out = ep->async_msgs[ep->async_head];
        ep->async_head = (uint8_t)((ep->async_head + 1U) %
                                   ENDPOINT_ASYNC_CAPACITY);
        ep->async_count--;
        endpoint_retry_group_exit_notifications_locked(ep);
        sched_unlock();
        return 0;
    }
    sched_unlock();
    return -2;
}

int endpoint_try_deliver(endpoint_t *ep, const ipc_msg_t *msg) {
    /* Callable from ISR context. */
    sched_lock();
    int rc = endpoint_try_deliver_locked(ep, msg);
    sched_unlock();
    return rc;
}

int endpoint_try_deliver_locked(endpoint_t *ep, const ipc_msg_t *msg) {
    if (!ep || ep->closed || !msg) return 0;
    thread_t *receiver = queue_pop(&ep->recv_waiters);
    if (!receiver) {
        return 0;
    }
    receiver->msg_buf = *msg;
    receiver->msg_buf.sender_group_id = 0;
    receiver->ipc_result = 0;
    sched_wake_locked(receiver);
    return 1;
}

int endpoint_notify_locked(endpoint_t *ep, const ipc_msg_t *msg) {
    if (!ep || !msg || ep->closed) return -1;
    thread_t *receiver = queue_pop(&ep->recv_waiters);
    if (receiver) {
        receiver->msg_buf = *msg;
        receiver->msg_buf.cap_handle = -1;
        receiver->msg_buf.cap_rights = receiver->msg_buf.cap_flags = 0;
        receiver->msg_buf.reserved = 0;
        receiver->msg_buf.sender_group_id = 0;
        receiver->ipc_result = 0;
        sched_wake_locked(receiver);
        return 0;
    }
    if (ep->async_count == ENDPOINT_ASYNC_CAPACITY) {
        ep->async_dropped++;
        return -1;
    }
    uint8_t tail = (uint8_t)((ep->async_head + ep->async_count) %
                             ENDPOINT_ASYNC_CAPACITY);
    ep->async_msgs[tail] = *msg;
    ep->async_msgs[tail].cap_handle = -1;
    ep->async_msgs[tail].cap_rights = ep->async_msgs[tail].cap_flags = 0;
    ep->async_msgs[tail].reserved = 0;
    ep->async_msgs[tail].sender_group_id = 0;
    ep->async_count++;
    return 0;
}

int endpoint_notify_user_group_exit_locked(endpoint_t *ep,
                                           uint64_t group_id) {
    if (!ep || !group_id || ep->closed) return -1;
    for (uint8_t i = 0; i < ep->async_count; ++i) {
        uint8_t index = (uint8_t)((ep->async_head + i) %
                                  ENDPOINT_ASYNC_CAPACITY);
        const ipc_msg_t *queued = &ep->async_msgs[index];
        if (queued->label == OS_DRIVER_CONTROL_LABEL &&
            queued->data[0] == OS_DRIVER_CONTROL_USER_GROUP_EXIT &&
            queued->data[1] == group_id && queued->data[2] == 0U &&
            queued->cap_handle == -1 && queued->cap_rights == 0U &&
            queued->cap_flags == 0U && queued->reserved == 0U &&
            queued->sender_group_id == 0U)
            return 0;
    }

    ipc_msg_t event = {0};
    event.label = OS_DRIVER_CONTROL_LABEL;
    event.data[0] = OS_DRIVER_CONTROL_USER_GROUP_EXIT;
    event.data[1] = group_id;
    event.cap_handle = -1;
    int result = endpoint_notify_locked(ep, &event);
    if (result != 0) ep->user_group_exit_retry_pending = 1U;
    return result;
}

void endpoint_irq_unbind_locked(endpoint_t *ep, struct irq_obj *irq) {
    if (!ep || ep->irq != irq) return;
    ep->irq = 0;
    /* An IRQ may have been acknowledged after its async message was queued
     * but before the receiver consumed it. Remove only this IRQ's tagged
     * event so a later binding cannot observe a stale interrupt. */
    uint8_t kept = 0;
    uint8_t original_count = ep->async_count;
    uint8_t original_head = ep->async_head;
    for (uint8_t read = 0; read < original_count; ++read) {
        uint8_t read_index = (uint8_t)(
            (original_head + read) % ENDPOINT_ASYNC_CAPACITY);
        ipc_msg_t message = ep->async_msgs[read_index];
        if (message.label == irq->line &&
            message.data[2] == IRQ_MSG_EVENT_TAG &&
            message.sender_group_id == 0 && message.cap_handle == -1 &&
            message.cap_flags == 0)
            continue;
        uint8_t write_index = (uint8_t)(
            (original_head + kept) % ENDPOINT_ASYNC_CAPACITY);
        if (write_index != read_index)
            ep->async_msgs[write_index] = message;
        ++kept;
    }
    for (uint8_t clear = kept; clear < original_count; ++clear) {
        uint8_t index = (uint8_t)(
            (original_head + clear) % ENDPOINT_ASYNC_CAPACITY);
        ep->async_msgs[index] = (ipc_msg_t){0};
    }
    ep->async_count = kept;
    if (!kept) ep->async_head = 0;
    thread_t *receiver;
    while ((receiver = queue_pop(&ep->recv_waiters)) != 0) {
        receiver->ipc_result = -1;
        receiver->msg_buf.label = UINT64_MAX;
        receiver->msg_buf.data[0] = 0;
        receiver->msg_buf.data[1] = 0;
        receiver->msg_buf.data[2] = 0;
        receiver->msg_buf.cap_handle = -1;
        receiver->msg_buf.cap_rights = receiver->msg_buf.cap_flags = 0;
        receiver->msg_buf.reserved = 0;
        receiver->msg_buf.sender_group_id = 0;
        sched_wake_locked(receiver);
    }
    endpoint_release(ep); /* drop the IRQ's endpoint reference */
}

static void endpoint_remove_waiter_locked(endpoint_t *ep, thread_t *t) {
    if (!ep || !t || !t->wait_endpoint || t->wait_endpoint != ep) return;
    thread_t **head = t->wait_kind == WAIT_SEND
                          ? &ep->send_waiters : &ep->recv_waiters;
    thread_t **link = head;
    while (*link && *link != t) link = &(*link)->wait_next;
    if (*link == t) *link = t->wait_next;
    t->wait_next = 0;
    t->wait_endpoint = 0;
    t->wait_cap_handle = -1;
    t->wait_kind = 0;
}

static void endpoint_revoke_pending_rpc_cap_locked(thread_t *caller,
                                                   thread_t *server,
                                                   int cap_lock_held) {
    if (!caller || !server || caller->reply_source_cap_handle < 0 ||
        caller->reply_received_cap_handle < 0)
        return;
    int handle = caller->reply_received_cap_handle;
    int revoke_rc = cap_lock_held
        ? cap_revoke_derived_locked(
              caller, caller->reply_source_cap_handle, server, handle,
              CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT)
        : cap_revoke_derived(
              caller, caller->reply_source_cap_handle, server, handle,
              CAP_READ | CAP_WRITE | CAP_GRANT | CAP_DMA | CAP_INPUT);
    if (revoke_rc == 0 &&
        server->msg_buf.cap_handle == handle &&
        (server->msg_buf.cap_flags & IPC_CAP_PRESENT)) {
        server->msg_buf.cap_handle = -1;
        server->msg_buf.cap_rights = 0;
        server->msg_buf.cap_flags = 0;
    }
}

static void endpoint_cancel_caller_locked(thread_t *caller) {
    if (!caller) return;
    thread_t *server = caller->reply_server;
    endpoint_revoke_pending_rpc_cap_locked(caller, server, 1);
    if (server && server->caller == caller) {
        server->caller = 0;
        server->caller_endpoint = 0;
        server->caller_endpoint_cap_handle = -1;
    }
    caller->reply_server = 0;
    caller->reply_endpoint = 0;
    caller->reply_endpoint_cap_handle = -1;
    caller->reply_source_cap_handle = -1;
    caller->reply_received_cap_handle = -1;
    caller->msg_buf.cap_handle = -1;
    caller->msg_buf.cap_rights = caller->msg_buf.cap_flags = 0;
    if (!caller->awaiting_reply) return;
    caller->awaiting_reply = 0;
    caller->wake_deadline_tick = 0;
    caller->ipc_result = -1;
    sched_wake_locked(caller);
}

static void endpoint_cancel_server_locked(thread_t *server) {
    if (!server) return;
    thread_t *caller = server->caller;
    server->caller = 0;
    server->caller_endpoint = 0;
    server->caller_endpoint_cap_handle = -1;
    if (caller && caller->reply_server == server)
        endpoint_cancel_caller_locked(caller);
}

int endpoint_shutdown_locked(endpoint_t *ep, const ipc_msg_t *msg) {
    if (!ep || !msg || ep->closed) return -1;
    ep->closed = 1U;

    /* Calls already queued for the service can no longer be accepted. Fail
     * them now so clients do not remain blocked after the driver exits. */
    thread_t *sender;
    while ((sender = queue_pop(&ep->send_waiters)) != 0) {
        if (sender->awaiting_reply) {
            sender->awaiting_reply = 0;
            sender->reply_server = 0;
            sender->reply_endpoint = 0;
            sender->reply_endpoint_cap_handle = -1;
            sender->wake_deadline_tick = 0;
            sender->reply_source_cap_handle = -1;
            sender->reply_received_cap_handle = -1;
            sender->msg_buf.cap_handle = -1;
            sender->msg_buf.cap_rights = sender->msg_buf.cap_flags = 0;
        }
        sender->ipc_result = -1;
        sched_wake_locked(sender);
    }

    /* Discard stale queued notifications, then deliver exactly one trusted
     * stop message. A running synchronous handler may finish its current RPC;
     * the next receive observes this message and starts orderly teardown. */
    for (uint32_t i = 0; i < ENDPOINT_ASYNC_CAPACITY; ++i)
        ep->async_msgs[i] = (ipc_msg_t){0};
    ep->async_head = 0;
    ep->async_count = 0;
    ep->user_group_exit_retry_pending = 0U;

    int delivered = 0;
    thread_t *receiver;
    while ((receiver = queue_pop(&ep->recv_waiters)) != 0) {
        if (!delivered) {
            receiver->msg_buf = *msg;
            receiver->msg_buf.cap_handle = -1;
            receiver->msg_buf.cap_rights = receiver->msg_buf.cap_flags = 0;
            receiver->msg_buf.reserved = 0;
            receiver->msg_buf.sender_group_id = 0;
            receiver->ipc_result = 0;
            delivered = 1;
        } else {
            receiver->ipc_result = -1;
        }
        sched_wake_locked(receiver);
    }
    if (!delivered) {
        ep->async_msgs[0] = *msg;
        ep->async_msgs[0].cap_handle = -1;
        ep->async_msgs[0].cap_rights = ep->async_msgs[0].cap_flags = 0;
        ep->async_msgs[0].reserved = 0;
        ep->async_msgs[0].sender_group_id = 0;
        ep->async_count = 1U;
    }
    return 0;
}

int endpoint_reopen_locked(endpoint_t *ep) {
    if (!ep || !ep->closed || ep->send_waiters || ep->recv_waiters || ep->irq)
        return -1;
    /* A stopped runner may have exited before consuming its queued stop
     * event. The old service group must already be quiescent at this point;
     * discard that event while reopening the stable endpoint object. */
    for (uint32_t i = 0; i < ENDPOINT_ASYNC_CAPACITY; ++i)
        ep->async_msgs[i] = (ipc_msg_t){0};
    ep->async_head = 0;
    ep->async_count = 0;
    ep->user_group_exit_retry_pending = 0U;
    ep->closed = 0U;
    return 0;
}

void endpoint_cap_revoke_locked(struct cap *authority,
                                uint8_t removed_rights) {
    if (!authority || authority->type != OBJ_ENDPOINT || !authority->obj ||
        !authority->owner)
        return;
    thread_t *owner = authority->owner;
    int32_t handle = -1;
    for (uint32_t i = 0; i < CAP_TABLE_SIZE; ++i) {
        if (&owner->caps[i] == authority) {
            handle = (int32_t)i;
            break;
        }
    }
    if (handle < 0) return;
    endpoint_t *ep = authority->obj;

    uint8_t wait_right = owner->awaiting_reply
        ? (CAP_READ | CAP_WRITE)
        : owner->wait_kind == WAIT_SEND ? CAP_WRITE : CAP_READ;
    if (owner->wait_endpoint == ep && owner->wait_cap_handle == handle &&
        (removed_rights & wait_right)) {
        endpoint_remove_waiter_locked(ep, owner);
        if (owner->awaiting_reply)
            endpoint_cancel_caller_locked(owner);
        else {
            owner->ipc_result = -1;
            sched_wake_locked(owner);
        }
    } else if (owner->reply_endpoint == ep &&
               owner->reply_endpoint_cap_handle == handle &&
               (removed_rights & (CAP_READ | CAP_WRITE))) {
        endpoint_cancel_caller_locked(owner);
    }

    if (owner->caller_endpoint == ep &&
        owner->caller_endpoint_cap_handle == handle &&
        (removed_rights & CAP_WRITE))
        endpoint_cancel_server_locked(owner);
}

void endpoint_timeout_locked(thread_t *t) {
    if (!t || !t->awaiting_reply) return;
    if (t->wait_endpoint) {
        endpoint_t *ep = t->wait_endpoint;
        if (t->wait_kind == WAIT_SEND)
            endpoint_remove_waiter_locked(ep, t);
    }
    thread_t *server = t->reply_server;
    if (server && server->caller == t) {
        server->caller = 0;
        server->caller_endpoint = 0;
        server->caller_endpoint_cap_handle = -1;
    }
    endpoint_revoke_pending_rpc_cap_locked(t, server, 0);
    t->reply_server = 0;
    t->reply_endpoint = 0;
    t->reply_endpoint_cap_handle = -1;
    t->reply_source_cap_handle = -1;
    t->reply_received_cap_handle = -1;
    t->awaiting_reply = 0;
    t->msg_buf.cap_handle = -1;
    t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
    t->ipc_result = -2;
}

void endpoint_close_locked(endpoint_t *ep) {
    if (!ep) return;
    ep->closed = 1U;
    thread_t *t;
    while ((t = queue_pop(&ep->send_waiters)) != 0) {
        t->awaiting_reply = 0;
        t->reply_server = 0;
        t->reply_endpoint = 0;
        t->reply_endpoint_cap_handle = -1;
        t->wake_deadline_tick = 0;
        t->reply_source_cap_handle = -1;
        t->reply_received_cap_handle = -1;
        t->msg_buf.cap_handle = -1;
        t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
        t->ipc_result = -1;
        sched_wake_locked(t);
    }
    while ((t = queue_pop(&ep->recv_waiters)) != 0) {
        t->ipc_result = -1;
        t->msg_buf.label = UINT64_MAX;
        t->msg_buf.data[0] = 0;
        t->msg_buf.data[1] = 0;
        t->msg_buf.data[2] = 0;
        t->msg_buf.cap_handle = -1;
        t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
        t->msg_buf.reserved = 0;
        t->msg_buf.sender_group_id = 0;
        sched_wake_locked(t);
    }
    for (uint32_t i = 0; i < ENDPOINT_ASYNC_CAPACITY; ++i)
        ep->async_msgs[i] = (ipc_msg_t){0};
    ep->async_head = 0;
    ep->async_count = 0;
    ep->user_group_exit_retry_pending = 0U;
}

void endpoint_thread_exit_locked(thread_t *t) {
    if (!t) return;
    if (t->wait_endpoint) endpoint_remove_waiter_locked(t->wait_endpoint, t);
    t->wake_deadline_tick = 0;
    if (t->caller) {
        thread_t *caller = t->caller;
        t->caller = 0;
        t->caller_endpoint = 0;
        t->caller_endpoint_cap_handle = -1;
        caller->reply_server = 0;
        caller->reply_endpoint = 0;
        caller->reply_endpoint_cap_handle = -1;
        caller->reply_source_cap_handle = -1;
        caller->reply_received_cap_handle = -1;
        caller->msg_buf.cap_handle = -1;
        caller->msg_buf.cap_rights = caller->msg_buf.cap_flags = 0;
        if (caller->awaiting_reply) {
            caller->awaiting_reply = 0;
            caller->wake_deadline_tick = 0;
            caller->ipc_result = -1;
            sched_wake_locked(caller);
        }
    }
    if (t->reply_server) {
        thread_t *server = t->reply_server;
        endpoint_revoke_pending_rpc_cap_locked(t, server, 0);
        t->reply_server = 0;
        if (server->caller == t) {
            server->caller = 0;
            server->caller_endpoint = 0;
            server->caller_endpoint_cap_handle = -1;
        }
    }
    t->reply_endpoint = 0;
    t->reply_endpoint_cap_handle = -1;
    t->reply_source_cap_handle = -1;
    t->reply_received_cap_handle = -1;
    t->msg_buf.cap_handle = -1;
    t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
    t->awaiting_reply = 0;
    t->caller_endpoint = 0;
    t->caller_endpoint_cap_handle = -1;
}

static int endpoint_call_locked(thread_t *t, endpoint_t *ep, int cap_handle,
                                ipc_msg_t *msg, uint64_t timeout_ticks) {
    if (!t || !ep || !msg || ep->closed ||
        (timeout_ticks &&
         ((msg->cap_flags & IPC_CAP_MOVE) ||
          ((msg->cap_flags & IPC_CAP_PRESENT) &&
           (msg->cap_rights & CAP_GRANT))))) {
        sched_unlock();
        return -1;
    }
    t->msg_buf = *msg;
    t->awaiting_reply = 1;
    t->reply_endpoint = ep;
    t->reply_endpoint_cap_handle = cap_handle;
    t->reply_source_cap_handle =
        (msg->cap_flags & IPC_CAP_PRESENT) &&
                !(msg->cap_flags & IPC_CAP_MOVE)
            ? msg->cap_handle : -1;
    t->reply_received_cap_handle = -1;
    t->ipc_result = 0;
    t->wake_deadline_tick = timeout_ticks
        ? sched_deadline_after(timeout_ticks) : 0;

    int32_t receiver_cap_handle = -1;
    thread_t *receiver = queue_find_rpc_receiver(ep, &receiver_cap_handle);
    if (receiver) {
        ipc_msg_t delivered = *msg;
        if (deliver_message_caps(t, receiver, &delivered) != 0) {
            t->awaiting_reply = 0;
            t->reply_endpoint = 0;
            t->reply_endpoint_cap_handle = -1;
            t->reply_source_cap_handle = -1;
            t->reply_received_cap_handle = -1;
            t->msg_buf.cap_handle = -1;
            t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
            t->wake_deadline_tick = 0;
            sched_unlock();
            return -1;
        }
        endpoint_remove_waiter_locked(ep, receiver);
        receiver->msg_buf = delivered;
        receiver->caller = t;
        receiver->caller_endpoint = ep;
        receiver->caller_endpoint_cap_handle = receiver_cap_handle;
        t->reply_server = receiver;
        t->reply_received_cap_handle =
            (delivered.cap_flags & IPC_CAP_PRESENT)
                ? delivered.cap_handle : -1;
        receiver->ipc_result = 0;
        sched_wake_locked(receiver);
        t->state = THREAD_BLOCKED;
        handoff_block_locked(receiver);
    } else {
        queue_push(&ep->send_waiters, t, ep, WAIT_SEND, cap_handle);
        t->state = THREAD_BLOCKED;
        schedule_locked();
    }

    if (t->ipc_result != 0) {
        t->awaiting_reply = 0;
        t->reply_endpoint = 0;
        t->reply_endpoint_cap_handle = -1;
        t->wake_deadline_tick = 0;
        t->reply_source_cap_handle = -1;
        t->reply_received_cap_handle = -1;
        t->msg_buf.cap_handle = -1;
        t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
        return t->ipc_result;
    }

    /* Woken by endpoint_reply: the reply is in our msg_buf. */
    *msg = t->msg_buf;
    t->awaiting_reply = 0;
    t->reply_endpoint = 0;
    t->reply_endpoint_cap_handle = -1;
    t->wake_deadline_tick = 0;
    t->reply_source_cap_handle = -1;
    t->reply_received_cap_handle = -1;
    t->msg_buf.cap_handle = -1;
    t->msg_buf.cap_rights = t->msg_buf.cap_flags = 0;
    return 0;
}

int endpoint_call(thread_t *t, int handle, ipc_msg_t *msg) {
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT,
                                       CAP_READ | CAP_WRITE);
    if (!ep) {
        sched_unlock();
        return -1;
    }
    return endpoint_call_locked(t, ep, handle, msg, 0);
}

int endpoint_call_timeout(thread_t *t, int handle, ipc_msg_t *msg,
                          uint64_t timeout_ticks) {
    if (!t || !msg || !timeout_ticks ||
        (msg->cap_flags & IPC_CAP_MOVE) != 0)
        return -1;
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT,
                                       CAP_READ | CAP_WRITE);
    if (!ep) {
        sched_unlock();
        return -1;
    }
    return endpoint_call_locked(t, ep, handle, msg, timeout_ticks);
}

int endpoint_call_write(thread_t *t, int handle, ipc_msg_t *msg) {
    if (!msg || (msg->cap_flags != 0 &&
                 msg->cap_flags != (IPC_CAP_PRESENT | IPC_CAP_MOVE)))
        return -1;
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT, CAP_WRITE);
    if (!ep) {
        sched_unlock();
        return -1;
    }
    return endpoint_call_locked(t, ep, handle, msg, 0);
}

int endpoint_call_object(thread_t *t, endpoint_t *ep, ipc_msg_t *msg) {
    if (!t || !ep || !msg) return -1;
    sched_lock();
    return endpoint_call_locked(t, ep, -1, msg, 0);
}

int endpoint_call_object_timeout(thread_t *t, endpoint_t *ep, ipc_msg_t *msg,
                                 uint64_t timeout_ticks) {
    if (!t || !ep || !msg || !timeout_ticks) return -1;
    sched_lock();
    return endpoint_call_locked(t, ep, -1, msg, timeout_ticks);
}

int endpoint_reply(thread_t *t, int handle, const ipc_msg_t *msg) {
    sched_lock();
    endpoint_t *ep = cap_resolve_rights(t, handle, OBJ_ENDPOINT, CAP_WRITE);
    if (!ep) {
        sched_unlock();
        return -1;
    }

    thread_t *caller = t->caller;
    if (!caller || !caller->awaiting_reply || caller->reply_server != t ||
        t->caller_endpoint != ep ||
        caller->reply_endpoint != ep) {
        sched_unlock();
        return -1;
    }
    ipc_msg_t delivered = *msg;
    if (deliver_message_caps(t, caller, &delivered) != 0) {
        sched_unlock();
        return -1;
    }
    t->caller = 0;
    t->caller_endpoint = 0;
    t->caller_endpoint_cap_handle = -1;
    caller->reply_server = 0;
    caller->reply_source_cap_handle = -1;
    caller->reply_received_cap_handle = -1;
    caller->msg_buf = delivered;
    caller->ipc_result = 0;
    caller->wake_deadline_tick = 0;
    sched_wake_locked(caller);
    sched_donate_locked(caller); /* caller runs at the next reschedule */
    sched_unlock();
    return 0;
}
