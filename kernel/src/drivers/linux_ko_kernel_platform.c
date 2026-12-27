#include "linux_ko_kernel_platform.h"

#include "../kprintf.h"
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../smp.h"

#include <stdint.h>

/* Single-slot, single-CPU kernel-module mapping arena for stage 1.
 * Cross-CPU TLB shootdown, module address randomization, and reclamation of
 * the page-table pages created for the arena are intentionally not part of
 * this test-only step. */

static uint64_t platform_base;
static uint64_t platform_phys;
static uint64_t platform_pages;
static int platform_active;

static int platform_reserve(uint64_t pages, uint64_t *base_out,
                            void *context) {
    uint64_t phys;
    (void)context;
    if (!base_out || !pages || pages > LINUX_KO_KERNEL_MAX_PAGES ||
        platform_active || smp_cpu_count() != 1)
        return -1;
    phys = pmm_alloc_frames(pages);
    if (!phys) {
        kprintf("linux-ko-kernel: reserve FAILED: no contiguous frames (%lu pages)\n",
                pages);
        return -1;
    }
    if (vmm_map_kernel_module_range(VMM_KERNEL_MODULE_BASE, phys, pages) != 0) {
        kprintf("linux-ko-kernel: reserve FAILED: VMM map (%lu pages, phys=%lx)\n",
                pages, phys);
        pmm_free_frames(phys, pages);
        return -1;
    }
    platform_base = VMM_KERNEL_MODULE_BASE;
    platform_phys = phys;
    platform_pages = pages;
    platform_active = 1;
    *base_out = platform_base;
    return 0;
}

static int platform_protect(uint64_t base, uint64_t page_offset,
                            uint64_t pages, int writable, int executable,
                            void *context) {
    (void)context;
    if (!platform_active || base != platform_base || !pages ||
        page_offset > platform_pages ||
        pages > platform_pages - page_offset) {
        kprintf("linux-ko-kernel: protect FAILED: argument/range (base=%lx offset=%lu pages=%lu)\n",
                base, page_offset, pages);
        return -1;
    }
    if (vmm_protect_kernel_module_range(
            base + page_offset * PAGE_SIZE, pages, writable, executable) != 0) {
        kprintf("linux-ko-kernel: protect FAILED: VMM (base=%lx offset=%lu pages=%lu w=%d x=%d)\n",
                base, page_offset, pages, writable, executable);
        return -1;
    }
    return 0;
}

static void platform_release(uint64_t base, uint64_t pages, void *context) {
    (void)context;
    if (!platform_active || base != platform_base || pages != platform_pages)
        return;
    if (vmm_unmap_kernel_module_range(base, pages) != 0) {
        /* Keep the physical frames and slot busy rather than freeing memory
         * that a stale translation could still reference. */
        kprintf("linux-ko-kernel: unmap failed; retaining module pages\n");
        return;
    }
    pmm_free_frames(platform_phys, pages);
    platform_base = 0;
    platform_phys = 0;
    platform_pages = 0;
    platform_active = 0;
}

int linux_ko_kernel_platform_memory(linux_ko_kernel_memory_t *memory_out) {
    if (!memory_out) return -1;
    memory_out->reserve = platform_reserve;
    memory_out->protect = platform_protect;
    memory_out->release = platform_release;
    memory_out->context = 0;
    return 0;
}
