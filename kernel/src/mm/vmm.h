#ifndef KERNEL_VMM_H
#define KERNEL_VMM_H

#include <stdint.h>

/* Bound page-table memory consumed by all user address spaces together. */
#define VMM_USER_TABLE_PAGE_LIMIT 4096U
/* Bound user-owned pages across all address spaces together. Keep enough room
 * for large userspace DSOs (Mesa softpipe is >17 MiB) plus process images. */
#if defined(__x86_64__)
#define VMM_USER_OWNED_PAGE_LIMIT 524288U
#elif defined(__aarch64__)
#define VMM_USER_OWNED_PAGE_LIMIT 524288U
#else
#define VMM_USER_OWNED_PAGE_LIMIT 8192U
#endif

/* Virtual slot metadata for 4096 scheduler stacks plus per-CPU stacks.
 * Physical stack pages are allocated lazily as threads are created. */
#define VMM_KERNEL_STACK_SLOT_COUNT 4128U
#define VMM_KERNEL_STACK_MAX_PAGES 16U

/* Minimal VMM: extends the live (Limine-provided) page tables.
 * Device MMIO is mapped uncacheable in a dedicated virtual range. */

void vmm_init(void);
/* Enable per-CPU paging features required by shared page tables. */
void vmm_cpu_init(void);
/* Resolve one supervisor virtual address through the active kernel page
 * tables. User mappings are rejected; the physical address includes the
 * original page offset. Intended for trusted DMA setup code. */
int vmm_kernel_virt_to_phys(uint64_t virt, uint64_t *phys_out);
uint64_t vmm_map_mmio(uint64_t phys, uint64_t size);
/* Bounded, cache-deduplicated device mapping. Returns zero on failure instead
 * of panicking when the range or mapping budget cannot be supported. */
uint64_t vmm_map_mmio_try(uint64_t phys, uint64_t size);
#if defined(__x86_64__)
/* Map device MMIO with supervisor read-only leaf PTEs. This is intended for
 * fixed hardware snapshots such as a live GGTT scan; x86 CR0.WP is enabled. */
uint64_t vmm_map_mmio_readonly_try(uint64_t phys, uint64_t size);
#endif

/* Allocate a supervisor-only kernel stack with an unmapped guard page below
 * it. The requested size must be page-aligned and fit the fixed stack arena. */
void *vmm_kernel_stack_alloc(uint64_t size);
void vmm_kernel_stack_free(void *base, uint64_t size);
/* Invalidate a kernel stack mapping on the current CPU when it is not active. */
void vmm_kernel_stack_invalidate_local(void *base, uint64_t size);
int vmm_kernel_stack_guard_fault(void *base, uint64_t size, uint64_t address);

#if defined(__x86_64__)
/* Trusted kernel-module stage-1 mapping arena. These helpers are only for the
 * single-CPU, trusted-image test loader; they are not exposed to user mode.
 * The range is supervisor-only and lies within +/-2 GiB of the kernel image
 * so x86-64 PC32/PLT32 relocations can reach kernel ABI adapters. */
#define VMM_KERNEL_MODULE_BASE 0xFFFFFFFFC0000000ULL
#define VMM_KERNEL_MODULE_LIMIT (VMM_KERNEL_MODULE_BASE + 0x01000000ULL)
int vmm_map_kernel_module_range(uint64_t virt, uint64_t phys, uint64_t pages);
int vmm_protect_kernel_module_range(uint64_t virt, uint64_t pages,
                                    int writable, int executable);
int vmm_unmap_kernel_module_range(uint64_t virt, uint64_t pages);
#endif

/* Address spaces: a new PML4 sharing the kernel half of the boot address
 * space, with an empty user half. */
uint64_t vmm_kernel_pml4(void);
uint64_t vmm_create_addrspace(void);
#if defined(__x86_64__)
/* Copy a Linux user address space for fork: owned pages get fresh frames,
 * unowned shared leaves (for example MAP_SHARED or framebuffer mappings)
 * stay aliased. Returns 0 on success and stores the new PML4. */
int vmm_clone_user_addrspace(uint64_t parent_pml4, uint64_t *child_pml4_out);
#endif
/* Atomically validate an unmapped user range, then map contiguous frames. */
int vmm_map_user_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                       uint64_t pages, int writable);
/* Map externally owned, noncontiguous physical frames as user pages. */
int vmm_map_user_pages(uint64_t pml4, uint64_t virt,
                       const uint64_t *phys_pages, uint64_t pages,
                       int writable, int executable);
#if defined(__x86_64__)
/* Map file page-cache frames as copy-on-write user pages. The leaf is kept
 * read-only; `writable` records that the logical mapping permits writes so a
 * write fault can acquire a private frame. */
int vmm_map_user_cow_pages(uint64_t pml4, uint64_t virt,
                           const uint64_t *phys_pages, uint64_t pages,
                           int writable, int executable);
/* Resolve a write fault on a private file mapping by copying the current file
 * page into an owned frame and making the leaf writable. Returns 1 when the
 * fault was handled, 0 when the leaf is not an eligible COW page. */
int vmm_user_cow_page(uint64_t pml4, uint64_t virt);
/* Unmap a private file mapping range, freeing only frames that have been
 * copied by COW and leaving file page-cache frames intact. */
int vmm_unmap_user_file_private_pages(uint64_t pml4, uint64_t virt,
                                      uint64_t pages);
/* Map externally owned, contiguous memory with 2 MiB user page leaves. */
int vmm_map_user_huge_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages, int writable);
int vmm_unmap_user_huge_range(uint64_t pml4, uint64_t virt,
                              uint64_t pages);
#endif
/* Map read-only user pages executable; writable+executable is never allowed. */
int vmm_map_user_exec_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages);
/* Map unowned physical device pages as user-accessible device memory. */
int vmm_map_user_mmio_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                            uint64_t pages, int writable);
/* Remove an exact user mapping range without freeing its backing frames. */
int vmm_unmap_user_range(uint64_t pml4, uint64_t virt, uint64_t pages);
/* Invalidate a local translation only when `root` is currently active. */
void vmm_tlb_invalidate_local(uint64_t root, uint64_t virt, uint64_t pages);
/* Map a page frame owned by this address space and reclaim it on destroy. */
int vmm_map_user_owned(uint64_t pml4, uint64_t virt, uint64_t phys,
                       int writable);
/* Owned read-only image page that may execute in user mode. */
int vmm_map_user_owned_code(uint64_t pml4, uint64_t virt, uint64_t phys);
/* Map/unmap one physically contiguous, allocator-owned user range. W+X is
 * rejected. Unmap frees the backing allocation after remote TLB revocation. */
int vmm_map_user_owned_range(uint64_t pml4, uint64_t virt, uint64_t phys,
                             uint64_t pages, int writable, int executable);
#if defined(__aarch64__)
/* Linux anonymous mappings need contiguous virtual pages but may use
 * unrelated allocator-owned physical frames. */
int vmm_map_user_owned_pages(uint64_t pml4, uint64_t virt,
                             const uint64_t *phys_pages, uint64_t pages,
                             int writable, int executable);
/* Synchronize allocator-owned DMA bytes with a noncoherent device. The base is
 * page-aligned; byte ranges are expanded to cache-line boundaries within the
 * owned, page-granular DMA allocation. */
int vmm_dma_cache_sync_range(uint64_t phys, uint64_t byte_offset,
                             uint64_t byte_length, int device_writes,
                             int before_device);
/* Page-granular convenience wrapper for initial map and teardown. */
int vmm_dma_cache_sync(uint64_t phys, uint64_t pages, int device_writes,
                       int before_device);
#endif
int vmm_protect_user_owned_range(uint64_t pml4, uint64_t virt,
                                 uint64_t pages, int writable,
                                 int executable, int user_accessible);
/* Linux mmap/mprotect permits writable executable user pages. Keep this
 * exception separate from the kernel's default W^X mapping interface. */
int vmm_protect_linux_user_range(uint64_t root, uint64_t virt, uint64_t pages,
                                  int writable, int executable,
                                  int user_accessible);
/* Enumerate present user address space mappings, including PROT_NONE ranges.
 * The cursor may start at zero. Permissions use Linux PROT_* bit values. */
int vmm_next_user_region(uint64_t root, uint64_t cursor, uint64_t *start,
                         uint64_t *end, unsigned int *protection);
#if defined(__x86_64__)
/* Return the committed region containing address, or the free gap containing
 * it. `mapped` is 0 for a free gap; the free region is bounded by the nearest
 * page-table mappings, not by Windows allocation granularity. */
int vmm_query_user_region(uint64_t root, uint64_t address,
                          uint64_t *base, uint64_t *size,
                          unsigned int *protection, int *mapped);
uint64_t vmm_user_space_top(void);
/* Windows VirtualProtect permits PAGE_EXECUTE_READWRITE. Keep that exception
 * confined to the Win32 personality; normal PE image mapping still rejects
 * writable executable sections. */
int vmm_protect_windows_user_range(uint64_t root, uint64_t virt,
                                   uint64_t pages, int writable,
                                   int executable, int user_accessible);
#endif
uint64_t vmm_user_owned_page_count(void);
/* Count present user leaf pages in one user address space. This includes
 * private/owned pages, shared MemoryObject mappings, and device/user mappings;
 * large user pages contribute their full span. The caller must keep the
 * address space alive (for a live thread group, holding the scheduler lock is
 * sufficient). Returns zero for the kernel or an invalid root. */
uint64_t vmm_user_mapped_pages(uint64_t root);
/* Kernel copy between owned mappings, including pages protected from users. */
int vmm_copy_user_owned_bytes(uint64_t pml4, uint64_t dst, uint64_t src,
                              uint64_t length);
int vmm_unmap_user_owned_range(uint64_t pml4, uint64_t virt, uint64_t pages);
/* Unmap and free any subset of owned user pages, including pages cut from a
 * larger contiguous allocation. Used to implement Linux MAP_FIXED. */
int vmm_unmap_user_owned_pages(uint64_t pml4, uint64_t virt,
                               uint64_t pages);
/* Destroy a private address space after no CPU can still run within it. */
void vmm_destroy_addrspace(uint64_t pml4);

/* Validate that [addr, addr+len) is entirely inside user space and mapped
 * with the USER bit at every level in `pml4`. If `need_write` is set, the
 * pages must also be writable. Syscalls must check user pointers with this
 * before dereferencing them. */
int vmm_user_range_ok(uint64_t pml4, uint64_t addr, uint64_t len,
                      int need_write);
/* True only when `addr` resolves to a user page executable at EL0/ring 3. */
int vmm_user_exec_ok(uint64_t pml4, uint64_t addr);
/* Resolve an owned user page, including PROT_NONE pages, for trusted kernel
 * operations such as private Linux MADV_DONTNEED handling. */
int vmm_user_owned_phys(uint64_t pml4, uint64_t addr, int need_write,
                        uint64_t *phys_out);

#endif
