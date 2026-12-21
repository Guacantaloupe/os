#ifndef OS_VIRTIO_SPLIT_QUEUE_H
#define OS_VIRTIO_SPLIT_QUEUE_H

#include <stdint.h>

/* Split-ring bookkeeping shared by VirtIO transports. DMA address validation,
 * cache maintenance, notification and device reset remain with the caller. */
#define OS_VIRTQ_MAX_SIZE 256U
#define OS_VIRTQ_DESC_NEXT 1U
#define OS_VIRTQ_DESC_WRITE 2U

typedef struct {
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} os_virtq_desc_t;

typedef struct {
    uint32_t id, length;
} os_virtq_used_element_t;

typedef struct {
    volatile os_virtq_desc_t *descriptors;
    volatile uint16_t *available;
    volatile uint16_t *used;
    uint16_t size, available_index, used_index, outstanding;
    uint16_t prepared;
    uint16_t owner[OS_VIRTQ_MAX_SIZE]; /* descriptor head + 1, or zero */
    uint32_t writable[OS_VIRTQ_MAX_SIZE];
} os_virtq_t;

_Static_assert(sizeof(os_virtq_desc_t) == 16U, "VirtIO descriptor size");
_Static_assert(sizeof(os_virtq_used_element_t) == 8U, "VirtIO used element size");

static inline int os_virtq_init(os_virtq_t *q, void *descriptors,
                                void *available, void *used, uint16_t size) {
    if (!q || !descriptors || !available || !used || !size ||
        size > OS_VIRTQ_MAX_SIZE || (size & (size - 1U)) ||
        ((uintptr_t)descriptors & 15U) || ((uintptr_t)available & 1U) ||
        ((uintptr_t)used & 3U)) return -1;
    volatile uint16_t *a = available, *u = used;
    if (a[1] || u[1]) return -1;
    q->descriptors = descriptors;
    q->available = a;
    q->used = u;
    q->size = size;
    q->available_index = q->used_index = q->outstanding = q->prepared = 0U;
    for (uint16_t i = 0; i < size; ++i) {
        q->owner[i] = 0U;
        q->writable[i] = 0U;
    }
    return 0;
}

/* Validate the complete chain before publishing any part of it. The caller
 * syncs the descriptor and available rings for the device before commit. */
static inline int os_virtq_prepare(os_virtq_t *q, uint16_t head) {
    if (!q || !q->size || head >= q->size || q->prepared ||
        q->outstanding >= q->size || q->available[1] != q->available_index)
        return -1;
    uint64_t visited[OS_VIRTQ_MAX_SIZE / 64U] = {0};
    uint32_t writable = 0U;
    uint16_t index = head;
    int writing = 0;
    for (uint16_t count = 0; ; ++count) {
        if (count >= q->size || index >= q->size || q->owner[index] ||
            (visited[index / 64U] & (UINT64_C(1) << (index % 64U)))) return -1;
        visited[index / 64U] |= UINT64_C(1) << (index % 64U);
        os_virtq_desc_t d = q->descriptors[index];
        if ((d.flags & ~(OS_VIRTQ_DESC_NEXT | OS_VIRTQ_DESC_WRITE)) ||
            d.address > UINT64_MAX - d.length) return -1;
        if (d.flags & OS_VIRTQ_DESC_WRITE) {
            writing = 1;
            if (d.length > UINT32_MAX - writable) return -1;
            writable += d.length;
        } else if (writing) return -1;
        if (!(d.flags & OS_VIRTQ_DESC_NEXT)) break;
        index = d.next;
    }
    for (uint16_t i = 0; i < q->size; ++i)
        if (visited[i / 64U] & (UINT64_C(1) << (i % 64U)))
            q->owner[i] = (uint16_t)(head + 1U);
    q->writable[head] = writable;
    q->available[2U + (q->available_index & (q->size - 1U))] = head;
    q->prepared = (uint16_t)(head + 1U);
    return 0;
}

/* Publish only after the ring entry has been made visible to the device.
 * A failed cache sync or notification requires resetting the queue. */
static inline int os_virtq_commit(os_virtq_t *q) {
    if (!q || !q->prepared || q->available[1] != q->available_index) return -1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    q->available_index = (uint16_t)(q->available_index + 1U);
    q->available[1] = q->available_index;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    q->prepared = 0U;
    ++q->outstanding;
    return 0;
}

/* Sync the used ring for the CPU before calling. Return 0 for no completion,
 * 1 for a validated completion, and -1 for a malformed device response. */
static inline int os_virtq_pop(os_virtq_t *q, uint32_t *id, uint32_t *length) {
    if (!q || !q->size || !id || !length ||
        q->available[1] != q->available_index) return -1;
    uint16_t index = q->used[1];
    uint16_t count = (uint16_t)(index - q->used_index);
    if (!count) return 0;
    if (count > q->outstanding) return -1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint16_t slot = q->used_index & (q->size - 1U);
    volatile uint32_t *entry = (volatile uint32_t *)((volatile uint8_t *)q->used + 4U + 8U * slot);
    uint32_t head = entry[0], bytes = entry[1];
    if (head >= q->size || q->owner[head] != head + 1U ||
        bytes > q->writable[head]) return -1;
    for (uint16_t i = 0; i < q->size; ++i)
        if (q->owner[i] == head + 1U) q->owner[i] = 0U;
    q->writable[head] = 0U;
    q->used_index = (uint16_t)(q->used_index + 1U);
    --q->outstanding;
    *id = head;
    *length = bytes;
    return 1;
}

#endif
