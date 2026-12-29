#include <stdio.h>
#include <string.h>
#include "../kernel/user/virtio_split_queue.h"

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); return 1; \
} } while (0)

typedef struct {
    uint16_t flags, index;
    os_virtq_used_element_t entries[8];
} used_ring_t;

static void complete(used_ring_t *used, uint32_t head, uint32_t length) {
    used->entries[used->index & 7U] = (os_virtq_used_element_t){head, length};
    ++used->index;
}

typedef struct {
    uint16_t flags, index;
    os_virtq_used_element_t entries[64];
} used_ring64_t;

/* The VirtIO-input event queue fills every entry with a posted event buffer.
 * Exercise the full 64-entry ring, exhaustion, refill and both index wraps. */
static int test_full_event_queue(void) {
    _Alignas(16) os_virtq_desc_t descriptors[64] = {0};
    uint16_t available[2U + 64U] = {0};
    used_ring64_t used = {0};
    os_virtq_t queue;
    uint32_t id = 0, length = 0;
    CHECK(os_virtq_init(&queue, descriptors, available, &used, 64) == 0);
    for (uint32_t i = 0; i < 64U; ++i) {
        descriptors[i] = (os_virtq_desc_t){
            .address = 0x20000U + (uint64_t)i * 8U,
            .length = 8U,
            .flags = OS_VIRTQ_DESC_WRITE,
            .next = 0U,
        };
        CHECK(os_virtq_prepare(&queue, (uint16_t)i) == 0);
        CHECK(os_virtq_commit(&queue) == 0);
    }
    CHECK(queue.outstanding == 64U && available[1] == 64U);
    CHECK(os_virtq_prepare(&queue, 0U) == -1); /* Ring is full. */
    for (uint32_t i = 0; i < 64U; ++i) {
        used.entries[used.index & 63U] = (os_virtq_used_element_t){i, 8U};
        ++used.index;
    }
    for (uint32_t i = 0; i < 64U; ++i) {
        CHECK(os_virtq_pop(&queue, &id, &length) == 1);
        CHECK(id == i && length == 8U);
    }
    CHECK(queue.outstanding == 0U && queue.available_index == 64U &&
          queue.used_index == 64U);

    for (uint32_t i = 0; i < 64U; ++i) {
        CHECK(os_virtq_prepare(&queue, (uint16_t)i) == 0);
        CHECK(os_virtq_commit(&queue) == 0);
    }
    CHECK(queue.outstanding == 64U && available[1] == 128U);
    for (uint32_t i = 0; i < 64U; ++i) {
        used.entries[used.index & 63U] =
            (os_virtq_used_element_t){63U - i, 8U};
        ++used.index;
    }
    for (uint32_t i = 0; i < 64U; ++i) {
        CHECK(os_virtq_pop(&queue, &id, &length) == 1);
        CHECK(id == 63U - i && length == 8U);
    }
    CHECK(queue.outstanding == 0U && queue.used_index == 128U);
    return 0;
}

int main(void) {
    _Alignas(16) os_virtq_desc_t descriptors[8] = {0};
    uint16_t available[10] = {0};
    used_ring_t used = {0};
    os_virtq_t queue;
    uint32_t id, length;
    CHECK(os_virtq_init(&queue, descriptors, available, &used, 3) == -1);
    CHECK(os_virtq_init(&queue, descriptors, available, &used, 8) == 0);
    CHECK(os_virtq_pop(&queue, &id, &length) == 0);
    available[1] = 1;
    CHECK(os_virtq_pop(&queue, &id, &length) == -1);
    CHECK(os_virtq_prepare(&queue, 0) == -1);
    available[1] = 0;

    descriptors[0] = (os_virtq_desc_t){0x1000, 16, OS_VIRTQ_DESC_NEXT, 1};
    descriptors[1] = (os_virtq_desc_t){0x2000, 32, OS_VIRTQ_DESC_WRITE, 0};
    CHECK(os_virtq_prepare(&queue, 0) == 0 && available[2] == 0 && available[1] == 0);
    CHECK(os_virtq_commit(&queue) == 0 && available[1] == 1 && queue.outstanding == 1);
    CHECK(os_virtq_prepare(&queue, 1) == -1); /* An in-flight chain owns it. */
    descriptors[2] = (os_virtq_desc_t){0x3000, 4, OS_VIRTQ_DESC_WRITE, 0};
    CHECK(os_virtq_prepare(&queue, 2) == 0 && os_virtq_commit(&queue) == 0);
    complete(&used, 2, 4); /* Completions may arrive out of order. */
    complete(&used, 0, 32);
    CHECK(os_virtq_pop(&queue, &id, &length) == 1 && id == 2 && length == 4);
    CHECK(os_virtq_pop(&queue, &id, &length) == 1 && id == 0 && length == 32);
    CHECK(!queue.outstanding && !queue.owner[0] && !queue.owner[1]);

    descriptors[0] = (os_virtq_desc_t){0x1000, 1, OS_VIRTQ_DESC_NEXT, 0};
    CHECK(os_virtq_prepare(&queue, 0) == -1); /* Cycle. */
    descriptors[0].next = 8;
    CHECK(os_virtq_prepare(&queue, 0) == -1);
    descriptors[0] = (os_virtq_desc_t){UINT64_MAX, 1, 0, 0};
    CHECK(os_virtq_prepare(&queue, 0) == -1);
    descriptors[0] = (os_virtq_desc_t){0x1000, 4, 4, 0};
    CHECK(os_virtq_prepare(&queue, 0) == -1); /* Indirect not negotiated. */
    descriptors[0] = (os_virtq_desc_t){0x1000, 4, OS_VIRTQ_DESC_WRITE | OS_VIRTQ_DESC_NEXT, 1};
    descriptors[1] = (os_virtq_desc_t){0x2000, 4, 0, 0};
    CHECK(os_virtq_prepare(&queue, 0) == -1); /* Read after write. */
    descriptors[0] = (os_virtq_desc_t){0x1000, 4, OS_VIRTQ_DESC_WRITE, 0};
    CHECK(os_virtq_prepare(&queue, 0) == 0 && os_virtq_commit(&queue) == 0);
    complete(&used, 0, 5);
    CHECK(os_virtq_pop(&queue, &id, &length) == -1 && queue.outstanding == 1);
    used.entries[(used.index - 1U) & 7U].length = 4;
    CHECK(os_virtq_pop(&queue, &id, &length) == 1 && length == 4);
    ++used.index; /* Device cannot complete an unsubmitted chain. */
    CHECK(os_virtq_pop(&queue, &id, &length) == -1);
    --used.index;

    for (unsigned i = 0; i < 65540U; ++i) {
        CHECK(os_virtq_prepare(&queue, 0) == 0 && os_virtq_commit(&queue) == 0);
        complete(&used, 0, 4);
        CHECK(os_virtq_pop(&queue, &id, &length) == 1 && id == 0 && length == 4);
    }
    CHECK(queue.available_index == queue.used_index && !queue.outstanding);
    if (test_full_event_queue() != 0) return 1;
    puts("PASS split virtqueue ownership, validation and index wrap");
    puts("PASS full 64-entry event queue, exhaustion, refill and wrap");
    return 0;
}
