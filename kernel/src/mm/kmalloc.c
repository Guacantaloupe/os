#include "kmalloc.h"

#include <stdint.h>

#include "../kprintf.h"
#include "../sync.h"
#include "pmm.h"

static spinlock_t heap_lock = SPINLOCK_INIT;

/* First-fit free-list allocator over a heap carved from physical frames.
 * Blocks carry a header; free blocks form an address-ordered list and
 * coalesce with neighbors on free. */

#define HEAP_INITIAL_PAGES 512U /* 2 MiB */
#define HEAP_GROWTH_PAGES 512U  /* 2 MiB per extension */
#define HEAP_MAX_PAGES 16384U   /* 64 MiB global kernel-heap limit */
#define ALIGN 16
#define MAGIC_USED 0xC0FFEE01u
#define MAGIC_FREE 0xC0FFEE02u

typedef struct block {
    uint32_t magic;
    uint32_t _pad;
    size_t size; /* payload bytes */
    struct block *next; /* next free block (only when free) */
} block_t;

#define HEADER_SIZE ((sizeof(block_t) + ALIGN - 1) & ~(ALIGN - 1))

static block_t *free_list;
static uint8_t *heap_base;
static size_t heap_size;
static size_t heap_pages_total;

static int block_touches(block_t *left, block_t *right) {
    return (uintptr_t)left + HEADER_SIZE + left->size == (uintptr_t)right;
}

/* Insert a free block in address order and merge adjacent blocks. */
static void insert_free_block_locked(block_t *block) {
    block_t **link = &free_list;
    block_t *previous = NULL;
    while (*link && (uintptr_t)*link < (uintptr_t)block) {
        previous = *link;
        link = &(*link)->next;
    }
    block->next = *link;
    *link = block;

    if (block->next && block_touches(block, block->next)) {
        block->size += HEADER_SIZE + block->next->size;
        block->next = block->next->next;
    }
    if (previous && block_touches(previous, block)) {
        previous->size += HEADER_SIZE + block->size;
        previous->next = block->next;
    }
}

/* Caller holds heap_lock. New spans are independently allocated by the PMM. */
static int grow_heap_locked(void) {
    if (heap_pages_total > HEAP_MAX_PAGES - HEAP_GROWTH_PAGES) return 0;
    uint64_t phys = pmm_alloc_frames(HEAP_GROWTH_PAGES);
    if (!phys) return 0;
    block_t *block = (block_t *)pmm_phys_to_virt(phys);
    block->magic = MAGIC_FREE;
    block->size = HEAP_GROWTH_PAGES * PAGE_SIZE - HEADER_SIZE;
    block->next = NULL;
    insert_free_block_locked(block);
    heap_pages_total += HEAP_GROWTH_PAGES;
    return 1;
}

void kmalloc_init(void) {
    uint64_t phys = pmm_alloc_frames(HEAP_INITIAL_PAGES);
    if (phys == 0) {
        kpanic("no contiguous frames for kernel heap");
    }
    heap_base = (uint8_t *)pmm_phys_to_virt(phys);
    heap_size = HEAP_INITIAL_PAGES * PAGE_SIZE;
    heap_pages_total = HEAP_INITIAL_PAGES;

    block_t *first = (block_t *)heap_base;
    first->magic = MAGIC_FREE;
    first->size = heap_size - HEADER_SIZE;
    first->next = NULL;
    free_list = first;
}

static size_t align_up(size_t n) {
    return (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
}

void *kmalloc(size_t size) {
    if (size == 0) {
        return NULL;
    }
    if (size > SIZE_MAX - (ALIGN - 1)) return NULL;
    size = align_up(size);
    if (size > SIZE_MAX - HEADER_SIZE - ALIGN) return NULL;

    uint64_t flags = spin_lock_irqsave(&heap_lock);
    for (;;) {
        block_t **prev = &free_list;
        block_t *found = NULL;
        for (block_t *b = free_list; b; prev = &b->next, b = b->next) {
            if (b->size >= size) {
                found = b;
                break;
            }
        }
        if (found) {
            if (found->size >= size + HEADER_SIZE + ALIGN) {
                block_t *rest = (block_t *)((uint8_t *)found + HEADER_SIZE + size);
                rest->magic = MAGIC_FREE;
                rest->size = found->size - size - HEADER_SIZE;
                rest->next = found->next;
                *prev = rest;
                found->size = size;
            } else {
                *prev = found->next;
            }
            found->magic = MAGIC_USED;
            found->next = NULL;
            spin_unlock_irqrestore(&heap_lock, flags);
            return (uint8_t *)found + HEADER_SIZE;
        }
        if (!grow_heap_locked()) {
            spin_unlock_irqrestore(&heap_lock, flags);
            return NULL;
        }
    }
}

void kfree(void *ptr) {
    if (!ptr) {
        return;
    }
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    block_t *b = (block_t *)((uint8_t *)ptr - HEADER_SIZE);
    if (b->magic != MAGIC_USED) {
        kpanic("kfree: bad block %p (magic %x)", ptr, b->magic);
    }
    b->magic = MAGIC_FREE;

    insert_free_block_locked(b);
    spin_unlock_irqrestore(&heap_lock, flags);
}

/* heap bounds for diagnostics */
void kmalloc_bounds(uint8_t **base, size_t *size) {
    *base = heap_base;
    *size = heap_size;
}
