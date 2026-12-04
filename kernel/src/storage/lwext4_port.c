#include "lwext4_port.h"

#include "../mm/kmalloc.h"
#include "../string.h"

#include <stdint.h>

void *ext4_user_malloc(size_t size) {
    return size ? kmalloc(size) : 0;
}

void *ext4_user_calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) return 0;
    size_t total = count * size;
    void *ptr = kmalloc(total ? total : 1);
    if (ptr) memset(ptr, 0, total);
    return ptr;
}

void ext4_user_free(void *ptr) {
    if (ptr) kfree(ptr);
}

static void ext4_sort_swap(uint8_t *a, uint8_t *b, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        uint8_t tmp = a[i];
        a[i] = b[i];
        b[i] = tmp;
    }
}

static void ext4_sort_sift(uint8_t *base, size_t root, size_t count,
                           size_t size,
                           int (*compare)(const void *, const void *)) {
    while (count > 1 && root <= (count - 2) / 2) {
        size_t child = root * 2 + 1;
        if (child + 1 < count &&
            compare(base + child * size, base + (child + 1) * size) < 0)
            ++child;
        if (compare(base + root * size, base + child * size) >= 0) return;
        ext4_sort_swap(base + root * size, base + child * size, size);
        root = child;
    }
}

/* Freestanding heapsort for lwext4's directory index sorter. */
void qsort(void *array, size_t count, size_t size,
           int (*compare)(const void *, const void *)) {
    if (!array || !compare || !size || count < 2 || count > SIZE_MAX / size)
        return;
    uint8_t *base = array;
    for (size_t start = count / 2; start; )
        ext4_sort_sift(base, --start, count, size, compare);
    for (size_t end = count; end > 1; ) {
        --end;
        ext4_sort_swap(base, base + end * size, size);
        ext4_sort_sift(base, 0, end, size, compare);
    }
}
