#include "../../mm/vmm.h"

#include "../../kprintf.h"
#include "../../mm/pmm.h"
#include "../../sync.h"
#include "../../string.h"

#define PTE_VALID 1ULL
#define PTE_TABLE 3ULL
#define PTE_AF (1ULL << 10)
#define PTE_SH_INNER (3ULL << 8)
#define PTE_AP_USER_RW (1ULL << 6)
#define PTE_AP_USER_RO (3ULL << 6)
#define PTE_PXN (1ULL << 53)
#define PTE_UXN (1ULL << 54)
#define PTE_SW_OWNED (1ULL << 55) /* leaf frame owned by this address space */
#define PTE_ADDR 0x0000FFFFFFFFF000ULL
#define USER_MAPPING_MAX_PAGES 32768U
#define USER_TABLE_RECLAIM_MAX (USER_MAPPING_MAX_PAGES * 3U)
#define KERNEL_STACK_SLOT_COUNT VMM_KERNEL_STACK_SLOT_COUNT
#define KERNEL_STACK_MAX_PAGES VMM_KERNEL_STACK_MAX_PAGES
#define KERNEL_STACK_SLOT_PAGES (KERNEL_STACK_MAX_PAGES + 1U)
#define KERNEL_STACK_BASE 0xFFFFFF8000000000ULL
#define MMIO_BASE 0xFFFFA00000000000ULL
#define MMIO_LIMIT (MMIO_BASE + 0x1000000000ULL)
#define MMIO_MAPPING_LIMIT 2048U

typedef struct {
    uint64_t phys_base;
    uint64_t span;
    uint64_t virt_base;
} mmio_mapping_t;

static spinlock_t vmm_lock = SPINLOCK_INIT;
static uint64_t kernel_ttbr0;
static uint64_t kernel_ttbr1;
static uint64_t mmio_next = MMIO_BASE;
static mmio_mapping_t mmio_mappings[MMIO_MAPPING_LIMIT];
static uint32_t mmio_mapping_count;
static uint8_t kernel_stack_slots[KERNEL_STACK_SLOT_COUNT];
/* Root and lower-level pages for all user address spaces; protected by lock. */
static uint32_t user_table_pages;
/* User-owned code/stack backing pages, protected by vmm_lock. */
static uint32_t user_owned_pages;

uint64_t vmm_user_owned_page_count(void) {
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t count = user_owned_pages;
    spin_unlock_irqrestore(&vmm_lock, flags);
    return count;
}
/* Protected by vmm_lock. Detach empty tables before TLBI but retain their
 * frames until the inner-shareable invalidation has completed. */
static uint64_t user_table_reclaim[USER_TABLE_RECLAIM_MAX];
static uint32_t user_table_reclaim_count;
/* Serialized by vmm_lock, like the table-reclaim scratch above. */
static uint64_t user_unmap_frames[USER_MAPPING_MAX_PAGES];

static uint64_t *table_at(uint64_t phys) {
    return (uint64_t *)pmm_phys_to_virt(phys);
}

static uint64_t alloc_table_frame(void) {
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    uint64_t phys = pmm_alloc_frame();
    if (phys && phys >= phys_top) {
        pmm_free_frames(phys, 1);
        return 0;
    }
    return phys;
}

static uint64_t alloc_user_table_frame(void) {
    if (user_table_pages >= VMM_USER_TABLE_PAGE_LIMIT) return 0;
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    uint64_t phys = pmm_alloc_user_frames(1);
    if (phys && phys >= phys_top) {
        pmm_free_frames(phys, 1);
        return 0;
    }
    if (phys) user_table_pages++;
    return phys;
}

void vmm_init(void) {
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(kernel_ttbr0));
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(kernel_ttbr1));
    kernel_ttbr0 &= PTE_ADDR;
    kernel_ttbr1 &= PTE_ADDR;
}

int vmm_kernel_virt_to_phys(uint64_t virt, uint64_t *phys_out) {
    if (!phys_out || !kernel_ttbr0 || !kernel_ttbr1 ||
        ((virt >> 48) != 0 && (virt >> 48) != 0xFFFFU)) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t root = (virt >> 63) ? kernel_ttbr1 : kernel_ttbr0;
    uint64_t *table = table_at(root);
    int result = -1;
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FFU];
        if (!(entry & PTE_VALID) || (entry & PTE_AP_USER_RW)) break;

        uint64_t type = entry & 3U;
        if (type == 1U && (shift == 30 || shift == 21)) {
            uint64_t page_mask = PTE_ADDR & ~((1ULL << shift) - 1ULL);
            *phys_out = (entry & page_mask) | (virt & ((1ULL << shift) - 1ULL));
            result = 0;
            break;
        }
        if (shift == 12 && type == PTE_TABLE) {
            *phys_out = (entry & PTE_ADDR) | (virt & (PAGE_SIZE - 1ULL));
            result = 0;
            break;
        }
        if (type != PTE_TABLE) break;
        table = table_at(entry & PTE_ADDR);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return result;
}

static uint64_t *next_table(uint64_t *table, uint64_t index, int user) {
    uint64_t entry = table[index];
    if (!(entry & PTE_VALID)) {
        uint64_t phys = user ? alloc_user_table_frame() : alloc_table_frame();
        if (!phys) return 0;
        uint64_t *child = table_at(phys);
        if (!user)
            for (int i = 0; i < 512; ++i) child[i] = 0;
        table[index] = phys | PTE_TABLE;
        return child;
    }
    if ((entry & 3) != PTE_TABLE) kpanic("aarch64 vmm: block mapping collision");
    return table_at(entry & PTE_ADDR);
}

static void tlb_invalidate_all(void) {
    __asm__ volatile("dsb ishst\n\ttlbi vmalle1is\n\tdsb ish\n\tisb"
                     ::: "memory");
}

/* Make newly written code visible to instruction fetch on every PE before
 * publishing executable user mappings. The backing RAM is addressed through
 * the HHDM, and DMA/CPU writable aliases are excluded by MemoryObject W^X. */
static void sync_executable_range(uint64_t phys, uint64_t pages) {
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!pages || (phys & (PAGE_SIZE - 1)) || phys >= phys_top ||
        pages > (phys_top - phys) / PAGE_SIZE)
        kpanic("aarch64 vmm: invalid executable cache-sync range");
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint64_t line_size = 4ULL << ((ctr >> 16) & 0xFULL);
    uint64_t start = (uint64_t)pmm_phys_to_virt(phys);
    uint64_t end = start + pages * PAGE_SIZE;
    for (uint64_t line = start & ~(line_size - 1); line < end;
         line += line_size)
        __asm__ volatile("dc cvau, %0" :: "r"(line) : "memory");
    __asm__ volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb"
                     ::: "memory");
}

int vmm_dma_cache_sync_range(uint64_t phys, uint64_t byte_offset,
                             uint64_t byte_length, int device_writes,
                             int before_device) {
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!byte_length || (phys & (PAGE_SIZE - 1U)) || phys >= phys_top ||
        byte_offset > phys_top - phys ||
        byte_length > phys_top - phys - byte_offset ||
        (device_writes != 0 && device_writes != 1) ||
        (before_device != 0 && before_device != 1))
        return -1;
    if (!before_device && !device_writes) return 0;

    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint64_t line_size = 4ULL << ((ctr >> 16) & 0xFULL);
    /* DMA allocations are page-granular. Reject a line larger than a page so
     * maintenance cannot spill outside an owned allocation at its edges. */
    if (!line_size || line_size > PAGE_SIZE ||
        (line_size & (line_size - 1U))) return -1;

    uint64_t start_phys = phys + byte_offset;
    uint64_t end_phys = start_phys + byte_length;
    uint64_t start = (uint64_t)pmm_phys_to_virt(start_phys);
    uint64_t end = (uint64_t)pmm_phys_to_virt(end_phys - 1U) + 1U;
    if (end <= start) return -1;
    uint64_t first_line = start & ~(line_size - 1U);
    uint64_t last_line = (end - 1U) & ~(line_size - 1U);
    int result = 0;
    for (uint64_t line = first_line;;) {
        if (before_device) {
            /* A device write must not be overwritten later by dirty CPU data. */
            if (device_writes)
                __asm__ volatile("dc civac, %0" :: "r"(line) : "memory");
            else
                __asm__ volatile("dc cvac, %0" :: "r"(line) : "memory");
        } else {
            /* Called only after the SMMU invalidation completion fence. */
            __asm__ volatile("dc ivac, %0" :: "r"(line) : "memory");
        }
        if (line == last_line) break;
        if (line > UINT64_MAX - line_size) {
            result = -1;
            break;
        }
        line += line_size;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return result;
}

int vmm_dma_cache_sync(uint64_t phys, uint64_t pages, int device_writes,
                       int before_device) {
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!pages || (phys & (PAGE_SIZE - 1U)) || phys >= phys_top ||
        pages > (phys_top - phys) / PAGE_SIZE)
        return -1;
    return vmm_dma_cache_sync_range(phys, 0, pages * PAGE_SIZE,
                                    device_writes, before_device);
}

static int map_page(uint64_t root, uint64_t virt, uint64_t phys,
                    int user, int writable, int device, int owned,
                    int executable) {
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!root || (root & (PAGE_SIZE - 1)) || root >= phys_top ||
        (virt & (PAGE_SIZE - 1)) ||
        (phys & (PAGE_SIZE - 1)) || phys >= phys_top ||
        (user && virt >= (1ULL << 48)) ||
        (!user && virt < 0xFFFF000000000000ULL))
        return -1;
    uint64_t *table = table_at(root);
    table = next_table(table, (virt >> 39) & 0x1ff, user);
    if (!table) return -1;
    table = next_table(table, (virt >> 30) & 0x1ff, user);
    if (!table) return -1;
    table = next_table(table, (virt >> 21) & 0x1ff, user);
    if (!table) return -1;
    uint64_t *leaf = &table[(virt >> 12) & 0x1ff];
    uint64_t attrs = PTE_TABLE | PTE_AF | PTE_SH_INNER | PTE_PXN | PTE_UXN;
    if (*leaf & PTE_VALID) return -1;
    if (user && owned && user_owned_pages >= VMM_USER_OWNED_PAGE_LIMIT)
        return -1;
    if (user) attrs |= writable ? PTE_AP_USER_RW : PTE_AP_USER_RO;
    else if (!writable) attrs |= 2ULL << 6;
    if (user && executable) attrs &= ~PTE_UXN;
    if (device) attrs = (attrs & ~(7ULL << 2)) | (1ULL << 2); /* AttrIdx 1 */
    if (owned) attrs |= PTE_SW_OWNED;
    *leaf = (phys & PTE_ADDR) | attrs;
    if (user && owned) user_owned_pages++;
    return 0;
}

static void unmap_page(uint64_t root, uint64_t virt) {
    uint64_t *table = table_at(root);
    const int shifts[] = {39, 30, 21};
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t entry = table[(virt >> shifts[level]) & 0x1ff];
        if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) return;
        table = table_at(entry & PTE_ADDR);
    }
    uint64_t *leaf = &table[(virt >> 12) & 0x1ff];
    if (*leaf & PTE_SW_OWNED) {
        if (!user_owned_pages)
            kpanic("aarch64 vmm: owned user-page accounting underflow");
        user_owned_pages--;
    }
    *leaf = 0;
}

/* Keep empty page-table pages allocated until the broadcast TLBI has
 * completed, so another CPU cannot walk a table that has been recycled. */
static void unlink_empty_user_tables(uint64_t root, uint64_t start,
                                     uint64_t pages) {
    const int shifts[] = {39, 30, 21};
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t virt = start + i * PAGE_SIZE;
        uint64_t *tables[4] = {table_at(root), 0, 0, 0};
        uint64_t *parents[3];
        unsigned depth = 0;
        for (unsigned level = 0; level < 3; ++level) {
            parents[level] =
                &tables[level][(virt >> shifts[level]) & 0x1ff];
            uint64_t entry = *parents[level];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
                break;
            }
            tables[level + 1] = table_at(entry & PTE_ADDR);
            depth = level + 1;
        }
        if (!depth) continue;

        for (int level = (int)depth; level >= 1; --level) {
            int empty = 1;
            for (int entry = 0; entry < 512; ++entry) {
                if (tables[level][entry] & PTE_VALID) {
                    empty = 0;
                    break;
                }
            }
            if (!empty) break;
            uint64_t frame = *parents[level - 1] & PTE_ADDR;
            *parents[level - 1] = 0;
            if (user_table_reclaim_count >= USER_TABLE_RECLAIM_MAX)
                kpanic("aarch64 vmm: user page-table reclaim list overflow");
            user_table_reclaim[user_table_reclaim_count++] = frame;
        }
    }
}

static void free_reclaimed_user_tables(void) {
    for (uint32_t i = 0; i < user_table_reclaim_count; ++i) {
        pmm_free_frames(user_table_reclaim[i], 1);
        if (!user_table_pages)
            kpanic("aarch64 vmm: user page-table accounting underflow");
        user_table_pages--;
    }
    user_table_reclaim_count = 0;
}

uint64_t vmm_map_mmio_try(uint64_t phys, uint64_t size) {
    uint64_t pbase = phys & ~(PAGE_SIZE - 1);
    uint64_t offset = phys - pbase;
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!size || size > UINT64_MAX - offset) return 0;
    uint64_t raw_span = offset + size;
    if (raw_span > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    uint64_t span = (raw_span + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (pbase >= phys_top || span > phys_top - pbase ||
        span > MMIO_LIMIT - MMIO_BASE) return 0;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    for (uint32_t i = 0; i < mmio_mapping_count; ++i) {
        mmio_mapping_t *mapping = &mmio_mappings[i];
        if (mapping->phys_base == pbase && mapping->span == span) {
            uint64_t result = mapping->virt_base + offset;
            spin_unlock_irqrestore(&vmm_lock, flags);
            return result;
        }
    }
    if (mmio_mapping_count == MMIO_MAPPING_LIMIT || mmio_next > MMIO_LIMIT ||
        span > MMIO_LIMIT - mmio_next) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    uint64_t virt = mmio_next;
    uint64_t pages = span / PAGE_SIZE;
    uint64_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        uint64_t off = mapped * PAGE_SIZE;
        if (map_page(kernel_ttbr1, virt + off, pbase + off,
                     0, 1, 1, 0, 0) != 0) break;
    }
    if (mapped != pages) {
        for (uint64_t i = 0; i < mapped; ++i)
            unmap_page(kernel_ttbr1, virt + i * PAGE_SIZE);
        tlb_invalidate_all();
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    tlb_invalidate_all();
    mmio_next += span;
    mmio_mappings[mmio_mapping_count++] = (mmio_mapping_t){
        .phys_base = pbase,
        .span = span,
        .virt_base = virt,
    };
    spin_unlock_irqrestore(&vmm_lock, flags);
    return virt + offset;
}

uint64_t vmm_map_mmio(uint64_t phys, uint64_t size) {
    uint64_t virtual_address = vmm_map_mmio_try(phys, size);
    if (!virtual_address)
        kpanic("aarch64 vmm: unable to map MMIO range %p+%lu",
               (void *)phys, size);
    return virtual_address;
}

void *vmm_kernel_stack_alloc(uint64_t size) {
    if (!size || (size & (PAGE_SIZE - 1)) ||
        size / PAGE_SIZE > KERNEL_STACK_MAX_PAGES) return 0;
    uint64_t pages = size / PAGE_SIZE;
    uint64_t phys = pmm_alloc_frames(pages);
    if (!phys) return 0;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint32_t slot = KERNEL_STACK_SLOT_COUNT;
    for (uint32_t i = 0; i < KERNEL_STACK_SLOT_COUNT; ++i) {
        if (!kernel_stack_slots[i]) {
            slot = i;
            kernel_stack_slots[i] = (uint8_t)pages;
            break;
        }
    }
    if (slot == KERNEL_STACK_SLOT_COUNT) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        pmm_free_frames(phys, pages);
        return 0;
    }

    uint64_t virt = KERNEL_STACK_BASE +
        ((uint64_t)slot * KERNEL_STACK_SLOT_PAGES + 1) * PAGE_SIZE;
    uint64_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        if (map_page(kernel_ttbr1, virt + mapped * PAGE_SIZE,
                     phys + mapped * PAGE_SIZE, 0, 1, 0, 0, 0) != 0)
            break;
    }
    if (mapped != pages) {
        for (uint64_t i = 0; i < mapped; ++i)
            unmap_page(kernel_ttbr1, virt + i * PAGE_SIZE);
        tlb_invalidate_all();
        kernel_stack_slots[slot] = 0;
        spin_unlock_irqrestore(&vmm_lock, flags);
        pmm_free_frames(phys, pages);
        return 0;
    }
    tlb_invalidate_all();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return (void *)virt;
}

void vmm_kernel_stack_free(void *base, uint64_t size) {
    uint64_t virt = (uint64_t)base;
    if (!base || !size || (size & (PAGE_SIZE - 1)) ||
        size / PAGE_SIZE > KERNEL_STACK_MAX_PAGES ||
        virt < KERNEL_STACK_BASE + PAGE_SIZE)
        kpanic("aarch64 vmm: invalid kernel stack release");
    uint64_t offset = virt - KERNEL_STACK_BASE;
    uint64_t stride = KERNEL_STACK_SLOT_PAGES * PAGE_SIZE;
    if (offset % stride != PAGE_SIZE)
        kpanic("aarch64 vmm: unaligned kernel stack release");
    uint64_t slot = offset / stride;
    if (slot >= KERNEL_STACK_SLOT_COUNT)
        kpanic("aarch64 vmm: kernel stack outside stack arena");
    uint64_t pages = size / PAGE_SIZE;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    if (kernel_stack_slots[slot] != pages)
        kpanic("aarch64 vmm: kernel stack size mismatch or slot already free");
    const unsigned shifts[] = {39, 30, 21};
    uint64_t *table = table_at(kernel_ttbr1);
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t entry = table[(virt >> shifts[level]) & 0x1ff];
        if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE)
            kpanic("aarch64 vmm: missing kernel stack table");
        table = table_at(entry & PTE_ADDR);
    }
    uint64_t phys = table[(virt >> 12) & 0x1ff] & PTE_ADDR;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *leaf_table = table_at(kernel_ttbr1);
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t entry = leaf_table[(va >> shifts[level]) & 0x1ff];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE)
                kpanic("aarch64 vmm: missing kernel stack table");
            leaf_table = table_at(entry & PTE_ADDR);
        }
        uint64_t leaf = leaf_table[(va >> 12) & 0x1ff];
        if (!(leaf & PTE_VALID) || (leaf & PTE_ADDR) != phys + i * PAGE_SIZE ||
            (leaf & (PTE_PXN | PTE_UXN)) != (PTE_PXN | PTE_UXN) ||
            (leaf & (3ULL << 6)) != 0)
            kpanic("aarch64 vmm: corrupt kernel stack mapping");
        unmap_page(kernel_ttbr1, va);
    }
    tlb_invalidate_all();
    kernel_stack_slots[slot] = 0;
    spin_unlock_irqrestore(&vmm_lock, flags);
    pmm_free_frames(phys, pages);
}

void vmm_kernel_stack_invalidate_local(void *base, uint64_t size) {
    uint64_t virt = (uint64_t)base;
    if (!base || virt < KERNEL_STACK_BASE + PAGE_SIZE) return;
    uint64_t offset = virt - KERNEL_STACK_BASE;
    uint64_t stride = KERNEL_STACK_SLOT_PAGES * PAGE_SIZE;
    if (offset % stride != PAGE_SIZE || !size ||
        (size & (PAGE_SIZE - 1)) || size / PAGE_SIZE > KERNEL_STACK_MAX_PAGES)
        return; /* Static per-CPU bootstrap/idle stacks are not in this arena. */
    __asm__ volatile("dsb ishst" ::: "memory");
    for (uint64_t i = 0; i < size / PAGE_SIZE; ++i) {
        uint64_t operand = (virt + i * PAGE_SIZE) >> 12;
        __asm__ volatile("tlbi vae1, %0" :: "r"(operand) : "memory");
    }
    __asm__ volatile("dsb ish\n\tisb" ::: "memory");
}

int vmm_kernel_stack_guard_fault(void *base, uint64_t size,
                                 uint64_t address) {
    uint64_t virt = (uint64_t)base;
    if (!base || !size || (size & (PAGE_SIZE - 1)) ||
        size / PAGE_SIZE > KERNEL_STACK_MAX_PAGES ||
        virt < KERNEL_STACK_BASE + PAGE_SIZE) return 0;
    uint64_t offset = virt - KERNEL_STACK_BASE;
    uint64_t stride = KERNEL_STACK_SLOT_PAGES * PAGE_SIZE;
    if (offset % stride != PAGE_SIZE || offset / stride >= KERNEL_STACK_SLOT_COUNT)
        return 0;
    return address >= virt - PAGE_SIZE && address < virt;
}

uint64_t vmm_kernel_pml4(void) { return kernel_ttbr0; }

uint64_t vmm_create_addrspace(void) {
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t root = alloc_user_table_frame();
    if (!root) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return root;
}

static int user_page_mapped(uint64_t root, uint64_t va) {
    uint64_t *table = table_at(root);
    const unsigned shifts[] = {39, 30, 21, 12};
    for (unsigned i = 0; i < 4; ++i) {
        uint64_t e = table[(va >> shifts[i]) & 0x1ff];
        if ((e & PTE_VALID) == 0) return 0;
        if (i == 3) return 1;
        if ((e & 3) != PTE_TABLE) return 1;
        table = table_at(e & PTE_ADDR);
    }
    return 0;
}

static int map_user_range(uint64_t root, uint64_t virt, uint64_t phys,
                          uint64_t pages, int writable, int executable,
                          int owned, int device) {
    const uint64_t user_top = 1ULL << 48;
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!root || root == kernel_ttbr0 || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) ||
        (phys & (PAGE_SIZE - 1)) || virt >= user_top ||
        pages > (user_top - virt) / PAGE_SIZE ||
        pages > USER_MAPPING_MAX_PAGES || phys >= phys_top ||
        pages > (phys_top - phys) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(root, virt + i * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    if (owned &&
        (user_owned_pages > VMM_USER_OWNED_PAGE_LIMIT ||
         pages > VMM_USER_OWNED_PAGE_LIMIT - user_owned_pages)) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    if (executable) sync_executable_range(phys, pages);
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        if (map_page(root, va, phys + i * PAGE_SIZE, 1, writable, device,
                     owned, executable) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page(root, virt + j * PAGE_SIZE);
            unlink_empty_user_tables(root, virt, i + 1);
            tlb_invalidate_all();
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    tlb_invalidate_all();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_map_user_range(uint64_t root, uint64_t virt, uint64_t phys,
                       uint64_t pages, int writable) {
    return map_user_range(root, virt, phys, pages, writable, 0, 0, 0);
}

int vmm_map_user_pages(uint64_t root, uint64_t virt,
                       const uint64_t *phys_pages, uint64_t pages,
                       int writable, int executable) {
    const uint64_t user_top = 1ULL << 48;
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!root || root == kernel_ttbr0 || !phys_pages || !pages ||
        virt < PAGE_SIZE || (virt & (PAGE_SIZE - 1)) ||
        virt >= user_top || pages > USER_MAPPING_MAX_PAGES ||
        pages > (user_top - virt) / PAGE_SIZE ||
        (writable && executable)) return -1;
    for (uint64_t i = 0; i < pages; ++i)
        if ((phys_pages[i] & (PAGE_SIZE - 1)) || phys_pages[i] >= phys_top)
            return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(root, virt + i * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i) {
        if (map_page(root, virt + i * PAGE_SIZE, phys_pages[i], 1,
                     writable, 0, 0, executable) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page(root, virt + j * PAGE_SIZE);
            unlink_empty_user_tables(root, virt, i + 1);
            tlb_invalidate_all();
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    tlb_invalidate_all();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_map_user_exec_range(uint64_t root, uint64_t virt, uint64_t phys,
                            uint64_t pages) {
    return map_user_range(root, virt, phys, pages, 0, 1, 0, 0);
}

int vmm_map_user_mmio_range(uint64_t root, uint64_t virt, uint64_t phys,
                            uint64_t pages, int writable) {
    return map_user_range(root, virt, phys, pages, writable, 0, 0, 1);
}

int vmm_map_user_owned(uint64_t root, uint64_t virt, uint64_t phys,
                       int writable) {
    return map_user_range(root, virt, phys, 1, writable, 0, 1, 0);
}

int vmm_map_user_owned_code(uint64_t root, uint64_t virt, uint64_t phys) {
    return map_user_range(root, virt, phys, 1, 0, 1, 1, 0);
}

int vmm_map_user_owned_range(uint64_t root, uint64_t virt, uint64_t phys,
                             uint64_t pages, int writable, int executable) {
    if (writable && executable) return -1;
    return map_user_range(root, virt, phys, pages, writable, executable, 1, 0);
}

int vmm_map_user_owned_pages(uint64_t root, uint64_t virt,
                             const uint64_t *phys_pages, uint64_t pages,
                             int writable, int executable) {
    const uint64_t user_top = 1ULL << 48;
    const uint64_t phys_top = PTE_ADDR + PAGE_SIZE;
    if (!root || root == kernel_ttbr0 || !phys_pages || !pages ||
        virt < PAGE_SIZE || (virt & (PAGE_SIZE - 1)) ||
        virt >= user_top || pages > (user_top - virt) / PAGE_SIZE ||
        pages > USER_MAPPING_MAX_PAGES || (writable && executable)) return -1;
    for (uint64_t i = 0; i < pages; ++i)
        if ((phys_pages[i] & (PAGE_SIZE - 1)) || phys_pages[i] >= phys_top)
            return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(root, virt + i * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    if (user_owned_pages > VMM_USER_OWNED_PAGE_LIMIT ||
        pages > VMM_USER_OWNED_PAGE_LIMIT - user_owned_pages) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    if (executable)
        for (uint64_t i = 0; i < pages; ++i)
            sync_executable_range(phys_pages[i], 1);
    for (uint64_t i = 0; i < pages; ++i) {
        if (map_page(root, virt + i * PAGE_SIZE, phys_pages[i], 1,
                     writable, 0, 1, executable) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page(root, virt + j * PAGE_SIZE);
            unlink_empty_user_tables(root, virt, i + 1);
            tlb_invalidate_all();
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    tlb_invalidate_all();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

static int protect_user_range(uint64_t root, uint64_t virt, uint64_t pages,
                              int writable, int executable,
                              int user_accessible, int allow_linux_rwx) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= user_top ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (user_top - virt) / PAGE_SIZE ||
        (writable && executable && !allow_linux_rwx)) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(root);
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t entry = table[(va >> (39 - level * 9)) & 0x1ff];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & PTE_ADDR);
        }
        uint64_t leaf = table[(va >> 12) & 0x1ff];
        uint64_t ap = (leaf >> 6) & 3;
        /* Protection applies to any user leaf. Ownership controls who frees
         * the physical frame, not who may change this address-space mapping. */
        if (!(leaf & PTE_VALID) || (ap != 0 && ap != 1 && ap != 3)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        if (executable) sync_executable_range(leaf & PTE_ADDR, 1);
    }
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(root);
        for (unsigned level = 0; level < 3; ++level)
            table = table_at(table[(va >> (39 - level * 9)) & 0x1ff] &
                             PTE_ADDR);
        uint64_t *leaf = &table[(va >> 12) & 0x1ff];
        *leaf &= ~((3ULL << 6) | PTE_UXN);
        if (user_accessible)
            *leaf |= writable ? PTE_AP_USER_RW : PTE_AP_USER_RO;
        if (!executable) *leaf |= PTE_UXN;
    }
    tlb_invalidate_all();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_protect_user_owned_range(uint64_t root, uint64_t virt, uint64_t pages,
                                 int writable, int executable, int accessible) {
    return protect_user_range(root, virt, pages, writable, executable,
                              accessible, 0);
}

int vmm_protect_linux_user_range(uint64_t root, uint64_t virt, uint64_t pages,
                                  int writable, int executable, int accessible) {
    return protect_user_range(root, virt, pages, writable, executable,
                              accessible, 1);
}

static int user_region_leaf(uint64_t root, uint64_t va, uint64_t *next,
                            unsigned int *prot) {
    uint64_t *table = table_at(root);
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t entry = table[(va >> shift) & 0x1ff];
        uint64_t span = 1ULL << shift;
        *next = (va & ~(span - 1)) + span;
        if ((entry & 3) != PTE_TABLE) return 0;
        if (shift == 12) {
            unsigned int ap = (unsigned int)((entry >> 6) & 3);
            *prot = (ap != 1 && ap != 3) ? 0U :
                1U | (ap == 1 ? 2U : 0U) | (!(entry & PTE_UXN) ? 4U : 0U);
            return 1;
        }
        table = table_at(entry & PTE_ADDR);
    }
    return 0;
}

int vmm_next_user_region(uint64_t root, uint64_t cursor, uint64_t *start,
                         uint64_t *end, unsigned int *protection) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || !start || !end || !protection ||
        cursor >= user_top) return 0;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t next = cursor;
    unsigned int prot = 0, first = 0;
    int found = 0;
    while (cursor < user_top) {
        int present = user_region_leaf(root, cursor, &next, &prot);
        if (found && (!present || prot != first)) break;
        if (present && !found) {
            *start = cursor;
            first = prot;
            found = 1;
        }
        cursor = next;
    }
    if (found) { *end = cursor; *protection = first; }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return found;
}

static uint64_t user_mapped_pages_level(uint64_t *table, int level) {
    uint64_t count = 0;
    for (uint64_t i = 0; i < 512; ++i) {
        uint64_t entry = table[i];
        if ((entry & 3) != PTE_TABLE) continue;
        if (level == 0) {
            count++;
            continue;
        }
        count += user_mapped_pages_level(
            table_at(entry & PTE_ADDR), level - 1);
    }
    return count;
}

uint64_t vmm_user_mapped_pages(uint64_t root) {
    if (!root || root == kernel_ttbr0) return 0;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *root_table = table_at(root);
    uint64_t count = 0;
    for (uint64_t i = 0; i < 256; ++i) {
        uint64_t entry = root_table[i];
        if ((entry & 3) != PTE_TABLE) continue;
        count += user_mapped_pages_level(
            table_at(entry & PTE_ADDR), 2);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return count;
}

static void destroy_user_table(uint64_t table_phys, int level) {
    uint64_t *table = table_at(table_phys);
    for (uint64_t i = 0; i < 512; ++i) {
        uint64_t entry = table[i];
        if ((entry & PTE_VALID) == 0) continue;
        if (level == 1) {
            if (entry & PTE_SW_OWNED) {
                if (!user_owned_pages)
                    kpanic("aarch64 vmm: owned user-page accounting underflow");
                user_owned_pages--;
                pmm_free_user_owned_frame(entry & PTE_ADDR);
            }
        } else {
            if ((entry & 3) != PTE_TABLE)
                kpanic("aarch64 vmm: unexpected user block during destroy");
            destroy_user_table(entry & PTE_ADDR, level - 1);
        }
        table[i] = 0;
    }
    if (!user_table_pages)
        kpanic("aarch64 vmm: user page-table accounting underflow");
    user_table_pages--;
    pmm_free_frames(table_phys, 1);
}

void vmm_destroy_addrspace(uint64_t root) {
    if (!root || root == kernel_ttbr0) return;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *table = table_at(root);
    for (uint64_t i = 0; i < 256; ++i) {
        if (table[i] & PTE_VALID) {
            if ((table[i] & 3) != PTE_TABLE)
                kpanic("aarch64 vmm: unexpected root block during destroy");
            destroy_user_table(table[i] & PTE_ADDR, 3);
            table[i] = 0;
        }
    }
    if (!user_table_pages)
        kpanic("aarch64 vmm: user page-table accounting underflow");
    user_table_pages--;
    pmm_free_frames(root, 1);
    spin_unlock_irqrestore(&vmm_lock, flags);
}

static int user_page_ok(uint64_t root, uint64_t va, int need_write) {
    if (!root) return 0;
    uint64_t *table = table_at(root);
    const unsigned shifts[] = {39, 30, 21, 12};
    for (unsigned i = 0; i < 4; ++i) {
        uint64_t e = table[(va >> shifts[i]) & 0x1ff];
        if ((e & PTE_VALID) == 0) return 0;
        if (i == 3) {
            if ((e & 3) != PTE_TABLE) return 0;
            uint64_t ap = (e >> 6) & 3;
            /* AP=2 is EL1 read-only with no EL0 access. Accept only the two
             * encodings that grant user access: AP=1 (RW) and AP=3 (RO). */
            if ((ap != 1 && ap != 3) || (need_write && ap != 1)) return 0;
            return 1;
        }
        if ((e & 3) != PTE_TABLE) return 0;
        table = table_at(e & PTE_ADDR);
    }
    return 0;
}

int vmm_user_exec_ok(uint64_t root, uint64_t va) {
    if (!root || va >= (1ULL << 48)) return 0;
    uint64_t *table = table_at(root);
    const unsigned shifts[] = {39, 30, 21, 12};
    for (unsigned i = 0; i < 4; ++i) {
        uint64_t e = table[(va >> shifts[i]) & 0x1ff];
        if ((e & PTE_VALID) == 0) return 0;
        if (i == 3) {
            uint64_t ap = (e >> 6) & 3;
            return (e & 3) == PTE_TABLE && (ap == 1 || ap == 3) &&
                   (e & PTE_UXN) == 0;
        }
        if ((e & 3) != PTE_TABLE) return 0;
        table = table_at(e & PTE_ADDR);
    }
    return 0;
}

int vmm_user_range_ok(uint64_t root, uint64_t addr, uint64_t len, int need_write) {
    if (!root) return 0;
    if (!len) return 1;
    if (addr + len < addr || addr >= (1ULL << 48) || addr + len > (1ULL << 48)) return 0;
    uint64_t first = addr & ~(PAGE_SIZE - 1);
    uint64_t last = (addr + len - 1) & ~(PAGE_SIZE - 1);
    for (uint64_t va = first;; va += PAGE_SIZE) {
        if (!user_page_ok(root, va, need_write)) return 0;
        if (va == last) break;
    }
    return 1;
}

int vmm_user_owned_phys(uint64_t root, uint64_t addr, int need_write,
                        uint64_t *phys_out) {
    if (!root || root == kernel_ttbr0 || addr >= (1ULL << 48) || !phys_out)
        return -1;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *table = table_at(root);
    const unsigned shifts[] = {39, 30, 21};
    for (unsigned i = 0; i < 3; ++i) {
        uint64_t entry = table[(addr >> shifts[i]) & 0x1ff];
        if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        table = table_at(entry & PTE_ADDR);
    }
    uint64_t leaf = table[(addr >> 12) & 0x1ff];
    uint64_t ap = (leaf >> 6) & 3;
    if (!(leaf & PTE_VALID) || (leaf & 3) != PTE_TABLE ||
        (ap != 0 && ap != 1 && ap != 3) ||
        !(leaf & PTE_SW_OWNED) || (need_write && ap != 1)) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    *phys_out = (leaf & PTE_ADDR) | (addr & (PAGE_SIZE - 1));
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_copy_user_owned_bytes(uint64_t root, uint64_t dst, uint64_t src,
                              uint64_t length) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || dst >= user_top || src >= user_top ||
        length > user_top - dst || length > user_top - src)
        return -1;
    uint64_t copied = 0;
    while (copied < length) {
        uint64_t dst_va = dst + copied;
        uint64_t src_va = src + copied;
        uint64_t amount = PAGE_SIZE - (dst_va & (PAGE_SIZE - 1));
        uint64_t src_remaining = PAGE_SIZE - (src_va & (PAGE_SIZE - 1));
        if (amount > src_remaining) amount = src_remaining;
        if (amount > length - copied) amount = length - copied;
        uint64_t dst_phys = 0, src_phys = 0;
        if (vmm_user_owned_phys(root, dst_va, 0, &dst_phys) != 0 ||
            vmm_user_owned_phys(root, src_va, 0, &src_phys) != 0)
            return -1;
        memmove((void *)pmm_phys_to_virt(dst_phys),
                (const void *)pmm_phys_to_virt(src_phys), (size_t)amount);
        copied += amount;
    }
    return 0;
}

int vmm_unmap_user_range(uint64_t root, uint64_t virt, uint64_t pages) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= user_top ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (user_top - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(root);
        int valid_path = 1;
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t entry = table[(va >> (39 - level * 9)) & 0x1ff];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
                valid_path = 0;
                break;
            }
            table = table_at(entry & PTE_ADDR);
        }
        if (!valid_path) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        uint64_t leaf = table[(va >> 12) & 0x1ff];
        uint64_t ap = (leaf >> 6) & 3;
        /* AP=0 is a tracked PROT_NONE page. Keep it unmap-able while still
         * rejecting invalid and kernel-only AP=2 leaves. */
        if (!(leaf & PTE_VALID) || (ap != 0 && ap != 1 && ap != 3) ||
            (leaf & PTE_SW_OWNED)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page(root, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(root, virt, pages);
    tlb_invalidate_all();
    free_reclaimed_user_tables();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_unmap_user_owned_range(uint64_t root, uint64_t virt,
                               uint64_t pages) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= user_top ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (user_top - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    uint64_t phys_base = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(root);
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t entry = table[(va >> (39 - level * 9)) & 0x1ff];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & PTE_ADDR);
        }
        uint64_t leaf = table[(va >> 12) & 0x1ff];
        uint64_t phys = leaf & PTE_ADDR;
        uint64_t ap = (leaf >> 6) & 3;
        /* AP=0 is a user-owned page protected with Linux PROT_NONE. The
         * ownership bit and contiguous backing still permit safe revocation. */
        if (!(leaf & PTE_VALID) || (ap != 0 && ap != 1 && ap != 3) ||
            !(leaf & PTE_SW_OWNED) ||
            (i && (phys_base > UINT64_MAX - i * PAGE_SIZE ||
                   phys != phys_base + i * PAGE_SIZE))) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        if (!i) phys_base = phys;
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page(root, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(root, virt, pages);
    tlb_invalidate_all();
    free_reclaimed_user_tables();
    spin_unlock_irqrestore(&vmm_lock, flags);
    pmm_free_frames(phys_base, pages);
    return 0;
}

int vmm_unmap_user_owned_pages(uint64_t root, uint64_t virt,
                               uint64_t pages) {
    const uint64_t user_top = 1ULL << 48;
    if (!root || root == kernel_ttbr0 || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= user_top ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (user_top - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(root);
        for (unsigned level = 0; level < 3; ++level) {
            uint64_t entry = table[(va >> (39 - level * 9)) & 0x1ff];
            if (!(entry & PTE_VALID) || (entry & 3) != PTE_TABLE) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & PTE_ADDR);
        }
        uint64_t leaf = table[(va >> 12) & 0x1ff];
        uint64_t ap = (leaf >> 6) & 3;
        if (!(leaf & PTE_VALID) || (ap != 0 && ap != 1 && ap != 3) ||
            !(leaf & PTE_SW_OWNED)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        user_unmap_frames[i] = leaf & PTE_ADDR;
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page(root, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(root, virt, pages);
    tlb_invalidate_all();
    free_reclaimed_user_tables();
    for (uint64_t i = 0; i < pages; ++i)
        pmm_free_user_owned_frame(user_unmap_frames[i]);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}
