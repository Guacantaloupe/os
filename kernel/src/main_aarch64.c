#include <stdint.h>

#include "../limine.h"
#include "../include/abi/linux_stack.h"
#include "app_manager.h"
#include "boot.h"
#include "io.h"
#include "kprintf.h"
#include "mm/kmalloc.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "obj/cap.h"
#include "obj/endpoint.h"
#include "obj/irq.h"
#include "obj/memobj.h"
#include "rng.h"
#include "sched/sched.h"
#include "sched/smp_progress_selftest.h"
#include "sched/process_metrics_selftest.h"
#include "serial.h"
#include "stack_guard.h"
#include "smp.h"
#include "string.h"
#include "syscall/syscall.h"
#include "iommu/smmuv3.h"
#include "storage/bootdisk.h"
#include "storage/block.h"
#include "storage/fatfs_mount.h"
#include "storage/lwext4_vfs.h"
#include "storage/module_vfs.h"
#include "storage/null_vfs.h"
#include "storage/tmpfs_vfs.h"
#include "storage/vfs.h"
#include "storage/storage_smp_selftest.h"
#include "storage/system_boot.h"
#include "arch/aarch64/fdt.h"
#include "arch/aarch64/pci.h"
#include "arch/aarch64/acpi.h"
#include "arch/aarch64/acpi_tables.h"
#include "drivers/manager_aarch64.h"
#include "drivers/manifest.h"
#include "display/framebuffer.h"
#include "input/keyboard.h"
#include "obj/mmio.h"
#include "net/lwip_port.h"
#include "time/clock.h"
#include "usb/cherryusb_osal_selftest.h"
#include "../include/abi/os_app_catalog.h"
#include "../include/abi/gpu_output.h"

static memobj_t *boot_display_memobj_aarch64;

LIMINE_USED LIMINE_SECTION(".requests_start")
static const uint64_t requests_start[4] = LIMINE_REQUESTS_START_MARKER;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_base_revision base_revision = LIMINE_BASE_REVISION_INIT;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_entropy_request entropy_req =
    LIMINE_ENTROPY_REQUEST(8);
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_memmap_request memmap_req = LIMINE_MEMMAP_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_hhdm_request hhdm_req = LIMINE_HHDM_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_framebuffer_request framebuffer_req =
    LIMINE_FRAMEBUFFER_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_module_request module_req = LIMINE_MODULE_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_dtb_request dtb_req = LIMINE_DTB_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_rsdp_request rsdp_req = LIMINE_RSDP_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests_end")
static const uint64_t requests_end[2] = LIMINE_REQUESTS_END_MARKER;

uint64_t g_hhdm_offset;
static uint64_t g_acpi_rsdp_physical;
extern void aarch64_platform_init(void);
extern void aarch64_platform_early_init(void);
extern int aarch64_platform_set_gic_regs(uint64_t distributor_base,
                                        uint64_t distributor_size,
                                        uint64_t cpu_interface_base,
                                        uint64_t cpu_interface_size);
extern int aarch64_platform_authorize_spi(uint32_t line);
extern uint64_t apic_ticks(void);

static int aarch64_ranges_overlap(uint64_t a_base, uint64_t a_size,
                                 uint64_t b_base, uint64_t b_size) {
    if (!a_size || !b_size || a_base > UINT64_MAX - a_size ||
        b_base > UINT64_MAX - b_size) return 1;
    return a_base < b_base + b_size && b_base < a_base + a_size;
}

static int aarch64_read_pl031_seconds(const fdt_view_t *dtb,
                                     const fdt_mmio_region_t *gicd,
                                     const fdt_mmio_region_t *gicc,
                                     const fdt_mmio_region_t *uart,
                                     uint64_t *seconds) {
    if (!dtb || !gicd || !gicc || !uart || !seconds ||
        fdt_root_compatible_device_is_dma_safe(dtb, "arm,pl031") != 1)
        return -1;

    fdt_mmio_region_t rtc;
    if (fdt_find_root_mmio_compatible(dtb, "arm,pl031", &rtc) != 0 ||
        rtc.size < sizeof(uint32_t) || (rtc.base & (PAGE_SIZE - 1U)) ||
        rtc.base > UINT64_MAX - rtc.size ||
        aarch64_ranges_overlap(rtc.base, rtc.size,
                               gicd->base, gicd->size) ||
        aarch64_ranges_overlap(rtc.base, rtc.size,
                               gicc->base, gicc->size) ||
        aarch64_ranges_overlap(rtc.base, rtc.size, uart->base, uart->size) ||
        !pmm_phys_range_is_device_mmio(rtc.base, 1U) ||
        mmio_protect_phys_range(rtc.base, 1U) != 0)
        return -1;

    uint64_t mapping = vmm_map_mmio_try(rtc.base, sizeof(uint32_t));
    if (!mapping) return -1;
    __asm__ volatile("dsb sy" ::: "memory");
    *seconds = *(volatile uint32_t *)mapping;
    return 0;
}

static int verify_aarch64_fatfs_vfs_read(void) {
    static const char expected[] =
        "This file is served from the boot FAT12 volume through FatFs and VFS.\r\n";
    char contents[sizeof(expected)];
    vfs_file_t *file = 0;
    if (vfs_open("/README.TXT", VFS_OPEN_READ, &file) != 0) return -1;
    size_t bytes_read = 0;
    int rc = vfs_read(file, contents, sizeof(expected) - 1, &bytes_read);
    int matches = rc == 0 && bytes_read == sizeof(expected) - 1;
    if (matches) {
        for (size_t i = 0; i < sizeof(expected) - 1; ++i)
            if (contents[i] != expected[i]) matches = 0;
    }
    if (vfs_close(file) != 0) matches = 0;
    return matches ? 0 : -1;
}

static int verify_aarch64_lwext4_vfs_read(void) {
    static const char expected[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    char contents[sizeof(expected)];
    vfs_file_t *file = 0;
    if (vfs_open("/ext/README.TXT", VFS_OPEN_READ, &file) != 0) return -1;
    size_t bytes_read = 0;
    int rc = vfs_read(file, contents, sizeof(expected) - 1, &bytes_read);
    int matches = rc == 0 && bytes_read == sizeof(expected) - 1;
    if (matches) {
        for (size_t i = 0; i < sizeof(expected) - 1; ++i)
            if (contents[i] != expected[i]) matches = 0;
    }
    if (vfs_close(file) != 0) matches = 0;
    return matches ? 0 : -1;
}

static int verify_aarch64_lwext4_vfs_write(void) {
    static const char path[] = "/ext/.lwext4-write-check";
    static const char expected[] = "lwext4 write/readback verified\r\n";
    char contents[sizeof(expected)];
    vfs_file_t *file = 0;
    size_t done = 0;
    int ok = vfs_open(path, VFS_OPEN_WRITE | VFS_OPEN_CREATE |
                            VFS_OPEN_TRUNCATE, &file) == 0;
    if (ok) {
        ok = vfs_write(file, expected, sizeof(expected) - 1, &done) == 0 &&
             done == sizeof(expected) - 1 && vfs_sync(file, 0) == 0;
        if (vfs_close(file) != 0) ok = 0;
    }
    file = 0;
    if (ok) ok = vfs_open(path, VFS_OPEN_READ, &file) == 0;
    if (ok) {
        done = 0;
        ok = vfs_read(file, contents, sizeof(expected) - 1, &done) == 0 &&
             done == sizeof(expected) - 1 &&
             memcmp(contents, expected, sizeof(expected) - 1) == 0;
        if (vfs_close(file) != 0) ok = 0;
    }
    if (vfs_unlink(path) != 0) ok = 0;
    return ok ? 0 : -1;
}

/* Home directories are created by the supervisor before applications start. */
static int prepare_home_directory(const char *path) {
    vfs_node_info_t info;
    if (vfs_stat(path, &info) != 0 && vfs_mkdir(path) != 0) return -1;
    return vfs_stat(path, &info) == 0 && (info.flags & VFS_NODE_DIRECTORY)
        ? 0 : -1;
}

static int prepare_aarch64_data_system_directory(void) {
    vfs_node_info_t info;
    if (vfs_stat("/data/system", &info) != 0 &&
        vfs_mkdir("/data/system") != 0)
        return -1;
    if (vfs_stat("/data/system", &info) != 0 ||
        !(info.flags & VFS_NODE_DIRECTORY))
        return -1;
    if (prepare_home_directory("/data/home") != 0)
        kprintf("storage: persistent home directory unavailable\n");
    return 0;
}

#define AARCH64_NVME_BLOCK_MANIFEST_ID 5ULL

static void mount_aarch64_persistent_data(void) {
    uint64_t deadline = apic_ticks() + 1000U;
    const block_device_t *device = 0;
    while (!(device = block_device_get(2U)) && apic_ticks() < deadline)
        sched_yield();
    if (!device) {
        kprintf("storage: AArch64 NVMe block service unavailable; skipping /data\n");
        return;
    }
    if (device->sector_size != 512U || !device->sector_count ||
        !device->read || !device->write || !device->flush) {
        kprintf("storage: AArch64 block geometry/write/flush unsupported; refusing writable /data\n");
        return;
    }
    if (block_device_flush(2U) != 0) {
        kprintf("storage: AArch64 NVMe flush probe failed; refusing writable /data\n");
        return;
    }

    static const uint8_t os_data_type_guid[16] = {
        0x20, 0xC0, 0xD5, 0xA9, 0x7C, 0x31, 0x7A, 0x4D,
        0x90, 0x00, 0x4F, 0x53, 0x44, 0x41, 0x54, 0x41,
    };
    uint32_t partition_ids[6];
    uint32_t data_partition_id = 0;
    int partition_count = block_device_discover_gpt(
        2U, 4U, 6U, 0, os_data_type_guid, &data_partition_id,
        partition_ids);
    if (partition_count <= 0) {
        kprintf(partition_count == 0
                    ? "storage: no supported GPT data partition; skipping /data\n"
                    : "storage: malformed/unsupported NVMe GPT; refusing writable /data\n");
        return;
    }
    if (!data_partition_id) {
        kprintf("storage: no unique recognized GPT data partition; refusing writable /data\n");
        return;
    }
    const block_device_t *partition = block_device_get(data_partition_id);
    if (!partition || partition->sector_size != 512U ||
        !partition->sector_count || !partition->read ||
        !partition->write || !partition->flush ||
        lwext4_vfs_mount(data_partition_id, 0, partition->sector_count,
                         "/data", false, true) != 0) {
        kprintf("storage: recognized GPT data partition could not mount ext4 at /data\n");
        return;
    }
    if (prepare_aarch64_data_system_directory() == 0)
        kprintf("storage: unique OS data partition mounted writable at /data\n");
    else
        kprintf("storage: /data mounted; /data/system unavailable, using volatile settings fallback\n");
}

#define USER_IMAGE_MAX_SIZE (16ULL * 1024 * 1024)
#define BOOT_MODULE_IMAGE_MAX_SIZE (64ULL * 1024 * 1024)
#define BOOT_MODULE_COUNT_MAX 64
#define BOOT_MODULE_TAG_MAX 128

static void boot_entropy_values(const uint64_t **values, size_t *count) {
    *values = 0;
    *count = 0;
    struct limine_entropy_response *response = entropy_req.response;
    if (!response || !response->value_count || !response->values) return;
    uint64_t available = response->value_count;
    if (available > 8U) available = 8U;
    *values = response->values;
    *count = (size_t)available;
}

static int boot_tag_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < BOOT_MODULE_TAG_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 0;
}

int boot_module_list_count(uint64_t *count) {
    struct limine_module_response *response = module_req.response;
    if (!count || !response || response->module_count > BOOT_MODULE_COUNT_MAX ||
        (response->module_count && !response->modules)) return -1;
    *count = response->module_count;
    return 0;
}

int boot_module_get_info(uint64_t index, char *tag, uint64_t tag_capacity,
                         const char **start, uint64_t *size) {
    struct limine_module_response *response = module_req.response;
    if (!tag || !tag_capacity || !start || !size || !response ||
        response->module_count > BOOT_MODULE_COUNT_MAX ||
        (response->module_count && !response->modules) ||
        index >= response->module_count) return -1;
    struct limine_file *file = response->modules[index];
    if (!file || !file->address || !file->size ||
        file->size > BOOT_MODULE_IMAGE_MAX_SIZE ||
        (uintptr_t)file->address > UINTPTR_MAX - file->size || !file->string)
        return -1;
    for (uint64_t i = 0; i < tag_capacity && i < BOOT_MODULE_TAG_MAX; ++i) {
        tag[i] = file->string[i];
        if (!tag[i]) {
            *start = (const char *)file->address;
            *size = file->size;
            return 0;
        }
    }
    uint64_t terminator = tag_capacity < BOOT_MODULE_TAG_MAX
        ? tag_capacity - 1 : BOOT_MODULE_TAG_MAX - 1;
    tag[terminator] = '\0';
    return -1;
}

int boot_module_find(const char *tag, const char **start, uint64_t *size) {
    if (!tag || !start || !size) return -1;
    uint64_t module_count;
    if (boot_module_list_count(&module_count) != 0) return -1;
    const char *found = 0;
    uint64_t found_size = 0;
    for (uint64_t i = 0; i < module_count; ++i) {
        char candidate[BOOT_MODULE_TAG_MAX];
        const char *blob = 0;
        uint64_t blob_size = 0;
        if (boot_module_get_info(i, candidate, sizeof(candidate), &blob,
                                 &blob_size) != 0) continue;
        if (boot_tag_equal(candidate, tag)) {
            if (found) return -1;
            found = blob;
            found_size = blob_size;
        }
    }
    if (!found) return -1;
    *start = found;
    *size = found_size;
    return 0;
}

uint64_t load_user_image(const char *start, const char *end) {
    if (!start || !end || (uintptr_t)end <= (uintptr_t)start) return 0;
    uint64_t size = (uintptr_t)end - (uintptr_t)start;
    if (size > USER_IMAGE_MAX_SIZE ||
        size > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    uint64_t root = vmm_create_addrspace();
    if (!root) return 0;
    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t i = 0; i < pages; ++i) {
        uint64_t phys = pmm_alloc_user_frames(1);
        if (!phys) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t off = i * PAGE_SIZE;
        uint64_t n = size - off < PAGE_SIZE ? size - off : PAGE_SIZE;
        memcpy((void *)pmm_phys_to_virt(phys), start + off, n);
        if (vmm_map_user_owned_code(root, 0x400000 + off, phys) != 0) {
            pmm_free_frames(phys, 1);
            vmm_destroy_addrspace(root);
            return 0;
        }
    }
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!stack) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    /* pmm_alloc_user_frames returns zero-filled backing. */
    if (vmm_map_user_owned(root, 0x80000000 - PAGE_SIZE, stack, 1) != 0) {
        pmm_free_frames(stack, 1);
        vmm_destroy_addrspace(root);
        return 0;
    }
    return root;
}

typedef struct __attribute__((packed)) {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} a64_elf_header_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} a64_elf_phdr_t;

#define A64_ELF_ET_EXEC 2U
#define A64_ELF_ET_DYN 3U
#define A64_ELF_EM_AARCH64 183U
#define A64_ELF_PT_LOAD 1U
#define A64_ELF_PT_DYNAMIC 2U
#define A64_ELF_PT_INTERP 3U
#define A64_ELF_PT_TLS 7U
#define A64_ELF_PF_X 1U
#define A64_ELF_PF_W 2U
#define A64_ELF_PF_R 4U
#define A64_DRIVER_STACK_TOP 0x80000000ULL
#define A64_DRIVER_STACK_PAGES 16U
#define A64_PIE_LOAD_BIAS 0x40000000ULL
#define A64_INTERPRETER_LOAD_BIAS 0x60000000ULL
#define A64_INTERPRETER_PATH_MAX 256U

enum {
    A64_AT_PHDR = 3, A64_AT_PHENT = 4, A64_AT_PHNUM = 5,
    A64_AT_PAGESZ = 6, A64_AT_BASE = 7, A64_AT_ENTRY = 9,
    A64_AT_HWCAP = 16, A64_AT_RANDOM = 25, A64_AT_EXECFN = 31,
    A64_AT_NULL = 0,
};

static int a64_elf_range_inside(uint64_t offset, uint64_t length,
                                uint64_t limit) {
    return offset <= limit && length <= limit - offset;
}

static int a64_elf_read_vfs(const char *path, void **image_out,
                            uint64_t *size_out) {
    if (!path || !image_out || !size_out) return -1;
    *image_out = 0;
    *size_out = 0;
    vfs_file_t *file = 0;
    if (vfs_open(path, VFS_OPEN_READ, &file) != 0 || !file) return -1;
    vfs_node_info_t info;
    if (vfs_fstat(file, &info) != 0 || !info.size ||
        info.size > USER_IMAGE_MAX_SIZE) {
        (void)vfs_close(file);
        return -1;
    }
    void *image = kmalloc((size_t)info.size);
    if (!image) {
        (void)vfs_close(file);
        return -1;
    }
    uint64_t done = 0;
    while (done < info.size) {
        size_t amount = (size_t)(info.size - done);
        if (amount > 4096U) amount = 4096U;
        size_t received = 0;
        if (vfs_read(file, (uint8_t *)image + done, amount, &received) != 0 ||
            !received || received > amount) {
            kfree(image);
            (void)vfs_close(file);
            return -1;
        }
        done += received;
    }
    if (vfs_close(file) != 0) {
        kfree(image);
        return -1;
    }
    *image_out = image;
    *size_out = info.size;
    return 0;
}

/* Map a bounded position-independent AArch64 ELF interpreter into an
 * existing address space. The interpreter performs its own RELATIVE and
 * symbol relocations after the kernel enters it. */
static int a64_elf_map_interpreter(uint64_t root, const void *image,
                                  uint64_t image_size, uint64_t load_bias,
                                  uint64_t *entry_out) {
    if (!root || !image || !entry_out ||
        image_size < sizeof(a64_elf_header_t) ||
        image_size > USER_IMAGE_MAX_SIZE) return -1;
    a64_elf_header_t header;
    memcpy(&header, image, sizeof(header));
    if (header.ident[0] != 0x7f || header.ident[1] != 'E' ||
        header.ident[2] != 'L' || header.ident[3] != 'F' ||
        header.ident[4] != 2 || header.ident[5] != 1 ||
        header.ident[6] != 1 || header.type != A64_ELF_ET_DYN ||
        header.machine != A64_ELF_EM_AARCH64 || header.version != 1 ||
        header.ehsize != sizeof(header) ||
        header.phentsize != sizeof(a64_elf_phdr_t) || !header.phnum ||
        header.phnum > 64 || header.entry > UINT64_MAX - load_bias ||
        !a64_elf_range_inside(header.phoff,
            (uint64_t)header.phnum * sizeof(a64_elf_phdr_t), image_size))
        return -1;
    uint64_t total_mem = 0;
    int load_count = 0, entry_executable = 0;
    for (uint16_t i = 0; i < header.phnum; ++i) {
        a64_elf_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header.phoff +
                     (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != A64_ELF_PT_LOAD) continue;
        if (!ph.memsz || ph.filesz > ph.memsz || !(ph.flags & A64_ELF_PF_R) ||
            (ph.flags & ~(A64_ELF_PF_R | A64_ELF_PF_W | A64_ELF_PF_X)) ||
            ((ph.flags & (A64_ELF_PF_W | A64_ELF_PF_X)) ==
             (A64_ELF_PF_W | A64_ELF_PF_X)) ||
            !a64_elf_range_inside(ph.offset, ph.filesz, image_size) ||
            ph.vaddr > UINT64_MAX - load_bias ||
            ph.memsz > UINT64_MAX - (ph.vaddr + load_bias) ||
            ph.memsz > USER_IMAGE_MAX_SIZE ||
            total_mem > USER_IMAGE_MAX_SIZE - ph.memsz ||
            (ph.offset & (PAGE_SIZE - 1)) !=
                (ph.vaddr & (PAGE_SIZE - 1)) ||
            (ph.align > 1 && ((ph.align & (ph.align - 1)) ||
                (ph.offset & (ph.align - 1)) !=
                (ph.vaddr & (ph.align - 1)))) ||
            ph.vaddr + load_bias < 0x10000 ||
            ph.vaddr + load_bias >= A64_DRIVER_STACK_TOP ||
            ph.memsz > A64_DRIVER_STACK_TOP - (ph.vaddr + load_bias))
            return -1;
        uint64_t start = ph.vaddr + load_bias;
        uint64_t end = start + ph.memsz;
        uint64_t page = start & ~(PAGE_SIZE - 1);
        uint64_t page_end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        if (page_end < end || (page_end - page) / PAGE_SIZE > 4096U)
            return -1;
        total_mem += ph.memsz;
        ++load_count;
        if ((ph.flags & A64_ELF_PF_X) && header.entry >= ph.vaddr &&
            header.entry - ph.vaddr < ph.filesz) entry_executable = 1;
        for (; page < page_end; page += PAGE_SIZE) {
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) return -1;
            int mapped = (ph.flags & A64_ELF_PF_X)
                ? vmm_map_user_owned_code(root, page, frame)
                : vmm_map_user_owned(root, page, frame,
                                     (ph.flags & A64_ELF_PF_W) != 0);
            if (mapped != 0) {
                pmm_free_frames(frame, 1);
                return -1;
            }
            uint64_t copy_start = page > start ? page : start;
            uint64_t file_end = start + ph.filesz;
            uint64_t copy_end = page + PAGE_SIZE < file_end
                ? page + PAGE_SIZE : file_end;
            if (copy_start < copy_end) {
                uint64_t src = ph.offset + copy_start - start;
                uint64_t dst = copy_start - page;
                memcpy((uint8_t *)pmm_phys_to_virt(frame) + dst,
                       (const uint8_t *)image + src,
                       (size_t)(copy_end - copy_start));
            }
        }
    }
    if (!load_count || !entry_executable ||
        header.entry + load_bias >= (1ULL << 48)) return -1;
    *entry_out = header.entry + load_bias;
    return 0;
}

/* Bounded AArch64 ELF loader for user processes and manifest drivers. It
 * maps PT_LOAD segments with ELF permissions; LINUX_ABI additionally admits
 * the configured interpreter, TLS, brk policy, and Linux dynamic PIEs, while
 * PROCESS_STACK independently controls the returned argc/argv stack pointer. */
uint64_t load_elf64_aarch64_image_args(
    const void *image, uint64_t image_size, const char *execfn,
    const char *const *argv, uint64_t argc,
    const char *const *envp, uint64_t envc, uint32_t load_flags,
    uint64_t *entry_out, uint64_t *stack_out,
    uint64_t *brk_base_out, uint64_t *brk_limit_out) {
    if (brk_base_out) *brk_base_out = 0;
    if (brk_limit_out) *brk_limit_out = 0;
    const uint32_t valid_load_flags = AARCH64_ELF_LOAD_PROCESS_STACK |
                                     AARCH64_ELF_LOAD_LINUX_ABI;
    if ((load_flags & ~valid_load_flags) != 0 ||
        ((load_flags & AARCH64_ELF_LOAD_LINUX_ABI) != 0 &&
         (load_flags & AARCH64_ELF_LOAD_PROCESS_STACK) == 0))
        return 0;
    int process_stack =
        (load_flags & AARCH64_ELF_LOAD_PROCESS_STACK) != 0;
    int linux_abi = (load_flags & AARCH64_ELF_LOAD_LINUX_ABI) != 0;
    if (!image || !execfn || (argc && !argv) || argc > 64 ||
        envc > 64 || (envc && !envp) || !entry_out || !stack_out ||
        image_size < sizeof(a64_elf_header_t) ||
        image_size > USER_IMAGE_MAX_SIZE) return 0;
    a64_elf_header_t header;
    memcpy(&header, image, sizeof(header));
    if (header.ident[0] != 0x7f || header.ident[1] != 'E' ||
        header.ident[2] != 'L' || header.ident[3] != 'F' ||
        header.ident[4] != 2 || header.ident[5] != 1 ||
        header.ident[6] != 1 ||
        (header.type != A64_ELF_ET_EXEC &&
         !(linux_abi && header.type == A64_ELF_ET_DYN)) ||
        header.machine != A64_ELF_EM_AARCH64 || header.version != 1 ||
        header.ehsize != sizeof(header) ||
        header.phentsize != sizeof(a64_elf_phdr_t) || !header.phnum ||
        (header.entry & 3U) ||
        header.phnum > 64 ||
        !a64_elf_range_inside(header.phoff,
            (uint64_t)header.phnum * sizeof(a64_elf_phdr_t), image_size))
        return 0;

    char interpreter_path[A64_INTERPRETER_PATH_MAX];
    memset(interpreter_path, 0, sizeof(interpreter_path));
    int have_interpreter = 0;
    for (uint16_t i = 0; i < header.phnum; ++i) {
        a64_elf_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header.phoff +
                     (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != A64_ELF_PT_INTERP) continue;
        if (!linux_abi || have_interpreter || ph.filesz < 2 ||
            ph.filesz > sizeof(interpreter_path) ||
            !a64_elf_range_inside(ph.offset, ph.filesz, image_size))
            return 0;
        const char *path = (const char *)image + ph.offset;
        if (path[0] != '/' || path[ph.filesz - 1] != '\0') return 0;
        for (uint64_t j = 0; j + 1 < ph.filesz; ++j)
            if (!path[j]) return 0;
        /* This boot image currently supplies one trusted interpreter. Keep
         * arbitrary user-selected loader paths out of the kernel VFS. */
        if (strcmp(path, "/lib/ld.so") != 0) return 0;
        memcpy(interpreter_path, path, (size_t)ph.filesz);
        have_interpreter = 1;
    }
    if ((header.type == A64_ELF_ET_DYN) != have_interpreter) return 0;
    uint64_t load_bias = header.type == A64_ELF_ET_DYN
        ? A64_PIE_LOAD_BIAS : 0;
    if (header.entry > UINT64_MAX - load_bias) return 0;
    uint64_t main_entry = header.entry + load_bias;

    uint64_t root = vmm_create_addrspace();
    if (!root) return 0;
    uint64_t total_mem = 0;
    uint32_t load_count = 0;
    int entry_executable = 0;
    uint64_t max_segment_page_end = 0;
    uint64_t phdr_table_size = (uint64_t)header.phnum *
                               sizeof(a64_elf_phdr_t);
    uint64_t phdr_vaddr = 0;
    int have_tls = 0;
    for (uint16_t i = 0; i < header.phnum; ++i) {
        a64_elf_phdr_t ph;
        uint64_t ph_offset = header.phoff +
                             (uint64_t)i * sizeof(a64_elf_phdr_t);
        memcpy(&ph, (const uint8_t *)image + ph_offset, sizeof(ph));
        if (ph.type == A64_ELF_PT_DYNAMIC && !have_interpreter) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (ph.type == A64_ELF_PT_DYNAMIC ||
            ph.type == A64_ELF_PT_INTERP) continue;
        if (ph.type == A64_ELF_PT_TLS) {
            if (!linux_abi || have_tls || ph.filesz > ph.memsz ||
                !a64_elf_range_inside(ph.offset, ph.filesz, image_size) ||
                (ph.align > 1 && (ph.align & (ph.align - 1)))) {
                vmm_destroy_addrspace(root);
                return 0;
            }
            have_tls = 1;
            continue;
        }
        if (ph.type != A64_ELF_PT_LOAD) continue;
        if (!ph.memsz || ph.filesz > ph.memsz || !(ph.flags & A64_ELF_PF_R) ||
            (ph.flags & ~(A64_ELF_PF_R | A64_ELF_PF_W | A64_ELF_PF_X)) ||
            ((ph.flags & (A64_ELF_PF_W | A64_ELF_PF_X)) ==
             (A64_ELF_PF_W | A64_ELF_PF_X)) ||
            !a64_elf_range_inside(ph.offset, ph.filesz, image_size) ||
            ph.vaddr > UINT64_MAX - load_bias ||
            ph.vaddr + load_bias < 0x10000 ||
            ph.vaddr + load_bias >= A64_DRIVER_STACK_TOP ||
            ph.memsz > A64_DRIVER_STACK_TOP - (ph.vaddr + load_bias) ||
            (ph.offset & (PAGE_SIZE - 1)) !=
                (ph.vaddr & (PAGE_SIZE - 1)) ||
            (ph.align > 1 && ((ph.align & (ph.align - 1)) ||
                (ph.offset & (ph.align - 1)) !=
                (ph.vaddr & (ph.align - 1)))) ||
            ph.memsz > USER_IMAGE_MAX_SIZE ||
            total_mem > USER_IMAGE_MAX_SIZE - ph.memsz) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        total_mem += ph.memsz;
        load_count++;
        uint64_t mapped_vaddr = ph.vaddr + load_bias;
        uint64_t segment_end = mapped_vaddr + ph.memsz;
        if ((ph.flags & A64_ELF_PF_X) && main_entry >= mapped_vaddr &&
            main_entry - mapped_vaddr < ph.filesz) entry_executable = 1;
        if (header.phoff >= ph.offset &&
            header.phoff - ph.offset <= ph.filesz &&
            phdr_table_size <= ph.filesz - (header.phoff - ph.offset)) {
            phdr_vaddr = mapped_vaddr + (header.phoff - ph.offset);
        }
        uint64_t page = mapped_vaddr & ~(PAGE_SIZE - 1);
        uint64_t page_end = (segment_end + PAGE_SIZE - 1) &
                            ~(PAGE_SIZE - 1);
        if (page_end > max_segment_page_end)
            max_segment_page_end = page_end;
        if (page_end > A64_DRIVER_STACK_TOP ||
            (page_end - page) / PAGE_SIZE > 4096) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        for (; page < page_end; page += PAGE_SIZE) {
            uint64_t phys = pmm_alloc_user_frames(1);
            if (!phys) {
                vmm_destroy_addrspace(root);
                return 0;
            }
            int executable = (ph.flags & A64_ELF_PF_X) != 0;
            int writable = (ph.flags & A64_ELF_PF_W) != 0;
            int mapped = executable
                ? vmm_map_user_owned_code(root, page, phys)
                : vmm_map_user_owned(root, page, phys, writable);
            if (mapped != 0) {
                pmm_free_frames(phys, 1);
                vmm_destroy_addrspace(root);
                return 0;
            }
            uint64_t copy_start = page > mapped_vaddr ? page : mapped_vaddr;
            uint64_t file_end = mapped_vaddr + ph.filesz;
            uint64_t copy_end = page + PAGE_SIZE < file_end
                ? page + PAGE_SIZE : file_end;
            if (copy_start < copy_end) {
                uint64_t src = ph.offset + copy_start - mapped_vaddr;
                uint64_t dst = copy_start - page;
                memcpy((uint8_t *)pmm_phys_to_virt(phys) + dst,
                       (const uint8_t *)image + src,
                       (size_t)(copy_end - copy_start));
            }
        }
    }
    if (!load_count || !entry_executable || main_entry >= (1ULL << 48)) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    const uint64_t stack_pages = linux_abi
        ? LINUX_USER_STACK_PAGES : A64_DRIVER_STACK_PAGES;
    const uint64_t stack_base = A64_DRIVER_STACK_TOP -
                                stack_pages * PAGE_SIZE;
    if (total_mem > USER_IMAGE_MAX_SIZE || phdr_table_size > PAGE_SIZE) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    if (!phdr_vaddr) {
        phdr_vaddr = max_segment_page_end;
        if (phdr_vaddr > stack_base - PAGE_SIZE) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t phdr_frame = pmm_alloc_user_frames(1);
        if (!phdr_frame) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (vmm_map_user_owned(root, phdr_vaddr, phdr_frame, 0) != 0) {
            pmm_free_frames(phdr_frame, 1);
            vmm_destroy_addrspace(root);
            return 0;
        }
        memcpy((void *)pmm_phys_to_virt(phdr_frame),
               (const uint8_t *)image + header.phoff,
               (size_t)phdr_table_size);
        uint64_t phdr_end = phdr_vaddr + PAGE_SIZE;
        if (phdr_end > max_segment_page_end)
            max_segment_page_end = phdr_end;
    } else if (!vmm_user_range_ok(root, phdr_vaddr, phdr_table_size, 0)) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    uint64_t brk_base = 0, brk_limit = 0;
    if (linux_abi) {
        if (max_segment_page_end > UINT64_MAX - 2 * PAGE_SIZE) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        brk_base = (max_segment_page_end + 2 * PAGE_SIZE) &
                   ~(PAGE_SIZE - 1);
        const uint64_t brk_bytes = 16ULL * 1024 * 1024;
        /* Keep the brk heap clear of the fixed interpreter window and the
         * process mmap arena. The interpreter is bounded by USER_IMAGE_MAX_SIZE. */
        uint64_t interp_end = A64_INTERPRETER_LOAD_BIAS +
                              USER_IMAGE_MAX_SIZE;
        uint64_t brk_end = brk_base + brk_bytes;
        if (brk_end < brk_base) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (have_interpreter && brk_base < interp_end &&
            brk_end > A64_INTERPRETER_LOAD_BIAS) {
            brk_base = (interp_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            brk_end = brk_base + brk_bytes;
        }
        if (brk_base < 0x10000 || brk_end < brk_base ||
            brk_end >= 0x100000000ULL ||
            brk_end >= stack_base) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        brk_limit = brk_end;
    }
    uint64_t initial_entry = main_entry;
    if (have_interpreter) {
        void *interpreter_image = 0;
        uint64_t interpreter_size = 0, interpreter_entry = 0;
        if (a64_elf_read_vfs(interpreter_path, &interpreter_image,
                             &interpreter_size) != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        int map_result = a64_elf_map_interpreter(
            root, interpreter_image, interpreter_size,
            A64_INTERPRETER_LOAD_BIAS, &interpreter_entry);
        kfree(interpreter_image);
        if (map_result != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        initial_entry = interpreter_entry;
    }
    uint64_t stack_phys = pmm_alloc_user_frames(stack_pages);
    if (!stack_phys) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    if (vmm_map_user_owned_range(root, stack_base, stack_phys,
                                 stack_pages, 1, 0) != 0) {
        pmm_free_frames(stack_phys, stack_pages);
        vmm_destroy_addrspace(root);
        return 0;
    }
    uint64_t argv_user[64], envp_user[64];
    uint64_t stack_cursor = stack_pages * PAGE_SIZE;
    uint64_t argument_bytes = 0;
    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack_phys);
    uint64_t execfn_length = strlen(execfn) + 1U;
    if (!execfn_length || execfn_length > 32768U) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    argument_bytes = execfn_length;
    for (uint64_t i = 0; i < argc; ++i) {
        if (!argv[i]) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t length = strlen(argv[i]) + 1U;
        if (length > 32768U - argument_bytes) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        argument_bytes += length;
    }
    for (uint64_t i = 0; i < envc; ++i) {
        if (!envp[i]) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t length = strlen(envp[i]) + 1U;
        if (length > 32768U - argument_bytes) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        argument_bytes += length;
    }
    if (argument_bytes > stack_cursor || execfn_length > stack_cursor) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    stack_cursor -= execfn_length;
    uint64_t execfn_user = stack_base + stack_cursor;
    memcpy(stack_alias + stack_cursor, execfn, (size_t)execfn_length);
    for (uint64_t i = envc; i > 0; --i) {
        uint64_t length = strlen(envp[i - 1U]) + 1U;
        stack_cursor -= length;
        envp_user[i - 1U] = stack_base + stack_cursor;
        memcpy(stack_alias + stack_cursor, envp[i - 1U], (size_t)length);
    }
    for (uint64_t i = argc; i > 0; --i) {
        uint64_t length = strlen(argv[i - 1U]) + 1U;
        stack_cursor -= length;
        argv_user[i - 1U] = stack_base + stack_cursor;
        memcpy(stack_alias + stack_cursor, argv[i - 1U], (size_t)length);
    }
    uint8_t random_bytes[16];
    int have_random = kernel_rng_bytes(random_bytes,
                                        sizeof(random_bytes)) == 0;
    if (!have_random || stack_cursor < sizeof(random_bytes)) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    uint64_t random_user = 0;
    uint64_t random_offset = stack_cursor - sizeof(random_bytes);
    stack_cursor = random_offset;
    random_user = stack_base + random_offset;
    memcpy(stack_alias + random_offset, random_bytes, sizeof(random_bytes));
    uint64_t initial_stack[3U + 2U * 64U + 20U];
    uint64_t word_count = 0;
    initial_stack[word_count++] = argc;
    for (uint64_t i = 0; i < argc; ++i)
        initial_stack[word_count++] = argv_user[i];
    initial_stack[word_count++] = 0;
    for (uint64_t i = 0; i < envc; ++i)
        initial_stack[word_count++] = envp_user[i];
    initial_stack[word_count++] = 0;
    const uint64_t auxv[] = {
        A64_AT_PHDR, phdr_vaddr,
        A64_AT_PHENT, sizeof(a64_elf_phdr_t),
        A64_AT_PHNUM, header.phnum,
        A64_AT_PAGESZ, PAGE_SIZE,
        A64_AT_ENTRY, main_entry,
        A64_AT_BASE, have_interpreter ? A64_INTERPRETER_LOAD_BIAS : 0,
        A64_AT_HWCAP, 0,
        A64_AT_RANDOM, random_user,
        A64_AT_EXECFN, execfn_user,
        A64_AT_NULL, 0,
    };
    memcpy(initial_stack + word_count, auxv, sizeof(auxv));
    word_count += sizeof(auxv) / sizeof(auxv[0]);
    uint64_t stack_bytes = word_count * sizeof(uint64_t);
    if (stack_cursor < stack_bytes) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    uint64_t stack_offset = (stack_cursor - stack_bytes) & ~15ULL;
    uint64_t stack_rsp = stack_base + stack_offset;
    memcpy(stack_alias + stack_offset, initial_stack,
           (size_t)stack_bytes);
    *entry_out = initial_entry;
    *stack_out = process_stack ? stack_rsp : A64_DRIVER_STACK_TOP;
    if (brk_base_out) *brk_base_out = brk_base;
    if (brk_limit_out) *brk_limit_out = brk_limit;
    return root;
}

uint64_t load_elf64_aarch64_driver(const void *image, uint64_t image_size,
                                  const char *argv0,
                                  int linux_process_stack,
                                  uint64_t *entry_out,
                                  uint64_t *stack_out,
                                  uint64_t *brk_base_out,
                                  uint64_t *brk_limit_out) {
    const char *argv[] = {argv0};
    return load_elf64_aarch64_image_args(
        image, image_size, argv0, argv, 1, NULL, 0,
        linux_process_stack ? AARCH64_ELF_LOAD_LINUX_PROCESS : 0,
        entry_out, stack_out,
        brk_base_out, brk_limit_out);
}

static volatile int echoed;
static volatile uint64_t spin_count;
static int service_ep;
static _Noreturn void spinner(void *unused) {
    (void)unused;
    for (;;) ++spin_count;
}

static _Noreturn void echo_service(void *unused) {
    (void)unused;
    thread_t *self = sched_current();
    for (;;) {
        ipc_msg_t m = {0};
        if (endpoint_recv(self, service_ep, &m) != 0) continue;
        int valid = m.label == 42 && m.data[0] == 0xA64;
        if ((m.cap_flags & IPC_CAP_PRESENT) && m.cap_handle >= 0 &&
            m.cap_rights) {
            sched_lock();
            (void)cap_revoke(self, m.cap_handle, m.cap_rights);
            sched_unlock();
        }
        /* Echo is a shared endpoint, so treat all input as untrusted. Return
         * a protocol error instead of turning a malformed request into a
         * kernel panic, and never reflect received capabilities. */
        m.cap_handle = -1;
        m.cap_rights = 0;
        m.cap_flags = 0;
        m.reserved = 0;
        m.label = valid ? 43U : UINT64_MAX;
        if (endpoint_reply(self, service_ep, &m) == 0 && valid)
            echoed = 1;
    }
}

typedef struct {
    uint64_t wayland_group;
    const char *mesa_image;
    uint64_t mesa_size;
    int mesa_rc;
} framebuffer_launcher_args_t;

/* Wait for the standalone compositor to release the framebuffer without
 * delaying the rest of the boot sequence. */
static void framebuffer_demo_launcher(void *argument) {
    const framebuffer_launcher_args_t *args = argument;
    if (args->wayland_group) {
        uint64_t deadline = apic_ticks() + 180000U;
        int quiesced = 0;
        while (apic_ticks() < deadline) {
            uint64_t flags = sched_lock_irqsave();
            quiesced = sched_user_thread_quiesced_locked(args->wayland_group);
            sched_unlock_irqrestore(flags);
            if (quiesced) break;
            sched_sleep_ticks(1);
        }
        if (!quiesced) {
            kprintf("AArch64: Wayland still owns framebuffer; skipping display demos\n");
            return;
        }
        kprintf("AArch64: Wayland smoke released framebuffer\n");
    }
    const char *mesa_demo_image = args->mesa_image;
    uint64_t mesa_demo_size = args->mesa_size;
    int mesa_module_rc = args->mesa_rc;
    const char *sdl_demo_image = 0;
    uint64_t sdl_demo_size = 0;
    if (mesa_module_rc != 0 &&
        framebuffer_get_surface() &&
        boot_module_find("user:os-sdl3-demo", &sdl_demo_image,
                         &sdl_demo_size) == 0 &&
        (uintptr_t)sdl_demo_image <= UINTPTR_MAX - sdl_demo_size) {
        uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
        uint64_t pml4 = load_elf64_aarch64_driver(
            sdl_demo_image, sdl_demo_size,
            "/bin/os-sdl3-framebuffer-demo", 1,
            &entry, &stack, &brk_base, &brk_limit);
        thread_t *sdl_demo = pml4
            ? thread_create_user("linux-sdl3-framebuffer", entry, stack,
                                 pml4, 0, 0)
            : 0;
        if (!sdl_demo || thread_set_linux_aarch64_abi(sdl_demo) != 0 ||
            thread_set_linux_aarch64_brk(sdl_demo, brk_base, brk_limit) != 0 ||
            thread_set_linux_aarch64_vfs_rights(
                sdl_demo, THREAD_LINUX_VFS_READ) != 0 ||
            thread_set_linux_display_access(sdl_demo, 1) != 0 ||
            thread_start(sdl_demo) != 0)
            kpanic("AArch64: failed to start SDL3 framebuffer application");
        kprintf("AArch64: launched authorized SDL3 Linux framebuffer app\n");
    }
    if (mesa_module_rc == 0) {
        if (!framebuffer_get_surface()) {
            kprintf("AArch64: Mesa framebuffer demo skipped; no display\n");
        } else if (!mesa_demo_image || !mesa_demo_size ||
                   (uintptr_t)mesa_demo_image > UINTPTR_MAX - mesa_demo_size) {
            kpanic("AArch64: Mesa framebuffer boot module is invalid");
        } else {
            uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
            uint64_t pml4 = load_elf64_aarch64_driver(
                mesa_demo_image, mesa_demo_size,
                "/bin/os-mesa-egl-demo", 1,
                &entry, &stack, &brk_base, &brk_limit);
            thread_t *mesa_demo = pml4
                ? thread_create_user("linux-mesa-egl-framebuffer", entry,
                                     stack, pml4, 0, 0)
                : 0;
            if (!mesa_demo || thread_set_linux_aarch64_abi(mesa_demo) != 0 ||
                thread_set_linux_aarch64_brk(
                    mesa_demo, brk_base, brk_limit) != 0 ||
                thread_set_linux_aarch64_vfs_rights(
                    mesa_demo, THREAD_LINUX_VFS_READ) != 0 ||
                thread_set_linux_display_access(mesa_demo, 1) != 0 ||
                thread_start(mesa_demo) != 0)
                kpanic("AArch64: failed to launch Mesa EGL framebuffer application");
            kprintf("AArch64: launched authorized Linux EGL softpipe app\n");
        }
    }
}

void kmain(void) {
    interrupts_disable();
    const uint64_t *entropy_values;
    size_t entropy_count;
    boot_entropy_values(&entropy_values, &entropy_count);
    if (kernel_rng_init(entropy_values, entropy_count) != 0) {
        serial_init();
        kpanic("no boot or hardware entropy source; refusing insecure boot");
    }
    if (stack_guard_init() != 0) {
        serial_init();
        kpanic("unable to initialize stack canary");
    }
    g_hhdm_offset = hhdm_req.response ? hhdm_req.response->offset : 0;
    if (!limine_base_revision_supported((const struct limine_base_revision *)&base_revision))
        kpanic("Limine base revision unsupported");
    if (!hhdm_req.response || !memmap_req.response) kpanic("missing Limine memory response");
    struct limine_rsdp_response *rsdp_response = rsdp_req.response;
    if (rsdp_response && rsdp_response->address) {
        uint64_t rsdp_virtual = (uint64_t)(uintptr_t)rsdp_response->address;
        if (rsdp_virtual < g_hhdm_offset)
            kpanic("Limine RSDP address is outside the higher-half direct map");
        g_acpi_rsdp_physical = rsdp_virtual - g_hhdm_offset;
    }
    acpica_osl_set_hhdm(g_hhdm_offset);
    if (g_acpi_rsdp_physical)
        acpica_osl_set_rsdp(g_acpi_rsdp_physical);
    smp_early_init();
    pmm_init(g_hhdm_offset, memmap_req.response);
    (void)framebuffer_reserve_boot_response(framebuffer_req.response);
    uint64_t usable = 0;
    for (uint64_t i = 0; i < memmap_req.response->entry_count; ++i) {
        struct limine_memmap_entry *e = memmap_req.response->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) {
            if (e->length > UINT64_MAX - usable)
                kpanic("usable memory size overflows");
            usable += e->length;
        }
    }
    kmalloc_init();
    vmm_init();
    aarch64_platform_early_init();
    smp_enable_guarded_stacks();
    fdt_view_t dtb;
    fdt_gicv2_regs_t gic_regs;
    fdt_mmio_region_t uart_regs;
    fdt_mmio_region_t aux_uart_regs;
    uint32_t uart_irq_line;
    uint64_t realtime_epoch_seconds = 0;
    int realtime_rtc_available = 0;
    if (dtb_req.response && dtb_req.response->dtb_ptr) {
        if (fdt_open(dtb_req.response->dtb_ptr, &dtb) != 0)
            kpanic("aarch64: rejected malformed or unsupported DTB");
    } else {
        kpanic("aarch64: Limine supplied no DTB; refusing guessed MMIO addresses");
    }
    int qemu_virt_dtb = fdt_root_compatible_has(&dtb, "linux,dummy-virt");
    if (qemu_virt_dtb < 0)
        kpanic("aarch64: malformed DTB root compatible list");
    acpica_osl_set_qemu_ged_mmio(qemu_virt_dtb == 1);
    /* Exercise repeated compatible-node discovery against the DTB Limine
     * actually supplied. This only validates described windows; do not start
     * a bus-mastering virtio device until AArch64 has SMMU DMA isolation. */
    uint32_t virtio_mmio_count = 0;
    fdt_mmio_region_t virtio_mmio;
    while (virtio_mmio_count < 32U &&
           fdt_find_root_mmio_compatible_at(
               &dtb, "virtio,mmio", virtio_mmio_count, 0x200ULL,
               &virtio_mmio) == 0)
        virtio_mmio_count++;
    /* Do not infer that DMA is usable just because an SMMUv3 appears in the
     * DTB. Global bypass abort can deny traffic without translation tables;
     * DMA stays unavailable until domains, queues, and fault handling exist. */
    fdt_mmio_region_t smmu_regs = {0};
    int smmu_discovery = fdt_find_root_mmio_compatible(
        &dtb, "arm,smmu-v3", &smmu_regs);
    int smmu_prepare_result = SMMUV3_PREPARE_ERROR_UNSUPPORTED;
    /* Validate and bring up the DTB-described UART before parsing interrupt
     * routing, so failures in the GIC/IRQ path remain diagnosable. */
    if (fdt_find_root_mmio_compatible_at(
            &dtb, "arm,pl011", 0U, 0x1000U, &uart_regs) != 0 ||
        serial_set_mmio_region(uart_regs.base, uart_regs.size) != 0)
        kpanic("aarch64: DTB lacks a safe PL011 MMIO region");
    static const uint8_t aux_mouse_profile_marker[] = {
        'A', 'U', 'X', 'M', 'S', 'M', '1'
    };
    const char *aux_mouse_marker = 0;
    uint64_t aux_mouse_marker_size = 0;
    int aux_mouse_module_rc = boot_module_find(
        "input:aux-pl011-mouse", &aux_mouse_marker,
        &aux_mouse_marker_size);
    int aux_mouse_profile = aux_mouse_module_rc == 0 &&
        aux_mouse_marker != 0 &&
        aux_mouse_marker_size == sizeof(aux_mouse_profile_marker) &&
        memcmp(aux_mouse_marker, aux_mouse_profile_marker,
               sizeof(aux_mouse_profile_marker)) == 0;
    int aux_uart_fdt_rc = aux_mouse_profile
        ? fdt_find_root_mmio_compatible_at(
            &dtb, "arm,pl011", 1U, 0x1000U, &aux_uart_regs)
        : -1;
    int aux_uart_map_rc = aux_uart_fdt_rc == 0
        ? serial_set_aux_mmio_region(aux_uart_regs.base, aux_uart_regs.size)
        : -1;
    int aux_uart_present = aux_mouse_profile && aux_uart_fdt_rc == 0 &&
        aux_uart_map_rc == 0;
    serial_init();
    int keyboard_ready = keyboard_init() == 0;
    kprintf("input: auxiliary PL011 module=%d profile=%u size=%lu FDT=%d base=%lx region=%lx MMIO=%d mapped=%u\n",
            aux_mouse_module_rc, (uint64_t)aux_mouse_profile,
            aux_mouse_marker_size, aux_uart_fdt_rc,
            aux_uart_fdt_rc == 0 ? aux_uart_regs.base : 0,
            aux_uart_fdt_rc == 0 ? aux_uart_regs.size : 0,
            aux_uart_map_rc, (uint64_t)serial_aux_available());
    int aux_uart_init_rc = aux_uart_present ? serial_init_aux() : -1;
    int aux_mouse_ready = aux_uart_init_rc == 0 &&
        serial_aux_available();
    kprintf("input: auxiliary PL011 init=%d mapped=%u\n",
            aux_uart_init_rc, (uint64_t)serial_aux_available());
    if (aux_mouse_ready) keyboard_set_aux_serial_mouse_mode(1);
    if (keyboard_ready)
        kprintf(aux_mouse_ready
                    ? "input: primary PL011 keyboard and authorized auxiliary PL011 mouse ready\n"
                    : "input: PL011 serial text keyboard ready; no pointer device\n");
    framebuffer_report_boot_reservation();
    kprintf("aarch64: FDT QEMU virt root-compatible match=%lu\n",
            (uint64_t)qemu_virt_dtb);
    if (virtio_mmio_count) {
        kprintf("aarch64: FDT indexed virtio-mmio discovery found %lu slots; DMA disabled pending SMMU isolation\n",
                (uint64_t)virtio_mmio_count);
    } else {
        kprintf("aarch64: supplied FDT has no indexed virtio-mmio nodes\n");
    }
    if (smmu_discovery == 0 && smmu_regs.size >= 0x20000ULL) {
        smmuv3_caps_t smmu_caps;
        int smmu_probe_result = smmuv3_probe(
            smmu_regs.base, smmu_regs.size, &smmu_caps);
        if (smmu_probe_result == 0) {
            uint32_t gbpa_after = smmu_caps.gbpa;
            int global_abort = smmuv3_enable_global_abort(
                smmu_regs.base, smmu_regs.size, &gbpa_after) == 0;
            if (global_abort && smmu_caps.default_deny_candidate)
                smmu_prepare_result = smmuv3_prepare_isolated_mode(
                    smmu_regs.base, smmu_regs.size, &smmu_caps);
            kprintf("aarch64: SMMUv3 IDR0=%lx IDR1=%lx SID bits=%lu OAS bits=%lu CMDQ=%lu EVTQ=%lu deny-candidate=%lu control-idle=%lu tables-preset=%lu queues-preset=%lu relaxed-ordering=%lu GBPA-update=%lu smmu-enabled=%lu global-abort=%lu GBPA=%lx; SMMU translation and DMA drivers remain disabled\n",
                    (uint64_t)smmu_caps.idr0,
                    (uint64_t)smmu_caps.idr1,
                    (uint64_t)smmu_caps.stream_id_bits,
                    (uint64_t)smmu_caps.output_address_bits,
                    (uint64_t)smmu_caps.command_queue_log2,
                    (uint64_t)smmu_caps.event_queue_log2,
                    (uint64_t)smmu_caps.default_deny_candidate,
                    (uint64_t)smmu_caps.control_idle_at_probe,
                    (uint64_t)smmu_caps.tables_preset,
                    (uint64_t)smmu_caps.queues_preset,
                    (uint64_t)smmu_caps.relaxed_ordering_supported,
                    (uint64_t)smmu_caps.gbpa_update_at_probe,
                    (uint64_t)smmu_caps.smmu_enabled_at_probe,
                    (uint64_t)global_abort,
                    (uint64_t)gbpa_after);
            if (smmu_prepare_result == 0) {
                kprintf("aarch64: SMMUv3 command queue and two-level stream table ready; CMDQ enabled, SMMUEN clear, DMA disabled\n");
            } else {
                kprintf("aarch64: SMMUv3 command queue preparation failed code=%lu; global abort remains the DMA guard\n",
                        (uint64_t)(-smmu_prepare_result));
            }
        } else {
            uint64_t smmu_pages = smmu_regs.size / PAGE_SIZE +
                (smmu_regs.size % PAGE_SIZE != 0U);
            pmm_log_phys_range_memmap(smmu_regs.base, smmu_pages);
            kprintf("aarch64: SMMUv3 probe failed code=%lu base=%lx size=%lx reserved=%lu device-mmio=%lu IDR0=%lx IDR1=%lx IDR5=%lx; device DMA remains disabled\n",
                    (uint64_t)(-smmu_probe_result),
                    smmu_regs.base, smmu_regs.size,
                    (uint64_t)pmm_phys_range_is_reserved(
                        smmu_regs.base, smmu_pages),
                    (uint64_t)pmm_phys_range_is_device_mmio(
                        smmu_regs.base, smmu_pages),
                    (uint64_t)smmu_caps.idr0,
                    (uint64_t)smmu_caps.idr1,
                    (uint64_t)smmu_caps.idr5);
        }
    } else if (smmu_discovery == 0) {
        kprintf("aarch64: FDT SMMUv3 window is undersized; device DMA remains disabled\n");
    } else {
        kprintf("aarch64: no unique supported SMMUv3 window; device DMA remains disabled\n");
    }
    /* Close SMMUv3's global-bypass DMA path before scanning PCI functions.
     * The subsequent ECAM pass still disables bus mastering and features on
     * each function; a failed scan leaves PCI unavailable. */
    int pci_ecam_ready = pci_aarch64_init(&dtb) == 0;
    kprintf("aarch64: generic PCI ECAM read-only access %s\n",
            pci_ecam_ready ? "ready" : "unavailable or unsafe");
    kprintf("aarch64: PL011 validated at %lx; parsing GIC and IRQ routing\n",
            uart_regs.base);
    if (framebuffer_init(framebuffer_req.response) == 0) {
        const framebuffer_surface_t *display = framebuffer_get_surface();
        kprintf("display: RGB framebuffer ready (%lu x %lu, %lu pixels/row)\n",
                display->width, display->height, display->pitch_pixels);
        boot_display_memobj_aarch64 = framebuffer_get_memobj();
        if (!boot_display_memobj_aarch64)
            kprintf("AArch64 display: user mapping capability unavailable\n");
    } else {
        kprintf("display: no supported RGB32 framebuffer\n");
    }
    if (g_acpi_rsdp_physical) {
        aarch64_acpi_root_t acpi_root;
        if (aarch64_acpi_validate_root(g_acpi_rsdp_physical,
                                       &acpi_root) == 0) {
            kprintf("aarch64: validated ACPI root at %lx, %lu bytes, %lu-byte entries\n",
                    acpi_root.root_table_physical,
                    (uint64_t)acpi_root.root_table_length,
                    (uint64_t)acpi_root.entry_size);
            uint64_t madt_physical = 0;
            uint32_t madt_length = 0;
            int madt_result = aarch64_acpi_find_table(
                &acpi_root, "APIC", &madt_physical, &madt_length);
            if (madt_result == 0) {
                kprintf("aarch64: checksummed ACPI MADT found at %lx (%lu bytes); FDT remains authoritative\n",
                        madt_physical, (uint64_t)madt_length);
                aarch64_acpi_gic_t acpi_gic;
                int gic_result = aarch64_acpi_parse_madt_gic(
                    madt_physical, &acpi_gic);
                if (gic_result == 0)
                    kprintf("aarch64: MADT GICD=%lx GICC=%lx version=%u (discovery only)\n",
                            acpi_gic.distributor_base,
                            acpi_gic.cpu_interface_base,
                            (uint64_t)acpi_gic.gic_version);
                else
                    kprintf("aarch64: MADT has no supported GICD record or is malformed\n");
            } else if (madt_result == 1) {
                kprintf("aarch64: no valid ACPI MADT; FDT remains authoritative\n");
            } else {
                kprintf("aarch64: ACPI root table entries rejected; FDT remains authoritative\n");
            }
        } else {
            kprintf("aarch64: rejected invalid or non-firmware ACPI root; continuing with FDT\n");
        }
    } else {
        kprintf("aarch64: no ACPI RSDP; using FDT firmware description\n");
    }
    if (fdt_find_gicv2_regs(&dtb, &gic_regs) != 0)
        kpanic("aarch64: DTB lacks a supported GICv2 layout");
    fdt_mmio_region_t smmu_irq_regs = {0};
    fdt_smmuv3_irqs_t smmu_irqs = {0};
    int smmu_fault_routes_ready = 0;
    if (fdt_find_smmuv3_irqs(&dtb, &gic_regs, &smmu_irq_regs,
                             &smmu_irqs) == 0) {
        int route_authorized = 0;
        if (smmu_irq_regs.base == smmu_regs.base &&
            smmu_irq_regs.size == smmu_regs.size) {
            if ((smmu_irqs.present_mask & FDT_SMMUV3_IRQ_COMBINED) &&
                aarch64_platform_authorize_spi(
                    smmu_irqs.combined_line) == 0) {
                route_authorized = 1;
            } else if ((smmu_irqs.present_mask &
                        (FDT_SMMUV3_IRQ_EVENTQ | FDT_SMMUV3_IRQ_GERROR)) ==
                           (FDT_SMMUV3_IRQ_EVENTQ | FDT_SMMUV3_IRQ_GERROR) &&
                       aarch64_platform_authorize_spi(
                           smmu_irqs.eventq_line) == 0 &&
                       aarch64_platform_authorize_spi(
                           smmu_irqs.gerror_line) == 0) {
                route_authorized = 1;
            }
        }
        smmu_fault_routes_ready = route_authorized;
        kprintf("aarch64: SMMUv3 IRQ routes discovered mask=%lx edge=%lx eventq=%lu gerror=%lu priq=%lu cmdq-sync=%lu combined=%lu; fault setup deferred until scheduler startup\n",
                (uint64_t)smmu_irqs.present_mask,
                (uint64_t)smmu_irqs.edge_mask,
                (uint64_t)smmu_irqs.eventq_line,
                (uint64_t)smmu_irqs.gerror_line,
                (uint64_t)smmu_irqs.priq_line,
                (uint64_t)smmu_irqs.cmdq_sync_line,
                (uint64_t)smmu_irqs.combined_line);
    } else {
        kprintf("aarch64: SMMUv3 named GIC IRQ routes unavailable or unsupported; routes not enabled, DMA disabled\n");
    }
    if (fdt_find_root_mmio_irq_compatible_at(
            &dtb, "arm,pl011", 0U, &gic_regs, &uart_regs,
            &uart_irq_line) != 0)
        kpanic("aarch64: DTB PL011 interrupt route is unsupported");
    uint64_t gicd_end = gic_regs.distributor_base + gic_regs.distributor_size;
    uint64_t gicc_end = gic_regs.cpu_interface_base +
                        gic_regs.cpu_interface_size;
    uint64_t uart_end = uart_regs.base + uart_regs.size;
    if ((uart_regs.base < gicd_end && gic_regs.distributor_base < uart_end) ||
        (uart_regs.base < gicc_end && gic_regs.cpu_interface_base < uart_end))
        kpanic("aarch64: DTB UART window overlaps GIC controls");
    fdt_mmio_region_t gicd_region = {
        .base = gic_regs.distributor_base,
        .size = gic_regs.distributor_size,
    };
    fdt_mmio_region_t gicc_region = {
        .base = gic_regs.cpu_interface_base,
        .size = gic_regs.cpu_interface_size,
    };
    realtime_rtc_available =
        aarch64_read_pl031_seconds(&dtb, &gicd_region, &gicc_region,
                                   &uart_regs,
                                   &realtime_epoch_seconds) == 0;
    if (aarch64_platform_set_gic_regs(
            gic_regs.distributor_base, gic_regs.distributor_size,
            gic_regs.cpu_interface_base, gic_regs.cpu_interface_size) != 0 ||
        aarch64_platform_authorize_spi(uart_irq_line) != 0)
        kpanic("aarch64: DTB device windows are not safe/reserved");
    if (driver_manager_prepare_aarch64(&dtb, &gic_regs, &uart_regs,
                                       uart_irq_line) != 0)
        kpanic("aarch64: driver manifests could not be prepared safely");
    kprintf("=== AArch64 kernel: Limine boot ===\n");
    kprintf("hhdm=%lx usable=%lu MiB\n", g_hhdm_offset, usable / (1024 * 1024));
    kprintf("aarch64: FDT v17 GICD=%lx GICC=%lx PL011=%lx IRQ=%lu (%lu-byte blob)\n",
            gic_regs.distributor_base, gic_regs.cpu_interface_base,
            uart_regs.base, (uint64_t)uart_irq_line,
            (uint64_t)dtb.total_size);
    aarch64_platform_init();
    kprintf("M11-A: EL1 exceptions, GIC and timer ready\n");
    if (realtime_rtc_available) {
        kernel_clock_init_realtime(realtime_epoch_seconds, apic_ticks());
        kprintf("clock: realtime initialized from DTB-described PL031 (UTC assumed)\n");
    } else {
        kprintf("clock: realtime unavailable; no safe, valid PL031 RTC found\n");
    }

    sched_init();
    if (smmu_prepare_result == 0 && smmu_fault_routes_ready) {
        int smmu_fault_result =
            smmuv3_enable_fault_reporting(&smmu_irqs);
        if (smmu_fault_result == 0) {
            int smmu_translation_result = pci_ecam_ready
                ? smmuv3_enable_isolated_translation() : -1;
            smmuv3_fault_status_t fault_status;
            (void)smmuv3_get_fault_status(&fault_status);
            kprintf("aarch64: SMMUv3 EVTQ/GERROR reporting active=%lu SMMUEN=%lu isolated-translation=%lu CAP_DMA=disabled\n",
                    (uint64_t)fault_status.fault_reporting_ready,
                    (uint64_t)fault_status.translation_enabled,
                    (uint64_t)(smmu_translation_result == 0));
        } else {
            kprintf("aarch64: SMMUv3 fault reporting setup failed; global abort remains the DMA guard\n");
        }
    } else if (smmu_prepare_result == 0) {
        kprintf("aarch64: SMMUv3 fault reporting routes unavailable; global abort remains the DMA guard\n");
    }
    syscall_init();
    if (cherryusb_osal_selftest() != 0)
        kpanic("AArch64 CherryUSB OSAL startup check failed");
    kprintf("AArch64 CherryUSB OSAL sem/mutex/mqueue wakeup PASS\n");
    if (bootdisk_register_module("fs:fat-demo", 0) == 0) {
        FRESULT fat_result = fatfs_mount_root();
        if (fat_result == FR_OK && fatfs_vfs_register_root() == 0) {
            kprintf("storage: FatFs FAT12 RAM boot volume mounted at /\n");
            if (verify_aarch64_fatfs_vfs_read() == 0)
                kprintf("storage: AArch64 VFS read/compare /README.TXT PASS\n");
            else
                kprintf("storage: AArch64 VFS read/compare /README.TXT FAIL\n");
        } else {
            fatfs_unmount_root();
            kprintf("storage: AArch64 FAT12 mount failed (FatFs=%u)\n",
                    (uint64_t)fat_result);
        }
    } else {
        kprintf("storage: no valid fs:fat-demo module; continuing without root volume\n");
    }
    if (tmpfs_vfs_mount("/tmp") == 0)
        kprintf("storage: AArch64 tmpfs mounted at /tmp\n");
    else
        kprintf("storage: AArch64 tmpfs /tmp mount failed; root FAT /tmp remains\n");
    const char *ext_image = 0;
    uint64_t ext_size = 0;
    if (boot_module_find("fs:ext-demo", &ext_image, &ext_size) == 0 &&
        bootdisk_register_module("fs:ext-demo", 1) == 0 &&
        (ext_size % 512U) == 0 &&
        lwext4_vfs_mount(1, 0, ext_size / 512U, "/ext", false,
                         false) == 0) {
        kprintf("storage: AArch64 lwext4 ext volume mounted read-write on RAM at /ext\n");
        if (prepare_home_directory("/ext/home") != 0)
            kprintf("storage: volatile home directory unavailable\n");
        if (verify_aarch64_lwext4_vfs_read() == 0)
            kprintf("storage: AArch64 VFS read/compare /ext/README.TXT PASS\n");
        else
            kprintf("storage: AArch64 VFS read/compare /ext/README.TXT FAIL\n");
        if (verify_aarch64_lwext4_vfs_write() == 0)
            kprintf("storage: AArch64 lwext4 VFS create/write/sync/read/unlink PASS\n");
        else
            kprintf("storage: AArch64 lwext4 VFS create/write/sync/read/unlink FAIL\n");
    } else {
        kprintf("storage: AArch64 optional lwext4 boot volume unavailable\n");
    }
    const char *mlibc_ld_image = 0;
    const char *mlibc_libc_image = 0;
    uint64_t mlibc_ld_size = 0, mlibc_libc_size = 0;
    if (boot_module_find("lib:ld.so", &mlibc_ld_image, &mlibc_ld_size) == 0 &&
        boot_module_find("lib:libc.so", &mlibc_libc_image,
                         &mlibc_libc_size) == 0 &&
        mlibc_ld_image && mlibc_libc_image && mlibc_ld_size &&
        mlibc_libc_size && module_vfs_mount() == 0)
        kprintf("storage: AArch64 immutable mlibc runtime mounted at /lib\n");
    if (null_vfs_mount() != 0)
        kpanic("AArch64 failed to mount /dev/null compatibility device");
    smp_start_aps();
    int storage_check = storage_smp_selftest();
    if (storage_check == 0)
        kprintf("storage: AArch64 lwext4 two-worker file check PASS\n");
    else if (storage_check == 1)
        kprintf("storage: AArch64 lwext4 SMP file check skipped (no ext volume)\n");
    else
        kpanic("AArch64 lwext4 SMP file operation check failed");
    sched_process_metrics_selftest();
    if (lwip_service_start() == 0)
        kprintf("network: lwIP NO_SYS core and loopback service started\n");
    else
        kprintf("network: lwIP core initialization failed\n");
    endpoint_t *ep = endpoint_create();
    if (!ep) kpanic("endpoint allocation failed");
    endpoint_t *printer_service_ep = endpoint_create();
    if (!printer_service_ep)
        kpanic("printer service endpoint allocation failed");
    endpoint_t *fault_ep = endpoint_create();
    if (!fault_ep) kpanic("driver supervisor endpoint allocation failed");
    thread_t *svc = thread_create("echo", echo_service, 0);
    if (!svc) kpanic("service thread allocation failed");
    service_ep = cap_install(svc, OBJ_ENDPOINT, ep, CAP_READ | CAP_WRITE);
    if (service_ep < 0 || thread_start(svc) != 0)
        kpanic("echo service initialization failed");
    const char *supervisor_image = 0;
    uint64_t supervisor_image_size = 0;
    if (boot_module_find("user:supervisor", &supervisor_image,
                         &supervisor_image_size) != 0 ||
        (uintptr_t)supervisor_image > UINTPTR_MAX - supervisor_image_size)
        kpanic("AArch64: missing or invalid user supervisor module");
    const char *supervisor_argv[] = {"driver-supervisor"};
    uint64_t supervisor_entry = 0, supervisor_stack = 0;
    uint64_t supervisor_pt = load_elf64_aarch64_image_args(
        supervisor_image, supervisor_image_size,
        "/system/services/driver-supervisor", supervisor_argv, 1,
        0, 0, 0, &supervisor_entry, &supervisor_stack, 0, 0);
    if (!supervisor_pt)
        kpanic("AArch64: could not load user driver supervisor");
    thread_t *driver_supervisor = thread_create_user(
        "driver-supervisor", supervisor_entry, supervisor_stack,
        supervisor_pt, 0, 0);
    if (!driver_supervisor)
        kpanic("AArch64: could not create user driver supervisor");
    int fault_handle = cap_install(driver_supervisor, OBJ_ENDPOINT, fault_ep,
                                   CAP_READ | CAP_WRITE);
    if (fault_handle != 0)
        kpanic("AArch64: unexpected supervisor event handle %d", fault_handle);
    int manager_handle = driver_manager_install_aarch64(
        driver_supervisor, fault_ep, ep, printer_service_ep);
    if (manager_handle != 1)
        kpanic("AArch64: unexpected driver-manager handle %d", manager_handle);
    if (thread_start(driver_supervisor) != 0)
        kpanic("AArch64: user driver supervisor start failed");
    interrupts_enable();
    smp_progress_selftest();
#if defined(OS_SMP_STRESS_TEST)
    smp_stability_selftest();
#endif
    if (driver_manager_start_manifest_aarch64(
            driver_supervisor, manager_handle,
            AARCH64_NVME_BLOCK_MANIFEST_ID) != 0)
        kprintf("storage: AArch64 NVMe manifest unavailable; skipping /data\n");
    mount_aarch64_persistent_data();
    /* Count this boot before the desktop can be started. */
    system_boot_note_start();
    vfs_seal_mounts();
    kprintf("storage: AArch64 VFS mount table sealed after boot storage discovery\n");
    thread_t *spin = thread_create("spinner", spinner, 0);
    if (!spin || thread_start(spin) != 0) kpanic("spinner allocation failed");

    const char *user_image = 0;
    uint64_t user_image_size = 0;
    if (boot_module_find("user:root", &user_image, &user_image_size) != 0 ||
        (uintptr_t)user_image > UINTPTR_MAX - user_image_size)
        kpanic("AArch64: missing or invalid root task module");
    uint64_t root_pt = load_user_image(user_image,
                                       user_image + user_image_size);
    if (!root_pt) kpanic("AArch64: could not load root task image");
    thread_t *root = thread_create_user("root-a64", 0x400000, 0x80000000,
                                       root_pt, 0, 0);
    if (!root) kpanic("EL0 thread allocation failed");
    int h = cap_install(root, OBJ_ENDPOINT, ep, CAP_READ | CAP_WRITE);
    if (h != 0) kpanic("unexpected endpoint handle %d", h);
    if (memobj_broker_install(root, MEMOBJ_DEFAULT_BROKER_PAGES) < 0)
        kpanic("AArch64: could not install root Memory Broker capability");
    if (boot_display_memobj_aarch64) {
        int display_cap = cap_install(root, OBJ_MEMOBJ,
                                      boot_display_memobj_aarch64,
                                      CAP_READ | CAP_WRITE);
        if (display_cap != 2)
            kpanic("AArch64: unexpected display cap %d", display_cap);
    }
    if (thread_start(root) != 0) kpanic("EL0 task start failed");

    const char *osapp_image = 0;
    uint64_t osapp_image_size = 0;
    if (boot_module_find(OS_APP_PACKAGE_HELLO_MODULE_TAG, &osapp_image,
                         &osapp_image_size) != 0 ||
        (uintptr_t)osapp_image > UINTPTR_MAX - osapp_image_size)
        kpanic("AArch64: missing or invalid OS-native Hello image");
    const char *osapp_argv[] = {OS_APP_PACKAGE_HELLO_APPLICATION_ID};
    uint64_t osapp_entry = 0, osapp_stack = 0;
    uint64_t osapp_brk_base = 0, osapp_brk_limit = 0;
    uint64_t osapp_pt = load_elf64_aarch64_image_args(
        osapp_image, osapp_image_size, OS_APP_PACKAGE_HELLO_EXECFN,
        osapp_argv, 1,
        0, 0, AARCH64_ELF_LOAD_PROCESS_STACK,
        &osapp_entry, &osapp_stack,
        &osapp_brk_base, &osapp_brk_limit);
    if (!osapp_pt) kpanic("AArch64: could not load OS-native Hello image");
    thread_t *osapp_hello = thread_create_user(
        OS_APP_PACKAGE_HELLO_BOOT_THREAD_NAME, osapp_entry, osapp_stack,
        osapp_pt, 0, 0);
    if (!osapp_hello || thread_start(osapp_hello) != 0)
        kpanic("AArch64: could not start OS-native Hello application");

    const char *linux_smoke_image = 0;
    uint64_t linux_smoke_size = 0;
    if (boot_module_find("user:linux-aarch64-smoke", &linux_smoke_image,
                         &linux_smoke_size) != 0 ||
        (uintptr_t)linux_smoke_image > UINTPTR_MAX - linux_smoke_size)
        kpanic("AArch64: missing or invalid Linux ABI smoke module");
    uint64_t linux_smoke_entry = 0, linux_smoke_stack = 0;
    uint64_t linux_smoke_brk_base = 0, linux_smoke_brk_limit = 0;
    uint64_t linux_smoke_pt = load_elf64_aarch64_driver(
        linux_smoke_image, linux_smoke_size, "linux-aarch64-smoke",
        1, &linux_smoke_entry,
        &linux_smoke_stack, &linux_smoke_brk_base,
        &linux_smoke_brk_limit);
    if (!linux_smoke_pt)
        kpanic("AArch64: could not load Linux ABI smoke ELF");
    thread_t *linux_smoke = thread_create_user(
        "linux-aarch64-smoke", linux_smoke_entry, linux_smoke_stack,
        linux_smoke_pt, 0, 0);
    if (!linux_smoke || thread_set_linux_aarch64_abi(linux_smoke) != 0 ||
        thread_set_linux_aarch64_brk(linux_smoke, linux_smoke_brk_base,
                                     linux_smoke_brk_limit) != 0 ||
        thread_set_linux_aarch64_vfs_rights(
            linux_smoke, THREAD_LINUX_VFS_READ |
                             THREAD_LINUX_VFS_WRITE) != 0 ||
        thread_start(linux_smoke) != 0)
        kpanic("AArch64: could not start Linux ABI smoke task");

    const char *mlibc_image = 0;
    uint64_t mlibc_image_size = 0;
    if (boot_module_find("user:mlibc-aarch64-static-smoke", &mlibc_image,
                         &mlibc_image_size) == 0 &&
        (uintptr_t)mlibc_image <= UINTPTR_MAX - mlibc_image_size) {
        uint64_t mlibc_entry = 0, mlibc_stack = 0;
        uint64_t mlibc_brk_base = 0, mlibc_brk_limit = 0;
        uint64_t mlibc_pt = load_elf64_aarch64_driver(
            mlibc_image, mlibc_image_size,
            "mlibc-aarch64-static-smoke", 1, &mlibc_entry, &mlibc_stack,
            &mlibc_brk_base, &mlibc_brk_limit);
        thread_t *mlibc = mlibc_pt
            ? thread_create_user("mlibc-aarch64-static-smoke", mlibc_entry,
                                 mlibc_stack, mlibc_pt, 0, 0)
            : 0;
        if (!mlibc || thread_set_linux_aarch64_abi(mlibc) != 0 ||
            thread_set_linux_aarch64_brk(mlibc, mlibc_brk_base,
                                         mlibc_brk_limit) != 0 ||
            thread_set_linux_aarch64_vfs_rights(
                mlibc, THREAD_LINUX_VFS_READ) != 0 ||
            thread_start(mlibc) != 0)
            kpanic("AArch64: could not start static mlibc smoke task");
    } else {
        kprintf("AArch64: static mlibc smoke image not configured\n");
    }
    const char *dynamic_mlibc_image = 0;
    uint64_t dynamic_mlibc_size = 0;
    if (boot_module_find("user:mlibc-aarch64-dynamic-smoke",
                         &dynamic_mlibc_image, &dynamic_mlibc_size) == 0 &&
        (uintptr_t)dynamic_mlibc_image <= UINTPTR_MAX - dynamic_mlibc_size) {
        uint64_t dynamic_entry = 0, dynamic_stack = 0;
        uint64_t dynamic_brk_base = 0, dynamic_brk_limit = 0;
        uint64_t dynamic_pt = load_elf64_aarch64_driver(
            dynamic_mlibc_image, dynamic_mlibc_size,
            "/bin/mlibc-aarch64-dynamic-smoke", 1,
            &dynamic_entry, &dynamic_stack,
            &dynamic_brk_base, &dynamic_brk_limit);
        thread_t *dynamic_mlibc = dynamic_pt
            ? thread_create_user("linux-mlibc-aarch64-dynamic",
                                 dynamic_entry, dynamic_stack,
                                 dynamic_pt, 0, 0)
            : 0;
        if (!dynamic_mlibc ||
            thread_set_linux_aarch64_abi(dynamic_mlibc) != 0 ||
            thread_set_linux_aarch64_brk(dynamic_mlibc, dynamic_brk_base,
                                         dynamic_brk_limit) != 0 ||
            thread_set_linux_aarch64_vfs_rights(
                dynamic_mlibc, THREAD_LINUX_VFS_READ |
                                   THREAD_LINUX_VFS_WRITE) != 0 ||
            thread_start(dynamic_mlibc) != 0)
            kpanic("AArch64: could not start dynamic mlibc smoke task");
    }
    const char *network_mlibc_image = 0;
    uint64_t network_mlibc_size = 0;
    if (boot_module_find("user:mlibc-aarch64-network-smoke",
                         &network_mlibc_image, &network_mlibc_size) == 0 &&
        (uintptr_t)network_mlibc_image <= UINTPTR_MAX - network_mlibc_size) {
        uint64_t network_entry = 0, network_stack = 0;
        uint64_t network_brk_base = 0, network_brk_limit = 0;
        uint64_t network_pt = load_elf64_aarch64_driver(
            network_mlibc_image, network_mlibc_size,
            "/bin/mlibc-aarch64-network-smoke", 1,
            &network_entry, &network_stack,
            &network_brk_base, &network_brk_limit);
        thread_t *network_mlibc = network_pt
            ? thread_create_user("linux-mlibc-aarch64-network", network_entry,
                                 network_stack, network_pt, 0, 0)
            : 0;
        if (!network_mlibc ||
            thread_set_linux_aarch64_abi(network_mlibc) != 0 ||
            thread_set_linux_network_rights(
                network_mlibc, THREAD_LINUX_NETWORK_CONNECT |
                                   THREAD_LINUX_NETWORK_LISTEN) != 0 ||
            thread_set_linux_aarch64_brk(network_mlibc, network_brk_base,
                                         network_brk_limit) != 0 ||
            thread_set_linux_aarch64_vfs_rights(
                network_mlibc, THREAD_LINUX_VFS_READ |
                                   THREAD_LINUX_VFS_WRITE) != 0 ||
            thread_start(network_mlibc) != 0)
            kpanic("AArch64: could not start mlibc network smoke task");
    }
    const char *wayland_session_image = 0;
    uint64_t wayland_session_size = 0;
    int wayland_session_rc = boot_module_find(
        "user:os-wayland-compositor", &wayland_session_image,
        &wayland_session_size);
    const char *wayland_demo_image = 0;
    uint64_t wayland_demo_size = 0;
    int wayland_demo_rc = wayland_session_rc == 0 ? -1 : boot_module_find(
        "user:os-wayland-demo", &wayland_demo_image, &wayland_demo_size);
    int wayland_session_mode = wayland_session_rc == 0;
    const char *wayland_input_smoke_image = 0;
    uint64_t wayland_input_smoke_size = 0;
    int wayland_input_smoke_mode = boot_module_find(
        "user:os-wayland-input-smoke", &wayland_input_smoke_image,
        &wayland_input_smoke_size) == 0;
    const char *wayland_usb_hid_smoke_image = 0;
    uint64_t wayland_usb_hid_smoke_size = 0;
    int wayland_usb_hid_smoke_mode = boot_module_find(
        "user:os-wayland-usb-hid-smoke", &wayland_usb_hid_smoke_image,
        &wayland_usb_hid_smoke_size) == 0;
    const char *wayland_pointer_smoke_image = 0;
    uint64_t wayland_pointer_smoke_size = 0;
    int wayland_pointer_smoke_mode = boot_module_find(
        "user:os-wayland-pointer-smoke", &wayland_pointer_smoke_image,
        &wayland_pointer_smoke_size) == 0;
    const char *wayland_virtio_input_smoke_image = 0;
    uint64_t wayland_virtio_input_smoke_size = 0;
    int wayland_virtio_input_smoke_mode = boot_module_find(
        "user:os-wayland-virtio-input-smoke",
        &wayland_virtio_input_smoke_image,
        &wayland_virtio_input_smoke_size) == 0;
    const char *wayland_pointer_settings_smoke_image = 0;
    uint64_t wayland_pointer_settings_smoke_size = 0;
    int wayland_pointer_settings_smoke_mode = boot_module_find(
        "user:os-wayland-pointer-settings-smoke",
        &wayland_pointer_settings_smoke_image,
        &wayland_pointer_settings_smoke_size) == 0;
    if (wayland_pointer_settings_smoke_mode && !wayland_session_mode)
        kpanic("AArch64: Settings-driven pointer smoke requires Wayland session mode");
    if ((wayland_input_smoke_mode && wayland_pointer_smoke_mode) ||
        (wayland_usb_hid_smoke_mode &&
         (wayland_input_smoke_mode || wayland_pointer_smoke_mode)))
        kpanic("AArch64: Wayland input smoke profiles conflict");
    if (wayland_virtio_input_smoke_mode &&
        (wayland_session_mode || !wayland_pointer_smoke_mode ||
         wayland_input_smoke_mode || wayland_usb_hid_smoke_mode))
        kpanic("AArch64: VirtIO-input Wayland smoke requires only non-session pointer smoke");
    if (wayland_pointer_smoke_mode && !wayland_virtio_input_smoke_mode) {
        if (aux_mouse_ready) {
            kprintf("input: auxiliary PL011 Microsoft serial mouse smoke mode enabled\n");
        } else {
            keyboard_set_serial_mouse_mode(1);
            kprintf("input: primary PL011 Microsoft serial mouse fallback enabled\n");
        }
    }

    const char *mesa_demo_image = 0;
    uint64_t mesa_demo_size = 0;
    int mesa_module_rc = boot_module_find(
        "user:os-mesa-demo", &mesa_demo_image, &mesa_demo_size);
    endpoint_t *wayland_desktop_endpoint = 0;
    endpoint_t *wayland_app_manager_endpoint = 0;
    int wayland_desktop_server_handle = -1;
    uint64_t wayland_demo_group = 0;
    const char *wayland_image = wayland_session_mode
        ? wayland_session_image : wayland_demo_image;
    uint64_t wayland_image_size = wayland_session_mode
        ? wayland_session_size : wayland_demo_size;
    if (wayland_session_mode || wayland_demo_rc == 0) {
        if (!wayland_image || !wayland_image_size ||
            (uintptr_t)wayland_image > UINTPTR_MAX - wayland_image_size)
            kpanic("AArch64: invalid Wayland compositor module");
        if (!framebuffer_get_surface()) {
            kprintf("AArch64: skipping Wayland demo; no boot framebuffer\n");
        } else {
            uint32_t gpu_count = 0;
            uint64_t gpu_manifests[DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX] = {0};
            uint64_t gpu_slots[DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX] = {0};
            uint64_t gpu_broker_pages = 0;
            char gpu_arg[64] = {0};
            if (wayland_session_mode) {
                const framebuffer_surface_t *surface = framebuffer_get_surface();
                uint32_t candidates = 0;
                if (surface && surface->width && surface->height &&
                    surface->width <= UINT32_MAX / 4U &&
                    surface->height <= UINT64_MAX / (surface->width * 4U)) {
                    uint64_t bytes = surface->width * surface->height * 4U;
                    if (bytes <= OS_GPU_OUTPUT_FRAME_MAX_BYTES &&
                        driver_manager_gpu_output_provider_count_aarch64(
                            &candidates) == 0 &&
                        candidates <= DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX) {
                        for (uint32_t i = 0; i < candidates; ++i) {
                            uint64_t id, slot;
                            if (driver_manager_gpu_output_provider_at_aarch64(
                                    i, &id, &slot) != 0) {
                                kprintf("aarch64 gpu-output: provider enumeration failed\n");
                                break;
                            }
                            if (driver_manager_start_manifest_aarch64(
                                    driver_supervisor, manager_handle, id) != 0) {
                                kprintf("aarch64 gpu-output: provider start failed %lu\n", id);
                                continue;
                            }
                            gpu_manifests[gpu_count] = id;
                            gpu_slots[gpu_count++] = slot;
                        }
                        if (gpu_count) gpu_broker_pages = OS_GPU_OUTPUT_FRAME_BROKER_PAGES;
                    }
                }
            }
            if (gpu_count) {
                static const char prefix[] = "--gpu-output-providers=";
                static const char *const pairs[] = {"3:4", "5:6", "7:8", "9:10"};
                size_t pos = sizeof(prefix) - 1U;
                memcpy(gpu_arg, prefix, pos);
                for (uint32_t i = 0; i < gpu_count; ++i) {
                    if (i) gpu_arg[pos++] = ',';
                    const char *pair = pairs[i];
                    while (*pair) gpu_arg[pos++] = *pair++;
                }
            }
            uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
            const char *wayland_execfn = wayland_session_mode
                ? "/bin/os-wayland-compositor"
                : "/bin/os-wayland-framebuffer-demo";
            const char *wayland_argv[14] = {wayland_execfn};
            uint64_t wayland_argc = 1;
            if (wayland_session_mode) {
                wayland_argv[wayland_argc++] = "--server";
                const char *usb_driver_manifest = 0;
                uint64_t usb_driver_manifest_size = 0;
                if (aux_mouse_ready ||
                    boot_module_find("manifest:driver:cherryusb-host-aarch64",
                                     &usb_driver_manifest,
                                     &usb_driver_manifest_size) == 0)
                    wayland_argv[wayland_argc++] = "--desktop-pointer";
                const char *welcome_test = 0;
                uint64_t welcome_test_size = 0;
                if (boot_module_find("test:wayland-welcome-autostart", &welcome_test,
                                     &welcome_test_size) == 0)
                    wayland_argv[wayland_argc++] = "--no-default-dock-pins";
                wayland_argv[wayland_argc++] = "--desktop-endpoint=1";
                wayland_argv[wayland_argc++] = "--memobj-broker=0";
                wayland_argv[wayland_argc++] = "--app-launcher-endpoint=2";
                if (gpu_count) wayland_argv[wayland_argc++] = gpu_arg;
                if (wayland_pointer_settings_smoke_mode)
                    wayland_argv[wayland_argc++] =
                        "--pointer-settings-smoke";
                const char *start_menu_legacy = 0;
                uint64_t start_menu_legacy_size = 0;
                if (boot_module_find("test:start-menu-legacy",
                                     &start_menu_legacy,
                                     &start_menu_legacy_size) == 0)
                    wayland_argv[wayland_argc++] = "--legacy-start-menu";
            } else if (wayland_usb_hid_smoke_mode)
                wayland_argv[wayland_argc++] = "--usb-hid-smoke";
            else if (wayland_input_smoke_mode)
                wayland_argv[wayland_argc++] = "--input-smoke";
            else if (wayland_pointer_smoke_mode) {
                wayland_argv[wayland_argc++] = "--pointer-smoke";
                if (wayland_virtio_input_smoke_mode)
                    wayland_argv[wayland_argc++] = "--virtio-input-smoke";
            }
            uint64_t pml4 = load_elf64_aarch64_image_args(
                wayland_image, wayland_image_size, wayland_execfn,
                wayland_argv, wayland_argc,
                0, 0, AARCH64_ELF_LOAD_LINUX_PROCESS,
                &entry, &stack, &brk_base, &brk_limit);
            thread_t *wayland_demo = pml4
                ? thread_create_user(wayland_session_mode
                                         ? "linux-wayland-compositor"
                                         : "linux-wayland-framebuffer",
                                     entry, stack, pml4, 0, 0)
                : 0;
            if (!wayland_demo ||
                thread_set_linux_aarch64_abi(wayland_demo) != 0 ||
                thread_set_linux_aarch64_brk(wayland_demo, brk_base,
                                             brk_limit) != 0 ||
                thread_set_linux_aarch64_vfs_rights(
                    wayland_demo,
                    THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE) != 0 ||
                thread_set_linux_display_access(wayland_demo, 1) != 0 ||
                thread_set_linux_input_access(wayland_demo, 1) != 0 ||
                (wayland_session_mode && thread_set_linux_session_credential_access(
                    wayland_demo, 1) != 0) ||
                thread_set_linux_wayland_socket_rights(
                    wayland_demo, THREAD_LINUX_WAYLAND_CONNECT |
                                      THREAD_LINUX_WAYLAND_BIND) != 0)
                kpanic("AArch64: failed to start Wayland compositor");
            if (wayland_session_mode) {
                wayland_desktop_endpoint = endpoint_create();
                int broker_handle = memobj_broker_install(wayland_demo, 16);
                wayland_desktop_server_handle = wayland_desktop_endpoint
                    ? cap_install(wayland_demo, OBJ_ENDPOINT,
                                  wayland_desktop_endpoint,
                                  CAP_READ | CAP_WRITE | CAP_GRANT)
                    : -1;
                if (!wayland_desktop_endpoint || broker_handle != 0 ||
                    wayland_desktop_server_handle != 1)
                    kpanic("AArch64: failed to provision desktop session capabilities");
                const char *driver_control_image = 0;
                uint64_t driver_control_image_size = 0;
                if (boot_module_find("user:driver-control",
                                     &driver_control_image,
                                     &driver_control_image_size) != 0 ||
                    !driver_control_image || !driver_control_image_size ||
                    (uintptr_t)driver_control_image >
                        UINTPTR_MAX - driver_control_image_size)
                    kpanic("AArch64: missing or invalid driver-control service module");
                const char *control_argv[] = {"driver-control-service"};
                uint64_t control_entry = 0, control_stack = 0;
                uint64_t control_pt = load_elf64_aarch64_image_args(
                    driver_control_image, driver_control_image_size,
                    "/system/services/driver-control", control_argv, 1,
                    0, 0, 0, &control_entry, &control_stack, 0, 0);
                thread_t *driver_control = control_pt
                    ? thread_create_user("driver-control-service",
                                         control_entry, control_stack,
                                         control_pt, 0, 0)
                    : 0;
                endpoint_t *driver_control_endpoint = endpoint_create();
                int control_endpoint_handle = driver_control &&
                        driver_control_endpoint
                    ? cap_install(driver_control, OBJ_ENDPOINT,
                                  driver_control_endpoint,
                                  CAP_READ | CAP_WRITE)
                    : -1;
                int control_manager_handle = driver_control
                    ? driver_manager_install_service_cap_aarch64(
                          driver_control)
                    : -1;
                if (!driver_control || !driver_control_endpoint ||
                    control_endpoint_handle != 0 ||
                    control_manager_handle != 1)
                    kpanic("AArch64: failed to provision restricted driver-control service");
                if (thread_start(driver_control) != 0)
                    kpanic("AArch64: failed to start restricted driver-control service");

                wayland_app_manager_endpoint =
                    app_manager_start(driver_control_endpoint,
                                      wayland_desktop_endpoint,
                                      printer_service_ep,
                                      wayland_demo->group_id);
                int app_manager_handle = wayland_app_manager_endpoint
                    ? cap_install(wayland_demo, OBJ_ENDPOINT,
                                  wayland_app_manager_endpoint,
                                  CAP_READ | CAP_WRITE)
                    : -1;
                if (!wayland_app_manager_endpoint || app_manager_handle != 2)
                    kpanic("AArch64: failed to provision app manager capability");
                endpoint_release(wayland_app_manager_endpoint);
                wayland_app_manager_endpoint = 0;
                const char *driver_stop_test_image = 0;
                uint64_t driver_stop_test_size = 0;
                if (boot_module_find("user:aarch64-driver-stop-test",
                                     &driver_stop_test_image,
                                     &driver_stop_test_size) == 0) {
                    const char *stop_test_argv[] = {"aarch64-driver-stop-test"};
                    uint64_t stop_test_entry = 0, stop_test_stack = 0;
                    uint64_t stop_test_pt = load_elf64_aarch64_image_args(
                        driver_stop_test_image, driver_stop_test_size,
                        "/system/tests/aarch64-driver-stop-test",
                        stop_test_argv, 1, 0, 0, 0,
                        &stop_test_entry, &stop_test_stack, 0, 0);
                    thread_t *stop_test_thread = stop_test_pt
                        ? thread_create_user("aarch64-driver-stop-test",
                                             stop_test_entry, stop_test_stack,
                                             stop_test_pt, 0, 0)
                        : 0;
                    int stop_test_handle = stop_test_thread
                        ? cap_install(stop_test_thread, OBJ_ENDPOINT,
                                      driver_control_endpoint,
                                      CAP_READ | CAP_WRITE)
                        : -1;
                    if (!stop_test_pt || !stop_test_thread ||
                        stop_test_handle != 0) {
                        kprintf("a64-driver-stop-test: provisioning failed (pt=%lu thread=%d handle=%d)\n",
                                stop_test_pt, stop_test_thread ? 1 : 0,
                                stop_test_handle);
                    } else if (thread_start(stop_test_thread) != 0) {
                        kprintf("a64-driver-stop-test: thread start failed\n");
                    } else {
                        kprintf("a64-driver-stop-test: launched with driver-control endpoint handle %d\n",
                                stop_test_handle);
                    }
                }
                endpoint_release(driver_control_endpoint);
                /* Only the trusted compositor receives each provider endpoint
                 * and its separate frame broker. Preserve the firmware path
                 * if any capability cannot be installed. */
                int endpoint_handles[DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX];
                int broker_handles[DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX];
                for (uint32_t i = 0; i < gpu_count; ++i) {
                    endpoint_handles[i] = -1;
                    broker_handles[i] = -1;
                }
                int gpu_handoff_ok = 1;
                for (uint32_t i = 0; i < gpu_count; ++i) {
                    endpoint_handles[i] = driver_manager_install_service_endpoint_aarch64(
                        wayland_demo, gpu_manifests[i], gpu_slots[i],
                        DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT, CAP_READ | CAP_WRITE);
                    if (endpoint_handles[i] != 3 + (int)i * 2) {
                        gpu_handoff_ok = 0;
                        break;
                    }
                    broker_handles[i] = memobj_broker_install(wayland_demo, gpu_broker_pages);
                    if (broker_handles[i] != 4 + (int)i * 2) {
                        gpu_handoff_ok = 0;
                        break;
                    }
                }
                if (!gpu_handoff_ok) {
                    sched_lock();
                    for (uint32_t i = gpu_count; i > 0; --i) {
                        if (broker_handles[i - 1U] >= 0)
                            (void)cap_revoke(wayland_demo, broker_handles[i - 1U], CAP_WRITE);
                        if (endpoint_handles[i - 1U] >= 0)
                            (void)cap_revoke(wayland_demo, endpoint_handles[i - 1U],
                                             CAP_READ | CAP_WRITE);
                    }
                    sched_unlock();
                    kprintf("aarch64 gpu-output: handoff failed; retaining framebuffer\n");
                } else if (gpu_count) {
                    kprintf("aarch64 gpu-output: compositor received %u providers\n", gpu_count);
                }
            }
            if (thread_start(wayland_demo) != 0)
                kpanic("AArch64: failed to start Wayland compositor");
            wayland_demo_group = wayland_demo->group_id
                ? wayland_demo->group_id : wayland_demo->id;
            kprintf(wayland_session_mode
                        ? "AArch64: launched persistent Wayland system compositor\n"
                        : "AArch64: launched authorized Wayland compositor smoke\n");
        }
    }
    if (!wayland_session_mode) {
        static framebuffer_launcher_args_t launcher_args;
        launcher_args = (framebuffer_launcher_args_t) {
            .wayland_group = wayland_demo_group,
            .mesa_image = mesa_demo_image, .mesa_size = mesa_demo_size,
            .mesa_rc = mesa_module_rc,
        };
        thread_t *launcher = thread_create("framebuffer-launcher",
                                           framebuffer_demo_launcher,
                                           &launcher_args);
        if (!launcher || thread_start(launcher) != 0)
            kpanic("AArch64: failed to start framebuffer demo launcher");
    }
    if (wayland_session_mode) {
        const char *welcome_test_image = 0;
        uint64_t welcome_test_size = 0;
        int start_welcome = boot_module_find("test:wayland-welcome-autostart",
            &welcome_test_image, &welcome_test_size) == 0;
        const char *dock_secondary_image = 0;
        uint64_t dock_secondary_size = 0;
        int dock_focus_smoke = boot_module_find(
            "user:os-wayland-welcome-dock-secondary",
            &dock_secondary_image, &dock_secondary_size) == 0;
        const char *client_image = 0;
        uint64_t client_size = 0;
        const char *launch_smoke_marker = 0;
        uint64_t launch_smoke_marker_size = 0;
        int app_launch_smoke = boot_module_find(
            "user:os-wayland-app-launch-smoke", &launch_smoke_marker,
            &launch_smoke_marker_size) == 0;
        if (start_welcome && boot_module_find("user:os-wayland-welcome", &client_image,
                             &client_size) == 0 && client_image &&
            client_size && (uintptr_t)client_image <=
                UINTPTR_MAX - client_size) {
            const char *execfn = "/system/apps/welcome";
            const char *argv[5] = { execfn, 0, 0, 0, 0 };
            uint64_t client_argc = 1;
            if (dock_focus_smoke)
                argv[client_argc++] = "--dock-smoke-primary";
            argv[client_argc++] = "--desktop-endpoint=0";
            if (app_launch_smoke)
                argv[client_argc++] = "--launch-smoke";
            uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
            uint64_t page_table = load_elf64_aarch64_image_args(
                client_image, client_size, execfn, argv,
                client_argc, 0, 0, AARCH64_ELF_LOAD_LINUX_PROCESS,
                &entry, &stack, &brk_base, &brk_limit);
            thread_t *client = page_table
                ? thread_create_user("wayland-welcome", entry, stack,
                                     page_table, 0, 0)
                : 0;
            int client_endpoint_handle = client && wayland_desktop_endpoint
                ? cap_install(client, OBJ_ENDPOINT,
                              wayland_desktop_endpoint,
                              CAP_READ | CAP_WRITE)
                : -1;
            if (client && thread_set_linux_aarch64_abi(client) == 0 &&
                thread_set_linux_aarch64_brk(client, brk_base, brk_limit) == 0 &&
                client_endpoint_handle == 0 &&
                thread_set_linux_aarch64_vfs_rights(
                    client, THREAD_LINUX_VFS_READ) == 0 &&
                thread_set_linux_wayland_socket_rights(
                    client, THREAD_LINUX_WAYLAND_CONNECT) == 0 &&
                thread_start(client) == 0) {
                kprintf("AArch64: launched isolated Wayland welcome client (no display/input authority)\n");
            } else {
                kprintf("AArch64: Wayland welcome client could not be started\n");
            }
            if (wayland_desktop_endpoint) {
                endpoint_release(wayland_desktop_endpoint);
                wayland_desktop_endpoint = 0;
            }
            if (dock_focus_smoke) {
                if (!dock_secondary_image || !dock_secondary_size ||
                    (uintptr_t)dock_secondary_image >
                        UINTPTR_MAX - dock_secondary_size)
                    kpanic("AArch64 Wayland Dock focus module is invalid");
                const char *secondary_execfn =
                    "/system/apps/welcome-secondary";
                const char *secondary_argv[] = {
                    secondary_execfn, "--dock-smoke-secondary" };
                uint64_t secondary_entry = 0, secondary_stack = 0;
                uint64_t secondary_brk_base = 0, secondary_brk_limit = 0;
                uint64_t secondary_page_table = load_elf64_aarch64_image_args(
                    dock_secondary_image, dock_secondary_size,
                    secondary_execfn, secondary_argv, 2, 0, 0,
                    AARCH64_ELF_LOAD_LINUX_PROCESS, &secondary_entry,
                    &secondary_stack, &secondary_brk_base,
                    &secondary_brk_limit);
                thread_t *secondary = secondary_page_table
                    ? thread_create_user("wayland-welcome-secondary",
                        secondary_entry, secondary_stack,
                        secondary_page_table, 0, 0)
                    : 0;
                if (!secondary ||
                    thread_set_linux_aarch64_abi(secondary) != 0 ||
                    thread_set_linux_aarch64_brk(
                        secondary, secondary_brk_base,
                        secondary_brk_limit) != 0 ||
                    thread_set_linux_aarch64_vfs_rights(
                        secondary, THREAD_LINUX_VFS_READ) != 0 ||
                    thread_set_linux_wayland_socket_rights(
                        secondary, THREAD_LINUX_WAYLAND_CONNECT) != 0 ||
                    thread_start(secondary) != 0)
                    kpanic("AArch64 failed to start Wayland Dock focus client");
                kprintf("AArch64: launched secondary Wayland Dock focus client\n");
            }
        } else {
            if (start_welcome)
                kprintf("AArch64: standalone Wayland welcome client module unavailable\n");
            if (wayland_desktop_endpoint) {
                endpoint_release(wayland_desktop_endpoint);
                wayland_desktop_endpoint = 0;
            }
        }
    }
    driver_manager_start_aarch64();
    if (g_acpi_rsdp_physical) {
        uint32_t acpi_status = acpica_init_aarch64();
        if (acpi_status != 0)
            kprintf("aarch64: ACPICA table load failed (%lu); continuing with FDT\n",
                    (uint64_t)acpi_status);
    }

    while (!echoed) {
        uint64_t start = apic_ticks();
        if (start > 2000) kpanic("timer or user IPC stalled");
        sched_yield();
        cpu_halt();
    }
    uint64_t timer_start = apic_ticks();
    while (apic_ticks() - timer_start < 12) cpu_halt();
    if (!spin_count) kpanic("AArch64 timer did not schedule the spinner");
    kprintf("M11-OK: EL0 syscall, isolated address space, IPC, timer preemption\n");
    /* Keep EL0 services, the scheduler and timer-driven preemption alive
     * after the boot-time verification sequence. */
    for (;;) cpu_halt();
}

