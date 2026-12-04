#include "pmm.h"

#include "../kprintf.h"
#include "../string.h"
#include "../sync.h"

static spinlock_t pmm_lock = SPINLOCK_INIT;

static uint64_t *bitmap;
static uint64_t *allocated;
static uint64_t *allocation_start;
static uint64_t *allocation_end;
static uint64_t bitmap_words;
static uint64_t total_pages; /* pages covered by the bitmap */
static uint64_t managed_pages; /* pages contributed by usable RAM regions */
static uint64_t used_pages;
static uint64_t free_pages;
static uint64_t kernel_reserve_pages;
static uint64_t allocation_cursor_page;
static uint64_t hhdm;
static struct limine_memmap_response *boot_memmap;
static uint64_t bitmap_phys_base;
static uint64_t bitmap_phys_size;
static int allocations_started;
#define PMM_FRAMEBUFFER_RANGES_MAX 16U
typedef struct {
    uint64_t base;
    uint64_t end;
} pmm_framebuffer_range_t;
static pmm_framebuffer_range_t framebuffer_ranges[PMM_FRAMEBUFFER_RANGES_MAX];
static uint32_t framebuffer_range_count;
typedef struct {
    uint64_t page_base;
    uint64_t page_end;
    uint64_t valid_base;
    uint64_t valid_end;
} pmm_kernel_framebuffer_range_t;
static pmm_kernel_framebuffer_range_t
    kernel_framebuffer_ranges[PMM_FRAMEBUFFER_RANGES_MAX];
static uint32_t kernel_framebuffer_range_count;

static int framebuffer_range_registered(uint64_t base, uint64_t end) {
    for (uint32_t i = 0; i < framebuffer_range_count; ++i)
        if (base >= framebuffer_ranges[i].base &&
            end <= framebuffer_ranges[i].end) return 1;
    return 0;
}

static int page_used(uint64_t page) {
    return (bitmap[page / 64] >> (page % 64)) & 1;
}

static int page_allocated(uint64_t page) {
    return (allocated[page / 64] >> (page % 64)) & 1;
}

static int page_allocation_start(uint64_t page) {
    return (allocation_start[page / 64] >> (page % 64)) & 1;
}

static int page_allocation_end(uint64_t page) {
    return (allocation_end[page / 64] >> (page % 64)) & 1;
}

static void set_used(uint64_t page, int used) {
    if (used) {
        bitmap[page / 64] |= 1ULL << (page % 64);
    } else {
        bitmap[page / 64] &= ~(1ULL << (page % 64));
    }
}

static void set_allocated(uint64_t page, int is_allocated) {
    if (is_allocated) {
        allocated[page / 64] |= 1ULL << (page % 64);
    } else {
        allocated[page / 64] &= ~(1ULL << (page % 64));
    }
}

static void set_allocation_start(uint64_t page, int is_start) {
    if (is_start) allocation_start[page / 64] |= 1ULL << (page % 64);
    else allocation_start[page / 64] &= ~(1ULL << (page % 64));
}

static void set_allocation_end(uint64_t page, int is_end) {
    if (is_end) allocation_end[page / 64] |= 1ULL << (page % 64);
    else allocation_end[page / 64] &= ~(1ULL << (page % 64));
}

static void mark_range(uint64_t base, uint64_t length, int used) {
    if (!length) return;
    if (length > UINT64_MAX - base)
        kpanic("pmm: memory range overflows base=%lx length=%lx", base,
               length);
    uint64_t end_addr = base + length;
    /* Never free a page only partially covered by a usable region. Reserved
     * ranges, in contrast, round outward so edge pages remain unavailable. */
    uint64_t start = base / PAGE_SIZE;
    uint64_t end = end_addr / PAGE_SIZE;
    if (used) {
        if (end_addr % PAGE_SIZE) end++;
    } else if (base % PAGE_SIZE) {
        start++;
    }
    if (end > total_pages) {
        end = total_pages;
    }
    for (uint64_t p = start; p < end; p++) {
        int was_used = page_used(p);
        if (was_used != used) {
            set_used(p, used);
            if (used) {
                used_pages++;
                if (free_pages == 0)
                    kpanic("pmm: free-page accounting underflow");
                free_pages--;
            } else {
                if (used_pages == 0)
                    kpanic("pmm: used-page accounting underflow");
                used_pages--;
                free_pages++;
            }
        }
    }
}

void pmm_init(uint64_t hhdm_offset, struct limine_memmap_response *memmap) {
    if (!memmap || (hhdm_offset & (PAGE_SIZE - 1)) ||
        (memmap->entry_count &&
         (!memmap->entries ||
          memmap->entry_count >
              (UINTPTR_MAX - (uintptr_t)memmap->entries) /
                  sizeof(*memmap->entries))))
        kpanic("invalid HHDM offset or memory map");
    hhdm = hhdm_offset;
    boot_memmap = memmap;

    /* Cover up to the highest usable address. */
    uint64_t max_end = 0;
    uint64_t previous_base = 0;
    uint64_t prior_max_end = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *e = memmap->entries[i];
        if (!e || (i && e->base < previous_base) ||
            e->length > UINT64_MAX - e->base)
            kpanic("invalid or unsorted memory map entry %lu", i);
        previous_base = e->base;
        uint64_t end = e->base + e->length;
        if (e->type == LIMINE_MEMMAP_USABLE) {
            if ((e->base & (PAGE_SIZE - 1)) ||
                (e->length & (PAGE_SIZE - 1)) || prior_max_end > e->base)
                kpanic("invalid or overlapping usable memory entry %lu", i);
            uint64_t usable_pages = e->length / PAGE_SIZE;
            if (usable_pages > UINT64_MAX - managed_pages)
                kpanic("usable memory page count overflows");
            managed_pages += usable_pages;
            if (end > max_end) max_end = end;
        }
        if (end > prior_max_end) prior_max_end = end;
    }
    /* Non-usable entries may overlap one another, but Limine guarantees that
     * no usable interval overlaps any other type. Verify the forward side too. */
    for (uint64_t i = 0; i < memmap->entry_count; ++i) {
        struct limine_memmap_entry *usable = memmap->entries[i];
        if (usable->type != LIMINE_MEMMAP_USABLE) continue;
        uint64_t end = usable->base + usable->length;
        for (uint64_t j = i + 1; j < memmap->entry_count; ++j) {
            struct limine_memmap_entry *other = memmap->entries[j];
            if (other->base >= end) break;
            if (other->length)
                kpanic("usable memory entry %lu overlaps entry %lu", i, j);
        }
    }
    if (max_end == 0) {
        kpanic("no usable memory in memory map");
    }
    if (hhdm > UINT64_MAX - max_end)
        kpanic("HHDM mapping overflows virtual address space");
    total_pages = max_end / PAGE_SIZE + (max_end % PAGE_SIZE != 0);
    bitmap_words = (total_pages + 63) / 64;

    /* Place the bitmap in the first usable region above 1 MiB that fits it.
     * The low 1 MiB stays reserved (real-mode quirks, later the SMP
     * trampoline). */
    uint64_t bitmap_bytes = bitmap_words * 8;
    if (bitmap_bytes > UINT64_MAX / 4) {
        kpanic("frame bitmaps are too large");
    }
    uint64_t metadata_bytes = bitmap_bytes * 4;
    uint64_t metadata_pages = metadata_bytes / PAGE_SIZE +
                              (metadata_bytes % PAGE_SIZE != 0);
    if (metadata_pages > UINT64_MAX / PAGE_SIZE) {
        kpanic("frame bitmap span is too large");
    }
    uint64_t metadata_span = metadata_pages * PAGE_SIZE;
    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *e = memmap->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE || e->base < 0x100000 ||
            e->base > UINT64_MAX - (PAGE_SIZE - 1)) continue;
        uint64_t aligned = (e->base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        uint64_t end = e->base + e->length; /* validated in first pass */
        if (aligned <= end && metadata_span <= end - aligned) {
            bitmap_phys = aligned;
            break;
        }
    }
    if (bitmap_phys == 0) {
        kpanic("no region large enough for frame bitmap");
    }
    bitmap_phys_base = bitmap_phys;
    bitmap_phys_size = metadata_span;

    bitmap = (uint64_t *)(hhdm + bitmap_phys);
    allocated = (uint64_t *)((uint8_t *)bitmap + bitmap_bytes);
    allocation_start = (uint64_t *)((uint8_t *)allocated + bitmap_bytes);
    allocation_end = (uint64_t *)((uint8_t *)allocation_start + bitmap_bytes);
    for (uint64_t i = 0; i < bitmap_words; i++) {
        bitmap[i] = ~0ULL;
        allocated[i] = 0;
        allocation_start[i] = 0;
        allocation_end[i] = 0;
    }
    used_pages = total_pages;

    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *e = memmap->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) {
            mark_range(e->base, e->length, 0);
        }
    }

    /* Both metadata maps occupy reserved pages and must never be freed. */
    mark_range(bitmap_phys, metadata_span, 1);

    /* Reserve the low 1 MiB wholesale. */
    mark_range(0, 0x100000, 1);

    /* Reserve one eighth of the initially free pages for kernel work, capped
     * at 4096 pages (16 MiB). Keep this watermark fixed for the boot lifetime. */
    kernel_reserve_pages = free_pages / 8;
    if (kernel_reserve_pages > 4096) kernel_reserve_pages = 4096;
}

int pmm_register_framebuffer_region(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE)
        return PMM_FRAMEBUFFER_REGISTER_INVALID;
    uint64_t bytes = pages * PAGE_SIZE;
    uint64_t end = phys + bytes;
    if (phys < 0x100000ULL ||
        (bitmap_phys_base < end && phys < bitmap_phys_base + bitmap_phys_size)) {
        return PMM_FRAMEBUFFER_REGISTER_CONFLICT;
    }

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    if (allocations_started) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAMEBUFFER_REGISTER_LATE;
    }
    for (uint32_t i = 0; i < framebuffer_range_count; ++i) {
        pmm_framebuffer_range_t *range = &framebuffer_ranges[i];
        if (phys >= range->base && end <= range->end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return 0;
        }
        if (phys < range->end && range->base < end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_CONFLICT;
        }
    }
    if (framebuffer_range_count >= PMM_FRAMEBUFFER_RANGES_MAX) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAMEBUFFER_REGISTER_CAPACITY;
    }

#define FRAMEBUFFER_BACKING_TYPE(type) \
    ((type) == LIMINE_MEMMAP_USABLE || \
     (type) == LIMINE_MEMMAP_RESERVED || \
     (type) == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE || \
     (type) == LIMINE_MEMMAP_FRAMEBUFFER || \
     (type) == LIMINE_MEMMAP_MAPPED_RESERVED)
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
        uint64_t entry_end = entry->base + entry->length;
        if (entry->length && entry->base < end && phys < entry_end &&
            !FRAMEBUFFER_BACKING_TYPE(entry->type)) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
    }
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            const struct limine_memmap_entry *entry = boot_memmap->entries[i];
            uint64_t entry_end = entry->base + entry->length;
            if (FRAMEBUFFER_BACKING_TYPE(entry->type) &&
                entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
        cursor = covered_end < end ? covered_end : end;
    }

    /* A firmware-allocated RAM framebuffer must be removed from the usable
     * pool before any kernel, page-table, or user allocation can claim it. */
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE || !entry->length) continue;
        uint64_t entry_end = entry->base + entry->length;
        uint64_t overlap_start = entry->base > phys ? entry->base : phys;
        uint64_t overlap_end = entry_end < end ? entry_end : end;
        if (overlap_start >= overlap_end) continue;
        uint64_t first = overlap_start / PAGE_SIZE;
        uint64_t limit = overlap_end / PAGE_SIZE;
        for (uint64_t page = first; page < limit; ++page) {
            if (page >= total_pages || page_used(page) ||
                page_allocated(page)) {
                spin_unlock_irqrestore(&pmm_lock, flags);
                return PMM_FRAMEBUFFER_REGISTER_BUSY;
            }
        }
    }
    mark_range(phys, bytes, 1);
    framebuffer_ranges[framebuffer_range_count++] =
        (pmm_framebuffer_range_t){ .base = phys, .end = end };
    spin_unlock_irqrestore(&pmm_lock, flags);
#undef FRAMEBUFFER_BACKING_TYPE
    return 0;
}

int pmm_register_kernel_framebuffer_region(uint64_t phys, uint64_t pages,
                                           uint64_t framebuffer_phys,
                                           uint64_t framebuffer_bytes) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE || !framebuffer_bytes ||
        framebuffer_bytes > UINT64_MAX - framebuffer_phys)
        return PMM_FRAMEBUFFER_REGISTER_INVALID;
    uint64_t page_bytes = pages * PAGE_SIZE;
    uint64_t page_end = phys + page_bytes;
    uint64_t framebuffer_end = framebuffer_phys + framebuffer_bytes;
    if (framebuffer_phys < phys || framebuffer_end > page_end ||
        phys < 0x100000ULL ||
        (bitmap_phys_base < page_end && phys < bitmap_phys_base + bitmap_phys_size))
        return PMM_FRAMEBUFFER_REGISTER_CONFLICT;

    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    if (allocations_started) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAMEBUFFER_REGISTER_LATE;
    }
    for (uint32_t i = 0; i < framebuffer_range_count; ++i) {
        pmm_framebuffer_range_t *range = &framebuffer_ranges[i];
        if (phys >= range->base && page_end <= range->end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return 0;
        }
        if (phys < range->end && range->base < page_end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_CONFLICT;
        }
    }
    for (uint32_t i = 0; i < kernel_framebuffer_range_count; ++i) {
        pmm_kernel_framebuffer_range_t *range = &kernel_framebuffer_ranges[i];
        if (range->page_base == phys && range->page_end == page_end &&
            range->valid_base == framebuffer_phys &&
            range->valid_end == framebuffer_end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return 0;
        }
        if (phys < range->page_end && range->page_base < page_end) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_CONFLICT;
        }
    }
    if (kernel_framebuffer_range_count >= PMM_FRAMEBUFFER_RANGES_MAX) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAMEBUFFER_REGISTER_CAPACITY;
    }

    /* The exact firmware pixel span must be described as framebuffer memory.
     * Only the page-rounded tail may be unclassified; another described
     * memory type inside the actual pixels is always rejected. */
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
        uint64_t entry_end = entry->base + entry->length;
        if (entry->length && entry->base < framebuffer_end &&
            framebuffer_phys < entry_end &&
            entry->type != LIMINE_MEMMAP_FRAMEBUFFER) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
        if (entry->length && entry->base < page_end && phys < entry_end &&
            entry->type != LIMINE_MEMMAP_USABLE &&
            entry->type != LIMINE_MEMMAP_RESERVED &&
            entry->type != LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE &&
            entry->type != LIMINE_MEMMAP_FRAMEBUFFER &&
            entry->type != LIMINE_MEMMAP_MAPPED_RESERVED) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
    }
    uint64_t cursor = framebuffer_phys;
    while (cursor < framebuffer_end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            const struct limine_memmap_entry *entry = boot_memmap->entries[i];
            uint64_t entry_end = entry->base + entry->length;
            if (entry->type == LIMINE_MEMMAP_FRAMEBUFFER &&
                entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            return PMM_FRAMEBUFFER_REGISTER_MEMMAP;
        }
        cursor = covered_end < framebuffer_end ? covered_end : framebuffer_end;
    }

    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->type != LIMINE_MEMMAP_USABLE || !entry->length) continue;
        uint64_t entry_end = entry->base + entry->length;
        uint64_t overlap_start = entry->base > phys ? entry->base : phys;
        uint64_t overlap_end = entry_end < page_end ? entry_end : page_end;
        if (overlap_start >= overlap_end) continue;
        uint64_t first = overlap_start / PAGE_SIZE;
        uint64_t limit = overlap_end / PAGE_SIZE +
                         (overlap_end % PAGE_SIZE != 0);
        for (uint64_t page = first; page < limit; ++page) {
            if (page >= total_pages || page_used(page) || page_allocated(page)) {
                spin_unlock_irqrestore(&pmm_lock, flags);
                return PMM_FRAMEBUFFER_REGISTER_BUSY;
            }
        }
    }
    mark_range(phys, page_bytes, 1);
    kernel_framebuffer_ranges[kernel_framebuffer_range_count++] =
        (pmm_kernel_framebuffer_range_t){
            .page_base = phys, .page_end = page_end,
            .valid_base = framebuffer_phys, .valid_end = framebuffer_end
        };
    spin_unlock_irqrestore(&pmm_lock, flags);
    return 0;
}

void pmm_log_framebuffer_memmap(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return;
    uint64_t end = phys + pages * PAGE_SIZE;
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (!entry || entry->length > UINT64_MAX - entry->base) continue;
        uint64_t entry_end = entry->base + entry->length;
        if (entry->length && entry->base < end && phys < entry_end)
            kprintf("pmm: framebuffer overlaps memmap[%lu] type=%lu base=%lx length=%lx\n",
                    i, entry->type, entry->base, entry->length);
    }
}

void pmm_log_phys_range_memmap(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return;
    uint64_t end = phys + pages * PAGE_SIZE;
    uint64_t overlaps = 0;
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        const struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (!entry || entry->length > UINT64_MAX - entry->base) continue;
        uint64_t entry_end = entry->base + entry->length;
        if (entry->length && entry->base < end && phys < entry_end) {
            kprintf("pmm: range %lx+%lu overlaps memmap[%lu] type=%lu base=%lx length=%lx\n",
                    phys, pages, i, entry->type, entry->base,
                    entry->length);
            overlaps++;
        }
    }
    if (!overlaps)
        kprintf("pmm: range %lx+%lu has no explicit memory-map entry\n",
                phys, pages);
}

static int phys_range_has_reserved_types(uint64_t phys, uint64_t pages,
                                         int allow_mapped) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return 0;
    uint64_t end = phys + pages * PAGE_SIZE;

#define ENTRY_ACCEPTED(entry) \
    ((entry)->type == LIMINE_MEMMAP_RESERVED || \
     (allow_mapped && (entry)->type == LIMINE_MEMMAP_MAPPED_RESERVED))

    /* A non-reserved entry anywhere in the range disqualifies it. This is
     * equivalent to checking every page, while allowing firmware RMRRs that
     * cover large ranges to be validated without a per-page scan. */
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) return 0;
        uint64_t entry_end = entry->base + entry->length;
        if (!ENTRY_ACCEPTED(entry) && entry->length &&
            entry->base < end && phys < entry_end) return 0;
    }

    /* Reserved entries may be adjacent or overlap each other. Walk the union
     * of those intervals and fail on the first uncovered byte. */
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            struct limine_memmap_entry *entry = boot_memmap->entries[i];
            uint64_t entry_end = entry->base + entry->length;
            if (ENTRY_ACCEPTED(entry) &&
                entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) return 0;
        cursor = covered_end < end ? covered_end : end;
    }
#undef ENTRY_ACCEPTED
    return 1;
}

int pmm_phys_range_is_reserved(uint64_t phys, uint64_t pages) {
    return phys_range_has_reserved_types(phys, pages, 0);
}

int pmm_phys_range_is_framebuffer(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return 0;
    uint64_t end = phys + pages * PAGE_SIZE;
    if (framebuffer_range_registered(phys, end)) return 1;
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) return 0;
        uint64_t entry_end = entry->base + entry->length;
        if (entry->type != LIMINE_MEMMAP_FRAMEBUFFER && entry->length &&
            entry->base < end && phys < entry_end) return 0;
    }
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            struct limine_memmap_entry *entry = boot_memmap->entries[i];
            uint64_t entry_end = entry->base + entry->length;
            if (entry->type == LIMINE_MEMMAP_FRAMEBUFFER &&
                entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) return 0;
        cursor = covered_end < end ? covered_end : end;
    }
    return 1;
}

int pmm_phys_range_is_kernel_framebuffer(uint64_t phys, uint64_t pages,
                                         uint64_t framebuffer_phys,
                                         uint64_t framebuffer_bytes) {
    if (!pages || (phys & (PAGE_SIZE - 1U)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE || !framebuffer_bytes ||
        framebuffer_bytes > UINT64_MAX - framebuffer_phys)
        return 0;
    uint64_t end = phys + pages * PAGE_SIZE;
    uint64_t framebuffer_end = framebuffer_phys + framebuffer_bytes;
    for (uint32_t i = 0; i < kernel_framebuffer_range_count; ++i) {
        const pmm_kernel_framebuffer_range_t *range =
            &kernel_framebuffer_ranges[i];
        if (range->page_base == phys && range->page_end == end &&
            range->valid_base == framebuffer_phys &&
            range->valid_end == framebuffer_end)
            return 1;
    }
    return 0;
}

int pmm_phys_range_is_device_mmio(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return 0;
    uint64_t end = phys + pages * PAGE_SIZE;
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) return 0;
        uint64_t entry_end = entry->base + entry->length;
        if (entry->length && entry->type != LIMINE_MEMMAP_RESERVED &&
            entry->base < end && phys < entry_end) return 0;
    }
    return 1;
}

int pmm_phys_range_is_reserved_or_mapped(uint64_t phys, uint64_t pages) {
    return phys_range_has_reserved_types(phys, pages, 1);
}

int pmm_phys_range_is_firmware(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return 0;
    uint64_t end = phys + pages * PAGE_SIZE;
#define FIRMWARE_TYPE(t) ((t) == LIMINE_MEMMAP_RESERVED || \
                          (t) == LIMINE_MEMMAP_ACPI_RECLAIMABLE || \
                          (t) == LIMINE_MEMMAP_ACPI_NVS || \
                          (t) == LIMINE_MEMMAP_MAPPED_RESERVED)
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) return 0;
        uint64_t entry_end = entry->base + entry->length;
        if (!FIRMWARE_TYPE(entry->type) && entry->length &&
            entry->base < end && phys < entry_end) return 0;
    }
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            struct limine_memmap_entry *entry = boot_memmap->entries[i];
            if (!FIRMWARE_TYPE(entry->type) ||
                entry->length > UINT64_MAX - entry->base) continue;
            uint64_t entry_end = entry->base + entry->length;
            if (entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) return 0;
        cursor = covered_end < end ? covered_end : end;
    }
#undef FIRMWARE_TYPE
    return 1;
}

int pmm_phys_range_is_acpi_memory(uint64_t phys, uint64_t pages) {
    if (!boot_memmap || !pages || (phys & (PAGE_SIZE - 1)) ||
        pages > (UINT64_MAX - phys) / PAGE_SIZE) return 0;
    uint64_t end = phys + pages * PAGE_SIZE;
#define ACPI_MEMORY_TYPE(t) ((t) == LIMINE_MEMMAP_ACPI_RECLAIMABLE || \
                             (t) == LIMINE_MEMMAP_ACPI_NVS)
    for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
        struct limine_memmap_entry *entry = boot_memmap->entries[i];
        if (entry->length > UINT64_MAX - entry->base) return 0;
        uint64_t entry_end = entry->base + entry->length;
        if (!ACPI_MEMORY_TYPE(entry->type) && entry->length &&
            entry->base < end && phys < entry_end) return 0;
    }
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            struct limine_memmap_entry *entry = boot_memmap->entries[i];
            if (!ACPI_MEMORY_TYPE(entry->type) ||
                entry->length > UINT64_MAX - entry->base) continue;
            uint64_t entry_end = entry->base + entry->length;
            if (entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) return 0;
        cursor = covered_end < end ? covered_end : end;
    }
#undef ACPI_MEMORY_TYPE
    return 1;
}

static uint64_t alloc_contiguous(uint64_t count, uint64_t alignment_pages) {
    if (!count || count > total_pages || !alignment_pages) return 0;
    uint64_t start = allocation_cursor_page < total_pages
                         ? allocation_cursor_page : 0;
    for (uint32_t pass = 0; pass < 2; ++pass) {
        uint64_t run = 0;
        uint64_t page = pass ? 0 : start;
        uint64_t limit = total_pages;
        if (pass) {
            /* Let a contiguous candidate that starts below the rover finish
             * across it; the rover is a search pivot, not a physical gap. */
            uint64_t extension = count - 1;
            if (extension <= total_pages - start)
                limit = start + extension;
        }
        for (; page < limit; ++page) {
            if (page_used(page)) {
                run = 0;
                continue;
            }
            if (!run && page % alignment_pages) continue;
            if (page_allocated(page) || page_allocation_start(page) ||
                page_allocation_end(page)) {
                kpanic("pmm: allocation metadata on free page=%lu", page);
            }
            if (++run == count) {
                uint64_t first = page + 1 - count;
                for (uint64_t p = first; p < first + count; p++) {
                    set_used(p, 1);
                    set_allocated(p, 1);
                }
                set_allocation_start(first, 1);
                set_allocation_end(page, 1);
                used_pages += count;
                if (free_pages < count)
                    kpanic("pmm: free-page accounting underflow on allocation");
                free_pages -= count;
                allocation_cursor_page = first + count;
                if (allocation_cursor_page >= total_pages)
                    allocation_cursor_page = 0;
                return first * PAGE_SIZE;
            }
        }
    }
    return 0;
}

/* Most page-table and object allocations request one frame. Use the bitmap
 * by machine word and keep a rover so these hot allocations avoid rescanning
 * every physical page from address zero while holding the PMM lock. */
static uint64_t alloc_one_frame_locked(void) {
    uint64_t start = allocation_cursor_page < total_pages
                         ? allocation_cursor_page : 0;
    for (uint32_t pass = 0; pass < 2; ++pass) {
        uint64_t page = pass ? 0 : start;
        uint64_t limit = pass ? start : total_pages;
        while (page < limit) {
            uint64_t word = page / 64;
            uint64_t free_bits = ~bitmap[word] & (~0ULL << (page % 64));
            if (free_bits) {
                uint64_t candidate = word * 64 +
                                     (uint64_t)__builtin_ctzll(free_bits);
                if (candidate >= limit) break;
                if (page_allocated(candidate) ||
                    page_allocation_start(candidate) ||
                    page_allocation_end(candidate))
                    kpanic("pmm: allocation metadata on free page=%lu",
                           candidate);
                if (free_pages == 0)
                    kpanic("pmm: free-page accounting underflow on allocation");
                set_used(candidate, 1);
                set_allocated(candidate, 1);
                set_allocation_start(candidate, 1);
                set_allocation_end(candidate, 1);
                used_pages++;
                free_pages--;
                allocation_cursor_page = candidate + 1;
                if (allocation_cursor_page >= total_pages)
                    allocation_cursor_page = 0;
                return candidate * PAGE_SIZE;
            }
            page = (word + 1) * 64;
        }
    }
    return 0;
}

uint64_t pmm_alloc_frame(void) {
    return pmm_alloc_frames(1);
}

uint64_t pmm_alloc_frames(uint64_t count) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    allocations_started = 1;
    uint64_t r = count == 1 ? alloc_one_frame_locked()
                            : alloc_contiguous(count, 1);
    spin_unlock_irqrestore(&pmm_lock, flags);
    return r;
}

uint64_t pmm_alloc_user_frames(uint64_t count) {
    return pmm_alloc_user_frames_aligned(count, 1);
}

uint64_t pmm_alloc_user_frames_aligned(uint64_t count,
                                       uint64_t alignment_pages) {
    if (!count || count > UINT64_MAX / PAGE_SIZE) return 0;
    if (!alignment_pages ||
        (alignment_pages & (alignment_pages - 1)) != 0) return 0;
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    allocations_started = 1;
    uint64_t r = 0;
    if (count <= free_pages &&
        free_pages - count >= kernel_reserve_pages)
        r = count == 1 && alignment_pages == 1
            ? alloc_one_frame_locked()
            : alloc_contiguous(count, alignment_pages);
    spin_unlock_irqrestore(&pmm_lock, flags);
    /* Mark the range allocated before clearing it, then publish its physical
     * address only after every byte is zero. This also protects user stacks,
     * page tables, and DMA backing from stale kernel or driver contents. */
    if (r) memset((void *)pmm_phys_to_virt(r), 0, count * PAGE_SIZE);
    return r;
}

void pmm_free_frames(uint64_t phys, uint64_t count) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    if (phys == 0 || (phys & (PAGE_SIZE - 1)) != 0 || count == 0) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        kpanic("pmm: invalid free range phys=%lx count=%lu", phys, count);
    }
    uint64_t first = phys / PAGE_SIZE;
    if (first >= total_pages || count > total_pages - first ||
        count > used_pages) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        kpanic("pmm: free range out of bounds phys=%lx count=%lu", phys,
               count);
    }
    uint64_t last = first + count - 1;
    if (!page_allocation_start(first) || !page_allocation_end(last)) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        kpanic("pmm: free range does not match an allocation phys=%lx count=%lu",
               phys, count);
    }
    for (uint64_t p = first; p < first + count; ++p) {
        if (!page_used(p) || !page_allocated(p) ||
            (p != first && page_allocation_start(p)) ||
            (p != last && page_allocation_end(p))) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            kpanic("pmm: free range crosses allocation boundary phys=%lx",
                   p * PAGE_SIZE);
        }
    }
    for (uint64_t p = first; p < first + count; p++) {
        set_used(p, 0);
        set_allocated(p, 0);
    }
    set_allocation_start(first, 0);
    set_allocation_end(last, 0);
    used_pages -= count;
    if (count > UINT64_MAX - free_pages)
        kpanic("pmm: free-page accounting overflow");
    free_pages += count;
    if (first < allocation_cursor_page) allocation_cursor_page = first;
    spin_unlock_irqrestore(&pmm_lock, flags);
}

void pmm_free_user_owned_frame(uint64_t phys) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    if (!phys || (phys & (PAGE_SIZE - 1)) != 0) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        kpanic("pmm: invalid user-owned frame release phys=%lx", phys);
    }
    uint64_t page = phys / PAGE_SIZE;
    if (page >= total_pages || !page_used(page) || !page_allocated(page)) {
        spin_unlock_irqrestore(&pmm_lock, flags);
        kpanic("pmm: user-owned frame is not allocated phys=%lx", phys);
    }

    uint64_t allocation_start = page;
    while (!page_allocation_start(allocation_start)) {
        if (allocation_start == 0 || !page_used(allocation_start - 1) ||
            !page_allocated(allocation_start - 1)) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            kpanic("pmm: user-owned frame has no allocation start phys=%lx",
                   phys);
        }
        allocation_start--;
    }
    uint64_t allocation_end = page;
    while (!page_allocation_end(allocation_end)) {
        if (allocation_end + 1 >= total_pages ||
            !page_used(allocation_end + 1) ||
            !page_allocated(allocation_end + 1)) {
            spin_unlock_irqrestore(&pmm_lock, flags);
            kpanic("pmm: user-owned frame has no allocation end phys=%lx",
                   phys);
        }
        allocation_end++;
    }

    /* Removing an interior page splits the physical run into two valid
     * allocations. Repeated address-space teardown can then release every
     * PTE-owned page without weakening pmm_free_frames() for other objects. */
    if (allocation_start < page)
        set_allocation_end(page - 1, 1);
    if (page < allocation_end)
        set_allocation_start(page + 1, 1);
    set_allocation_start(page, 0);
    set_allocation_end(page, 0);
    set_used(page, 0);
    set_allocated(page, 0);
    if (!used_pages || free_pages >= total_pages)
        kpanic("pmm: user-owned frame accounting overflow/underflow");
    used_pages--;
    free_pages++;
    if (page < allocation_cursor_page) allocation_cursor_page = page;
    spin_unlock_irqrestore(&pmm_lock, flags);
}

void pmm_stats(uint64_t *used, uint64_t *total) {
    uint64_t flags = spin_lock_irqsave(&pmm_lock);
    *total = managed_pages;
    *used = managed_pages - free_pages;
    spin_unlock_irqrestore(&pmm_lock, flags);
}

uint64_t pmm_phys_to_virt(uint64_t phys) {
    if (phys > UINT64_MAX - hhdm)
        kpanic("pmm: physical-to-HHDM conversion overflows phys=%lx",
               phys);
    return hhdm + phys;
}

int pmm_hhdm_virt_to_phys(uint64_t virt, uint64_t size,
                          uint64_t *phys_out) {
    if (!boot_memmap || !phys_out || !size || virt < hhdm ||
        virt > UINT64_MAX - size) return -1;
    uint64_t phys = virt - hhdm;
    if (phys > UINT64_MAX - size) return -1;
    uint64_t end = phys + size;
    uint64_t cursor = phys;
    while (cursor < end) {
        uint64_t covered_end = cursor;
        for (uint64_t i = 0; i < boot_memmap->entry_count; ++i) {
            const struct limine_memmap_entry *entry =
                boot_memmap->entries[i];
            if (entry->length > UINT64_MAX - entry->base) return -1;
            uint64_t entry_end = entry->base + entry->length;
            if (entry->base <= cursor && entry_end > covered_end)
                covered_end = entry_end;
        }
        if (covered_end == cursor) return -1;
        cursor = covered_end < end ? covered_end : end;
    }
    *phys_out = phys;
    return 0;
}
