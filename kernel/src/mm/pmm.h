#ifndef KERNEL_PMM_H
#define KERNEL_PMM_H

#include <stdint.h>

#include "../../limine.h"

#define PAGE_SIZE 4096ULL

/* Physical frame allocator: bitmap over all usable physical memory.
 * Returns physical addresses; 0 means failure (page 0 is never free). */

void pmm_init(uint64_t hhdm_offset, struct limine_memmap_response *memmap);

uint64_t pmm_alloc_frame(void);
uint64_t pmm_alloc_frames(uint64_t count);
/* Allocate zero-filled user/driver-controlled backing while preserving the
 * kernel reserve. No caller may expose recycled physical contents to EL0. */
uint64_t pmm_alloc_user_frames(uint64_t count);
/* Allocate zero-filled contiguous user frames whose first page is aligned to
 * `alignment_pages`, while preserving the kernel reserve. */
uint64_t pmm_alloc_user_frames_aligned(uint64_t count,
                                       uint64_t alignment_pages);
void pmm_free_frames(uint64_t phys, uint64_t count);
/* Release one frame owned by a user mapping, splitting its original
 * contiguous allocation metadata when necessary. */
void pmm_free_user_owned_frame(uint64_t phys);

/* Snapshot usable-RAM page counts; excludes address-space holes and reserved
 * non-usable regions. `used` includes kernel, firmware, and reserved pages. */
void pmm_stats(uint64_t *used, uint64_t *total);
uint64_t pmm_phys_to_virt(uint64_t phys);
/* Convert a Limine HHDM pointer back to physical space only when the full
 * span belongs to memory described by the boot memory map. */
int pmm_hhdm_virt_to_phys(uint64_t virt, uint64_t size, uint64_t *phys_out);
/* Register a Limine-described framebuffer region before PMM allocations begin.
 * This reserves any framebuffer pages reported inside usable RAM. */
int pmm_register_framebuffer_region(uint64_t phys, uint64_t pages);
/* Reserve page-rounded backing for a framebuffer while keeping a partial last
 * page kernel-only. framebuffer_phys/bytes describe the exact firmware range. */
int pmm_register_kernel_framebuffer_region(uint64_t phys, uint64_t pages,
                                          uint64_t framebuffer_phys,
                                          uint64_t framebuffer_bytes);
void pmm_log_framebuffer_memmap(uint64_t phys, uint64_t pages);
void pmm_log_phys_range_memmap(uint64_t phys, uint64_t pages);
/* Detailed failure codes returned by pmm_register_framebuffer_region. */
#define PMM_FRAMEBUFFER_REGISTER_INVALID (-1)
#define PMM_FRAMEBUFFER_REGISTER_LATE (-2)
#define PMM_FRAMEBUFFER_REGISTER_CONFLICT (-3)
#define PMM_FRAMEBUFFER_REGISTER_CAPACITY (-4)
#define PMM_FRAMEBUFFER_REGISTER_MEMMAP (-5)
#define PMM_FRAMEBUFFER_REGISTER_BUSY (-6)
/* True only when every page is wholly in a RESERVED region and no other
 * memory-map type overlaps it. Excludes RAM, ACPI, modules, firmware-mapped
 * pages, and other reserved subtypes. */
int pmm_phys_range_is_reserved(uint64_t phys, uint64_t pages);
/* True only when every page is covered by Limine framebuffer memory and no
 * non-framebuffer memory-map entry overlaps it. */
int pmm_phys_range_is_framebuffer(uint64_t phys, uint64_t pages);
int pmm_phys_range_is_kernel_framebuffer(uint64_t phys, uint64_t pages,
                                         uint64_t framebuffer_phys,
                                         uint64_t framebuffer_bytes);
/* Accept platform-described device MMIO in RESERVED regions or unmapped
 * physical holes, but reject overlap with usable, ACPI, module, kernel,
 * framebuffer, or mapped-reserved entries. The caller must validate the
 * source description and protect the range before exposing it. */
int pmm_phys_range_is_device_mmio(uint64_t phys, uint64_t pages);
/* Also accepts Limine RESERVED_MAPPED for firmware runtime/RMRR ranges. */
int pmm_phys_range_is_reserved_or_mapped(uint64_t phys, uint64_t pages);
/* ACPI reclaimable/NVS memory, excluding generic reserved device ranges. */
int pmm_phys_range_is_acpi_memory(uint64_t phys, uint64_t pages);
/* Validate memory-mapped firmware tables/registers: reserved, ACPI reclaimable,
 * ACPI NVS, or explicitly mapped-reserved pages only. */
int pmm_phys_range_is_firmware(uint64_t phys, uint64_t pages);

#endif
