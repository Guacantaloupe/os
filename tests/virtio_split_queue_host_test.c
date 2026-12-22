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
    puts("PASS split virtqueue ownership, validation and index wrap");
    return 0;
}
