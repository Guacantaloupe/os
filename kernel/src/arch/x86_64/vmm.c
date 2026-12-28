#include "../../mm/vmm.h"

#include "../../kprintf.h"
#include "../../io.h"
#include "../../sync.h"
#include "../../mm/pmm.h"
#include "../../smp.h"
#include "../../string.h"

static spinlock_t vmm_lock = SPINLOCK_INIT;

#define ENTRY_PRESENT (1ULL << 0)
#define ENTRY_WRITABLE (1ULL << 1)
#define ENTRY_USER (1ULL << 2)
#define ENTRY_LARGE (1ULL << 7)
#define ENTRY_WRITE_THROUGH (1ULL << 3)
#define ENTRY_CACHE_DISABLE (1ULL << 4)
#define ENTRY_MMIO_FLAGS (ENTRY_WRITE_THROUGH | ENTRY_CACHE_DISABLE)
#define ENTRY_OWNED (1ULL << 9) /* software: leaf frame owned by address space */
#define ENTRY_COW (1ULL << 10) /* software: private file leaf still aliases file */
#define ENTRY_CAN_WRITE (1ULL << 11) /* software: logical mapping permits writes */
#define ENTRY_NO_EXECUTE (1ULL << 63)
#define ADDR_MASK 0x000FFFFFFFFFF000ULL
#define IA32_EFER 0xC0000080
#define EFER_NXE (1ULL << 11)
#define USER_MAPPING_MAX_PAGES 131072U
#define USER_TABLE_RECLAIM_MAX (USER_MAPPING_MAX_PAGES * 3U)
#define KERNEL_STACK_SLOT_COUNT VMM_KERNEL_STACK_SLOT_COUNT
#define KERNEL_STACK_MAX_PAGES VMM_KERNEL_STACK_MAX_PAGES
#define KERNEL_STACK_SLOT_PAGES (KERNEL_STACK_MAX_PAGES + 1U)
#define KERNEL_STACK_BASE 0xFFFFFF8000000000ULL

/* Device MMIO mappings live here, far from the HHDM and the kernel image. */
#define MMIO_BASE 0xFFFFA00000000000ULL
#define MMIO_LIMIT (MMIO_BASE + 0x1000000000ULL)
#define MMIO_MAPPING_LIMIT 2048U

typedef struct {
    uint64_t phys_base;
    uint64_t span;
    uint64_t virt_base;
    uint8_t writable;
} mmio_mapping_t;

static uint64_t pml4_phys;
static uint64_t mmio_next = MMIO_BASE;
static mmio_mapping_t mmio_mappings[MMIO_MAPPING_LIMIT];
static uint32_t mmio_mapping_count;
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
static uint8_t kernel_stack_slots[KERNEL_STACK_SLOT_COUNT];
/* Protected by vmm_lock. Parent entries are detached before shootdown; these
 * frames remain allocated until every CPU has invalidated the old walk. */
static uint64_t user_table_reclaim[USER_TABLE_RECLAIM_MAX];
static uint32_t user_table_reclaim_count;
/* Physical leaves staged until remote CPUs acknowledge unmapping. */
static uint64_t user_unmap_frames[USER_MAPPING_MAX_PAGES];

static uint64_t *table_at(uint64_t phys) {
    return (uint64_t *)pmm_phys_to_virt(phys);
}

void vmm_cpu_init(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~((1ULL << 2) | (1ULL << 3)); /* clear EM and TS */
    cr0 |= (1ULL << 1) | (1ULL << 5) | (1ULL << 16); /* MP, NE, WP */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0) : "memory");

    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : "c"(0) : "memory");
    const uint32_t required_fp = (1U << 24) | (1U << 25) | (1U << 26);
    if ((edx & required_fp) != required_fp)
        kpanic("CPU lacks x86-64 FXSAVE/SSE2 state support");
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 &= ~((1ULL << 16) | (1ULL << 18) | (1ULL << 20) | (1ULL << 21));
    cr4 |= (1ULL << 9) | (1ULL << 10); /* OSFXSR and OSXMMEXCPT */
    /* FSGSBASE and OSXSAVE stay off: FS/GS and AVX state are not managed. */

    /* SMEP blocks kernel fetches from user pages; SMAP blocks kernel data
     * access except inside explicit STAC/CLAC user-copy windows. */
    percpu_self()->smap_enabled = 0;
    int enable_smap = 0;
    uint32_t max_leaf = 0;
    __asm__ volatile("cpuid" : "+a"(max_leaf), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : "c"(0) : "memory");
    if (max_leaf >= 7) {
        uint32_t eax = 7;
        __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                         "=d"(edx) : "c"(0) : "memory");
        if (ebx & (1U << 7)) cr4 |= 1ULL << 20;
        if (ebx & (1U << 20)) {
            cr4 |= 1ULL << 21;
            enable_smap = 1;
        }
    }
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
    percpu_self()->smap_enabled = (uint8_t)enable_smap;

    static const uint32_t initial_mxcsr = 0x1F80U;
    __asm__ volatile("fninit\n\tldmxcsr %0" :: "m"(initial_mxcsr)
                     : "memory");

    eax = 0x80000000U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : : "memory");
    if (eax < 0x80000001U) kpanic("cpu lacks extended feature flags");
    eax = 0x80000001U;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx),
                     "=d"(edx) : : "memory");
    if ((edx & (1U << 20)) == 0) kpanic("cpu lacks NX page protection");
    wrmsr(IA32_EFER, rdmsr(IA32_EFER) | EFER_NXE);
}

void vmm_init(void) {
    vmm_cpu_init();
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    pml4_phys = cr3 & ADDR_MASK;
}

int vmm_kernel_virt_to_phys(uint64_t virt, uint64_t *phys_out) {
    if (!phys_out || !pml4_phys ||
        ((virt >> 47) != 0 && (virt >> 47) != 0x1FFFFU)) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *table = table_at(pml4_phys);
    int result = -1;
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FFU];
        if (!(entry & ENTRY_PRESENT) || (entry & ENTRY_USER)) break;

        if ((shift == 30 || shift == 21) && (entry & ENTRY_LARGE)) {
            uint64_t page_mask = shift == 30
                ? 0x000FFFFFC0000000ULL : 0x000FFFFFFFE00000ULL;
            uint64_t offset_mask = (1ULL << shift) - 1ULL;
            *phys_out = (entry & page_mask) | (virt & offset_mask);
            result = 0;
            break;
        }
        if (shift == 12) {
            *phys_out = (entry & ADDR_MASK) | (virt & (PAGE_SIZE - 1ULL));
            result = 0;
            break;
        }
        table = table_at(entry & ADDR_MASK);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return result;
}

static int map_page_in(uint64_t pml4, uint64_t virt, uint64_t phys,
                       uint64_t extra_flags, int user) {
    uint64_t mid_flags = ENTRY_PRESENT | ENTRY_WRITABLE | (user ? ENTRY_USER : 0);
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 21; shift -= 9) {
        uint64_t *e = &table[(virt >> shift) & 0x1FF];
        if (!(*e & ENTRY_PRESENT)) {
            if (user && user_table_pages >= VMM_USER_TABLE_PAGE_LIMIT)
                return -1;
            uint64_t frame = user ? pmm_alloc_user_frames(1) :
                                    pmm_alloc_frame();
            if (frame == 0) return -1;
            if (user) user_table_pages++;
            uint64_t *t = table_at(frame);
            /* User page-table frames arrive zeroed from the PMM. Kernel page
             * tables use the unrestricted allocator and must be cleared here. */
            if (!user)
                for (int i = 0; i < 512; i++) t[i] = 0;
            *e = frame | mid_flags;
        }
        table = table_at(*e & ADDR_MASK);
    }
    uint64_t *entry = &table[(virt >> 12) & 0x1FF];
    if (*entry & ENTRY_PRESENT) return -1;
    if (user && (extra_flags & ENTRY_OWNED) &&
        user_owned_pages >= VMM_USER_OWNED_PAGE_LIMIT) return -1;
    *entry = phys | extra_flags | ENTRY_PRESENT |
             (user ? ENTRY_USER : 0);
    if (user && (extra_flags & ENTRY_OWNED)) user_owned_pages++;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    return 0;
}

static void unmap_page_in(uint64_t pml4, uint64_t virt) {
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT) || (entry & (1ULL << 7))) {
            __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
            return;
        }
        table = table_at(entry & ADDR_MASK);
    }
    uint64_t *leaf = &table[(virt >> 12) & 0x1FF];
    if (*leaf & ENTRY_OWNED) {
        if (!user_owned_pages)
            kpanic("vmm: owned user-page accounting underflow");
        user_owned_pages--;
    }
    *leaf = 0;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

static int kernel_module_range_valid(uint64_t virt, uint64_t pages) {
    if (!pages || (virt & (PAGE_SIZE - 1ULL)) != 0ULL ||
        virt < VMM_KERNEL_MODULE_BASE || virt >= VMM_KERNEL_MODULE_LIMIT)
        return 0;
    if (pages > (VMM_KERNEL_MODULE_LIMIT - virt) / PAGE_SIZE) return 0;
    if (virt > UINT64_MAX - pages * PAGE_SIZE) return 0;
    return 1;
}

/* Walk to the 4 KiB leaf for a kernel-module virtual address. Must hold
 * vmm_lock. Rejects missing and non-leaf entries and a user leaf.
 *
 * Limine's get_next_level() creates every intermediate table with
 * PT_TABLE_FLAGS = VALID | WRITE | USER, including for supervisor-only kernel
 * mappings. x86-64 grants user access only when the U/S bit is set in every
 * entry, so a non-user leaf remains supervisor-only even when its parent
 * tables carry USER. Reject USER only at the leaf; otherwise every kernel
 * mapping created under Limine's parent PML4 entry fails protect/unmap. */
static int kernel_module_leaf_locked(uint64_t virt, uint64_t **leaf_out) {
    uint64_t *table = table_at(pml4_phys);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FFU];
        if (!(entry & ENTRY_PRESENT) || (entry & ENTRY_LARGE))
            return -1;
        table = table_at(entry & ADDR_MASK);
    }
    if (!(table[(virt >> 12) & 0x1FFU] & ENTRY_PRESENT)) return -1;
    if (table[(virt >> 12) & 0x1FFU] & ENTRY_USER) return -1;
    *leaf_out = &table[(virt >> 12) & 0x1FFU];
    return 0;
}

int vmm_map_kernel_module_range(uint64_t virt, uint64_t phys,
                                uint64_t pages) {
    uint64_t flags, mapped = 0;
    if (!pml4_phys || !kernel_module_range_valid(virt, pages) ||
        (phys & (PAGE_SIZE - 1ULL)) != 0ULL ||
        phys > UINT64_MAX - pages * PAGE_SIZE)
        return -1;
    flags = spin_lock_irqsave(&vmm_lock);
    while (mapped < pages) {
        if (map_page_in(pml4_phys, virt + mapped * PAGE_SIZE,
                        phys + mapped * PAGE_SIZE,
                        ENTRY_WRITABLE | ENTRY_NO_EXECUTE, 0) != 0)
            break;
        ++mapped;
    }
    if (mapped != pages) {
        for (uint64_t i = 0; i < mapped; ++i)
            unmap_page_in(pml4_phys, virt + i * PAGE_SIZE);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return mapped == pages ? 0 : -1;
}

int vmm_protect_kernel_module_range(uint64_t virt, uint64_t pages,
                                    int writable, int executable) {
    uint64_t flags;
    int ok = 1;
    if ((writable && executable) || !kernel_module_range_valid(virt, pages))
        return -1;
    flags = spin_lock_irqsave(&vmm_lock);
    /* Validate every leaf before changing any mapping. */
    for (uint64_t i = 0; i < pages && ok; ++i) {
        uint64_t *leaf = 0;
        if (kernel_module_leaf_locked(virt + i * PAGE_SIZE, &leaf) != 0 ||
            (*leaf & ENTRY_OWNED))
            ok = 0;
    }
    for (uint64_t i = 0; i < pages && ok; ++i) {
        uint64_t *leaf = 0;
        if (kernel_module_leaf_locked(virt + i * PAGE_SIZE, &leaf) != 0) {
            ok = 0;
            break;
        }
        if (writable) *leaf |= ENTRY_WRITABLE;
        else *leaf &= ~ENTRY_WRITABLE;
        if (executable) *leaf &= ~ENTRY_NO_EXECUTE;
        else *leaf |= ENTRY_NO_EXECUTE;
        __asm__ volatile("invlpg (%0)" : : "r"(virt + i * PAGE_SIZE)
                         : "memory");
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return ok ? 0 : -1;
}

int vmm_unmap_kernel_module_range(uint64_t virt, uint64_t pages) {
    uint64_t flags;
    int ok = 1;
    if (!pml4_phys || !kernel_module_range_valid(virt, pages)) return -1;
    flags = spin_lock_irqsave(&vmm_lock);
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t *leaf = 0;
        if (kernel_module_leaf_locked(virt + i * PAGE_SIZE, &leaf) != 0 ||
            (*leaf & ENTRY_OWNED)) {
            ok = 0;
            continue;
        }
        unmap_page_in(pml4_phys, virt + i * PAGE_SIZE);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return ok ? 0 : -1;
}

/* Page-table pages cannot be freed until remote CPUs acknowledge the TLB
 * shootdown. They may still be walking those tables after leaf entries have
 * been cleared. */
static void unlink_empty_user_tables(uint64_t pml4, uint64_t start,
                                     uint64_t pages) {
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t virt = start + i * PAGE_SIZE;
        uint64_t *tables[4] = { table_at(pml4), 0, 0, 0 };
        uint64_t *parents[3];
        unsigned depth = 0;
        for (int level = 0; level < 3; ++level) {
            int shift = 39 - level * 9;
            parents[level] =
                &tables[level][(virt >> shift) & 0x1FF];
            uint64_t entry = *parents[level];
            if (!(entry & ENTRY_PRESENT) || (entry & (1ULL << 7))) {
                break;
            }
            tables[level + 1] = table_at(entry & ADDR_MASK);
            depth = (unsigned)level + 1;
        }
        if (!depth) continue;

        for (int level = (int)depth; level >= 1; --level) {
            int empty = 1;
            for (int entry = 0; entry < 512; ++entry) {
                if (tables[level][entry] & ENTRY_PRESENT) {
                    empty = 0;
                    break;
                }
            }
            if (!empty) break;
            uint64_t frame = *parents[level - 1] & ADDR_MASK;
            *parents[level - 1] = 0;
            if (user_table_reclaim_count >= USER_TABLE_RECLAIM_MAX)
                kpanic("vmm: user page-table reclaim list overflow");
            user_table_reclaim[user_table_reclaim_count++] = frame;
        }
    }
}

static void free_reclaimed_user_tables(void) {
    for (uint32_t i = 0; i < user_table_reclaim_count; ++i) {
        pmm_free_frames(user_table_reclaim[i], 1);
        if (!user_table_pages)
            kpanic("vmm: user page-table accounting underflow");
        user_table_pages--;
    }
    user_table_reclaim_count = 0;
}

static uint64_t vmm_map_mmio_try_mode(uint64_t phys, uint64_t size,
                                      int writable) {
    uint64_t phys_base = phys & ~(PAGE_SIZE - 1);
    uint64_t offset = phys - phys_base;
    const uint64_t phys_top = ADDR_MASK + PAGE_SIZE;
    if (!size || size > UINT64_MAX - offset) return 0;
    uint64_t raw_span = offset + size;
    if (raw_span > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    uint64_t span = (raw_span + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (phys_base >= phys_top || span > phys_top - phys_base) return 0;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    for (uint32_t i = 0; i < mmio_mapping_count; ++i) {
        mmio_mapping_t *mapping = &mmio_mappings[i];
        if (mapping->writable != (uint8_t)writable &&
            phys_base < mapping->phys_base + mapping->span &&
            mapping->phys_base < phys_base + span) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return 0;
        }
        if (mapping->phys_base == phys_base && mapping->span == span &&
            mapping->writable == (uint8_t)writable) {
            uint64_t virt = mapping->virt_base + offset;
            spin_unlock_irqrestore(&vmm_lock, flags);
            return virt;
        }
    }
    if (mmio_mapping_count == MMIO_MAPPING_LIMIT ||
        mmio_next > MMIO_LIMIT || span > MMIO_LIMIT - mmio_next) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    uint64_t virt = mmio_next;
    uint64_t pages = span / PAGE_SIZE;
    uint64_t i = 0;
    for (; i < pages; ++i) {
        if (map_page_in(pml4_phys, virt + i * PAGE_SIZE,
                        phys_base + i * PAGE_SIZE,
                        (writable ? ENTRY_WRITABLE : 0U) |
                            ENTRY_WRITE_THROUGH | ENTRY_CACHE_DISABLE |
                            ENTRY_NO_EXECUTE, 0) != 0) {
            for (uint64_t rollback = 0; rollback < i; ++rollback)
                unmap_page_in(pml4_phys,
                              virt + rollback * PAGE_SIZE);
            spin_unlock_irqrestore(&vmm_lock, flags);
            return 0;
        }
    }
    mmio_next += span;
    mmio_mappings[mmio_mapping_count++] = (mmio_mapping_t){
        .phys_base = phys_base,
        .span = span,
        .virt_base = virt,
        .writable = (uint8_t)writable,
    };
    spin_unlock_irqrestore(&vmm_lock, flags);
    return virt + offset;
}

uint64_t vmm_map_mmio_try(uint64_t phys, uint64_t size) {
    return vmm_map_mmio_try_mode(phys, size, 1);
}

uint64_t vmm_map_mmio_readonly_try(uint64_t phys, uint64_t size) {
    return vmm_map_mmio_try_mode(phys, size, 0);
}

uint64_t vmm_map_mmio(uint64_t phys, uint64_t size) {
    uint64_t virtual_address = vmm_map_mmio_try(phys, size);
    if (!virtual_address)
        kpanic("vmm: unable to map MMIO range %p+%lu",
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
        if (map_page_in(pml4_phys, virt + mapped * PAGE_SIZE,
                        phys + mapped * PAGE_SIZE,
                        ENTRY_WRITABLE | ENTRY_NO_EXECUTE, 0) != 0)
            break;
    }
    if (mapped != pages) {
        for (uint64_t i = 0; i < mapped; ++i)
            unmap_page_in(pml4_phys, virt + i * PAGE_SIZE);
        kernel_stack_slots[slot] = 0;
        spin_unlock_irqrestore(&vmm_lock, flags);
        pmm_free_frames(phys, pages);
        return 0;
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return (void *)virt;
}

void vmm_kernel_stack_free(void *base, uint64_t size) {
    uint64_t virt = (uint64_t)base;
    if (!base || !size || (size & (PAGE_SIZE - 1)) ||
        size / PAGE_SIZE > KERNEL_STACK_MAX_PAGES ||
        virt < KERNEL_STACK_BASE + PAGE_SIZE) kpanic("vmm: invalid kernel stack release");
    uint64_t offset = virt - KERNEL_STACK_BASE;
    uint64_t stride = KERNEL_STACK_SLOT_PAGES * PAGE_SIZE;
    if (offset % stride != PAGE_SIZE) kpanic("vmm: unaligned kernel stack release");
    uint64_t slot = offset / stride;
    if (slot >= KERNEL_STACK_SLOT_COUNT)
        kpanic("vmm: kernel stack outside stack arena");
    uint64_t pages = size / PAGE_SIZE;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    if (kernel_stack_slots[slot] != pages)
        kpanic("vmm: kernel stack size mismatch or slot already free");
    uint64_t phys = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t *table = table_at(pml4_phys);
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t va = virt + i * PAGE_SIZE;
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || (entry & (1ULL << 7)))
                kpanic("vmm: missing kernel stack mapping");
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_WRITABLE) ||
            !(leaf & ENTRY_NO_EXECUTE) || (leaf & ENTRY_USER))
            kpanic("vmm: missing kernel stack leaf");
        uint64_t frame = leaf & ADDR_MASK;
        if (i == 0) phys = frame;
        else if (frame != phys + i * PAGE_SIZE)
            kpanic("vmm: noncontiguous kernel stack frames");
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page_in(pml4_phys, virt + i * PAGE_SIZE);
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
    for (uint64_t i = 0; i < size / PAGE_SIZE; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        __asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
    }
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

uint64_t vmm_kernel_pml4(void) {
    return pml4_phys;
}

uint64_t vmm_create_addrspace(void) {
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    if (user_table_pages >= VMM_USER_TABLE_PAGE_LIMIT) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    uint64_t pml4 = pmm_alloc_user_frames(1);
    if (pml4 == 0) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return 0;
    }
    user_table_pages++;
    uint64_t *new_table = table_at(pml4);
    uint64_t *kern = table_at(pml4_phys);
    /* User half (0-255) empty; kernel half (256-511) shared. The kernel
     * image, HHDM and MMIO windows stay valid in every address space. */
    for (int i = 256; i < 512; i++) {
        new_table[i] = kern[i];
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return pml4;
}

#define USER_SPACE_TOP 0x0000800000000000ULL

/* Levels: 3 = PML4, 2 = PDPT, 1 = PD, 0 = PT with page leaves. The caller
 * holds vmm_lock. User-owned leaves are copied into new frames; non-owned
 * leaves (shared file/device mappings) keep their physical frame. Huge
 * leaves are rejected until a Linux caller needs them. */
static int clone_user_table_locked(uint64_t parent_table, uint64_t child_table,
                                   int level) {
    uint64_t *parent = table_at(parent_table);
    uint64_t *child = table_at(child_table);
    uint64_t limit = level == 3 ? 256U : 512U;
    for (uint64_t i = 0; i < limit; ++i) {
        uint64_t entry = parent[i];
        if (!(entry & ENTRY_PRESENT)) continue;
        if (level == 0) {
            if (entry & ENTRY_LARGE) return -1;
            if (entry & ENTRY_OWNED) {
                if (user_owned_pages >= VMM_USER_OWNED_PAGE_LIMIT) return -1;
                uint64_t frame = pmm_alloc_user_frames(1);
                if (!frame) return -1;
                memcpy((void *)pmm_phys_to_virt(frame),
                       (const void *)pmm_phys_to_virt(entry & ADDR_MASK),
                       PAGE_SIZE);
                child[i] = frame | ENTRY_PRESENT |
                           (entry & (ENTRY_USER | ENTRY_WRITABLE |
                                     ENTRY_NO_EXECUTE | ENTRY_OWNED |
                                     ENTRY_MMIO_FLAGS));
                user_owned_pages++;
            } else {
                child[i] = (entry & ~ENTRY_OWNED);
            }
        } else {
            if (!(entry & ENTRY_USER) || (entry & ENTRY_LARGE)) return -1;
            if (user_table_pages >= VMM_USER_TABLE_PAGE_LIMIT) return -1;
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) return -1;
            user_table_pages++;
            child[i] = frame | ENTRY_PRESENT | ENTRY_WRITABLE | ENTRY_USER;
            if (clone_user_table_locked(entry & ADDR_MASK, frame,
                                        level - 1) != 0) return -1;
        }
    }
    return 0;
}

int vmm_clone_user_addrspace(uint64_t parent, uint64_t *child_out) {
    if (!parent || parent == pml4_phys || !child_out) return -1;
    *child_out = 0;
    uint64_t child = vmm_create_addrspace();
    if (!child) return -1;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    int result = clone_user_table_locked(parent, child, 3);
    spin_unlock_irqrestore(&vmm_lock, flags);
    if (result != 0) {
        vmm_destroy_addrspace(child);
        return -1;
    }
    *child_out = child;
    return 0;
}

static int user_page_mapped(uint64_t pml4, uint64_t virt) {
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t e = table[(virt >> shift) & 0x1FF];
        if (!(e & ENTRY_PRESENT)) return 0;
        if (shift == 12 || (e & (1ULL << 7))) return 1;
        table = table_at(e & ADDR_MASK);
    }
    return 0;
}

static int map_user_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                          uint64_t pages, int writable, int executable,
                          int owned, int device) {
    const uint64_t phys_top = ADDR_MASK + PAGE_SIZE;
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) ||
        (phys & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE ||
        phys >= phys_top || pages > (phys_top - phys) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(pml4, virt + i * PAGE_SIZE)) {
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
    for (uint64_t i = 0; i < pages; ++i) {
        if (map_page_in(pml4, virt + i * PAGE_SIZE, phys + i * PAGE_SIZE,
                        (writable ? ENTRY_WRITABLE : 0) |
                            (executable ? 0 : ENTRY_NO_EXECUTE) |
                            (owned ? ENTRY_OWNED : 0) |
                            (device ? ENTRY_MMIO_FLAGS : 0), 1) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page_in(pml4, virt + j * PAGE_SIZE);
            /* A sibling CPU may have loaded one of the partially installed
             * translations while sharing this address space. Do not return
             * the backing object to its caller until every online CPU has
             * discarded translations created before rollback. */
            unlink_empty_user_tables(pml4, virt, i + 1);
            smp_tlb_shootdown_user_range(pml4, virt, i + 1);
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_map_user_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                       uint64_t pages, int writable) {
    return map_user_range(pml4, virt, phys, pages, writable, 0, 0, 0);
}

int vmm_map_user_pages(uint64_t pml4, uint64_t virt,
                       const uint64_t *phys_pages, uint64_t pages,
                       int writable, int executable) {
    const uint64_t phys_top = ADDR_MASK + PAGE_SIZE;
    if (!pml4 || pml4 == pml4_phys || !phys_pages || !pages ||
        virt < PAGE_SIZE || (virt & (PAGE_SIZE - 1)) ||
        virt >= USER_SPACE_TOP || pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE ||
        (writable && executable)) return -1;
    for (uint64_t i = 0; i < pages; ++i)
        if ((phys_pages[i] & (PAGE_SIZE - 1)) || phys_pages[i] >= phys_top)
            return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(pml4, virt + i * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i) {
        if (map_page_in(pml4, virt + i * PAGE_SIZE, phys_pages[i],
                        (writable ? ENTRY_WRITABLE : 0) |
                            (executable ? 0 : ENTRY_NO_EXECUTE), 1) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page_in(pml4, virt + j * PAGE_SIZE);
            unlink_empty_user_tables(pml4, virt, i + 1);
            smp_tlb_shootdown_user_range(pml4, virt, i + 1);
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_map_user_cow_pages(uint64_t pml4, uint64_t virt,
                           const uint64_t *phys_pages, uint64_t pages,
                           int writable, int executable) {
    const uint64_t phys_top = ADDR_MASK + PAGE_SIZE;
    if (!pml4 || pml4 == pml4_phys || !phys_pages || !pages ||
        virt < PAGE_SIZE || (virt & (PAGE_SIZE - 1)) ||
        virt >= USER_SPACE_TOP || pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;
    for (uint64_t i = 0; i < pages; ++i)
        if ((phys_pages[i] & (PAGE_SIZE - 1)) || phys_pages[i] >= phys_top)
            return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        if (user_page_mapped(pml4, virt + i * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i) {
        if (map_page_in(pml4, virt + i * PAGE_SIZE, phys_pages[i],
                        ENTRY_COW | (writable ? ENTRY_CAN_WRITE : 0) |
                            (executable ? 0 : ENTRY_NO_EXECUTE), 1) != 0) {
            for (uint64_t j = 0; j <= i; ++j)
                unmap_page_in(pml4, virt + j * PAGE_SIZE);
            unlink_empty_user_tables(pml4, virt, i + 1);
            smp_tlb_shootdown_user_range(pml4, virt, i + 1);
            free_reclaimed_user_tables();
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_user_cow_page(uint64_t pml4, uint64_t virt) {
    if (!pml4 || pml4 == pml4_phys || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP) return 0;
    uint64_t new_phys = pmm_alloc_user_frames(1);
    if (!new_phys) return 0;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
            (entry & ENTRY_LARGE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            pmm_free_frames(new_phys, 1);
            return 0;
        }
        table = table_at(entry & ADDR_MASK);
    }
    uint64_t *leaf = &table[(virt >> 12) & 0x1FF];
    uint64_t old = *leaf;
    if (!(old & ENTRY_PRESENT) || (old & ENTRY_LARGE) ||
        !(old & ENTRY_USER) || !(old & ENTRY_COW) ||
        !(old & ENTRY_CAN_WRITE) || (old & ENTRY_OWNED) ||
        user_owned_pages >= VMM_USER_OWNED_PAGE_LIMIT) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        pmm_free_frames(new_phys, 1);
        return 0;
    }
    /* The source is a file page-cache frame. The mapping retains the file
     * reference, and unmapping/truncating this range would need vmm_lock, so
     * it stays valid while the copy runs. */
    memcpy((void *)pmm_phys_to_virt(new_phys),
           (const void *)pmm_phys_to_virt(old & ADDR_MASK), PAGE_SIZE);
    *leaf = new_phys | ENTRY_PRESENT | ENTRY_USER | ENTRY_OWNED |
            ENTRY_WRITABLE | (old & (ENTRY_NO_EXECUTE | ENTRY_MMIO_FLAGS));
    user_owned_pages++;
    smp_tlb_shootdown_user_range(pml4, virt, 1);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 1;
}

static int map_user_large_page(uint64_t pml4, uint64_t virt, uint64_t phys,
                               int writable) {
    uint64_t mid_flags = ENTRY_PRESENT | ENTRY_WRITABLE | ENTRY_USER;
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 30; shift -= 9) {
        uint64_t *entry = &table[(virt >> shift) & 0x1FF];
        if (!(*entry & ENTRY_PRESENT)) {
            if (user_table_pages >= VMM_USER_TABLE_PAGE_LIMIT) return -1;
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) return -1;
            user_table_pages++;
            *entry = frame | mid_flags;
        } else if (*entry & ENTRY_LARGE) {
            return -1;
        }
        table = table_at(*entry & ADDR_MASK);
    }
    uint64_t *leaf = &table[(virt >> 21) & 0x1FF];
    if (*leaf & ENTRY_PRESENT) return -1;
    *leaf = (phys & ADDR_MASK) | ENTRY_PRESENT | ENTRY_LARGE |
            ENTRY_USER | (writable ? ENTRY_WRITABLE : 0) |
            ENTRY_NO_EXECUTE;
    return 0;
}

static int clear_user_large_page(uint64_t pml4, uint64_t virt) {
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 30; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT) || (entry & ENTRY_LARGE)) return -1;
        table = table_at(entry & ADDR_MASK);
    }
    uint64_t *leaf = &table[(virt >> 21) & 0x1FF];
    if (!(*leaf & ENTRY_PRESENT) || !(*leaf & ENTRY_LARGE) ||
        !(*leaf & ENTRY_USER) || (*leaf & ENTRY_OWNED)) return -1;
    *leaf = 0;
    return 0;
}

int vmm_map_user_huge_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages, int writable) {
    const uint64_t huge_size = 1ULL << 21;
    const uint64_t huge_pages = huge_size / PAGE_SIZE;
    const uint64_t phys_top = ADDR_MASK + PAGE_SIZE;
    if (!pml4 || pml4 == pml4_phys || !pages ||
        pages > USER_MAPPING_MAX_PAGES || pages % huge_pages ||
        (virt & (huge_size - 1)) || (phys & (huge_size - 1)) ||
        virt < PAGE_SIZE || virt >= USER_SPACE_TOP ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE ||
        phys >= phys_top || pages > (phys_top - phys) / PAGE_SIZE)
        return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t page = 0; page < pages; ++page) {
        if (user_page_mapped(pml4, virt + page * PAGE_SIZE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    uint64_t mapped = 0;
    for (; mapped < pages; mapped += huge_pages) {
        if (map_user_large_page(pml4,
                virt + mapped * PAGE_SIZE,
                phys + mapped * PAGE_SIZE, writable) != 0) break;
    }
    if (mapped != pages) {
        for (uint64_t offset = 0; offset < mapped; offset += huge_pages)
            if (clear_user_large_page(pml4,
                    virt + offset * PAGE_SIZE) != 0)
                kpanic("vmm: huge-page map rollback lost a leaf");
        /* The failed insertion may have allocated empty intermediate tables
         * even when it did not install a leaf. Reclaim that first path too. */
        unlink_empty_user_tables(pml4, virt, mapped + huge_pages);
        smp_tlb_shootdown_user_range(pml4, virt, mapped + huge_pages);
        free_reclaimed_user_tables();
        spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_unmap_user_huge_range(uint64_t pml4, uint64_t virt,
                              uint64_t pages) {
    const uint64_t huge_size = 1ULL << 21;
    const uint64_t huge_pages = huge_size / PAGE_SIZE;
    if (!pml4 || pml4 == pml4_phys || !pages ||
        pages > USER_MAPPING_MAX_PAGES || pages % huge_pages ||
        (virt & (huge_size - 1)) || virt < PAGE_SIZE ||
        virt >= USER_SPACE_TOP ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t offset = 0; offset < pages; offset += huge_pages) {
        uint64_t va = virt + offset * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift >= 30; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || (entry & ENTRY_LARGE) ||
                !(entry & ENTRY_USER)) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t leaf = table[(va >> 21) & 0x1FF];
        if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_LARGE) ||
            !(leaf & ENTRY_USER) || (leaf & ENTRY_OWNED)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t offset = 0; offset < pages; offset += huge_pages)
        if (clear_user_large_page(pml4,
                virt + offset * PAGE_SIZE) != 0)
            kpanic("vmm: validated huge-page range changed under lock");
    unlink_empty_user_tables(pml4, virt, pages);
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    free_reclaimed_user_tables();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_map_user_exec_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages) {
    return map_user_range(pml4, virt, phys, pages, 0, 1, 0, 0);
}

int vmm_map_user_mmio_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages, int writable) {
    return map_user_range(pml4, virt, phys, pages, writable, 0, 0, 1);
}

int vmm_map_user_owned(uint64_t pml4, uint64_t virt, uint64_t phys,
                       int writable) {
    return map_user_range(pml4, virt, phys, 1, writable, 0, 1, 0);
}

int vmm_map_user_owned_code(uint64_t pml4, uint64_t virt, uint64_t phys) {
    return map_user_range(pml4, virt, phys, 1, 0, 1, 1, 0);
}

int vmm_map_user_owned_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                             uint64_t pages, int writable, int executable) {
    if (writable && executable) return -1;
    return map_user_range(pml4, virt, phys, pages, writable, executable, 1, 0);
}

static int protect_user_range(uint64_t pml4, uint64_t virt,
                              uint64_t pages, int writable, int executable,
                              int user_accessible, int allow_linux_rwx) {
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE ||
        (writable && executable && !allow_linux_rwx)) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
                (entry & (1ULL << 7))) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        /* Protection applies to any user leaf. Ownership controls who frees
         * the physical frame, not who may change this address-space mapping. */
        if (!(leaf & ENTRY_PRESENT)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift > 12; shift -= 9)
            table = table_at(table[(va >> shift) & 0x1FF] & ADDR_MASK);
        uint64_t *leaf = &table[(va >> 12) & 0x1FF];
        if (user_accessible) *leaf |= ENTRY_USER;
        else *leaf &= ~ENTRY_USER;
        if (*leaf & ENTRY_COW) {
            /* File-backed private pages become writable only through a COW
             * fault; remember the logical write permission in software. */
            *leaf &= ~ENTRY_WRITABLE;
            if (writable) *leaf |= ENTRY_CAN_WRITE;
            else *leaf &= ~ENTRY_CAN_WRITE;
        } else {
            *leaf &= ~ENTRY_CAN_WRITE;
            if (writable) *leaf |= ENTRY_WRITABLE;
            else *leaf &= ~ENTRY_WRITABLE;
        }
        if (executable) *leaf &= ~ENTRY_NO_EXECUTE;
        else *leaf |= ENTRY_NO_EXECUTE;
    }
    smp_tlb_shootdown_user_range(pml4, virt, pages);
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

int vmm_protect_windows_user_range(uint64_t root, uint64_t virt,
                                   uint64_t pages, int writable,
                                   int executable, int accessible) {
    /* PAGE_EXECUTE_READWRITE is part of the Windows protection contract. The
     * exception stays behind the Win32 syscall; normal image loading keeps
     * its no-W+X invariant. */
    return protect_user_range(root, virt, pages, writable, executable,
                              accessible, 1);
}

/* Return the next leaf or the end of a missing page-table subtree. */
static int user_region_leaf(uint64_t root, uint64_t va, uint64_t *next,
                            unsigned int *prot) {
    uint64_t *table = table_at(root);
    int writable = 1, executable = 1;
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t entry = table[(va >> shift) & 0x1ff];
        uint64_t span = 1ULL << shift;
        *next = (va & ~(span - 1)) + span;
        if (!(entry & ENTRY_PRESENT)) return 0;
        int entry_writable = (entry & ENTRY_WRITABLE) != 0 ||
            ((entry & (ENTRY_COW | ENTRY_CAN_WRITE)) ==
             (ENTRY_COW | ENTRY_CAN_WRITE));
        int entry_executable = (entry & ENTRY_NO_EXECUTE) == 0;
        if (shift == 12 || (entry & ENTRY_LARGE)) {
            *prot = !(entry & ENTRY_USER) ? 0U :
                1U | ((writable && entry_writable) ? 2U : 0U) |
                ((executable && entry_executable) ? 4U : 0U);
            return 1;
        }
        writable &= entry_writable;
        executable &= entry_executable;
        if (!(entry & ENTRY_USER)) return 0;
        table = table_at(entry & ADDR_MASK);
    }
    return 0;
}

int vmm_next_user_region(uint64_t root, uint64_t cursor, uint64_t *start,
                         uint64_t *end, unsigned int *protection) {
    if (!root || root == pml4_phys || !start || !end || !protection ||
        cursor >= USER_SPACE_TOP) return 0;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t next = cursor;
    unsigned int prot = 0, first = 0;
    int found = 0;
    while (cursor < USER_SPACE_TOP) {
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
        if (!(entry & ENTRY_PRESENT)) continue;
        if (level == 2 && (entry & ENTRY_LARGE)) {
            count += 512ULL * 512ULL; /* 1 GiB leaf counts as 4 KiB pages */
            continue;
        }
        if (level == 1 && (entry & ENTRY_LARGE)) {
            count += 512ULL; /* 2 MiB leaf */
            continue;
        }
        if (level == 0) {
            count++;
            continue;
        }
        if (!(entry & ENTRY_USER)) continue;
        count += user_mapped_pages_level(
            table_at(entry & ADDR_MASK), level - 1);
    }
    return count;
}

uint64_t vmm_user_mapped_pages(uint64_t root) {
    if (!root || root == pml4_phys) return 0;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *pml4 = table_at(root);
    uint64_t count = 0;
    for (uint64_t i = 0; i < 256; ++i) {
        uint64_t entry = pml4[i];
        if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER)) continue;
        count += user_mapped_pages_level(
            table_at(entry & ADDR_MASK), 2);
    }
    spin_unlock_irqrestore(&vmm_lock, flags);
    return count;
}

int vmm_query_user_region(uint64_t root, uint64_t address,
                          uint64_t *base, uint64_t *size,
                          unsigned int *protection, int *mapped) {
    if (!root || root == pml4_phys || !base || !size || !protection ||
        !mapped || address >= USER_SPACE_TOP)
        return -1;
    uint64_t previous_end = 0;
    uint64_t cursor = 0;
    while (cursor < USER_SPACE_TOP) {
        uint64_t start = 0, end = 0;
        unsigned int prot = 0;
        if (!vmm_next_user_region(root, cursor, &start, &end, &prot)) {
            if (address < previous_end) return -1;
            *base = previous_end;
            *size = USER_SPACE_TOP - previous_end;
            *protection = 0;
            *mapped = 0;
            return 0;
        }
        if (end <= start || start < cursor) return -1;
        if (address < start) {
            *base = previous_end;
            *size = start - previous_end;
            *protection = 0;
            *mapped = 0;
            return 0;
        }
        if (address < end) {
            *base = start;
            *size = end - start;
            *protection = prot;
            *mapped = 1;
            return 0;
        }
        previous_end = end;
        cursor = end;
    }
    if (address < previous_end) return -1;
    *base = previous_end;
    *size = USER_SPACE_TOP - previous_end;
    *protection = 0;
    *mapped = 0;
    return 0;
}

uint64_t vmm_user_space_top(void) {
    return USER_SPACE_TOP;
}

static int owned_user_phys_locked(uint64_t pml4, uint64_t virt,
                                 uint64_t *phys_out) {
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t entry = table[(virt >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT) || (entry & (1ULL << 7))) return -1;
        table = table_at(entry & ADDR_MASK);
    }
    uint64_t leaf = table[(virt >> 12) & 0x1FF];
    if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_OWNED)) return -1;
    *phys_out = (leaf & ADDR_MASK) | (virt & (PAGE_SIZE - 1));
    return 0;
}

int vmm_copy_user_owned_bytes(uint64_t pml4, uint64_t dst, uint64_t src,
                              uint64_t length) {
    if (!pml4 || pml4 == pml4_phys || dst >= USER_SPACE_TOP ||
        src >= USER_SPACE_TOP || length > USER_SPACE_TOP - dst ||
        length > USER_SPACE_TOP - src)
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
        uint64_t flags = spin_lock_irqsave(&vmm_lock);
        int valid = owned_user_phys_locked(pml4, dst_va, &dst_phys) == 0 &&
                    owned_user_phys_locked(pml4, src_va, &src_phys) == 0;
        spin_unlock_irqrestore(&vmm_lock, flags);
        if (!valid) return -1;
        memmove((void *)pmm_phys_to_virt(dst_phys),
                (const void *)pmm_phys_to_virt(src_phys), (size_t)amount);
        copied += amount;
    }
    return 0;
}

static void destroy_user_table(uint64_t table_phys, int level) {
    uint64_t *table = table_at(table_phys);
    for (uint64_t i = 0; i < 512; ++i) {
        uint64_t entry = table[i];
        if (!(entry & ENTRY_PRESENT)) continue;
        if (level == 1) {
            if (entry & ENTRY_OWNED) {
                if (!user_owned_pages)
                    kpanic("vmm: owned user-page accounting underflow");
                user_owned_pages--;
                pmm_free_user_owned_frame(entry & ADDR_MASK);
            }
        } else if (entry & ENTRY_LARGE) {
            /* 2 MiB leaves alias externally owned MemoryObject frames. */
            if (level != 2 || (entry & ENTRY_OWNED))
                kpanic("vmm: invalid huge user mapping during destroy");
        } else {
            destroy_user_table(entry & ADDR_MASK, level - 1);
        }
        table[i] = 0;
    }
    if (!user_table_pages)
        kpanic("vmm: user page-table accounting underflow");
    user_table_pages--;
    pmm_free_frames(table_phys, 1);
}

void vmm_destroy_addrspace(uint64_t pml4) {
    if (!pml4 || pml4 == pml4_phys) return;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *root = table_at(pml4);
    for (uint64_t i = 0; i < 256; ++i) {
        if (root[i] & ENTRY_PRESENT) {
            destroy_user_table(root[i] & ADDR_MASK, 3);
            root[i] = 0;
        }
    }
    if (!user_table_pages)
        kpanic("vmm: user page-table accounting underflow");
    user_table_pages--;
    pmm_free_frames(pml4, 1);
    spin_unlock_irqrestore(&vmm_lock, flags);
}

static int user_page_ok(uint64_t pml4, uint64_t virt, int need_write) {
    if (!pml4) return 0;
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t e = table[(virt >> shift) & 0x1FF];
        if (!(e & ENTRY_PRESENT) || !(e & ENTRY_USER)) {
            return 0;
        }
        if (need_write && !(e & (ENTRY_WRITABLE | ENTRY_CAN_WRITE))) {
            return 0;
        }
        if (shift == 12) {
            return 1;
        }
        if (e & (1ULL << 7)) { /* huge page: leaf at this level */
            return 1;
        }
        table = table_at(e & ADDR_MASK);
    }
    return 0;
}

static int user_page_exec_ok(uint64_t pml4, uint64_t virt) {
    if (!pml4 || virt >= USER_SPACE_TOP) return 0;
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift >= 12; shift -= 9) {
        uint64_t e = table[(virt >> shift) & 0x1FF];
        if (!(e & ENTRY_PRESENT) || !(e & ENTRY_USER) ||
            (e & ENTRY_NO_EXECUTE)) return 0;
        if (shift == 12 || (e & (1ULL << 7))) return 1;
        table = table_at(e & ADDR_MASK);
    }
    return 0;
}

int vmm_user_exec_ok(uint64_t pml4, uint64_t addr) {
    return user_page_exec_ok(pml4, addr);
}

int vmm_user_range_ok(uint64_t pml4, uint64_t addr, uint64_t len,
                      int need_write) {
    if (!pml4) return 0;
    if (len == 0) {
        return 1;
    }
    if (addr + len < addr || addr >= USER_SPACE_TOP ||
        addr + len > USER_SPACE_TOP) {
        return 0;
    }
    uint64_t first = addr & ~(PAGE_SIZE - 1);
    uint64_t last = (addr + len - 1) & ~(PAGE_SIZE - 1);
    for (uint64_t page = first; page <= last; page += PAGE_SIZE) {
        if (!user_page_ok(pml4, page, need_write)) {
            return 0;
        }
    }
    return 1;
}

int vmm_user_owned_phys(uint64_t pml4, uint64_t addr, int need_write,
                        uint64_t *phys_out) {
    if (!pml4 || pml4 == pml4_phys || addr >= USER_SPACE_TOP || !phys_out)
        return -1;
    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    uint64_t *table = table_at(pml4);
    for (int shift = 39; shift > 12; shift -= 9) {
        uint64_t entry = table[(addr >> shift) & 0x1FF];
        if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
            (need_write && !(entry & ENTRY_WRITABLE)) ||
            (entry & (1ULL << 7))) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        table = table_at(entry & ADDR_MASK);
    }
    uint64_t leaf = table[(addr >> 12) & 0x1FF];
    if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_OWNED) ||
        (need_write && (!(leaf & ENTRY_USER) ||
                        !(leaf & ENTRY_WRITABLE)))) {
        spin_unlock_irqrestore(&vmm_lock, flags);
        return -1;
    }
    *phys_out = (leaf & ADDR_MASK) | (addr & (PAGE_SIZE - 1));
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_unmap_user_range(uint64_t pml4, uint64_t virt, uint64_t pages) {
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        int valid_path = 1;
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
                (entry & (1ULL << 7))) {
                valid_path = 0;
                break;
            }
            table = table_at(entry & ADDR_MASK);
        }
        if (!valid_path) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        /* PROT_NONE clears the leaf USER bit but keeps the leaf installed so
         * mprotect can restore access. The tracked caller owns the VMA; this
         * primitive only verifies that its backing frame is non-owned. */
        if (!(leaf & ENTRY_PRESENT) || (leaf & ENTRY_OWNED)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page_in(pml4, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(pml4, virt, pages);
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    free_reclaimed_user_tables();
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_unmap_user_owned_range(uint64_t pml4, uint64_t virt,
                               uint64_t pages) {
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    uint64_t phys_base = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
                (entry & (1ULL << 7))) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        uint64_t phys = leaf & ADDR_MASK;
        if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_USER) ||
            !(leaf & ENTRY_OWNED) ||
            (i && (phys_base > UINT64_MAX - i * PAGE_SIZE ||
                   phys != phys_base + i * PAGE_SIZE))) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        if (!i) phys_base = phys;
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page_in(pml4, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(pml4, virt, pages);
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    free_reclaimed_user_tables();
    spin_unlock_irqrestore(&vmm_lock, flags);
    pmm_free_frames(phys_base, pages);
    return 0;
}

int vmm_unmap_user_owned_pages(uint64_t pml4, uint64_t virt,
                               uint64_t pages) {
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
                (entry & ENTRY_LARGE)) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        if (!(leaf & ENTRY_PRESENT) || !(leaf & ENTRY_OWNED)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        user_unmap_frames[i] = leaf & ADDR_MASK;
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page_in(pml4, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(pml4, virt, pages);
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    free_reclaimed_user_tables();
    for (uint64_t i = 0; i < pages; ++i)
        pmm_free_user_owned_frame(user_unmap_frames[i]);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

int vmm_unmap_user_file_private_pages(uint64_t pml4, uint64_t virt,
                                      uint64_t pages) {
    if (!pml4 || pml4 == pml4_phys || !pages || virt < PAGE_SIZE ||
        (virt & (PAGE_SIZE - 1)) || virt >= USER_SPACE_TOP ||
        pages > USER_MAPPING_MAX_PAGES ||
        pages > (USER_SPACE_TOP - virt) / PAGE_SIZE) return -1;

    uint64_t flags = spin_lock_irqsave(&vmm_lock);
    user_table_reclaim_count = 0;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t va = virt + i * PAGE_SIZE;
        uint64_t *table = table_at(pml4);
        for (int shift = 39; shift > 12; shift -= 9) {
            uint64_t entry = table[(va >> shift) & 0x1FF];
            if (!(entry & ENTRY_PRESENT) || !(entry & ENTRY_USER) ||
                (entry & ENTRY_LARGE)) {
                spin_unlock_irqrestore(&vmm_lock, flags);
                return -1;
            }
            table = table_at(entry & ADDR_MASK);
        }
        uint64_t leaf = table[(va >> 12) & 0x1FF];
        if (!(leaf & ENTRY_PRESENT) || (leaf & ENTRY_LARGE)) {
            spin_unlock_irqrestore(&vmm_lock, flags);
            return -1;
        }
        user_unmap_frames[i] = (leaf & ENTRY_OWNED)
            ? (leaf & ADDR_MASK) : 0;
    }
    for (uint64_t i = 0; i < pages; ++i)
        unmap_page_in(pml4, virt + i * PAGE_SIZE);
    unlink_empty_user_tables(pml4, virt, pages);
    smp_tlb_shootdown_user_range(pml4, virt, pages);
    free_reclaimed_user_tables();
    for (uint64_t i = 0; i < pages; ++i)
        if (user_unmap_frames[i])
            pmm_free_user_owned_frame(user_unmap_frames[i]);
    spin_unlock_irqrestore(&vmm_lock, flags);
    return 0;
}

void vmm_tlb_invalidate_local(uint64_t pml4, uint64_t virt, uint64_t pages) {
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if ((cr3 & ADDR_MASK) != pml4) return;
    for (uint64_t i = 0; i < pages; ++i)
        __asm__ volatile("invlpg (%0)" : : "r"(virt + i * PAGE_SIZE)
                         : "memory");
}
