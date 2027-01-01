#include <stdint.h>

#include "abi/gpu_output.h"
#include "abi/win64_process.h"
#include "../limine.h"
#include "app_manager.h"
#include "boot.h"
#include "arch/x86_64/acpi.h"
#include "arch/x86_64/apic.h"
#include "arch/x86_64/gdt.h"
#include "arch/x86_64/idt.h"
#include "arch/x86_64/pci.h"
#include "arch/x86_64/pe.h"
#include "arch/x86_64/rtc.h"
#include "arch/x86_64/x86_compat.h"
#include "arch/x86_64/linux_layout_selftest.h"
#include "arch/x86_64/windows_sys_kernel_stage1.h"
#ifdef OS_LINUX_KO_KERNEL_STAGE1
#include "drivers/linux_ko_kernel_stage1.h"
#endif
#include "drivers/manager.h"
#include "drivers/manifest.h"
#include "drm/virtgpu_node.h"
#include "display/framebuffer.h"
#include "input/keyboard.h"
#include "io.h"
#include "iommu/amdvi.h"
#include "iommu/dma.h"
#include "kprintf.h"
#include "net/lwip_port.h"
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
#include "storage/bootdisk.h"
#include "storage/block.h"
#include "storage/fatfs_mount.h"
#include "storage/lwext4_vfs.h"
#include "storage/module_vfs.h"
#include "storage/null_vfs.h"
#include "storage/proc_vfs.h"
#include "storage/sysfs_vfs.h"
#include "storage/tmpfs_vfs.h"
#include "storage/vfs.h"
#include "storage/storage_smp_selftest.h"
#include "storage/system_boot.h"
#include "time/clock.h"
#include "usb/cherryusb_osal_selftest.h"
#include "string.h"
#include "syscall/syscall.h"
#include "../include/abi/os_app_catalog.h"

static memobj_t *boot_display_memobj;

static const char *display_vendor_name(uint16_t vendor_id) {
    switch (vendor_id) {
    case 0x8086U: return "Intel";
    case 0x1002U: return "AMD";
    case 0x10DEU: return "NVIDIA";
    default: return "other";
    }
}

/* ---- Limine requests ---- */

LIMINE_USED LIMINE_SECTION(".requests_start")
static const uint64_t requests_start[4] = LIMINE_REQUESTS_START_MARKER;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_base_revision base_revision = LIMINE_BASE_REVISION_INIT;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_entropy_request entropy_req =
    LIMINE_ENTROPY_REQUEST(8);

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_bootloader_info_request bootloader_info_req =
    LIMINE_BOOTLOADER_INFO_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_memmap_request memmap_req = LIMINE_MEMMAP_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_hhdm_request hhdm_req = LIMINE_HHDM_REQUEST;
LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_framebuffer_request framebuffer_req =
    LIMINE_FRAMEBUFFER_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_executable_address_request exec_addr_req =
    LIMINE_EXECUTABLE_ADDRESS_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_rsdp_request rsdp_req = LIMINE_RSDP_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_module_request module_req = LIMINE_MODULE_REQUEST;

LIMINE_USED LIMINE_SECTION(".requests")
static volatile struct limine_stack_size_request stack_size_req =
    LIMINE_STACK_SIZE_REQUEST(256 * 1024);

LIMINE_USED LIMINE_SECTION(".requests_end")
static const uint64_t requests_end[2] = LIMINE_REQUESTS_END_MARKER;

/* ---- globals other modules need ---- */

uint64_t g_hhdm_offset;
static int iommu_available_state;

#define BOOT_MODULE_COUNT_MAX 64
#define BOOT_MODULE_TAG_MAX 128
#define BOOT_MODULE_IMAGE_MAX_SIZE (64ULL * 1024 * 1024)
#define USER_IMAGE_MAX_SIZE (16ULL * 1024 * 1024)

static int module_tag_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0; i < BOOT_MODULE_TAG_MAX; ++i) {
        if (a[i] != b[i]) return 0;
        if (a[i] == '\0') return 1;
    }
    return 0;
}

static int verify_lwext4_vfs_write(const char *path) {
    static const char expected[] = "lwext4 write/readback verified\r\n";
    if (!path) return -1;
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

static int verify_fatfs_vfs_metadata(const char *path) {
    static const char payload[] = "fatfs metadata verified\r\n";
    vfs_file_t *file = 0;
    size_t done = 0;
    int ok = vfs_open(path, VFS_OPEN_WRITE | VFS_OPEN_CREATE |
                             VFS_OPEN_TRUNCATE, &file) == 0;
    if (ok) {
        ok = vfs_write(file, payload, sizeof(payload) - 1, &done) == 0 &&
             done == sizeof(payload) - 1 && vfs_sync(file, 0) == 0;
        if (vfs_close(file) != 0) ok = 0;
    }
    vfs_node_info_t info;
    memset(&info, 0, sizeof(info));
    if (ok) ok = vfs_stat(path, &info) == 0 && info.mtime > 1700000000ULL;
    if (ok) {
        vfs_node_info_t times = info;
        times.mtime = 1700000000ULL;
        times.atime = times.mtime;
        times.ctime = times.mtime;
        times.birthtime = 0;
        ok = vfs_set_times(path, &times) == 0;
    }
    if (ok) {
        memset(&info, 0, sizeof(info));
        ok = vfs_stat(path, &info) == 0 && info.mtime == 1700000000ULL;
    }
    if (ok) {
        vfs_node_info_t fstat_info;
        memset(&fstat_info, 0, sizeof(fstat_info));
        file = 0;
        ok = vfs_open(path, VFS_OPEN_READ, &file) == 0;
        if (ok) {
            ok = vfs_fstat(file, &fstat_info) == 0 &&
                 fstat_info.mtime == 1700000000ULL;
            if (vfs_close(file) != 0) ok = 0;
        }
    }
    uint32_t writable_mode = info.mode;
    if (ok) ok = vfs_chmod(path, writable_mode & ~0222U) == 0;
    if (ok) {
        memset(&info, 0, sizeof(info));
        ok = vfs_stat(path, &info) == 0 && (info.mode & 0222U) == 0;
    }
    if (ok) ok = vfs_chmod(path, writable_mode | 0200U) == 0;
    if (ok) {
        memset(&info, 0, sizeof(info));
        ok = vfs_stat(path, &info) == 0 && (info.mode & 0200U) != 0;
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

static int prepare_data_system_directory(void) {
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

/* Start the isolated AHCI block service after the supervisor exists but
 * before user tasks can observe the VFS mount table. GPT partitions stay
 * read-only except for one explicitly typed OS data partition. */
static void start_ahci_readonly_mount(void) {
    if (driver_manager_start_manifest(DRIVER_MANIFEST_AHCI_BLOCK) != 0) {
        kprintf("storage: AHCI block driver unavailable; skipping /sata\n");
        return;
    }
    uint64_t deadline = apic_ticks() + 1000U;
    const block_device_t *device = 0;
    while (!(device = block_device_get(3U)) && apic_ticks() < deadline)
        sched_yield();
    if (!device || device->sector_size != 512U || !device->sector_count ||
        !device->read) {
        kprintf("storage: AHCI block service did not register; skipping /sata\n");
        return;
    }

    const char *runtime_usr_marker = 0;
    uint64_t runtime_usr_marker_size = 0;
    int mount_runtime_usr = boot_module_find(
        "runtime:usr", &runtime_usr_marker, &runtime_usr_marker_size) == 0;
    static const char *const fat_partition_mounts[] = {
        "/fat-sata1", "/fat-sata2", "/fat-sata3",
        "/fat-sata4", "/fat-sata5", "/fat-sata6",
    };
    static const char *const ext_partition_mounts[] = {
        "/sata1", "/sata2", "/sata3", "/sata4", "/sata5", "/sata6",
    };
    /* Raw GPT GUID bytes for a9d5c020-317c-4d7a-9000-4f5344415441.
     * This private OS data type is never inferred from filesystem contents. */
    static const uint8_t os_data_type_guid[16] = {
        0x20, 0xC0, 0xD5, 0xA9, 0x7C, 0x31, 0x7A, 0x4D,
        0x90, 0x00, 0x4F, 0x53, 0x44, 0x41, 0x54, 0x41,
    };
    uint32_t partition_ids[6];
    uint32_t data_partition_id = 0;
    int partition_count = block_device_discover_gpt(
        3U, 4U, 6U, 0, os_data_type_guid, &data_partition_id,
        partition_ids);
    if (partition_count > 0) {
        for (int i = 0; i < partition_count; ++i) {
            uint32_t id = partition_ids[i];
            const block_device_t *partition = block_device_get(id);
            if (!partition) continue;
            uint32_t runtime_partition_id = data_partition_id
                ? data_partition_id : partition_ids[0];
            if (mount_runtime_usr && id == runtime_partition_id) {
                if (lwext4_vfs_mount(id, 0, partition->sector_count, "/usr",
                                     true, false) == 0)
                    kprintf("storage: OS runtime root mounted read-only at /usr\n");
                else
                    kprintf("storage: OS runtime root mount at /usr failed\n");
                continue;
            }
            if (id == data_partition_id && partition->write &&
                partition->flush &&
                lwext4_vfs_mount(id, 0, partition->sector_count, "/data",
                                 false, true) == 0) {
                if (prepare_data_system_directory() == 0)
                    kprintf("storage: dedicated OS data partition mounted writable at /data\n");
                else
                    kprintf("storage: /data mounted, but /data/system is unavailable; settings will use volatile storage\n");
                continue;
            }
            if (id < 10U && fatfs_mount_drive((uint8_t)id) == FR_OK) {
                if (fatfs_vfs_register_drive_readonly(
                        (uint8_t)id, fat_partition_mounts[i]) == 0) {
                    kprintf("storage: read-only GPT FAT partition mounted at %s\n",
                            fat_partition_mounts[i]);
                    continue;
                }
                fatfs_unmount_drive((uint8_t)id);
            }
            if (lwext4_vfs_mount(id, 0, partition->sector_count,
                                 ext_partition_mounts[i], true, false) == 0)
                kprintf("storage: read-only GPT ext partition mounted at %s\n",
                        ext_partition_mounts[i]);
        }
        return;
    }
    if (partition_count < 0) {
        kprintf("storage: AHCI GPT is malformed or unsupported; refusing whole-disk fallback\n");
        return;
    }
    FRESULT fat_result = fatfs_mount_drive(3U);
    if (fat_result == FR_OK) {
        if (fatfs_vfs_register_drive_readonly(3U, "/fat-sata") == 0) {
            kprintf("storage: AHCI FAT volume mounted read-only at /fat-sata\n");
            return;
        }
        fatfs_unmount_drive(3U);
    }
    if (lwext4_vfs_mount(3U, 0, device->sector_count, "/sata", true,
                         false) != 0) {
        kprintf("storage: AHCI volume is not a supported ext filesystem\n");
        return;
    }
    static const char expected[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    char contents[sizeof(expected) - 1U];
    vfs_file_t *file = 0;
    size_t done = 0;
    int ok = vfs_open("/sata/README.TXT", VFS_OPEN_READ, &file) == 0;
    if (ok) {
        ok = vfs_read(file, contents, sizeof(contents), &done) == 0 &&
             done == sizeof(contents) &&
             memcmp(contents, expected, sizeof(contents)) == 0;
        if (vfs_close(file) != 0) ok = 0;
    }
    if (ok)
        kprintf("storage: isolated AHCI block service mounted read-only at /sata; ext file verified\n");
    else
        kprintf("storage: AHCI service mounted, but ext file verification failed\n");
}

#if defined(OS_WINDOWS_STORAHCI_QEMU_TEST)
static _Noreturn void verify_windows_storahci_sector_read(void *unused) {
    (void)unused;
    uint64_t deadline = apic_ticks() + 180000U;
    const block_device_t *device = 0;
    while (!(device = block_device_get(2U)) && apic_ticks() < deadline)
        sched_sleep_ticks(100U);
    if (!device || device->sector_size != 512U || !device->sector_count ||
        !device->read)
        kpanic("Windows StorAHCI QEMU read test: block device unavailable");
    uint8_t *sector = kmalloc(512U);
    if (!sector)
        kpanic("Windows StorAHCI QEMU read test: buffer allocation failed");
    int read_result = block_device_read(2U, 2U, 1U, sector);
    int ext2_magic_valid = read_result == 0 &&
        sector[56U] == 0x53U && sector[57U] == 0xEFU;
    kprintf("storage: Windows StorAHCI sector 2 read rc=%d magic_hi=%u magic_lo=%u\n",
            read_result, sector[57U], sector[56U]);
    kfree(sector);
    if (!ext2_magic_valid)
        kpanic("Windows StorAHCI QEMU READ(16) sector 2 failed");
    kprintf("storage: Windows StorAHCI READ(16) sector 2 ext2 magic PASS\n");
#if defined(OS_WINDOWS_STORAHCI_QEMU_RW_TEST)
    if (!device->write)
        kpanic("Windows StorAHCI QEMU write test: endpoint is read-only");
    uint8_t write_pattern[512U];
    uint8_t readback[512U];
    for (uint32_t i = 0U; i < sizeof(write_pattern); ++i)
        write_pattern[i] = (uint8_t)(0xA5U ^ (i * 37U) ^ (i >> 2U));
    /* LBA 4095 is the final sector of the 2 MiB test image. Its containing
     * ext2 block is free in the generated fixture; QEMU receives a private
     * copy so this WRITE(16) cannot alter the source image. */
    if (block_device_write(2U, 4095U, 1U, write_pattern) != 0)
        kpanic("Windows StorAHCI QEMU WRITE(16) LBA 4095 failed");
    kprintf("storage: Windows StorAHCI WRITE(16) completion captured; pausing before readback\n");
    sched_sleep_ticks(500U);
    if (block_device_read(2U, 4095U, 1U, readback) != 0)
        kpanic("Windows StorAHCI QEMU WRITE(16) readback failed");
    for (uint32_t i = 0U; i < sizeof(write_pattern); ++i) {
        if (readback[i] != write_pattern[i]) {
            kprintf("storage: Windows StorAHCI write mismatch offset=%u expected=%u actual=%u\n",
                    i, write_pattern[i], readback[i]);
            kpanic("Windows StorAHCI QEMU WRITE(16) data mismatch");
        }
    }
    kprintf("storage: Windows StorAHCI WRITE(16) LBA 4095 readback PASS\n");
#endif
    thread_exit();
}
#endif

#if defined(OS_NVME_QEMU_TEST)
static void verify_nvme_live_mount(void) {
    if (driver_manager_start_manifest(DRIVER_MANIFEST_NVME_TEST) != 0)
        kpanic("NVMe test driver manifest could not start");
    uint64_t deadline = apic_ticks() + 1000U;
    const block_device_t *device = 0;
    while (!(device = block_device_get(2U)) && apic_ticks() < deadline)
        cpu_halt();
    if (!device || device->sector_size != 512U ||
        device->sector_count != 2048U || !device->write || !device->flush)
        kpanic("NVMe test did not register expected live block service");
    if (lwext4_vfs_mount(2U, 0, device->sector_count, "/nvme", false,
                         false) != 0)
        kpanic("NVMe read-write ext2 mount failed");
    static const char expected[] =
        "This file is served from the ext filesystem through lwext4 and VFS.\r\n";
    char contents[sizeof(expected) - 1U];
    vfs_file_t *file = 0;
    size_t done = 0;
    int ok = vfs_open("/nvme/README.TXT", VFS_OPEN_READ, &file) == 0;
    if (ok) {
        ok = vfs_read(file, contents, sizeof(contents), &done) == 0 &&
             done == sizeof(contents) &&
             memcmp(contents, expected, sizeof(contents)) == 0;
        if (vfs_close(file) != 0) ok = 0;
    }
    if (!ok) kpanic("NVMe ext2 file read through VFS failed");
    if (verify_lwext4_vfs_write("/nvme/.lwext4-write-check") != 0)
        kpanic("NVMe lwext4 write/readback/unlink failed");
    kprintf("storage: live NVMe lwext4 read/write/sync/unlink PASS\n");

    /* Exercise PRP-list DMA with a four-page request in unallocated ext2
     * blocks near the end of the disposable QEMU image. */
    enum { NVME_MULTIPAGE_SECTORS = 32 };
    const size_t bytes = NVME_MULTIPAGE_SECTORS * 512U;
    uint8_t *write_data = kmalloc(bytes);
    uint8_t *read_data = kmalloc(bytes);
    if (!write_data || !read_data) {
        kfree(write_data);
        kfree(read_data);
        kpanic("NVMe multi-page test buffer allocation failed");
    }
    for (size_t i = 0; i < bytes; ++i)
        write_data[i] = (uint8_t)(i * 37U + (i >> 8) + 11U);
    int io_ok = block_device_write(2U, 2016U, NVME_MULTIPAGE_SECTORS,
                                   write_data) == 0 &&
                block_device_flush(2U) == 0 &&
                block_device_read(2U, 2016U, NVME_MULTIPAGE_SECTORS,
                                  read_data) == 0 &&
                memcmp(write_data, read_data, bytes) == 0;
    kfree(read_data);
    kfree(write_data);
    if (!io_ok) kpanic("NVMe multi-page PRP block I/O failed");
    kprintf("storage: NVMe multi-page PRP block I/O PASS\n");

    /* Read the full 1 MiB namespace, then write those exact bytes back to
     * exercise MDTS-split maximum-size writes without changing disk contents. */
    memobj_t *full_read = memobj_create(256U);
    if (!full_read) kpanic("NVMe maximum-read MemoryObject allocation failed");
    memobj_t *full_readback = memobj_create(256U);
    if (!full_readback) {
        memobj_release(full_read);
        kpanic("NVMe maximum-write MemoryObject allocation failed");
    }
    uint8_t *full_data = (uint8_t *)pmm_phys_to_virt(full_read->phys);
    int full_read_ok = block_device_read(2U, 0, 2048U, full_data) == 0 &&
        full_data[2U * 512U + 56U] == 0x53U &&
        full_data[2U * 512U + 57U] == 0xEFU;
    for (size_t i = 0; full_read_ok && i < bytes; ++i) {
        uint8_t expected_byte = (uint8_t)(i * 37U + (i >> 8) + 11U);
        if (full_data[2016U * 512U + i] != expected_byte)
            full_read_ok = 0;
    }
    uint8_t *full_readback_data =
        (uint8_t *)pmm_phys_to_virt(full_readback->phys);
    int full_write_ok = full_read_ok &&
        block_device_write(2U, 0, 2048U, full_data) == 0 &&
        block_device_flush(2U) == 0 &&
        block_device_read(2U, 0, 2048U, full_readback_data) == 0 &&
        memcmp(full_data, full_readback_data, 1024U * 1024U) == 0;
    memobj_release(full_readback);
    memobj_release(full_read);
    if (!full_write_ok) kpanic("NVMe 1 MiB MDTS-split read/write failed");
    kprintf("storage: NVMe 1 MiB block request MDTS-split read/write PASS\n");
}
#endif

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

int boot_module_find(const char *tag, const char **start, uint64_t *size) {
    struct limine_module_response *response = module_req.response;
    if (!tag || !start || !size || !response ||
        response->module_count > BOOT_MODULE_COUNT_MAX ||
        (response->module_count && !response->modules)) return -1;

    const char *found = 0;
    uint64_t found_size = 0;
    for (uint64_t i = 0; i < response->module_count; ++i) {
        struct limine_file *file = response->modules[i];
        if (!file || !file->address || !file->size ||
            file->size > BOOT_MODULE_IMAGE_MAX_SIZE ||
            (uintptr_t)file->address > UINTPTR_MAX - file->size ||
            !file->string) continue;
        if (module_tag_equal(file->string, tag)) {
            if (found) return -1;
            found = (const char *)file->address;
            found_size = file->size;
        }
    }
    if (!found) return -1;
    *start = found;
    *size = found_size;
    return 0;
}

typedef struct {
    uint32_t first_target_rva;
    uint32_t relocation_count;
} pe64_smoke_relocation_state_t;

typedef struct {
    const char *image;
    uint64_t image_size;
    const pe64_image_info_t *info;
    uint32_t source_lookup_count;
    uint32_t base_allocation_count;
} pe64_smoke_dll_t;

typedef struct {
    uint32_t import_count;
    uint32_t iat_rva[3];
} pe64_smoke_import_state_t;

static int pe64_smoke_ascii_equal(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ac = *a++, bc = *b++;
        if (ac >= 'A' && ac <= 'Z') ac = (char)(ac + ('a' - 'A'));
        if (bc >= 'A' && bc <= 'Z') bc = (char)(bc + ('a' - 'A'));
        if (ac != bc) return 0;
    }
    return *a == *b;
}

static void pe64_fixture_write_u16(uint8_t *image, uint32_t offset,
                                   uint16_t value) {
    image[offset] = (uint8_t)value;
    image[offset + 1U] = (uint8_t)(value >> 8);
}

static void pe64_fixture_write_u32(uint8_t *image, uint32_t offset,
                                   uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i)
        image[offset + i] = (uint8_t)(value >> (i * 8U));
}

static void pe64_fixture_write_u64(uint8_t *image, uint32_t offset,
                                   uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        image[offset + i] = (uint8_t)(value >> (i * 8U));
}

static void pe64_fixture_build(uint8_t *image, pe64_image_info_t *info,
                               const char *export_name,
                               const char *forwarder, uint32_t ordinal_base,
                               uint64_t load_base,
                               pe64_module_image_t *module) {
    memset(image, 0, 0x400U);
    memset(info, 0, sizeof(*info));
    info->image_size = 0x2000U;
    info->section_count = 1U;
    info->sections[0] = (pe64_section_t){
        .virtual_address = 0x1000U,
        .virtual_size = 0x200U,
        .raw_offset = 0x200U,
        .raw_size = 0x200U,
    };
    info->directories[0] = (pe64_directory_t){
        .rva = 0x1000U,
        .size = 0x80U,
    };
    pe64_fixture_write_u32(image, 0x210U, ordinal_base);
    pe64_fixture_write_u32(image, 0x214U, 1U); /* function count */
    pe64_fixture_write_u32(image, 0x218U, 1U); /* name count */
    pe64_fixture_write_u32(image, 0x21CU, 0x1040U);
    pe64_fixture_write_u32(image, 0x220U, 0x1044U);
    pe64_fixture_write_u32(image, 0x224U, 0x1048U);
    pe64_fixture_write_u32(image, 0x240U,
                           forwarder ? 0x1060U : 0x1100U);
    pe64_fixture_write_u32(image, 0x244U, 0x1050U);
    pe64_fixture_write_u16(image, 0x248U, 0U);
    memcpy(image + 0x250U, export_name, strlen(export_name) + 1U);
    if (forwarder)
        memcpy(image + 0x260U, forwarder, strlen(forwarder) + 1U);
    *module = (pe64_module_image_t){
        .image = image,
        .image_size = 0x400U,
        .info = info,
        .load_base = load_base,
    };
}

typedef struct {
    pe64_module_image_t module_a;
    pe64_module_image_t module_b;
} pe64_forwarder_fixture_context_t;

static int pe64_fixture_resolve_module(void *opaque, const char *module_name,
                                      pe64_module_image_t *module_out) {
    pe64_forwarder_fixture_context_t *fixture = opaque;
    if (!fixture || !module_name || !module_out) return -1;
    if (pe64_smoke_ascii_equal(module_name, "modulea.dll")) {
        *module_out = fixture->module_a;
        return 0;
    }
    if (pe64_smoke_ascii_equal(module_name, "moduleb.dll")) {
        *module_out = fixture->module_b;
        return 0;
    }
    return -1;
}

static int pe64_ordinal_zero_import_visitor(void *opaque,
                                            const char *module_name,
                                            const char *symbol_name,
                                            uint16_t ordinal,
                                            uint32_t iat_rva) {
    uint32_t *visits = opaque;
    if (!visits || !module_name || symbol_name || ordinal != 0U ||
        iat_rva != 0x1050U ||
        !pe64_smoke_ascii_equal(module_name, "ordinal-zero.dll"))
        return -1;
    ++*visits;
    return 0;
}

static void pe64_ordinal_zero_import_selftest(void) {
    uint8_t image[0x400U] = {0};
    pe64_image_info_t info = {0};
    info.image_size = 0x2000U;
    info.headers_size = 0x200U;
    info.section_count = 1U;
    info.sections[0] = (pe64_section_t){
        .virtual_address = 0x1000U,
        .virtual_size = 0x200U,
        .raw_offset = 0x200U,
        .raw_size = 0x200U,
    };
    info.directories[1] = (pe64_directory_t){
        .rva = 0x1000U,
        .size = 2U * 20U,
    };
    pe64_fixture_write_u32(image, 0x200U, 0x1040U);
    pe64_fixture_write_u32(image, 0x20CU, 0x1080U);
    pe64_fixture_write_u32(image, 0x210U, 0x1050U);
    pe64_fixture_write_u64(image, 0x240U, 1ULL << 63);
    memcpy(image + 0x280U, "ordinal-zero.dll", sizeof("ordinal-zero.dll"));

    uint32_t visits = 0;
    if (pe64_visit_imports(image, sizeof(image), &info,
                           pe64_ordinal_zero_import_visitor, &visits) != 0 ||
        visits != 1U)
        kpanic("Windows PE ordinal-zero import was rejected");
    kprintf("Windows PE ordinal-zero import PASS\n");
}

static void pe64_forwarder_parser_selftest(void) {
    static const char named_forwarder[] = "KERNELBASE.dll.GetTickCount64";
    static const char ordinal_forwarder[] = "ntdll.#65535";
    static const char overflow_forwarder[] = "ntdll.#65536";
    static const char malformed_forwarder[] = "ntdll.#12x";
    pe64_forwarder_t parsed;
    if (pe64_parse_forwarder(named_forwarder, sizeof(named_forwarder),
                             &parsed) != 0 || parsed.by_ordinal ||
        !pe64_smoke_ascii_equal(parsed.module_name, "KERNELBASE.dll") ||
        !pe64_smoke_ascii_equal(parsed.symbol_name, "GetTickCount64"))
        kpanic("Windows PE named forwarder parse failed");
    if (pe64_parse_forwarder(ordinal_forwarder, sizeof(ordinal_forwarder),
                             &parsed) != 0 || !parsed.by_ordinal ||
        parsed.ordinal != UINT16_MAX || parsed.symbol_name[0] ||
        !pe64_smoke_ascii_equal(parsed.module_name, "ntdll"))
        kpanic("Windows PE ordinal forwarder parse failed");
    if (pe64_parse_forwarder(overflow_forwarder, sizeof(overflow_forwarder),
                             &parsed) == 0 ||
        pe64_parse_forwarder(malformed_forwarder,
                             sizeof(malformed_forwarder), &parsed) == 0 ||
        pe64_parse_forwarder(named_forwarder, sizeof(named_forwarder) - 1U,
                             &parsed) == 0)
        kpanic("Windows PE malformed forwarder was accepted");

    uint8_t image_a[0x400U], image_b[0x400U];
    pe64_image_info_t info_a, info_b;
    pe64_forwarder_fixture_context_t fixture = {0};
    pe64_fixture_build(image_a, &info_a, "Forwarded",
                       "moduleb.dll.Real", 1U, 0x10000000U,
                       &fixture.module_a);
    pe64_fixture_build(image_b, &info_b, "Real", NULL, 7U,
                       0x20000000U, &fixture.module_b);
    uint64_t address = 0;
    if (pe64_resolve_export(&fixture.module_a, "Forwarded", 0, 0,
                            pe64_fixture_resolve_module, &fixture,
                            &address) != 0 ||
        address != fixture.module_b.load_base + 0x1100U)
        kpanic("Windows PE named forwarded export resolution failed");

    pe64_fixture_build(image_a, &info_a, "Forwarded",
                       "moduleb.dll.#7", 1U, 0x10000000U,
                       &fixture.module_a);
    if (pe64_resolve_export(&fixture.module_a, "Forwarded", 0, 0,
                            pe64_fixture_resolve_module, &fixture,
                            &address) != 0 ||
        address != fixture.module_b.load_base + 0x1100U)
        kpanic("Windows PE ordinal forwarded export resolution failed");

    pe64_fixture_build(image_a, &info_a, "Forwarded",
                       "modulea.dll.Forwarded", 1U, 0x10000000U,
                       &fixture.module_a);
    if (pe64_resolve_export(&fixture.module_a, "Forwarded", 0, 0,
                            pe64_fixture_resolve_module, &fixture,
                            &address) == 0)
        kpanic("Windows PE forwarded export cycle exceeded depth limit");
    kprintf("Windows PE forwarded-export parse/resolve/depth PASS\n");
}

static int pe64_smoke_find_module(void *opaque, const char *module_name,
                                 const void **image_out,
                                 uint64_t *image_size_out) {
    pe64_smoke_dll_t *dll = opaque;
    if (!dll || !image_out || !image_size_out ||
        (!pe64_smoke_ascii_equal(module_name, "windows-pe-smoke-dll.dll") &&
         !pe64_smoke_ascii_equal(module_name, "kernel32.dll")))
        return -1;
    ++dll->source_lookup_count;
    *image_out = dll->image;
    *image_size_out = dll->image_size;
    return 0;
}

static int pe64_smoke_choose_dll_base(void *opaque, const char *module_name,
                                      const pe64_image_info_t *info,
                                      uint64_t *load_base_out) {
    pe64_smoke_dll_t *dll = opaque;
    if (!dll || !info || !load_base_out ||
        (!pe64_smoke_ascii_equal(module_name, "windows-pe-smoke-dll.dll") &&
         !pe64_smoke_ascii_equal(module_name, "kernel32.dll")))
        return -1;
    ++dll->base_allocation_count;
    *load_base_out = info->preferred_base;
    return 0;
}

typedef struct {
    const char *module_name;
    const char *tag;
} pe64_windows_boot_module_t;

static const pe64_windows_boot_module_t pe64_windows_boot_modules[] = {
    {"kernel32.dll", "windows:kernel32"},
    {"msvcrt.dll", "windows:msvcrt"},
    {"ucrtbase.dll", "windows:ucrtbase"},
    {"api-ms-win-crt-private-l1-1-0.dll",
     "windows:api-ms-win-crt-private-l1-1-0"},
    {"api-ms-win-crt-stdio-l1-1-0.dll",
     "windows:api-ms-win-crt-stdio-l1-1-0"},
    {"api-ms-win-crt-runtime-l1-1-0.dll",
     "windows:api-ms-win-crt-runtime-l1-1-0"},
    {"api-ms-win-crt-locale-l1-1-0.dll",
     "windows:api-ms-win-crt-locale-l1-1-0"},
    {"api-ms-win-crt-heap-l1-1-0.dll",
     "windows:api-ms-win-crt-heap-l1-1-0"},
    {"api-ms-win-crt-string-l1-1-0.dll",
     "windows:api-ms-win-crt-string-l1-1-0"},
    {"api-ms-win-crt-math-l1-1-0.dll",
     "windows:api-ms-win-crt-math-l1-1-0"},
    {"api-ms-win-crt-environment-l1-1-0.dll",
     "windows:api-ms-win-crt-environment-l1-1-0"},
    {"api-ms-win-crt-time-l1-1-0.dll",
     "windows:api-ms-win-crt-time-l1-1-0"},
    {"api-ms-win-crt-utility-l1-1-0.dll",
     "windows:api-ms-win-crt-utility-l1-1-0"},
    {"api-ms-win-crt-convert-l1-1-0.dll",
     "windows:api-ms-win-crt-convert-l1-1-0"},
    {"api-ms-win-crt-filesystem-l1-1-0.dll",
     "windows:api-ms-win-crt-filesystem-l1-1-0"},
};

static const pe64_windows_boot_module_t *pe64_windows_boot_module_for(
    const char *module_name) {
    if (!module_name) return 0;
    for (uint32_t i = 0;
         i < sizeof(pe64_windows_boot_modules) /
                 sizeof(pe64_windows_boot_modules[0]);
         ++i) {
        if (pe64_smoke_ascii_equal(module_name,
                                   pe64_windows_boot_modules[i].module_name))
            return &pe64_windows_boot_modules[i];
    }
    return 0;
}

static int pe64_boot_windows_module(void *opaque, const char *module_name,
                                   const void **image_out,
                                   uint64_t *image_size_out) {
    (void)opaque;
    if (!module_name || !image_out || !image_size_out) return -1;
    const pe64_windows_boot_module_t *module =
        pe64_windows_boot_module_for(module_name);
    if (!module) return -1;
    return boot_module_find(module->tag, (const char **)image_out,
                            image_size_out);
}

static int pe64_boot_windows_dll_base(void *opaque, const char *module_name,
                                      const pe64_image_info_t *info,
                                      uint64_t *load_base_out) {
    (void)opaque;
    if (!module_name || !info || !load_base_out ||
        !pe64_windows_boot_module_for(module_name))
        return -1;
    *load_base_out = info->preferred_base;
    return 0;
}

static int pe64_smoke_visit_import(void *opaque, const char *module_name,
                                   const char *symbol_name, uint16_t ordinal,
                                   uint32_t iat_rva) {
    pe64_smoke_import_state_t *state = opaque;
    if (!state || state->import_count >= 3U ||
        !pe64_smoke_ascii_equal(module_name, "windows-pe-smoke-dll.dll"))
        return -1;
    uint32_t index;
    if (ordinal == 7U && !symbol_name)
        index = 2;
    else if (!ordinal && symbol_name &&
             pe64_smoke_ascii_equal(symbol_name, "pe_smoke_dll_export"))
        index = 0;
    else if (!ordinal && symbol_name && pe64_smoke_ascii_equal(
                 symbol_name, "pe_smoke_dll_export_twice"))
        index = 1;
    else
        return -1;
    if (state->iat_rva[index]) return -1;
    state->iat_rva[index] = iat_rva;
    ++state->import_count;
    return 0;
}

static int pe64_smoke_visit_relocation(void *opaque, uint32_t target_rva,
                                       uint16_t type) {
    pe64_smoke_relocation_state_t *state = opaque;
    if (type != 10U || state->relocation_count == UINT32_MAX) return -1;
    if (!state->relocation_count) state->first_target_rva = target_rva;
    ++state->relocation_count;
    return 0;
}

static void pe64_boot_mapping_smoke(void) {
    pe64_forwarder_parser_selftest();
    pe64_ordinal_zero_import_selftest();
    const char *image = 0, *dll_image = 0;
    uint64_t image_size = 0, dll_image_size = 0;
    if (boot_module_find("windows:pe-smoke", &image, &image_size) != 0 ||
        boot_module_find("windows:pe-smoke-dll", &dll_image,
                         &dll_image_size) != 0 ||
        !image || !image_size || !dll_image || !dll_image_size)
        kpanic("missing Windows PE EXE/DLL smoke images");

    pe64_image_info_t info, dll_info;
    pe64_smoke_relocation_state_t relocations = {0};
    if (pe64_inspect_image(image, image_size, &info) != 0 ||
        pe64_inspect_image(dll_image, dll_image_size, &dll_info) != 0 ||
        !dll_info.directories[0].rva || !dll_info.directories[0].size ||
        pe64_visit_relocations(image, image_size, &info,
                               pe64_smoke_visit_relocation,
                               &relocations) != 0 ||
        !relocations.relocation_count)
        kpanic("invalid Windows PE EXE/DLL smoke image");

    pe64_smoke_import_state_t imports = {0};
    if (pe64_visit_imports(image, image_size, &info,
                           pe64_smoke_visit_import, &imports) != 0 ||
        imports.import_count != 3U || !imports.iat_rva[0] ||
        !imports.iat_rva[1] || !imports.iat_rva[2])
        kpanic("Windows PE smoke EXE import table mismatch");

    uint64_t load_base = info.preferred_base + 0x10000000ULL;
    uint64_t original_value = 0;
    int relocation_file_backed = 0;
    for (uint16_t i = 0; i < info.section_count; ++i) {
        const pe64_section_t *section = &info.sections[i];
        if (relocations.first_target_rva < section->virtual_address) continue;
        uint64_t offset = (uint64_t)relocations.first_target_rva -
                          section->virtual_address;
        if (offset > section->raw_size || sizeof(original_value) >
            section->raw_size - offset) continue;
        memcpy(&original_value, image + section->raw_offset + offset,
               sizeof(original_value));
        relocation_file_backed = 1;
        break;
    }
    if (!relocation_file_backed ||
        original_value > UINT64_MAX - (load_base - info.preferred_base))
        kpanic("Windows PE relocation target is not file backed");

    uint64_t pml4 = vmm_create_addrspace();
    pe64_smoke_dll_t dll_catalog = {
        .image = dll_image, .image_size = dll_image_size, .info = &dll_info,
    };
    pe64_loaded_module_t loaded_modules[4];
    uint32_t loaded_module_count = 0;
    uint64_t entry = 0;
    if (!pml4 || pe64_load_executable(
            pml4, "windows-pe-smoke.exe", image, image_size, load_base,
            pe64_smoke_find_module, pe64_smoke_choose_dll_base,
            &dll_catalog, loaded_modules,
            sizeof(loaded_modules) / sizeof(loaded_modules[0]),
            &loaded_module_count, &entry) != 0 ||
        loaded_module_count != 2U ||
        dll_catalog.source_lookup_count != 1U ||
        dll_catalog.base_allocation_count != 1U ||
        loaded_modules[1].state != PE64_MODULE_MAPPED ||
        !pe64_smoke_ascii_equal(loaded_modules[1].module_name,
                                "windows-pe-smoke-dll.dll")) {
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("could not load Windows PE EXE/DLL dependency graph");
    }
    uint64_t dll_base = loaded_modules[1].image.load_base;
    if (loaded_modules[1].entry != dll_base) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE smoke DLL unexpectedly has a process entry");
    }
    uint32_t export_rva = 0;
    char forwarder[PE64_IMPORT_NAME_MAX];
    if (pe64_lookup_export(dll_image, dll_image_size, &dll_info,
                           "pe_smoke_dll_export", 0, 0, &export_rva,
                           forwarder, sizeof(forwarder)) !=
            PE64_EXPORT_ADDRESS ||
        !vmm_user_exec_ok(pml4, dll_base + export_rva)) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE smoke DLL export unavailable");
    }
    uint64_t phys = 0;
    if (!vmm_user_exec_ok(pml4, entry) ||
        vmm_user_owned_phys(pml4, entry, 0, &phys) != 0 || !phys) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE entry mapping is not executable and owned");
    }
    const uint8_t *entry_code = (const uint8_t *)pmm_phys_to_virt(phys);
    if (!entry_code[0]) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE entry mapping contains no code");
    }
    for (uint32_t i = 0; i < 3U; ++i) {
        const char *symbol = i == 0 ? "pe_smoke_dll_export"
                            : i == 1 ? "pe_smoke_dll_export_twice" : NULL;
        uint32_t ordinal = i == 2 ? 7U : 0U;
        uint32_t target_rva = 0;
        uint64_t iat_phys = 0;
        uint64_t iat_address = load_base + imports.iat_rva[i];
        if (pe64_lookup_export(dll_image, dll_image_size, &dll_info,
                               symbol, ordinal, i == 2, &target_rva, forwarder,
                               sizeof(forwarder)) != PE64_EXPORT_ADDRESS ||
            vmm_user_owned_phys(pml4, iat_address, 0, &iat_phys) != 0 ||
            !iat_phys || *(const uint64_t *)pmm_phys_to_virt(iat_phys) !=
                dll_base + target_rva ||
            !vmm_user_exec_ok(pml4, dll_base + target_rva)) {
            vmm_destroy_addrspace(pml4);
            kpanic("Windows PE smoke IAT dependency binding failed");
        }
    }
    uint64_t relocated_phys = 0;
    uint64_t relocated_address = load_base + relocations.first_target_rva;
    if (vmm_user_owned_phys(pml4, relocated_address, 0,
                            &relocated_phys) != 0 || !relocated_phys ||
        *(const uint64_t *)pmm_phys_to_virt(relocated_phys) !=
            original_value + (load_base - info.preferred_base)) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE DIR64 relocation value mismatch");
    }
    vmm_destroy_addrspace(pml4);
    kprintf("Windows PE32+ DLL/named+ordinal-imports/IAT/ASLR/W^X/reclaim PASS\n");
}

static void driver_remote_kill_selftest(void) {
    if (smp_cpu_count() < 2) {
        kprintf("driver isolation remote-kill check SKIP (single CPU)\n");
        return;
    }

    static const uint8_t spin_forever[] = {0xF3, 0x90, 0xEB, 0xFC};
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !stack) {
        if (code) pmm_free_user_owned_frame(code);
        if (stack) pmm_free_user_owned_frame(stack);
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("driver isolation selftest memory allocation failed");
    }
    memcpy((void *)pmm_phys_to_virt(code), spin_forever,
           sizeof(spin_forever));
    if (vmm_map_user_owned_code(pml4, 0x400000ULL, code) != 0) {
        pmm_free_user_owned_frame(code);
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("driver isolation selftest code mapping failed");
    }
    if (vmm_map_user_owned(pml4, 0x80000000ULL - PAGE_SIZE,
                           stack, 1) != 0) {
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("driver isolation selftest stack mapping failed");
    }

    thread_t *rogue = thread_create_user("driver-spin-selftest",
                                         0x400000ULL, 0x80000000ULL,
                                         pml4, 0, 0);
    if (!rogue || thread_start(rogue) != 0) {
        if (rogue) {
            sched_lock();
            (void)sched_kill_user_group_locked(rogue->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("driver isolation selftest thread start failed");
    }

    uint64_t group_id = rogue->group_id;
    uint64_t deadline = apic_ticks() + 100;
    int killed_remotely = 0;
    uint32_t remote_cpu = UINT32_MAX;
    uint64_t ipi_count_before = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        if (smp_thread_running_on_remote_cpu(rogue, &remote_cpu)) {
            ipi_count_before =
                smp_reschedule_ipi_handled_count(remote_cpu);
            killed_remotely =
                sched_kill_user_group_locked(group_id) == 0;
            sched_unlock();
            break;
        }
        sched_unlock();
        sched_yield();
    }
    if (!killed_remotely)
        kpanic("driver isolation selftest never ran rogue task on an AP");

    deadline = apic_ticks() + 100;
    int group_quiesced = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        group_quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (group_quiesced) break;
        sched_yield();
    }
    if (!group_quiesced)
        kpanic("driver isolation selftest AP failed to quiesce rogue task");
    deadline = apic_ticks() + 100;
    while (apic_ticks() < deadline) {
        if (remote_cpu != UINT32_MAX &&
            smp_reschedule_ipi_handled_count(remote_cpu) > ipi_count_before) {
            kprintf("driver isolation remote kill/IPI-ack/quiesce PASS\n");
            return;
        }
        sched_yield();
    }
    kpanic("driver isolation remote reschedule IPI not observed");
}

static void driver_portio_sandbox_selftest(void) {
    /* Attempt COM2 I/O without a manifest-granted port bitmap. A correct x86
     * TSS I/O bitmap raises #GP at OUT and terminates only this driver group. */
    static const uint8_t probe[] = {
        0x66, 0xBA, 0xF8, 0x02, /* mov dx, COM2 base */
        0xB0, 0x5A,             /* mov al, test byte */
        0xEE,                   /* out dx, al: must #GP at RIP 0x400006 */
        0xEB, 0xFE,             /* unauthorized I/O would loop forever */
    };
    const uint64_t code_va = 0x400000ULL;
    const uint64_t stack_top = 0x80000000ULL;
    uint64_t pml4 = vmm_create_addrspace();
    uint64_t code = pmm_alloc_user_frames(1);
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!pml4 || !code || !stack) {
        if (code) pmm_free_user_owned_frame(code);
        if (stack) pmm_free_user_owned_frame(stack);
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("driver port-I/O sandbox selftest allocation failed");
    }
    memset((void *)pmm_phys_to_virt(code), 0, PAGE_SIZE);
    memcpy((void *)pmm_phys_to_virt(code), probe, sizeof(probe));
    if (vmm_map_user_owned_code(pml4, code_va, code) != 0) {
        pmm_free_user_owned_frame(code);
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("driver port-I/O sandbox code mapping failed");
    }
    if (vmm_map_user_owned(pml4, stack_top - PAGE_SIZE, stack, 1) != 0) {
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("driver port-I/O sandbox stack mapping failed");
    }
    thread_t *probe_thread = thread_create_user(
        "driver-portio-deny-selftest", code_va, stack_top, pml4, 0, 0);
    if (!probe_thread || thread_start(probe_thread) != 0) {
        if (probe_thread) {
            sched_lock();
            (void)sched_kill_user_group_locked(probe_thread->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("driver port-I/O sandbox probe failed to start");
    }

    uint64_t group_id = probe_thread->group_id;
    uint64_t deadline = apic_ticks() + 100U;
    int quiesced = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) break;
        sched_yield();
    }
    if (!quiesced) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("unprivileged driver port-I/O probe remained active");
    }
    kprintf("driver isolation unauthorized port-I/O group teardown PASS\n");
}

static void windows_pe_execution_selftest(void) {
    const char *exe_image = 0, *dll_image = 0;
    uint64_t exe_size = 0, dll_size = 0;
    if (boot_module_find("windows:pe-smoke", &exe_image, &exe_size) != 0 ||
        boot_module_find("windows:pe-smoke-dll", &dll_image, &dll_size) != 0)
        kpanic("Windows PE execution smoke modules unavailable");
    pe64_image_info_t exe_info, dll_info;
    if (pe64_inspect_image(exe_image, exe_size, &exe_info) != 0 ||
        pe64_inspect_image(dll_image, dll_size, &dll_info) != 0)
        kpanic("Windows PE execution smoke image validation failed");

    uint64_t pml4 = vmm_create_addrspace();
    uint64_t exe_base = exe_info.preferred_base + 0x10000000ULL;
    pe64_smoke_dll_t dll_catalog = {
        .image = dll_image, .image_size = dll_size, .info = &dll_info,
    };
    pe64_loaded_module_t loaded_modules[4];
    uint32_t loaded_module_count = 0;
    uint64_t entry = 0;
    if (!pml4 || pe64_load_executable(
            pml4, "windows-pe-smoke.exe", exe_image, exe_size, exe_base,
            pe64_smoke_find_module, pe64_smoke_choose_dll_base,
            &dll_catalog, loaded_modules,
            sizeof(loaded_modules) / sizeof(loaded_modules[0]),
            &loaded_module_count, &entry) != 0 ||
        loaded_module_count != 2U ||
        dll_catalog.source_lookup_count != 1U ||
        dll_catalog.base_allocation_count != 1U ||
        loaded_modules[1].state != PE64_MODULE_MAPPED ||
        loaded_modules[1].entry != loaded_modules[1].image.load_base) {
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("Windows PE execution smoke dependency loading failed");
    }

    uint32_t result_rva = 0;
    char forwarder[PE64_IMPORT_NAME_MAX];
    if (pe64_lookup_export(exe_image, exe_size, &exe_info,
                           "pe_smoke_result", 0, 0, &result_rva,
                           forwarder, sizeof(forwarder)) !=
            PE64_EXPORT_ADDRESS ||
        result_rva > UINT64_MAX - exe_base) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE execution result export unavailable");
    }
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!stack) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE execution stack allocation failed");
    }
    if (vmm_map_user_owned(pml4, 0x80000000ULL - PAGE_SIZE,
                           stack, 1) != 0) {
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("Windows PE execution stack mapping failed");
    }
    /* Enter a PE image as if the Windows loader had called its entry point:
     * the callee sees RSP == 8 (mod 16), a return slot, and 32-byte shadow
     * space. Keep the return sentinel inside the owned stack mapping. */
    const uint64_t stack_top = 0x80000000ULL;
    const uint64_t entry_rsp = stack_top - 5U * sizeof(uint64_t);
    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack);
    memset(stack_alias, 0, PAGE_SIZE);
    *(uint64_t *)(stack_alias + PAGE_SIZE - 5U * sizeof(uint64_t)) =
        UINT64_MAX;
    win64_loaded_image_t windows_modules[4];
    for (uint32_t i = 0; i < loaded_module_count; ++i) {
        windows_modules[i] = (win64_loaded_image_t){
            .name = loaded_modules[i].module_name,
            .image_base = loaded_modules[i].image.load_base,
            .entry_point = loaded_modules[i].info.entry_rva
                ? loaded_modules[i].entry : 0,
            .image_size = loaded_modules[i].info.image_size,
            .initialization_order =
                loaded_modules[i].initialization_order,
            .is_dll = (loaded_modules[i].info.characteristics &
                       PE64_FILE_DLL) != 0,
        };
    }
    thread_t *process = thread_create_windows_x64_user(
        "windows-pe-smoke", entry, entry_rsp, pml4, exe_base,
        "windows-pe-smoke.exe", windows_modules, loaded_module_count, 0, 0U);
    if (!process || thread_start(process) != 0) {
        if (process) {
            sched_lock();
            (void)sched_kill_user_group_locked(process->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("Windows PE execution thread could not start");
    }
    uint64_t group_id = process->group_id;
    uint64_t result_address = exe_base + result_rva;
    uint64_t result_phys = 0;
    if (vmm_user_owned_phys(pml4, result_address, 0, &result_phys) != 0 ||
        !result_phys) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("Windows PE result page unavailable");
    }

    uint64_t deadline = apic_ticks() + 200;
    int result_seen = 0;
    while (apic_ticks() < deadline) {
        if (*(volatile const uint64_t *)pmm_phys_to_virt(result_phys) == 43) {
            result_seen = 1;
            break;
        }
        sched_yield();
    }
    sched_lock();
    int killed = sched_kill_user_group_locked(group_id) == 0;
    sched_unlock();
    if (!killed) kpanic("Windows PE execution thread did not remain live");

    deadline = apic_ticks() + 100;
    while (apic_ticks() < deadline) {
        sched_lock();
        int quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) {
            if (!result_seen)
                kpanic("Windows PE EXE/DLL call did not return expected value");
            kprintf("Windows PE EXE->DLL ring3 call/result/reclaim PASS\n");
            return;
        }
        sched_yield();
    }
    kpanic("Windows PE execution thread failed to quiesce");
}

static void windows_pe_msvcrt_selftest(void) {
    const char *exe_image = 0;
    uint64_t exe_size = 0;
    if (boot_module_find("windows:pe-msvcrt-smoke", &exe_image,
                         &exe_size) != 0)
        kpanic("Windows msvcrt PE smoke executable unavailable");
    pe64_image_info_t exe_info;
    if (pe64_inspect_image(exe_image, exe_size, &exe_info) != 0)
        kpanic("Windows msvcrt PE smoke image invalid");

    uint64_t pml4 = vmm_create_addrspace();
    pe64_loaded_module_t modules[PE64_LOADED_MODULE_LIMIT];
    uint32_t module_count = 0;
    uint64_t entry = 0;
    if (!pml4 || pe64_load_executable(
            pml4, "windows-pe-msvcrt-smoke.exe", exe_image, exe_size,
            exe_info.preferred_base, pe64_boot_windows_module,
            pe64_boot_windows_dll_base, 0, modules,
            PE64_LOADED_MODULE_LIMIT, &module_count, &entry) != 0 ||
        module_count != 3U) {
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("Windows msvcrt/kernel32 dependency mapping failed");
    }

    uint32_t result_rva = 0;
    char forwarder[PE64_IMPORT_NAME_MAX];
    if (pe64_lookup_export(exe_image, exe_size, &exe_info,
            "windows_msvcrt_smoke_result", 0, 0, &result_rva,
            forwarder, sizeof(forwarder)) != PE64_EXPORT_ADDRESS) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows msvcrt PE result export unavailable");
    }
    const uint64_t stack_top = 0x80000000ULL;
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!stack || vmm_map_user_owned(pml4, stack_top - PAGE_SIZE,
                                     stack, 1) != 0) {
        if (stack) pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("Windows msvcrt PE stack setup failed");
    }
    const uint64_t entry_rsp = stack_top - 5U * sizeof(uint64_t);
    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack);
    memset(stack_alias, 0, PAGE_SIZE);
    *(uint64_t *)(stack_alias + PAGE_SIZE - 5U * sizeof(uint64_t)) =
        UINT64_MAX;

    win64_loaded_image_t win_modules[PE64_LOADED_MODULE_LIMIT];
    for (uint32_t i = 0; i < module_count; ++i) {
        win_modules[i] = (win64_loaded_image_t){
            .name = modules[i].module_name,
            .image_base = modules[i].image.load_base,
            .entry_point = modules[i].info.entry_rva ? modules[i].entry : 0,
            .image_size = modules[i].info.image_size,
            .initialization_order = modules[i].initialization_order,
            .is_dll = (modules[i].info.characteristics & PE64_FILE_DLL) != 0,
        };
    }
    thread_t *process = thread_create_windows_x64_user(
        "windows-pe-msvcrt-smoke", entry, entry_rsp, pml4,
        exe_info.preferred_base, "windows-pe-msvcrt-smoke.exe",
        win_modules, module_count, 0, 0U);
    if (!process || thread_start(process) != 0) {
        if (process) {
            sched_lock();
            (void)sched_kill_user_group_locked(process->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("Windows msvcrt PE process failed to start");
    }
    uint64_t result_phys = 0;
    if (vmm_user_owned_phys(pml4, exe_info.preferred_base + result_rva,
                            0, &result_phys) != 0 || !result_phys) {
        sched_lock();
        (void)sched_kill_user_group_locked(process->group_id);
        sched_unlock();
        kpanic("Windows msvcrt PE result mapping unavailable");
    }
    const uint64_t expected = 0x4D53564352544F4BULL;
    uint64_t deadline = apic_ticks() + 200U;
    int result_seen = 0;
    while (apic_ticks() < deadline) {
        if (*(volatile const uint64_t *)pmm_phys_to_virt(result_phys) ==
            expected) {
            result_seen = 1;
            break;
        }
        sched_yield();
    }
    sched_lock();
    (void)sched_kill_user_group_locked(process->group_id);
    sched_unlock();
    deadline = apic_ticks() + 100U;
    while (apic_ticks() < deadline) {
        sched_lock();
        int quiesced = sched_user_thread_quiesced_locked(process->group_id);
        sched_unlock();
        if (quiesced) {
            if (!result_seen)
                kpanic("Windows msvcrt allocation/string APIs failed");
            kprintf("Windows PE -> msvcrt -> kernel32 malloc/free/string ABI PASS\n");
            return;
        }
        sched_yield();
    }
    kpanic("Windows msvcrt PE process failed to quiesce");
}

/* Bounded static TLS data/index setup for the Windows UCRT boot selftest.
 * It handles IMAGE_DIRECTORY_ENTRY_TLS data blocks, AddressOfIndex, a 64-entry
 * TLS pointer array, the TEB thread_local_storage pointer, and collects
 * AddressOfCallbacks entries for the startup thunk. LoadConfig/CFG and exact
 * per-DLL callback ordering are not handled. */
#define WIN64_PE_TLS_DIRECTORY 9U
#define WIN64_PE_TLS_BYTES_MAX (64U * 1024U)
#define WIN64_PE_TLS_PAGE_MAX 256U

typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t address_of_index;
    uint64_t address_of_callbacks;
    uint32_t size_of_zero_fill;
    uint32_t characteristics;
} win64_pe_tls_directory_t;

typedef struct {
    uint64_t start_va;
    uint64_t index_va;
    uint64_t block_va;
    uint64_t raw_size;
    uint32_t zero_fill;
    uint32_t index;
    uint32_t block_pages;
} win64_pe_tls_record_t;

static int win64_tls_align_up(uint64_t value, uint64_t alignment,
                              uint64_t *out) {
    if (!out || !alignment || (alignment & (alignment - 1U))) return -1;
    if (value > UINT64_MAX - (alignment - 1U)) return -1;
    *out = (value + alignment - 1U) & ~(alignment - 1U);
    return 0;
}

static int win64_tls_read_user(uint64_t pml4, uint64_t address, void *buffer,
                               uint64_t size) {
    uint8_t *destination = (uint8_t *)buffer;
    if (!pml4 || (!buffer && size)) return -1;
    while (size) {
        uint64_t page = address & ~(PAGE_SIZE - 1U);
        uint64_t offset = address & (PAGE_SIZE - 1U);
        uint64_t chunk = PAGE_SIZE - offset;
        uint64_t phys = 0;
        if (chunk > size) chunk = size;
        if (vmm_user_owned_phys(pml4, page, 0, &phys) != 0 || !phys)
            return -1;
        memcpy(destination, (const uint8_t *)pmm_phys_to_virt(phys) + offset,
               (size_t)chunk);
        address += chunk;
        destination += chunk;
        size -= chunk;
    }
    return 0;
}

static int win64_tls_write_user(uint64_t pml4, uint64_t address,
                                const void *buffer, uint64_t size) {
    const uint8_t *source = (const uint8_t *)buffer;
    if (!pml4 || (!buffer && size)) return -1;
    while (size) {
        uint64_t page = address & ~(PAGE_SIZE - 1U);
        uint64_t offset = address & (PAGE_SIZE - 1U);
        uint64_t chunk = PAGE_SIZE - offset;
        uint64_t phys = 0;
        if (chunk > size) chunk = size;
        if (vmm_user_owned_phys(pml4, page, 1, &phys) != 0 || !phys)
            return -1;
        memcpy((uint8_t *)pmm_phys_to_virt(phys) + offset, source,
               (size_t)chunk);
        address += chunk;
        source += chunk;
        size -= chunk;
    }
    return 0;
}

static int win64_tls_copy_user(uint64_t pml4, uint64_t destination,
                               uint64_t source, uint64_t size) {
    if (!pml4) return -1;
    while (size) {
        uint64_t source_page = source & ~(PAGE_SIZE - 1U);
        uint64_t destination_page = destination & ~(PAGE_SIZE - 1U);
        uint64_t source_offset = source & (PAGE_SIZE - 1U);
        uint64_t destination_offset = destination & (PAGE_SIZE - 1U);
        uint64_t chunk = PAGE_SIZE - source_offset;
        uint64_t destination_room = PAGE_SIZE - destination_offset;
        uint64_t source_phys = 0;
        uint64_t destination_phys = 0;
        if (chunk > destination_room) chunk = destination_room;
        if (chunk > size) chunk = size;
        if (vmm_user_owned_phys(pml4, source_page, 0, &source_phys) != 0 ||
            !source_phys ||
            vmm_user_owned_phys(pml4, destination_page, 1,
                                &destination_phys) != 0 ||
            !destination_phys)
            return -1;
        memcpy((uint8_t *)pmm_phys_to_virt(destination_phys) +
                   destination_offset,
               (const uint8_t *)pmm_phys_to_virt(source_phys) + source_offset,
               (size_t)chunk);
        source += chunk;
        destination += chunk;
        size -= chunk;
    }
    return 0;
}

static int win64_tls_find_free(uint64_t pml4, uint64_t pages,
                               uint64_t *base_out) {
    if (!pml4 || !pages || !base_out ||
        pages > UINT64_MAX / PAGE_SIZE)
        return -1;
    uint64_t bytes = pages * PAGE_SIZE;
    uint64_t limit = vmm_user_space_top();
    uint64_t cursor = 0x0000000010000000ULL;
    while (cursor < limit) {
        uint64_t region_base = 0, region_size = 0;
        unsigned int protection = 0;
        int mapped = 0;
        if (vmm_query_user_region(pml4, cursor, &region_base, &region_size,
                                  &protection, &mapped) != 0)
            return -1;
        if (region_size > UINT64_MAX - region_base) return -1;
        uint64_t region_end = region_base + region_size;
        if (mapped) {
            uint64_t next = 0;
            if (region_end <= cursor ||
                win64_tls_align_up(region_end, PAGE_SIZE, &next) != 0 ||
                next <= cursor)
                return -1;
            cursor = next;
            continue;
        }
        uint64_t candidate = 0;
        if (win64_tls_align_up(cursor, PAGE_SIZE, &candidate) != 0) return -1;
        if (candidate < region_end && region_end - candidate >= bytes) {
            *base_out = candidate;
            return 0;
        }
        if (region_end <= cursor) return -1;
        uint64_t next = 0;
        if (win64_tls_align_up(region_end, PAGE_SIZE, &next) != 0 ||
            next <= cursor)
            return -1;
        cursor = next;
    }
    return -1;
}

static int win64_pe_tls_prepare(uint64_t pml4,
                                const pe64_loaded_module_t *modules,
                                uint32_t module_count, uint64_t *array_out,
                                uint32_t *tls_count_out,
                                win64_tls_callback_t *callbacks,
                                uint32_t callback_capacity,
                                uint32_t *callback_count_out) {
    win64_pe_tls_record_t records[PE64_LOADED_MODULE_LIMIT];
    uint32_t count = 0;
    uint64_t total_pages = 1U;
    if (!pml4 || !modules || !module_count || !array_out ||
        module_count > PE64_LOADED_MODULE_LIMIT || !callbacks ||
        !callback_capacity || !callback_count_out)
        return -1;
    *array_out = 0;
    if (tls_count_out) *tls_count_out = 0;
    *callback_count_out = 0;
    for (uint32_t i = 0; i < module_count; ++i) {
        const pe64_loaded_module_t *module = &modules[i];
        pe64_directory_t tls_data =
            module->info.directories[WIN64_PE_TLS_DIRECTORY];
        if (!tls_data.rva) continue;
        if (!module->image.image || !module->image.load_base ||
            !module->info.image_size ||
            module->info.image_size < sizeof(win64_pe_tls_directory_t) ||
            tls_data.size < sizeof(win64_pe_tls_directory_t) ||
            tls_data.rva >
                module->info.image_size - sizeof(win64_pe_tls_directory_t))
            return -1;
        uint64_t load_base = module->image.load_base;
        if (load_base > UINT64_MAX - module->info.image_size) return -1;
        uint64_t image_end = load_base + module->info.image_size;
        win64_pe_tls_directory_t directory;
        if (win64_tls_read_user(pml4, load_base + tls_data.rva, &directory,
                                sizeof(directory)) != 0)
            return -1;
        if (directory.end < directory.start) return -1;
        uint64_t raw_size = directory.end - directory.start;
        if (raw_size > WIN64_PE_TLS_BYTES_MAX ||
            directory.size_of_zero_fill >
                WIN64_PE_TLS_BYTES_MAX - raw_size)
            return -1;
        if (raw_size &&
            (directory.start < load_base || directory.end > image_end))
            return -1;
        if (!directory.address_of_index ||
            (directory.address_of_index & 3U) ||
            directory.address_of_index < load_base ||
            directory.address_of_index > image_end - sizeof(uint32_t))
            return -1;
        if (directory.address_of_callbacks) {
            uint64_t callback_array = directory.address_of_callbacks;
            if ((callback_array & 7U) || callback_array < load_base ||
                callback_array > image_end - sizeof(uint64_t))
                return -1;
            for (uint32_t slot = 0;; ++slot) {
                uint64_t array_slot =
                    callback_array + (uint64_t)slot * sizeof(uint64_t);
                uint64_t callback_address = 0;
                if (array_slot < callback_array ||
                    array_slot > image_end - sizeof(uint64_t))
                    return -1;
                if (win64_tls_read_user(pml4, array_slot, &callback_address,
                                        sizeof(callback_address)) != 0)
                    return -1;
                if (!callback_address) break;
                if (callback_address < load_base || callback_address >= image_end)
                    return -1;
                if (*callback_count_out >= callback_capacity) return -1;
                callbacks[*callback_count_out] = (win64_tls_callback_t){
                    .image_base = load_base,
                    .callback = callback_address,
                };
                ++*callback_count_out;
            }
        }
        uint64_t total_bytes = raw_size + directory.size_of_zero_fill;
        uint64_t block_pages =
            (total_bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
        if (!block_pages) block_pages = 1U;
        if (block_pages > WIN64_PE_TLS_PAGE_MAX ||
            total_pages > WIN64_PE_TLS_PAGE_MAX - block_pages)
            return -1;
        records[count] = (win64_pe_tls_record_t){
            .start_va = directory.start,
            .index_va = directory.address_of_index,
            .block_va = 0,
            .raw_size = raw_size,
            .zero_fill = directory.size_of_zero_fill,
            .index = count,
            .block_pages = (uint32_t)block_pages,
        };
        total_pages += block_pages;
        ++count;
    }
    if (!count) return 0;
    uint64_t base = 0;
    if (win64_tls_find_free(pml4, total_pages, &base) != 0) return -1;
    uint64_t mapped_pages = 0;
    for (uint64_t page = 0; page < total_pages; ++page) {
        uint64_t frame = pmm_alloc_user_frames(1);
        if (!frame) {
            if (mapped_pages)
                (void)vmm_unmap_user_owned_pages(pml4, base, mapped_pages);
            return -1;
        }
        if (vmm_map_user_owned(pml4, base + page * PAGE_SIZE, frame, 1) != 0) {
            pmm_free_user_owned_frame(frame);
            if (mapped_pages)
                (void)vmm_unmap_user_owned_pages(pml4, base, mapped_pages);
            return -1;
        }
        ++mapped_pages;
    }
    uint64_t next_block_page = 1U;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t block_va = base + next_block_page * PAGE_SIZE;
        uint64_t pointer = block_va;
        uint32_t index = records[i].index;
        records[i].block_va = block_va;
        if (win64_tls_write_user(
                pml4, base + (uint64_t)records[i].index * sizeof(uint64_t),
                &pointer, sizeof(pointer)) != 0 ||
            win64_tls_write_user(pml4, records[i].index_va, &index,
                                 sizeof(index)) != 0) {
            (void)vmm_unmap_user_owned_pages(pml4, base, total_pages);
            return -1;
        }
        if (records[i].raw_size &&
            win64_tls_copy_user(pml4, block_va, records[i].start_va,
                                records[i].raw_size) != 0) {
            (void)vmm_unmap_user_owned_pages(pml4, base, total_pages);
            return -1;
        }
        next_block_page += records[i].block_pages;
    }
    *array_out = base;
    if (tls_count_out) *tls_count_out = count;
    return 0;
}

static int win64_teb_attach_tls(thread_t *thread, uint64_t tls_array) {
    uint64_t phys = 0;
    if (!thread || !thread->pml4 || !thread->gs_base) return -1;
    if (vmm_user_owned_phys(thread->pml4, thread->gs_base, 1, &phys) != 0 ||
        !phys)
        return -1;
    win64_teb_prefix_t *teb =
        (win64_teb_prefix_t *)pmm_phys_to_virt(phys);
    teb->thread_local_storage = tls_array;
    return 0;
}

static void windows_pe_ucrt_selftest(void) {
    const char *exe_image = 0;
    uint64_t exe_size = 0;
    if (boot_module_find("windows:ucrt-hello", &exe_image, &exe_size) != 0)
        return;
    if (!exe_image || !exe_size)
        kpanic("Windows UCRT hello image unavailable");
    pe64_image_info_t exe_info;
    if (pe64_inspect_image(exe_image, exe_size, &exe_info) != 0)
        kpanic("Windows UCRT hello image invalid");

    uint64_t pml4 = vmm_create_addrspace();
    pe64_loaded_module_t modules[PE64_LOADED_MODULE_LIMIT];
    uint32_t module_count = 0;
    uint64_t entry = 0;
    if (!pml4 || pe64_load_executable(
            pml4, "hello.exe", exe_image, exe_size, exe_info.preferred_base,
            pe64_boot_windows_module, pe64_boot_windows_dll_base, 0,
            modules, PE64_LOADED_MODULE_LIMIT, &module_count, &entry) != 0) {
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("Windows UCRT hello dependency loading failed");
    }
    int ucrtbase_loaded = 0;
    for (uint32_t i = 0; i < module_count; ++i) {
        if (modules[i].module_name &&
            pe64_smoke_ascii_equal(modules[i].module_name, "ucrtbase.dll"))
            ucrtbase_loaded = 1;
    }
    if (!ucrtbase_loaded || !entry) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows UCRT hello import resolution incomplete");
    }
    kprintf("Windows UCRT hello loaded %u modules\n",
            (uint64_t)module_count);

    uint64_t tls_array = 0;
    uint32_t tls_count = 0;
    win64_tls_callback_t tls_callbacks[WIN64_TLS_CALLBACK_LIMIT];
    uint32_t tls_callback_count = 0;
    if (win64_pe_tls_prepare(pml4, modules, module_count, &tls_array,
                             &tls_count, tls_callbacks,
                             WIN64_TLS_CALLBACK_LIMIT,
                             &tls_callback_count) != 0) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows UCRT hello TLS setup failed");
    }
    if (tls_count) {
        kprintf("Windows UCRT hello TLS modules %u\n",
                (uint64_t)tls_count);
        kprintf("Windows UCRT hello TLS callbacks %u\n",
                (uint64_t)tls_callback_count);
    }

    const uint64_t stack_top = 0x80000000ULL;
    uint64_t stack = pmm_alloc_user_frames(1);
    if (!stack) {
        vmm_destroy_addrspace(pml4);
        kpanic("Windows UCRT hello stack allocation failed");
    }
    if (vmm_map_user_owned(pml4, stack_top - PAGE_SIZE, stack, 1) != 0) {
        pmm_free_user_owned_frame(stack);
        vmm_destroy_addrspace(pml4);
        kpanic("Windows UCRT hello stack mapping failed");
    }
    const uint64_t entry_rsp = stack_top - 5U * sizeof(uint64_t);
    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack);
    memset(stack_alias, 0, PAGE_SIZE);
    *(uint64_t *)(stack_alias + PAGE_SIZE - 5U * sizeof(uint64_t)) =
        UINT64_MAX;

    win64_loaded_image_t win_modules[PE64_LOADED_MODULE_LIMIT];
    for (uint32_t i = 0; i < module_count; ++i) {
        win_modules[i] = (win64_loaded_image_t){
            .name = modules[i].module_name,
            .image_base = modules[i].image.load_base,
            .entry_point = modules[i].info.entry_rva ? modules[i].entry : 0,
            .image_size = modules[i].info.image_size,
            .initialization_order = modules[i].initialization_order,
            .is_dll = (modules[i].info.characteristics & PE64_FILE_DLL) != 0,
        };
    }
    thread_t *process = thread_create_windows_x64_user(
        "windows-ucrt-hello", entry, entry_rsp, pml4, exe_info.preferred_base,
        "hello.exe", win_modules, module_count, tls_callbacks,
        tls_callback_count);
    if (process && tls_array &&
        win64_teb_attach_tls(process, tls_array) != 0)
        kpanic("Windows UCRT hello TLS TEB setup failed");
    if (!process ||
        thread_set_windows_x64_vfs_rights(
            process, THREAD_WINDOWS_VFS_READ | THREAD_WINDOWS_VFS_WRITE) != 0 ||
        thread_set_windows_x64_vfs_scope(process, "/ext", "/ext") != 0 ||
        thread_start(process) != 0) {
        if (process) {
            sched_lock();
            (void)sched_kill_user_group_locked(process->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("Windows UCRT hello process could not start");
    }
    uint64_t group_id = process->group_id;
    uint64_t deadline = apic_ticks() + 2000U;
    int quiesced = 0;
    while (apic_ticks() < deadline) {
        sched_lock();
        quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) break;
        sched_yield();
    }
    if (!quiesced) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("Windows UCRT hello process failed to quiesce");
    }
    kprintf("Windows UCRT hello process completed\n");
}

static void windows_pe_win32_console_selftest(void) {
    const char *exe_image = 0, *dll_image = 0;
    uint64_t exe_size = 0, dll_size = 0;
    if (boot_module_find("windows:pe-win32-smoke", &exe_image,
                         &exe_size) != 0 ||
        boot_module_find("windows:kernel32", &dll_image,
                         &dll_size) != 0)
        kpanic("Win32 PE console smoke modules unavailable");

    pe64_image_info_t exe_info, dll_info;
    if (pe64_inspect_image(exe_image, exe_size, &exe_info) != 0 ||
        pe64_inspect_image(dll_image, dll_size, &dll_info) != 0)
        kpanic("Win32 PE console smoke image validation failed");

    uint64_t pml4 = vmm_create_addrspace();
    /* This minimal API smoke has no DIR64 relocation table; honor its image
     * base, which is distinct from the DLL's reserved base. */
    uint64_t exe_base = exe_info.preferred_base;
    pe64_smoke_dll_t dll_catalog = {
        .image = dll_image, .image_size = dll_size, .info = &dll_info,
    };
    pe64_loaded_module_t loaded_modules[4];
    uint32_t loaded_module_count = 0;
    uint64_t entry = 0;
    int load_rc = pml4 ? pe64_load_executable(
            pml4, "windows-pe-win32-smoke.exe", exe_image, exe_size,
            exe_base, pe64_smoke_find_module, pe64_smoke_choose_dll_base,
            &dll_catalog, loaded_modules,
            sizeof(loaded_modules) / sizeof(loaded_modules[0]),
            &loaded_module_count, &entry) : -1;
    if (load_rc != 0 ||
        loaded_module_count != 2U ||
        dll_catalog.source_lookup_count != 1U ||
        dll_catalog.base_allocation_count != 1U) {
        kprintf("Win32 PE load diagnostics: rc=%d modules=%u source=%u base=%u\n",
                (uint64_t)(int64_t)load_rc, loaded_module_count,
                dll_catalog.source_lookup_count,
                dll_catalog.base_allocation_count);
        if (pml4) vmm_destroy_addrspace(pml4);
        kpanic("Win32 PE console import loading failed");
    }

    uint32_t result_rva = 0;
    char forwarder[PE64_IMPORT_NAME_MAX];
    if (pe64_lookup_export(exe_image, exe_size, &exe_info,
                           "win32_smoke_result", 0, 0, &result_rva,
                           forwarder, sizeof(forwarder)) !=
            PE64_EXPORT_ADDRESS ||
        result_rva > UINT64_MAX - exe_base) {
        vmm_destroy_addrspace(pml4);
        kpanic("Win32 PE console result export unavailable");
    }

    const uint64_t stack_top = 0x80000000ULL;
    const uint64_t stack_pages = 16U;
    uint64_t stack = pmm_alloc_user_frames(stack_pages);
    if (!stack) {
        vmm_destroy_addrspace(pml4);
        kpanic("Win32 PE console stack allocation failed");
    }
    if (vmm_map_user_owned_range(pml4, stack_top - stack_pages * PAGE_SIZE,
                                 stack, stack_pages, 1, 0) != 0) {
        pmm_free_frames(stack, stack_pages);
        vmm_destroy_addrspace(pml4);
        kpanic("Win32 PE console stack mapping failed");
    }
    const uint64_t entry_rsp = stack_top - 5U * sizeof(uint64_t);
    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack);
    memset(stack_alias, 0, (size_t)(stack_pages * PAGE_SIZE));
    *(uint64_t *)(stack_alias + stack_pages * PAGE_SIZE -
                  5U * sizeof(uint64_t)) = UINT64_MAX;

    win64_loaded_image_t windows_modules[4];
    for (uint32_t i = 0; i < loaded_module_count; ++i) {
        windows_modules[i] = (win64_loaded_image_t){
            .name = loaded_modules[i].module_name,
            .image_base = loaded_modules[i].image.load_base,
            .entry_point = loaded_modules[i].info.entry_rva
                ? loaded_modules[i].entry : 0,
            .image_size = loaded_modules[i].info.image_size,
            .initialization_order =
                loaded_modules[i].initialization_order,
            .is_dll = (loaded_modules[i].info.characteristics &
                       PE64_FILE_DLL) != 0,
        };
    }
    thread_t *process = thread_create_windows_x64_user(
        "windows-pe-win32-smoke", entry, entry_rsp, pml4, exe_base,
        "windows-pe-win32-smoke.exe", windows_modules,
        loaded_module_count, 0, 0U);
    if (!process ||
        thread_set_windows_x64_vfs_rights(
            process, THREAD_WINDOWS_VFS_READ | THREAD_WINDOWS_VFS_WRITE) != 0 ||
        thread_set_windows_x64_device_rights(
            process, THREAD_WINDOWS_DEVICE_NULL) != 0 ||
        thread_set_windows_x64_vfs_scope(process, "/ext", "/ext") != 0 ||
        thread_start(process) != 0) {
        if (process) {
            sched_lock();
            (void)sched_kill_user_group_locked(process->group_id);
            sched_unlock();
        } else {
            vmm_destroy_addrspace(pml4);
        }
        kpanic("Win32 PE console thread could not start");
    }

    uint64_t group_id = process->group_id;
    uint64_t result_phys = 0;
    if (vmm_user_owned_phys(pml4, exe_base + result_rva, 0,
                            &result_phys) != 0 || !result_phys) {
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
        kpanic("Win32 PE console result page unavailable");
    }
    /* Low bits report Win32 stdio/error/IDs, VFS metadata/read, denied
     * filesystem writes, capability-gated Null device I/O/query/close,
     * ANSI path/command-line wrappers, environment lookups, directory
     * creation/removal through both ANSI and UTF-16 paths, startup
     * information, ANSI environment-string allocation/free, performance
     * counter/frequency monotonicity, FILETIME progression, and bounded
     * directory enumeration. */
    const uint64_t expected = ((uint64_t)35U << 32) | 0x7FFFFFFU;
    uint64_t deadline = apic_ticks() + 100U;
    int result_seen = 0;
    while (apic_ticks() < deadline) {
        if (*(volatile const uint64_t *)pmm_phys_to_virt(result_phys) ==
            expected) {
            result_seen = 1;
            break;
        }
        sched_yield();
    }
    if (!result_seen) {
        uint64_t observed =
            *(volatile const uint64_t *)pmm_phys_to_virt(result_phys);
        kprintf("Win32 PE console result mismatch: got=%lx expected=%lx\n",
                observed, expected);
        sched_lock();
        (void)sched_kill_user_group_locked(group_id);
        sched_unlock();
    }

    deadline = apic_ticks() + 100U;
    while (apic_ticks() < deadline) {
        sched_lock();
        int quiesced = sched_user_thread_quiesced_locked(group_id);
        sched_unlock();
        if (quiesced) {
            if (!result_seen)
                kpanic("Win32 GetStdHandle/WriteFile ABI smoke failed");
            kprintf("Win32 GetFileAttributesW/CreateFileW/ReadFile/CloseHandle bridge PASS\n");
            kprintf("Win32 ANSI GetCommandLineA/GetFileAttributesA/CreateFileA bridge PASS\n");
            kprintf("Win32 environment GetEnvironmentVariableA/W bridge PASS\n");
            kprintf("Win32 CreateDirectoryA/W/RemoveDirectoryA/W bridge PASS\n");
            kprintf("Win32 startup information and ANSI environment strings bridge PASS\n");
            kprintf("Win32 performance counter and FILETIME bridge PASS\n");
            return;
        }
        sched_yield();
    }
    kpanic("Win32 PE console thread failed to quiesce");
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

static const char *memmap_type_name(uint64_t type) {
    switch (type) {
    case LIMINE_MEMMAP_USABLE: return "usable";
    case LIMINE_MEMMAP_RESERVED: return "reserved";
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE: return "acpi-reclaimable";
    case LIMINE_MEMMAP_ACPI_NVS: return "acpi-nvs";
    case LIMINE_MEMMAP_BAD_MEMORY: return "bad-memory";
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE: return "bootloader-reclaimable";
    case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES: return "kernel-and-modules";
    case LIMINE_MEMMAP_FRAMEBUFFER: return "framebuffer";
    case LIMINE_MEMMAP_MAPPED_RESERVED: return "mapped-reserved";
    default: return "unknown";
    }
}

_Noreturn void halt(void) {
    interrupts_disable();
    for (;;) {
        cpu_halt();
    }
}

/* Load a flat user image (loaded at 0x400000, stack top 0x80000000)
 * into a fresh address space. */
uint64_t load_user_image(const char *blob_start, const char *blob_end) {
    if (!blob_start || !blob_end ||
        (uintptr_t)blob_end <= (uintptr_t)blob_start) return 0;
    uint64_t blob_size = (uintptr_t)blob_end - (uintptr_t)blob_start;
    if (blob_size > USER_IMAGE_MAX_SIZE ||
        blob_size > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    uint64_t pml4 = vmm_create_addrspace();
    if (!pml4) return 0;

    uint64_t code_pages = (blob_size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t i = 0; i < code_pages; i++) {
        uint64_t frame = pmm_alloc_user_frames(1);
        if (!frame) {
            vmm_destroy_addrspace(pml4);
            return 0;
        }
        uint64_t off = i * PAGE_SIZE;
        uint64_t chunk = blob_size - off < PAGE_SIZE ? blob_size - off : PAGE_SIZE;
        memcpy((void *)pmm_phys_to_virt(frame), blob_start + off, chunk);
        if (vmm_map_user_owned_code(pml4, 0x400000 + off, frame) != 0) {
            pmm_free_frames(frame, 1);
            vmm_destroy_addrspace(pml4);
            return 0;
        }
    }
    uint64_t ustack = pmm_alloc_user_frames(1);
    if (!ustack) {
        vmm_destroy_addrspace(pml4);
        return 0;
    }
    /* pmm_alloc_user_frames returns zero-filled backing. */
    if (vmm_map_user_owned(pml4, 0x80000000 - PAGE_SIZE, ustack, 1) != 0) {
        pmm_free_frames(ustack, 1);
        vmm_destroy_addrspace(pml4);
        return 0;
    }
    return pml4;
}

/* ---- M3 IPC demo ---- */

static volatile int pongs;

typedef struct {
    int handle;
} ping_arg_t;
static ping_arg_t arg_pinger, arg_ponger;

static _Noreturn void pinger(void *argp) {
    ping_arg_t *a = argp;
    ipc_msg_t m = {0};
    for (int i = 0; i < 5; i++) {
        m.label = 100 + (uint64_t)i;
        m.data[0] = (uint64_t)i;
        endpoint_send(sched_current(), a->handle, &m);
        endpoint_recv(sched_current(), a->handle, &m);
        kprintf("pinger: ack %lu\n", m.label);
    }
    thread_exit();
}

static _Noreturn void ponger(void *argp) {
    ping_arg_t *a = argp;
    ipc_msg_t m = {0};
    for (int i = 0; i < 5; i++) {
        endpoint_recv(sched_current(), a->handle, &m);
        kprintf("ponger: got label %lu data %lu\n", m.label, m.data[0]);
        m.label += 1000;
        endpoint_send(sched_current(), a->handle, &m);
    }
    pongs = 1;
    thread_exit();
}

/* ---- M5 spinners (never block; only preemption lets the other run) ---- */

/* Each worker writes its own cache line. The boot CPU samples these values. */
_Alignas(64) static uint64_t count_a;
_Alignas(64) static uint64_t count_b;
_Alignas(64) static uint64_t mask_a;
_Alignas(64) static uint64_t mask_b;
static uint32_t spinner_stop;

static _Noreturn void spinner_a(void *arg) {
    (void)arg;
    uint64_t count = 0, mask = 0;
    while (!__atomic_load_n(&spinner_stop, __ATOMIC_RELAXED)) {
        __atomic_store_n(&count_a, ++count, __ATOMIC_RELAXED);
        uint64_t bit = 1ULL << percpu_self()->cpu_index;
        if (!(mask & bit)) {
            mask |= bit;
            __atomic_store_n(&mask_a, mask, __ATOMIC_RELAXED);
        }
    }
    thread_exit();
}

static _Noreturn void spinner_b(void *arg) {
    (void)arg;
    uint64_t count = 0, mask = 0;
    while (!__atomic_load_n(&spinner_stop, __ATOMIC_RELAXED)) {
        __atomic_store_n(&count_b, ++count, __ATOMIC_RELAXED);
        uint64_t bit = 1ULL << percpu_self()->cpu_index;
        if (!(mask & bit)) {
            mask |= bit;
            __atomic_store_n(&mask_b, mask, __ATOMIC_RELAXED);
        }
    }
    thread_exit();
}

/* ---- M4/M6 echo service (kernel side) ---- */

static volatile int m4_done;
static volatile int m6_done;
static volatile int m7_done;
static volatile int m8_done;
static memobj_t *g_memobj;

static _Noreturn void echo_service(void *argp) {
    int handle = *(int *)argp;
    ipc_msg_t m = {0};
    int got42 = 0, got77 = 0, got88 = 0, got200 = 0;

    /* Messages from root and the driver race with each other; dispatch on
     * the label instead of assuming an arrival order. */
    while (!(got42 && got77 && got88 && got200)) {
        endpoint_recv(sched_current(), handle, &m);
        switch (m.label) {
        case 42: /* M4: plain echo with +1 */
            kprintf("echo service: got label %lu data0 %lx\n", m.label,
                    m.data[0]);
            m.label = 43;
            m.data[0] += 1;
            endpoint_send(sched_current(), handle, &m);
            m4_done = 1;
            got42 = 1;
            break;
        case 77: /* M6: verify the shared MemoryObject */
        {
            uint64_t *shared = (uint64_t *)pmm_phys_to_virt(g_memobj->phys);
            kprintf("echo service: memobj content %lx %s\n", *shared,
                    *shared == 0xDEADBEEFCAFEULL ? "(verified)" : "(MISMATCH!)");
            if (*shared != 0xDEADBEEFCAFEULL) {
                kpanic("memobj content mismatch");
            }
            m.label = 78;
            endpoint_send(sched_current(), handle, &m);
            m6_done = 1;
            got77 = 1;
            break;
        }
        case 88: /* M7: the userspace driver reports success */
            kprintf("echo service: uart driver reported success\n");
            m7_done = 1;
            got88 = 1;
            break;
        case 200: /* M8: synchronous RPC */
            m.label = 201;
            endpoint_reply(sched_current(), handle, &m);
            m8_done = 1;
            got200 = 1;
            break;
        default:
            kprintf("echo service: unexpected label %lu\n", m.label);
            break;
        }
    }
    thread_exit();
}

typedef struct {
    uint64_t wayland_group;
    const char *mesa_image;
    uint64_t mesa_size;
    int mesa_rc;
    const char *sdl_image;
    uint64_t sdl_size;
    int sdl_rc;
} framebuffer_launcher_args_t;

/* The standalone Wayland smoke may run for minutes. Keep boot progress
 * independent while retaining exclusive ownership of the boot framebuffer. */
static void framebuffer_demo_launcher(void *argument) {
    const framebuffer_launcher_args_t *args = argument;
    uint64_t wayland_demo_group = args->wayland_group;
    const char *mesa_demo_image = args->mesa_image;
    uint64_t mesa_demo_size = args->mesa_size;
    int mesa_module_rc = args->mesa_rc;
    const char *sdl_demo_image = args->sdl_image;
    uint64_t sdl_demo_size = args->sdl_size;
    int sdl_module_rc = args->sdl_rc;
    /* Wayland and the framebuffer demos share the single boot framebuffer.
     * Let the compositor/client smoke release its mapping before starting a
     * second direct framebuffer owner. */
    int framebuffer_demo_slot_free = 1;
    if (wayland_demo_group) {
        uint64_t wayland_deadline = apic_ticks() + 180000U;
        int wayland_quiesced = 0;
        while (apic_ticks() < wayland_deadline) {
            uint64_t flags = sched_lock_irqsave();
            wayland_quiesced = sched_user_thread_quiesced_locked(
                wayland_demo_group);
            sched_unlock_irqrestore(flags);
            if (wayland_quiesced) break;
            sched_sleep_ticks(1);
        }
        if (wayland_quiesced) {
            kprintf("wayland: framebuffer smoke exited and released its session\n");
        } else {
            framebuffer_demo_slot_free = 0;
            kprintf("wayland: smoke still owns framebuffer; skipping the next display demo\n");
        }
    }

    if (!framebuffer_demo_slot_free) {
        /* Keep the active compositor's direct framebuffer mapping exclusive. */
    } else if (mesa_module_rc != 0 && !framebuffer_get_surface()) {
        kprintf("sdl3: skipped; no supported boot framebuffer\n");
    } else if (mesa_module_rc != 0 && sdl_module_rc != 0) {
        kprintf("sdl3: skipped; boot demo module lookup failed (%d)\n",
                sdl_module_rc);
    } else if (mesa_module_rc != 0 &&
               (uintptr_t)sdl_demo_image > UINTPTR_MAX - sdl_demo_size) {
        kprintf("sdl3: skipped; boot demo module range overflows\n");
    } else if (mesa_module_rc != 0) {
        uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
        uint64_t pml4 = load_elf64_user_image(
            sdl_demo_image, sdl_demo_size, "/bin/os-sdl3-framebuffer-demo",
            &entry, &stack, &brk_base, &brk_limit);
        thread_t *sdl_demo = pml4
            ? thread_create_user("linux-sdl3-framebuffer", entry, stack,
                                 pml4, 0, 0)
            : 0;
        if (!sdl_demo || thread_set_linux_x86_64_abi(sdl_demo) != 0 ||
            thread_set_linux_x86_64_brk(sdl_demo, brk_base, brk_limit) != 0 ||
            thread_set_linux_x86_64_vfs_rights(
                sdl_demo, THREAD_LINUX_VFS_READ) != 0 ||
            thread_set_linux_display_access(sdl_demo, 1) != 0 ||
            thread_start(sdl_demo) != 0)
            kpanic("failed to start SDL3 framebuffer application");
        kprintf("sdl3: launched authorized Linux framebuffer application\n");
    }
    if (framebuffer_demo_slot_free && mesa_module_rc == 0) {
        if (!framebuffer_get_surface()) {
            kprintf("mesa: skipped; no supported boot framebuffer\n");
        } else if (!mesa_demo_image || !mesa_demo_size ||
                   (uintptr_t)mesa_demo_image > UINTPTR_MAX - mesa_demo_size) {
            kpanic("Mesa framebuffer demo boot module is invalid");
        } else {
            uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
            uint64_t pml4 = load_elf64_user_image(
                mesa_demo_image, mesa_demo_size,
                "/bin/os-mesa-egl-demo", &entry, &stack,
                &brk_base, &brk_limit);
            thread_t *mesa_demo = pml4
                ? thread_create_user("linux-mesa-egl-framebuffer", entry,
                                     stack, pml4, 0, 0)
                : 0;
            if (!mesa_demo || thread_set_linux_x86_64_abi(mesa_demo) != 0 ||
                thread_set_linux_x86_64_brk(
                    mesa_demo, brk_base, brk_limit) != 0 ||
                thread_set_linux_x86_64_vfs_rights(
                    mesa_demo, THREAD_LINUX_VFS_READ |
                               THREAD_LINUX_VFS_WRITE) != 0 ||
                thread_set_linux_display_access(mesa_demo, 1) != 0 ||
                thread_start(mesa_demo) != 0)
                kpanic("failed to start Mesa EGL framebuffer application");
            kprintf("mesa: launched authorized Linux EGL softpipe application\n");
        }
    }
}

void kmain(void) {
    interrupts_disable(); /* no firmware interrupt before IDT/APIC setup */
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
    smp_early_init(); /* per-CPU state + BSP GS/GDT for early exceptions */
    idt_init();
    serial_init();
    kprintf("=== kernel m0 (c) : boot ===\n");

    if (!limine_base_revision_supported(
            (const struct limine_base_revision *)&base_revision)) {
        kprintf("FATAL: limine base revision not supported\n");
        halt();
    }

    /* Disable conventional segment-0 PCI Bus Master before any allocator or
     * firmware-table work. This is deliberately best-effort; the later MCFG
     * scan is authoritative and fails closed if full quiescence is not proven. */
    uint32_t early_pci_seen = 0, early_pci_failed = 0;
    int early_pci_result = pci_early_quiesce_legacy(
        &early_pci_seen, &early_pci_failed);
    kprintf("pci early legacy quiescence: %lu functions, %lu failures\n",
            (uint64_t)early_pci_seen, (uint64_t)early_pci_failed);
    if (early_pci_result != 0)
        kpanic("early PCI scan could not disable Bus Master; halting before PMM");

    struct limine_bootloader_info_response *bl = bootloader_info_req.response;
    if (bl) {
        kprintf("bootloader: %s %s\n", bl->name, bl->version);
    }

    struct limine_hhdm_response *hhdm = hhdm_req.response;
    if (!hhdm) {
        kprintf("FATAL: no HHDM response\n");
        halt();
    }
    g_hhdm_offset = hhdm->offset;
    kprintf("hhdm offset: %lx\n", g_hhdm_offset);

    struct limine_executable_address_response *addr = exec_addr_req.response;
    if (addr) {
        kprintf("kernel: phys %lx virt %lx\n", addr->physical_base, addr->virtual_base);
    }

    struct limine_memmap_response *memmap = memmap_req.response;
    if (!memmap) {
        kprintf("FATAL: no memory map response\n");
        halt();
    }

    /* The memory allocator is needed to map PCI ECAM. Initialize only the
     * required boot foundations, then quiesce PCI before verbose serial output
     * and allocator self-checks extend the window for firmware-left DMA. */
    pmm_init(g_hhdm_offset, memmap);
    (void)framebuffer_reserve_boot_response(framebuffer_req.response);
    framebuffer_report_boot_reservation();
    kmalloc_init();

    struct limine_rsdp_response *rsdp = rsdp_req.response;
    madt_info_t madt;
    if (!rsdp || !acpi_parse_madt((uint64_t)rsdp->address, g_hhdm_offset, &madt)) {
        kprintf("FATAL: no MADT found\n");
        halt();
    }
    uint64_t realtime_epoch_seconds = 0;
    int realtime_rtc_available =
        x86_64_rtc_read_unix_seconds(&realtime_epoch_seconds) == 0;
    acpica_osl_set_rsdp((uint64_t)rsdp->address - g_hhdm_offset);
    acpica_osl_set_hhdm(g_hhdm_offset);

    /* Establish kernel mappings before enumerating ECAM. The MCFG pass first
     * clears Bus Master, INTx/MSI/MSI-X, and ATS/PRI/PASID on every declared
     * function, including functions outside the driver-visible topology. */
    vmm_init();
    if (framebuffer_init(framebuffer_req.response) == 0) {
        const framebuffer_surface_t *display = framebuffer_get_surface();
        kprintf("display: RGB framebuffer ready (%lu x %lu, %lu pixels/row)\n",
                display->width, display->height, display->pitch_pixels);
        boot_display_memobj = framebuffer_get_memobj();
        if (!boot_display_memobj)
            kprintf("display: user mapping capability unavailable\n");
    } else {
        kprintf("display: no supported RGB32 framebuffer\n");
    }
    pe64_boot_mapping_smoke();
    smp_enable_guarded_stacks();
    int pci_ecam_ready = pci_ecam_init(g_hhdm_offset) == 0;
    uint32_t dma_disabled = 0, msi_disabled = 0;
    int pci_topology_ready = 0;
    if (pci_ecam_ready) {
        if (pci_quiesce_all_devices(&dma_disabled, &msi_disabled) == 0) {
            pci_topology_ready = 1;
            kprintf("pci: reachable topology verified after MCFG quiescence\n");
        } else {
            kprintf("pci: reachable topology invalid; device capabilities disabled\n");
        }
    }
    if (pci_topology_ready && pci_quiesce_extended_dma_features() != 0) {
        kprintf("pci: could not clear ATS/PRI/PASID; PCI DMA remains disabled\n");
        pci_ecam_ready = 0;
    }
    uint64_t framebuffer_phys = 0U, framebuffer_bytes = 0U;
    pci_framebuffer_bar_match_t framebuffer_bar_match = {0};
    int framebuffer_range_status = framebuffer_get_physical_range(
        &framebuffer_phys, &framebuffer_bytes);
    int framebuffer_bar_scan_status =
        framebuffer_range_status == 0 && pci_topology_ready && pci_ecam_ready
            ? pci_find_unique_framebuffer_bar_match(
                  framebuffer_phys, framebuffer_bytes,
                  &framebuffer_bar_match)
            : -1;
    if (framebuffer_bar_scan_status == 0 &&
        framebuffer_bar_match.state == PCI_FRAMEBUFFER_BAR_MATCH_UNIQUE) {
        kprintf("display: framebuffer range %lx+%lu is uniquely contained by PCI %02x:%02x.%x BAR%lu range %lx+%lu; this does not prove active scanout ownership\n",
                framebuffer_bar_match.framebuffer_phys,
                framebuffer_bar_match.framebuffer_bytes,
                (unsigned)framebuffer_bar_match.bus,
                (unsigned)framebuffer_bar_match.device,
                (unsigned)framebuffer_bar_match.function,
                (unsigned long)framebuffer_bar_match.bar,
                framebuffer_bar_match.bar_base,
                framebuffer_bar_match.bar_bytes);
    } else {
        kprintf("display: framebuffer PCI BAR association UNKNOWN (range_status=%ld scan_status=%ld matches=%lu scan_complete=%lu); UNKNOWN does not mean the display is not GPU-driven\n",
                (long)framebuffer_range_status,
                (long)framebuffer_bar_scan_status,
                (uint64_t)framebuffer_bar_match.match_count,
                (uint64_t)framebuffer_bar_match.scan_complete);
    }
    if (pci_topology_ready && pci_ecam_ready) {
        pci_display_device_info_t displays[
            PCI_DISPLAY_DEVICE_SNAPSHOT_MAX] = {0};
        uint32_t display_count = 0;
        if (pci_enumerate_display_devices(
                displays, PCI_DISPLAY_DEVICE_SNAPSHOT_MAX,
                &display_count) == 0) {
            if (!display_count) {
                kprintf("gpu: no reachable PCI display controllers found\n");
            } else {
                uint32_t reported = display_count <
                        PCI_DISPLAY_DEVICE_SNAPSHOT_MAX
                    ? display_count : PCI_DISPLAY_DEVICE_SNAPSHOT_MAX;
                for (uint32_t i = 0; i < reported; ++i) {
                    const pci_display_device_info_t *display = &displays[i];
                    kprintf("gpu: discovered %s PCI %02x:%02x.%x %04x:%04x sub=%04x:%04x class=%02x%02x%02x rev=%02x hdr=%02x (no native driver binding)\n",
                            display_vendor_name(display->vendor_id),
                            (unsigned)display->bus,
                            (unsigned)display->device,
                            (unsigned)display->function,
                            (unsigned)display->vendor_id,
                            (unsigned)display->device_id,
                            (unsigned)display->subsystem_vendor_id,
                            (unsigned)display->subsystem_device_id,
                            (unsigned)display->base_class,
                            (unsigned)display->subclass,
                            (unsigned)display->programming_interface,
                            (unsigned)display->revision_id,
                            (unsigned)display->header_type);
                    for (uint32_t bar = 0;
                         bar < PCI_DISPLAY_BAR_SLOTS; ++bar) {
                        uint32_t flags = display->bar_flags[bar];
                        if (flags & PCI_DISPLAY_BAR_UPPER_64BIT) {
                            kprintf("gpu:   BAR%lu continues the preceding 64-bit BAR\n",
                                    (unsigned long)bar);
                        } else if (flags & PCI_DISPLAY_BAR_ASSIGNED) {
                            const char *kind = (flags & PCI_DISPLAY_BAR_IO)
                                ? "I/O" : "MMIO";
                            kprintf("gpu:   firmware BAR%lu %s 0x%lx%s%s\n",
                                    (unsigned long)bar, kind,
                                    (unsigned long)display->bar_base[bar],
                                    (flags & PCI_DISPLAY_BAR_64BIT)
                                        ? " 64-bit" : "",
                                    (flags & PCI_DISPLAY_BAR_PREFETCHABLE)
                                        ? " prefetchable" : "");
                        }
                    }
                }
                if (display_count > reported)
                    kprintf("gpu: display inventory truncated (%lu total)\n",
                            (unsigned long)display_count);
            }
        } else {
            kprintf("gpu: PCI display inventory unavailable\n");
        }
    }
    /* Attempt default-deny translation even after a PCI enumeration error so
     * a device that ignored the Bus Master clear cannot DMA during the fatal
     * path. No PCI capability is issued unless the validated scan succeeded. */
    amdvi_ivrs_info_t amdvi_info;
    int amdvi_discovery = amdvi_ivrs_discover(g_hhdm_offset, &amdvi_info);
    if (amdvi_discovery == AMDVI_DISCOVERY_PARSED ||
        amdvi_discovery == AMDVI_DISCOVERY_PARSED_WITH_UNSUPPORTED) {
        kprintf("amdvi: IVRS discovery units=%u segment0=%u unsupported=%x topology_reject=%x candidate=%u; hardware probe and backend initialization follow\n",
                amdvi_info.iommu_unit_count,
                amdvi_info.segment0_unit_count,
                amdvi_info.unsupported_reasons,
                amdvi_info.dma_topology_reasons,
                (unsigned)amdvi_info.dma_topology_candidate);
        if (amdvi_info.dma_topology_candidate && pci_topology_ready &&
            pci_ecam_ready) {
            amdvi_hardware_info_t amdvi_hardware;
            if (amdvi_hardware_probe(&amdvi_info, &amdvi_hardware) == 0) {
                kprintf("amdvi: read-only PCI/MMIO capability match validated; efr=%u translation_pre_enabled=%u; backend initialization pending\n",
                        (unsigned)amdvi_hardware.efr_valid,
                        (unsigned)amdvi_hardware.translation_was_enabled);
            } else {
                kprintf("amdvi: hardware capability probe rejected; no AMD-Vi registers were written and DMA remains unavailable\n");
            }
        }
    } else if (amdvi_discovery == AMDVI_DISCOVERY_MALFORMED) {
        kprintf("amdvi: IVRS is malformed; no AMD-Vi DMA backend\n");
    }
    iommu_available_state = iommu_init(g_hhdm_offset) == 0;
    if (!iommu_available_state)
        kprintf("iommu: unavailable; PCI bus mastering will remain disabled\n");
    else
        kprintf("iommu: DMA translation backend initialized\n");
    if (!pci_ecam_ready || !pci_topology_ready)
        kpanic("PCI startup validation failed; refusing device access");

    kprintf("memory map: %lu entries\n", memmap->entry_count);
    uint64_t usable = 0;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *e = memmap->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) {
            if (e->length > UINT64_MAX - usable)
                kpanic("usable memory size overflows");
            usable += e->length;
        }
        kprintf("  [%2lu] %016lx - %016lx  %8lu KiB  %s\n",
                i, e->base, e->base + e->length, e->length / 1024,
                memmap_type_name(e->type));
    }
    kprintf("usable memory: %lu MiB\n", usable / (1024 * 1024));
    kprintf("M0-OK\n");

    /* ---- M1: physical memory + kernel heap ---- */
    uint64_t used, total;
    pmm_stats(&used, &total);
    kprintf("pmm: %lu / %lu pages used\n", used, total);

    uint64_t fa = pmm_alloc_frame();
    uint64_t fb = pmm_alloc_frame();
    pmm_free_frames(fa, 1);
    uint64_t fc = pmm_alloc_frame();
    if (fa != fc) {
        kpanic("pmm: freed frame not reused (%lx vs %lx)", fa, fc);
    }
    kprintf("pmm alloc/free ok: %lx %lx %lx\n", fa, fb, fc);

    uint64_t *arr = kmalloc(1000 * sizeof(uint64_t));
    if (!arr) {
        kpanic("kmalloc failed");
    }
    for (int i = 0; i < 1000; i++) {
        arr[i] = (uint64_t)i * i;
    }
    uint64_t sum = 0;
    for (int i = 0; i < 1000; i++) {
        sum += arr[i];
    }
    kfree(arr);
    void *again = kmalloc(32);
    if (!again) {
        kpanic("kmalloc after kfree failed");
    }
    kfree(again);
    kprintf("heap ok: sum %lu\n", sum);
    pmm_free_frames(fb, 1);
    pmm_free_frames(fc, 1);

    kprintf("M1-OK\n");

    /* ---- M2: GDT/IDT/exceptions + APIC + timer ---- */
    kprintf("gdt + tss loaded (bsp)\n");
    kprintf("idt loaded\n");

    __asm__ volatile("int3");
    kprintf("breakpoint survived\n");

    kprintf("madt: lapic %lx, ioapic %s%lx, %lu cpus\n", madt.lapic_phys,
            madt.has_ioapic ? "" : "none", madt.has_ioapic ? madt.ioapic_phys : 0,
            (uint64_t)madt.cpu_count);

    apic_init(madt.lapic_phys);
    if (realtime_rtc_available) {
        kernel_clock_init_realtime(realtime_epoch_seconds, apic_ticks());
        kprintf("clock: realtime initialized from CMOS RTC (UTC assumed)\n");
    } else {
        kprintf("clock: realtime unavailable; CMOS RTC was invalid or unreadable\n");
    }
    if (madt.has_ioapic) {
        ioapic_mask_all(madt.ioapic_phys, madt.ioapic_gsi_base);
    }
	if (keyboard_init() == 0) {
		kprintf("input: i8042 keyboard polling initialized (set-1 translation)\n");
	} else {
		kprintf("input: i8042 keyboard unavailable; input queue stays empty\n");
	}

    interrupts_enable();
    while (apic_ticks() < 10) {
        cpu_halt();
    }
    kprintf("10 timer ticks received (%d Hz)\n", APIC_TIMER_HZ);

    kprintf("M2-OK\n");

    /* ---- M3: objects + scheduler + IPC ---- */
    sched_init();
    syscall_init();
    if (cherryusb_osal_selftest() != 0)
        kpanic("CherryUSB OSAL startup check failed");
    kprintf("CherryUSB OSAL sem/mutex/mqueue wakeup PASS\n");
    int fat_root_mounted = 0;
    if (bootdisk_register_module("fs:fat-demo", 0) == 0) {
        FRESULT fat_result = fatfs_mount_root();
        if (fat_result == FR_OK && fatfs_vfs_register_root() == 0) {
            fat_root_mounted = 1;
            kprintf("storage: FatFs FAT12 RAM boot volume mounted at /\n");
            if (verify_fatfs_vfs_metadata("/fatfs-metadata-test.txt") == 0)
                kprintf("storage: FatFs VFS timestamp/attribute PASS\n");
            else
                kprintf("storage: FatFs VFS timestamp/attribute FAIL\n");
        } else {
            fatfs_unmount_root();
            kprintf("storage: FAT12 boot volume could not mount (FatFs=%u)\n",
                    (uint64_t)fat_result);
        }
    } else {
        kprintf("storage: no valid fs:fat-demo boot module; continuing without root volume\n");
    }
    /* The root FAT volume cannot implement POSIX unlink-while-open for
     * multi-cluster files (FatFs frees the cluster chain at unlink) and its
     * path-hash inode is not stable for an unlinked descriptor. Provide the
     * Linux /tmp namespace with a real in-memory filesystem so Wine's
     * server temp files survive unlink for their open descriptors and
     * MAP_SHARED mappings. */
    if (tmpfs_vfs_mount("/tmp") == 0)
        kprintf("storage: tmpfs mounted at /tmp\n");
    else
        kprintf("storage: tmpfs /tmp mount failed; root FAT /tmp remains\n");
    if (sysfs_vfs_mount("/sys") == 0)
        kprintf("storage: sysfs mounted at /sys\n");
    else
        kprintf("storage: sysfs /sys mount failed\n");
    if (proc_vfs_mount() == 0)
        kprintf("storage: procfs directories mounted at /proc\n");
    else
        kprintf("storage: procfs /proc directory mount failed\n");
    const char *ext_image = 0;
    uint64_t ext_size = 0;
    int ext_module_found =
        boot_module_find("fs:ext-demo", &ext_image, &ext_size) == 0;
    int ext_registered = 0;
    if (ext_module_found)
        ext_registered = bootdisk_register_module("fs:ext-demo", 1) == 0;
    int ext_mounted = 0;
    if (ext_registered && (ext_size % 512U) == 0)
        ext_mounted = lwext4_vfs_mount(1, 0, ext_size / 512U, "/ext", false,
                                       false) == 0;
    if (ext_mounted) {
        kprintf("storage: lwext4 ext volume mounted read-write on RAM at /ext\n");
        if (prepare_home_directory("/ext/home") != 0)
            kprintf("storage: volatile home directory unavailable\n");
        if (fat_root_mounted && fatfs_vfs_register_drive(0U, "/ext/fat") == 0)
            kprintf("storage: boot FAT volume mounted at /ext/fat\n");
        if (verify_lwext4_vfs_write("/ext/.lwext4-write-check") == 0)
            kprintf("storage: lwext4 VFS create/write/sync/read/unlink PASS\n");
        else
            kprintf("storage: lwext4 VFS create/write/sync/read/unlink FAIL\n");
    } else {
        if (!ext_module_found)
            kprintf("storage: fs:ext-demo boot module not found\n");
        else if (!ext_registered)
            kprintf("storage: fs:ext-demo bootdisk registration failed (size=%lu)\n",
                    ext_size);
        else if ((ext_size % 512U) != 0)
            kprintf("storage: fs:ext-demo image size is not sector aligned (%lu)\n",
                    ext_size);
        else
            kprintf("storage: fs:ext-demo lwext4 mount failed (size=%lu)\n",
                    ext_size);
        kprintf("storage: optional lwext4 boot volume unavailable\n");
    }
    const char *mlibc_ld_image = 0;
    const char *mlibc_libc_image = 0;
    uint64_t mlibc_ld_size = 0, mlibc_libc_size = 0;
    if (boot_module_find("lib:ld.so", &mlibc_ld_image, &mlibc_ld_size) == 0 &&
        boot_module_find("lib:libc.so", &mlibc_libc_image,
                         &mlibc_libc_size) == 0 &&
        mlibc_ld_image && mlibc_libc_image && mlibc_ld_size &&
        mlibc_libc_size && module_vfs_mount() == 0) {
        kprintf("storage: immutable mlibc runtime modules mounted at /lib\n");
    }
    if (acpica_init() != 0)
        kprintf("acpica: unavailable; keeping validated early ACPI parser\n");
#ifdef OS_LINUX_KO_KERNEL_STAGE1
    /* Stage 1 maps transient supervisor pages without a cross-CPU TLB
     * shootdown; run before any application processor is online. */
    (void)linux_ko_kernel_stage1_selftest();
#endif
    /* The Windows stage-1 loader shares the transient single-CPU supervisor
     * mapping arena; run before any application processor is online. */
    windows_sys_kernel_stage1_boot_selftest();
    smp_start_aps(); /* bring all APs online before spawning work */
    driver_portio_sandbox_selftest();
    x86_compat_selftest();
    linux_layout_selftest();
    windows_pe_execution_selftest();
    windows_pe_msvcrt_selftest();
    windows_pe_ucrt_selftest();
    if (null_vfs_mount() != 0)
        kpanic("failed to mount /dev/null for Win32 device integration");
    if (virtgpu_node_mount() != 0)
        kprintf("drm: VirtGPU render node mount unavailable\n");
    windows_pe_win32_console_selftest();
    driver_remote_kill_selftest();
    sched_process_metrics_selftest();
    int storage_check = storage_smp_selftest();
    if (storage_check == 0)
        kprintf("storage: lwext4 two-worker file operation check PASS\n");
    else if (storage_check == 1)
        kprintf("storage: lwext4 SMP file operation check skipped (no ext volume)\n");
    else
        kpanic("lwext4 SMP file operation check failed");
    if (lwip_service_start() == 0)
        kprintf("network: lwIP NO_SYS core and loopback service started\n");
    else
        kprintf("network: lwIP core initialization failed\n");

    endpoint_t *ep = endpoint_create();
    if (!ep) {
        kpanic("endpoint_create failed");
    }

    thread_t *t1 = thread_create("pinger", pinger, &arg_pinger);
    thread_t *t2 = thread_create("ponger", ponger, &arg_ponger);
    if (!t1 || !t2) {
        kpanic("thread_create failed");
    }
    arg_pinger.handle = cap_install(t1, OBJ_ENDPOINT, ep, CAP_READ | CAP_WRITE);
    arg_ponger.handle = cap_install(t2, OBJ_ENDPOINT, ep, CAP_READ | CAP_WRITE);
    if (arg_pinger.handle < 0 || arg_ponger.handle < 0) {
        kpanic("cap_install failed");
    }
    if (thread_start(t1) != 0 || thread_start(t2) != 0) {
        kpanic("failed to start IPC demo threads");
    }

    while (!pongs) {
        sched_yield();
    }
    kprintf("ipc ping-pong complete (rendezvous over capability handles)\n");

    kprintf("M3-OK\n");

    /* ---- M4: root task in ring 3 + IPC round-trip timing ---- */
    const char *root_image = 0;
    uint64_t root_image_size = 0;
    if (boot_module_find("user:root", &root_image, &root_image_size) != 0 ||
        (uintptr_t)root_image > UINTPTR_MAX - root_image_size)
        kpanic("missing or invalid root task module");
    kprintf("root task image: %lu bytes\n", root_image_size);
    uint64_t root_entry = 0, root_stack = 0;
    uint64_t root_brk_base = 0, root_brk_limit = 0;
    uint64_t user_pml4 = load_elf64_user_image(
        root_image, root_image_size, "root", &root_entry, &root_stack,
        &root_brk_base, &root_brk_limit);
    if (!user_pml4) kpanic("could not load root task module");

    endpoint_t *ep_echo = endpoint_create();
    endpoint_t *ep_printer = endpoint_create();
    endpoint_t *ep_irq = endpoint_create();
    endpoint_t *ep_supervisor = endpoint_create();
    memobj_t *mo = memobj_create(1);
    if (!ep_echo || !ep_printer || !ep_irq || !ep_supervisor || !mo) {
        kpanic("M6 object creation failed");
    }
    g_memobj = mo;

    const char *supervisor_image = 0;
    uint64_t supervisor_image_size = 0;
    if (boot_module_find("user:supervisor", &supervisor_image,
                         &supervisor_image_size) != 0 ||
        (uintptr_t)supervisor_image > UINTPTR_MAX - supervisor_image_size)
        kpanic("missing or invalid supervisor module");
    uint64_t supervisor_entry = 0, supervisor_stack = 0;
    uint64_t supervisor_brk_base = 0, supervisor_brk_limit = 0;
    uint64_t supervisor_pml4 = load_elf64_user_image(
        supervisor_image, supervisor_image_size, "irq-supervisor",
        &supervisor_entry, &supervisor_stack, &supervisor_brk_base,
        &supervisor_brk_limit);
    if (!supervisor_pml4) kpanic("could not load supervisor module");
    thread_t *supervisor = thread_create_user(
        "irq-supervisor", supervisor_entry, supervisor_stack,
        supervisor_pml4, 0, 0);
    if (!supervisor) kpanic("failed to create IRQ supervisor");
    if (cap_install(supervisor, OBJ_ENDPOINT, ep_supervisor,
                    CAP_READ | CAP_WRITE) != 0) {
        kpanic("failed to install supervisor endpoint");
    }
    if (driver_manager_install(supervisor, ep_echo, ep_printer) != 1) {
        kpanic("failed to install driver-manager capability");
    }
    lwip_native_nic_policy_ready();
    irq_set_supervisor(ep_supervisor);
    if (thread_start(supervisor) != 0)
        kpanic("failed to start IRQ supervisor");
    irq_iommu_fault_monitor_enable();
    start_ahci_readonly_mount();
    /* Count this boot before the desktop can be started.  The compositor
     * clears the counter only after sign-in (or an automatic login). */
    system_boot_note_start();

    static int echo_handle;
    thread_t *svc = thread_create("echo-svc", echo_service, &echo_handle);
    if (!svc) {
        kpanic("thread_create echo service failed");
    }
    echo_handle = cap_install(svc, OBJ_ENDPOINT, ep_echo, CAP_READ | CAP_WRITE);
    if (echo_handle < 0 || thread_start(svc) != 0) {
        kpanic("failed to initialize echo service");
    }

#if defined(OS_NVME_QEMU_TEST)
    verify_nvme_live_mount();
#endif
    vfs_seal_mounts();
    kprintf("storage: VFS mount table sealed before user services\n");

    thread_t *root = thread_create_user("root", root_entry, root_stack,
                                        user_pml4, 0, 0);
    if (!root) {
        kpanic("thread_create_user failed");
    }
    /* root's cap table: echo, IRQ endpoint, memobj, PIT, memory broker. */
    int h0 = cap_install(root, OBJ_ENDPOINT, ep_echo, CAP_READ | CAP_WRITE);
    int h1 = cap_install(root, OBJ_ENDPOINT, ep_irq, CAP_READ | CAP_WRITE);
    int h2 = cap_install(root, OBJ_MEMOBJ, mo, CAP_READ | CAP_WRITE);
    int h3 = irq_cap_install(root, 0, CAP_WRITE);
    int h4 = memobj_broker_install(root, 0);
    if (h0 != 0 || h1 != 1 || h2 != 2 || h3 != 3 || h4 != 4) {
        kpanic("unexpected root handles %d %d %d", h0, h1, h2);
    }
    if (boot_display_memobj) {
        int h5 = cap_install(root, OBJ_MEMOBJ, boot_display_memobj,
                             CAP_READ | CAP_WRITE);
        if (h5 != 5) kpanic("unexpected display capability handle %d", h5);
    }
    if (thread_start(root) != 0) kpanic("failed to start root task");

#if defined(OS_WINDOWS_STORAHCI_QEMU_TEST)
    thread_t *storahci_read_check = thread_create(
        "windows-storahci-read-check",
        verify_windows_storahci_sector_read, 0);
    if (!storahci_read_check || thread_start(storahci_read_check) != 0)
        kpanic("failed to start Windows StorAHCI QEMU read test");
#endif

    const char *osapp_image = 0;
    uint64_t osapp_image_size = 0;
    if (boot_module_find(OS_APP_PACKAGE_HELLO_MODULE_TAG, &osapp_image,
                         &osapp_image_size) != 0)
        kpanic("missing OS-native Hello application image");
    const char *osapp_argv[] = {OS_APP_PACKAGE_HELLO_APPLICATION_ID};
    uint64_t osapp_entry = 0, osapp_stack = 0;
    uint64_t osapp_brk_base = 0, osapp_brk_limit = 0;
    uint64_t osapp_pml4 = load_elf64_user_image_args(
        osapp_image, osapp_image_size, OS_APP_PACKAGE_HELLO_EXECFN,
        osapp_argv, 1,
        0, 0, &osapp_entry, &osapp_stack, &osapp_brk_base,
        &osapp_brk_limit);
    if (!osapp_pml4) kpanic("could not load OS-native Hello application");
    thread_t *osapp_hello = thread_create_user(
        OS_APP_PACKAGE_HELLO_BOOT_THREAD_NAME, osapp_entry, osapp_stack,
        osapp_pml4, 0, 0);
    if (!osapp_hello || thread_start(osapp_hello) != 0)
        kpanic("could not start OS-native Hello application");

    const char *linux_image = 0;
    uint64_t linux_image_size = 0;
    if (boot_module_find("linux:smoke", &linux_image,
                         &linux_image_size) != 0)
        kpanic("missing Linux ABI smoke image");
    uint64_t linux_entry = 0, linux_stack = 0;
    uint64_t linux_brk_base = 0, linux_brk_limit = 0;
    uint64_t linux_pml4 = load_elf64_user_image(
        linux_image, linux_image_size, "linux-smoke",
        &linux_entry, &linux_stack, &linux_brk_base, &linux_brk_limit);
    if (!linux_pml4) kpanic("could not load Linux ABI smoke image");
    thread_t *linux_smoke = thread_create_user(
        "linux-smoke", linux_entry, linux_stack, linux_pml4, 0, 0);
    /* The Limine smoke module is not a VFS file. Advertise an existing VFS
     * ELF so /proc/self/exe target-following paths are testable here; App
     * Manager and execve record the real image path. */
    if (!linux_smoke || thread_set_linux_x86_64_abi(linux_smoke) != 0 ||
        thread_set_linux_x86_64_vfs_rights(
            linux_smoke, THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE) != 0 ||
        /* The Limine Linux smoke module is the trusted Wine/Wayland launcher.
         * Wine children inherit this client-connect right across fork and
         * exec so their Wayland driver can open /os-wayland-0. */
        thread_set_linux_wayland_socket_rights(
            linux_smoke, THREAD_LINUX_WAYLAND_CONNECT) != 0 ||
        thread_set_linux_x86_64_brk(linux_smoke, linux_brk_base,
                                    linux_brk_limit) != 0 ||
        thread_set_linux_exec_path(linux_smoke, "/ext/linux-exec-child") != 0 ||
        thread_start(linux_smoke) != 0)
        kpanic("failed to start Linux ABI smoke image");
    uint64_t linux_smoke_id = linux_smoke->id;

    const char *mlibc_image = 0;
    uint64_t mlibc_image_size = 0;
    if (boot_module_find("linux:mlibc-app", &mlibc_image,
                         &mlibc_image_size) == 0) {
        uint64_t mlibc_entry = 0, mlibc_stack = 0;
        uint64_t mlibc_brk_base = 0, mlibc_brk_limit = 0;
        uint64_t mlibc_pml4 = load_elf64_user_image(
            mlibc_image, mlibc_image_size, "/bin/mlibc-hello",
            &mlibc_entry, &mlibc_stack, &mlibc_brk_base,
            &mlibc_brk_limit);
        thread_t *mlibc_task = mlibc_pml4
            ? thread_create_user("linux-mlibc", mlibc_entry, mlibc_stack,
                                 mlibc_pml4, 0, 0)
            : 0;
        if (!mlibc_task) {
            if (mlibc_pml4) vmm_destroy_addrspace(mlibc_pml4);
            kprintf("mlibc: dynamic Linux program address space unavailable\n");
        } else if (thread_set_linux_x86_64_abi(mlibc_task) != 0 ||
                   thread_set_linux_network_rights(
                       mlibc_task, THREAD_LINUX_NETWORK_CONNECT |
                                       THREAD_LINUX_NETWORK_LISTEN) != 0 ||
                   thread_set_linux_x86_64_vfs_rights(
                       mlibc_task,
                       THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE) != 0 ||
                   thread_set_linux_x86_64_brk(mlibc_task, mlibc_brk_base,
                                               mlibc_brk_limit) != 0 ||
                   thread_start(mlibc_task) != 0) {
            kpanic("failed to configure dynamic Linux user program");
        } else {
            kprintf("mlibc: dynamic Linux program entered through /lib/ld.so\n");
        }
    }
    const char *dbus_smoke_image = 0;
    uint64_t dbus_smoke_image_size = 0;
    if (boot_module_find("linux:dbus-smoke", &dbus_smoke_image,
                         &dbus_smoke_image_size) == 0) {
        const char *dbus_smoke_argv[] = {
            "dbus-daemon", "--nofork",
            "--config-file=/lib/dbus-session-smoke.conf",
            "--print-address=2",
        };
        const char *dbus_smoke_envp[] = {
            "HOME=/", "LANG=C", "LC_ALL=C", "PATH=/bin",
        };
        uint64_t dbus_smoke_entry = 0, dbus_smoke_stack = 0;
        uint64_t dbus_smoke_brk_base = 0, dbus_smoke_brk_limit = 0;
        uint64_t dbus_smoke_pml4 = load_elf64_user_image_args(
            dbus_smoke_image, dbus_smoke_image_size, "/bin/dbus-daemon",
            dbus_smoke_argv, 4, dbus_smoke_envp, 4,
            &dbus_smoke_entry, &dbus_smoke_stack, &dbus_smoke_brk_base,
            &dbus_smoke_brk_limit);
        thread_t *dbus_smoke = dbus_smoke_pml4
            ? thread_create_user("linux-dbus-smoke", dbus_smoke_entry,
                                 dbus_smoke_stack, dbus_smoke_pml4, 0, 0)
            : 0;
        if (!dbus_smoke) {
            if (dbus_smoke_pml4) vmm_destroy_addrspace(dbus_smoke_pml4);
            kprintf("dbus-smoke: user address space unavailable\n");
        } else if (thread_set_linux_x86_64_abi(dbus_smoke) != 0 ||
                   thread_set_linux_x86_64_vfs_rights(
                       dbus_smoke, THREAD_LINUX_VFS_READ |
                                       THREAD_LINUX_VFS_WRITE) != 0 ||
                   thread_set_linux_x86_64_brk(
                       dbus_smoke, dbus_smoke_brk_base,
                       dbus_smoke_brk_limit) != 0 ||
                   thread_start(dbus_smoke) != 0) {
            kpanic("failed to configure D-Bus smoke task");
        } else {
            kprintf("dbus-smoke: launched session bus daemon\n");
        }
    }
    const char *dpdk_eal_image = 0;
    uint64_t dpdk_eal_image_size = 0;
    if (boot_module_find("linux:dpdk-eal-smoke", &dpdk_eal_image,
                         &dpdk_eal_image_size) == 0) {
        uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
        uint64_t pml4 = load_elf64_user_image(
            dpdk_eal_image, dpdk_eal_image_size, "/bin/dpdk-eal-smoke",
            &entry, &stack, &brk_base, &brk_limit);
        thread_t *task = pml4
            ? thread_create_user("linux-dpdk-eal", entry, stack, pml4, 0, 0)
            : 0;
        if (!task) {
            if (pml4) vmm_destroy_addrspace(pml4);
            kprintf("dpdk-eal: user address space unavailable\n");
        } else if (thread_set_linux_x86_64_abi(task) != 0 ||
                   thread_set_linux_x86_64_vfs_rights(
                       task, THREAD_LINUX_VFS_READ |
                             THREAD_LINUX_VFS_WRITE) != 0 ||
                   thread_set_linux_x86_64_brk(task, brk_base, brk_limit) != 0 ||
                   thread_start(task) != 0) {
            kpanic("failed to configure DPDK EAL smoke task");
        } else {
            kprintf("dpdk-eal: launched Linux EAL smoke application\n");
        }
    }
    const char *cherryusb_posix_image = 0;
    uint64_t cherryusb_posix_image_size = 0;
    if (boot_module_find("linux:cherryusb-posix-smoke",
                         &cherryusb_posix_image,
                         &cherryusb_posix_image_size) == 0) {
        uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
        uint64_t pml4 = load_elf64_user_image(
            cherryusb_posix_image, cherryusb_posix_image_size,
            "/bin/cherryusb-posix-smoke", &entry, &stack,
            &brk_base, &brk_limit);
        thread_t *task = pml4
            ? thread_create_user("linux-cherryusb-posix", entry, stack,
                                 pml4, 0, 0)
            : 0;
        if (!task) {
            if (pml4) vmm_destroy_addrspace(pml4);
            kprintf("cherryusb-posix: user address space unavailable\n");
        } else if (thread_set_linux_x86_64_abi(task) != 0 ||
                   thread_set_linux_x86_64_vfs_rights(
                       task, THREAD_LINUX_VFS_READ |
                             THREAD_LINUX_VFS_WRITE) != 0 ||
                   thread_set_linux_x86_64_brk(task, brk_base, brk_limit) != 0 ||
                   thread_start(task) != 0) {
            kpanic("failed to configure CherryUSB POSIX OSAL smoke task");
        } else {
            kprintf("cherryusb-posix: launched Linux POSIX OSAL smoke\n");
        }
    }
    const char *mesa_demo_image = 0;
    uint64_t mesa_demo_size = 0;
    int mesa_module_rc = boot_module_find(
        "user:os-mesa-demo", &mesa_demo_image, &mesa_demo_size);
    const char *sdl_demo_image = 0;
    uint64_t sdl_demo_size = 0;
    int sdl_module_rc = boot_module_find(
        "user:os-sdl3-demo", &sdl_demo_image, &sdl_demo_size);
    const char *wayland_demo_image = 0;
    uint64_t wayland_demo_size = 0;
    const char *wayland_session_image = 0;
    uint64_t wayland_session_size = 0;
    int wayland_session_rc = boot_module_find(
        "user:os-wayland-compositor", &wayland_session_image,
        &wayland_session_size);
    int wayland_demo_rc = wayland_session_rc == 0 ? -1 : boot_module_find(
        "user:os-wayland-demo", &wayland_demo_image, &wayland_demo_size);
    const char *wayland_usb_hid_smoke_image = 0;
    uint64_t wayland_usb_hid_smoke_size = 0;
    int wayland_usb_hid_smoke_mode = wayland_session_rc != 0 &&
        wayland_demo_rc == 0 && boot_module_find(
            "user:os-wayland-usb-hid-smoke", &wayland_usb_hid_smoke_image,
            &wayland_usb_hid_smoke_size) == 0;
    const char *wayland_pointer_smoke_image = 0;
    uint64_t wayland_pointer_smoke_size = 0;
    int wayland_pointer_smoke_mode = wayland_session_rc != 0 &&
        wayland_demo_rc == 0 && boot_module_find(
            "user:os-wayland-pointer-smoke", &wayland_pointer_smoke_image,
            &wayland_pointer_smoke_size) == 0;
    uint64_t wayland_demo_group = 0;
    endpoint_t *wayland_desktop_endpoint = 0;
    endpoint_t *wayland_app_manager_endpoint = 0;
    int wayland_desktop_server_handle = -1;
    int wayland_session_mode = wayland_session_rc == 0;
    const char *wayland_image = wayland_session_mode
        ? wayland_session_image : wayland_demo_image;
    uint64_t wayland_image_size = wayland_session_mode
        ? wayland_session_size : wayland_demo_size;
    if (!wayland_session_mode && wayland_demo_rc != 0) {
        /* Headless GPU profiles have a render provider manifest but no
         * Wayland output consumer. Start that manifest here so a DRM render
         * node (and Blender/Mesa) can use it without a compositor. */
        uint32_t headless_render_count = 0;
        if (driver_manager_gpu_render_provider_count(
                &headless_render_count) == 0 && headless_render_count) {
            for (uint32_t i = 0; i < headless_render_count; ++i) {
                uint64_t manifest_id = 0, endpoint_slot = 0;
                if (driver_manager_gpu_render_provider_at(
                        i, &manifest_id, &endpoint_slot) != 0)
                    continue;
                if (driver_manager_start_manifest(manifest_id) == 0)
                    kprintf("gpu-render: started headless provider manifest=%lu slot=%lu\n",
                            manifest_id, endpoint_slot);
                else
                    kprintf("gpu-render: headless provider start failed manifest=%lu slot=%lu\n",
                            manifest_id, endpoint_slot);
            }
        }
    }

    if (wayland_session_mode || wayland_demo_rc == 0) {
        if (!wayland_image || !wayland_image_size ||
            (uintptr_t)wayland_image > UINTPTR_MAX - wayland_image_size ||
            !framebuffer_get_surface())
            kpanic("Wayland framebuffer boot module is invalid");
        uint32_t gpu_output_provider_count = 0;
        uint64_t gpu_output_manifest_ids[
            DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX] = {0};
        uint64_t gpu_output_endpoint_slots[
            DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX] = {0};
        int gpu_output_optin = 0;
        uint64_t gpu_output_broker_pages = 0;
        uint64_t audio_output_manifest_id = 0;
        uint64_t audio_output_endpoint_slot = 0;
        int audio_output_optin = 0;
        if (wayland_session_mode) {
            const framebuffer_surface_t *surface = framebuffer_get_surface();
            if (surface &&
                surface->width && surface->height &&
                surface->width <= UINT32_MAX / 4U &&
                surface->height <= UINT64_MAX /
                                       (surface->width * 4U)) {
                uint64_t bytes = surface->width * surface->height * 4U;
                uint64_t pages = bytes <= UINT64_MAX - 4095U
                    ? (bytes + 4095U) / 4096U : 0U;
                uint32_t registered_count = 0;
                if (bytes && bytes <= OS_GPU_OUTPUT_FRAME_MAX_BYTES &&
                    pages && pages <= 4096U &&
                    driver_manager_gpu_output_provider_count(
                        &registered_count) == 0) {
                    int enumeration_failed = 0;
                    if (registered_count >
                        DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX) {
                        enumeration_failed = 1;
                    }
                    for (uint32_t i = 0;
                         !enumeration_failed && i < registered_count; ++i) {
                        uint64_t manifest_id = 0;
                        uint64_t endpoint_slot = 0;
                        if (driver_manager_gpu_output_provider_at(
                                i, &manifest_id, &endpoint_slot) != 0) {
                            kprintf("gpu-output: provider enumeration failed at index %u\n",
                                    i);
                            enumeration_failed = 1;
                            break;
                        }
                        if (driver_manager_start_manifest(manifest_id) != 0) {
                            kprintf("gpu-output: provider start failed manifest=%lu slot=%lu\n",
                                    manifest_id, endpoint_slot);
                            continue;
                        }
                        uint32_t active = gpu_output_provider_count++;
                        gpu_output_manifest_ids[active] = manifest_id;
                        gpu_output_endpoint_slots[active] = endpoint_slot;
                        kprintf("gpu-output: started provider manifest=%lu slot=%lu\n",
                                manifest_id, endpoint_slot);
                    }
                    if (enumeration_failed) {
                        gpu_output_provider_count = 0;
                        memset(gpu_output_manifest_ids, 0,
                               sizeof(gpu_output_manifest_ids));
                        memset(gpu_output_endpoint_slots, 0,
                               sizeof(gpu_output_endpoint_slots));
                        kprintf("gpu-output: provider list unavailable; retaining firmware framebuffer\n");
                    } else if (gpu_output_provider_count) {
                        gpu_output_optin = 1;
                        gpu_output_broker_pages = OS_GPU_OUTPUT_FRAME_BROKER_PAGES;
                    } else {
                        kprintf("gpu-output: no registered provider started; retaining firmware framebuffer\n");
                    }
                } else {
                    kprintf("gpu-output: provider discovery unavailable or unsupported framebuffer size; retaining firmware framebuffer\n");
                }
            }
        }

        uint32_t gpu_render_provider_count = 0;
        if (driver_manager_gpu_render_provider_count(
                &gpu_render_provider_count) == 0 &&
            gpu_render_provider_count)
            kprintf("gpu-render: provider count=%u\n",
                    gpu_render_provider_count);

        const char *drm_smoke_image = 0;
        uint64_t drm_smoke_size = 0;
        if (boot_module_find("linux:drm-virtgpu-smoke", &drm_smoke_image,
                             &drm_smoke_size) == 0) {
            uint64_t drm_entry = 0, drm_stack = 0;
            uint64_t drm_brk_base = 0, drm_brk_limit = 0;
            uint64_t drm_pml4 = load_elf64_user_image(
                drm_smoke_image, drm_smoke_size, "/bin/drm-virtgpu-smoke",
                &drm_entry, &drm_stack, &drm_brk_base, &drm_brk_limit);
            thread_t *drm_task = drm_pml4
                ? thread_create_user("linux-drm-virtgpu", drm_entry,
                                     drm_stack, drm_pml4, 0, 0)
                : 0;
            if (!drm_task) {
                if (drm_pml4) vmm_destroy_addrspace(drm_pml4);
                kprintf("drm-smoke: user address space unavailable\n");
            } else if (thread_set_linux_x86_64_abi(drm_task) != 0 ||
                       thread_set_linux_x86_64_vfs_rights(
                           drm_task, THREAD_LINUX_VFS_READ |
                                     THREAD_LINUX_VFS_WRITE) != 0 ||
                       thread_set_linux_x86_64_brk(
                           drm_task, drm_brk_base, drm_brk_limit) != 0 ||
                       thread_start(drm_task) != 0) {
                kprintf("drm-smoke: failed to start Linux DRM smoke\n");
            } else {
                kprintf("drm-smoke: launched Linux render-node smoke\n");
            }
        }

        /* Audio output is a compositor-private service. Its manifest role is
         * resolved uniquely, then only the trusted compositor receives the
         * endpoint and a separate small broker for read-only PCM submissions. */
        if (wayland_session_mode &&
            driver_manager_find_service_endpoint(
                DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT,
                &audio_output_manifest_id,
                &audio_output_endpoint_slot) == 0) {
            if (driver_manager_start_manifest(audio_output_manifest_id) == 0) {
                audio_output_optin = 1;
                kprintf("audio-output: started provider manifest=%lu slot=%lu\n",
                        audio_output_manifest_id,
                        audio_output_endpoint_slot);
            } else {
                kprintf("audio-output: provider start failed; continuing without hardware audio\n");
            }
        }

        char gpu_output_providers_arg[64] = {0};
        if (gpu_output_optin) {
            static const char prefix[] = "--gpu-output-providers=";
            static const char *const capability_pairs[] = {
                "3:4", "5:6", "7:8", "9:10"
            };
            size_t arg_size = sizeof(prefix) - 1U;
            memcpy(gpu_output_providers_arg, prefix, arg_size);
            for (uint32_t i = 0; i < gpu_output_provider_count; ++i) {
                if (i) gpu_output_providers_arg[arg_size++] = ',';
                const char *pair = capability_pairs[i];
                while (*pair) gpu_output_providers_arg[arg_size++] = *pair++;
            }
            gpu_output_providers_arg[arg_size] = '\0';
        }
        char audio_output_endpoint_arg[40] = {0};
        char audio_memory_broker_arg[40] = {0};
        if (audio_output_optin) {
            static const char prefix[] = "--audio-output-endpoint=";
            static const char broker_prefix[] = "--audio-memory-broker=";
            static const char *const endpoint_handles[] = {
                "3", "5", "7", "9", "11"
            };
            static const char *const broker_handles[] = {
                "4", "6", "8", "10", "12"
            };
            if (gpu_output_provider_count > DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX) {
                audio_output_optin = 0;
                kprintf("audio-output: invalid GPU capability count; disabling audio handoff\n");
            } else {
                const char *endpoint = endpoint_handles[gpu_output_provider_count];
                const char *broker = broker_handles[gpu_output_provider_count];
                size_t prefix_size = sizeof(prefix) - 1U;
                size_t broker_prefix_size = sizeof(broker_prefix) - 1U;
                memcpy(audio_output_endpoint_arg, prefix, prefix_size);
                memcpy(audio_memory_broker_arg, broker_prefix,
                       broker_prefix_size);
                size_t endpoint_size = 0, broker_size = 0;
                while (endpoint[endpoint_size]) ++endpoint_size;
                while (broker[broker_size]) ++broker_size;
                memcpy(audio_output_endpoint_arg + prefix_size, endpoint,
                       endpoint_size + 1U);
                memcpy(audio_memory_broker_arg + broker_prefix_size, broker,
                       broker_size + 1U);
            }
        }
        uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
        const char *wayland_execfn = wayland_session_mode
            ? "/bin/os-wayland-compositor"
            : "/bin/os-wayland-framebuffer-demo";
        const char *wayland_argv[16] = {wayland_execfn};
        uint64_t wayland_argc = 1U;
        if (wayland_session_mode) {
            wayland_argv[wayland_argc++] = "--server";
            const char *welcome_test = 0;
            uint64_t welcome_test_size = 0;
            if (boot_module_find("test:wayland-welcome-autostart", &welcome_test,
                                 &welcome_test_size) == 0)
                wayland_argv[wayland_argc++] = "--no-default-dock-pins";
            const char *pointer_smoke_image = 0;
            uint64_t pointer_smoke_size = 0;
            if (boot_module_find("test:wayland-pointer-settings", &pointer_smoke_image,
                                 &pointer_smoke_size) == 0)
                wayland_argv[wayland_argc++] = "--pointer-settings-smoke";
            const char *start_menu_legacy = 0;
            uint64_t start_menu_legacy_size = 0;
            if (boot_module_find("test:start-menu-legacy",
                                 &start_menu_legacy,
                                 &start_menu_legacy_size) == 0)
                wayland_argv[wayland_argc++] = "--legacy-start-menu";
            wayland_argv[wayland_argc++] = "--desktop-endpoint=1";
            wayland_argv[wayland_argc++] = "--memobj-broker=0";
            wayland_argv[wayland_argc++] = "--app-launcher-endpoint=2";
            if (gpu_output_optin)
                wayland_argv[wayland_argc++] = gpu_output_providers_arg;
            if (audio_output_optin) {
                wayland_argv[wayland_argc++] = audio_output_endpoint_arg;
                wayland_argv[wayland_argc++] = audio_memory_broker_arg;
            }
        } else if (wayland_usb_hid_smoke_mode) {
            wayland_argv[wayland_argc++] = "--usb-hid-smoke";
        } else if (wayland_pointer_smoke_mode) {
            wayland_argv[wayland_argc++] = "--pointer-smoke";
        }
        uint64_t pml4 = load_elf64_user_image_args(
            wayland_image, wayland_image_size, wayland_execfn,
            wayland_argv, wayland_argc, 0, 0,
            &entry, &stack, &brk_base, &brk_limit);
        if (!pml4) {
            kprintf("wayland: compositor ELF load failed (check image and PT_INTERP runtime modules)\n");
            kpanic("could not load authorized Wayland compositor");
        }
        thread_t *wayland_demo = pml4
            ? thread_create_user(wayland_session_mode
                                     ? "linux-wayland-compositor"
                                     : "linux-wayland-framebuffer",
                                 entry, stack, pml4, 0, 0)
            : 0;
        if (!wayland_demo) {
            kprintf("wayland: compositor thread creation failed (entry=%llx, stack=%llx)\n",
                    (unsigned long long)entry, (unsigned long long)stack);
            kpanic("failed to create authorized Wayland compositor");
        }
        int wayland_abi_rc = thread_set_linux_x86_64_abi(wayland_demo);
        int wayland_brk_rc = thread_set_linux_x86_64_brk(
            wayland_demo, brk_base, brk_limit);
        int wayland_vfs_rc = thread_set_linux_x86_64_vfs_rights(
            wayland_demo,
            THREAD_LINUX_VFS_READ | THREAD_LINUX_VFS_WRITE);
        int wayland_display_rc = thread_set_linux_display_access(
            wayland_demo, 1);
        int wayland_input_rc = thread_set_linux_input_access(
            wayland_demo, 1);
        int wayland_credential_rc = wayland_session_mode
            ? thread_set_linux_session_credential_access(wayland_demo, 1) : 0;
        int wayland_socket_rc = thread_set_linux_wayland_socket_rights(
            wayland_demo, THREAD_LINUX_WAYLAND_CONNECT |
                              THREAD_LINUX_WAYLAND_BIND);
        if (wayland_abi_rc != 0 || wayland_brk_rc != 0 ||
            wayland_vfs_rc != 0 || wayland_display_rc != 0 ||
            wayland_input_rc != 0 || wayland_socket_rc != 0 ||
            wayland_credential_rc != 0) {
            kprintf("wayland: compositor authority setup failed abi=%d brk=%d vfs=%d display=%d input=%d socket=%d\n",
                    wayland_abi_rc, wayland_brk_rc, wayland_vfs_rc,
                    wayland_display_rc, wayland_input_rc, wayland_socket_rc);
            kpanic("failed to authorize Wayland compositor");
        }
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
                kpanic("failed to provision desktop session capabilities");
            const char *driver_control_image = 0;
            uint64_t driver_control_image_size = 0;
            if (boot_module_find("user:driver-control", &driver_control_image,
                                 &driver_control_image_size) != 0 ||
                !driver_control_image || !driver_control_image_size ||
                (uintptr_t)driver_control_image >
                    UINTPTR_MAX - driver_control_image_size)
                kpanic("missing or invalid driver-control service module");
            uint64_t control_entry = 0, control_stack = 0;
            uint64_t control_brk_base = 0, control_brk_limit = 0;
            uint64_t control_pml4 = load_elf64_user_image(
                driver_control_image, driver_control_image_size,
                "driver-control-service", &control_entry, &control_stack,
                &control_brk_base, &control_brk_limit);
            thread_t *driver_control = control_pml4
                ? thread_create_user("driver-control-service", control_entry,
                                     control_stack, control_pml4, 0, 0)
                : 0;
            endpoint_t *driver_control_endpoint = endpoint_create();
            int control_endpoint_handle = driver_control &&
                    driver_control_endpoint
                ? cap_install(driver_control, OBJ_ENDPOINT,
                              driver_control_endpoint,
                              CAP_READ | CAP_WRITE)
                : -1;
            int control_manager_handle = driver_control
                ? driver_manager_install_service_cap(driver_control) : -1;
            if (!driver_control || !driver_control_endpoint ||
                control_endpoint_handle != 0 || control_manager_handle != 1)
                kpanic("failed to provision restricted driver-control service");
            if (thread_start(driver_control) != 0)
                kpanic("failed to start restricted driver-control service");

            wayland_app_manager_endpoint =
                app_manager_start(driver_control_endpoint,
                                  wayland_desktop_endpoint,
                                  ep_printer,
                                  wayland_demo->group_id);
            int app_manager_handle = wayland_app_manager_endpoint
                ? cap_install(wayland_demo, OBJ_ENDPOINT,
                              wayland_app_manager_endpoint,
                              CAP_READ | CAP_WRITE)
                : -1;
            if (!wayland_app_manager_endpoint || app_manager_handle != 2)
                kpanic("failed to provision desktop app manager capability");
            endpoint_release(wayland_app_manager_endpoint);
            wayland_app_manager_endpoint = 0;
            if (gpu_output_optin) {
                int endpoint_handles[
                    DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX];
                int broker_handles[
                    DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX];
                for (uint32_t i = 0;
                     i < DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX; ++i) {
                    endpoint_handles[i] = -1;
                    broker_handles[i] = -1;
                }
                int setup_ok = 1;
                for (uint32_t i = 0; i < gpu_output_provider_count; ++i) {
                    int expected_endpoint = 3 + (int)(i * 2U);
                    int expected_broker = expected_endpoint + 1;
                    int endpoint_handle =
                        driver_manager_install_service_endpoint(
                            wayland_demo, gpu_output_manifest_ids[i],
                            gpu_output_endpoint_slots[i],
                            DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT,
                            CAP_READ | CAP_WRITE);
                    if (endpoint_handle >= 0)
                        endpoint_handles[i] = endpoint_handle;
                    if (endpoint_handle != expected_endpoint) {
                        kprintf("gpu-output: endpoint install failed provider=%u manifest=%lu slot=%lu got=%d expected=%d\n",
                                i, gpu_output_manifest_ids[i],
                                gpu_output_endpoint_slots[i], endpoint_handle,
                                expected_endpoint);
                        setup_ok = 0;
                        break;
                    }
                    int broker_handle = memobj_broker_install(
                        wayland_demo, gpu_output_broker_pages);
                    if (broker_handle >= 0) broker_handles[i] = broker_handle;
                    if (broker_handle != expected_broker) {
                        kprintf("gpu-output: frame broker install failed provider=%u got=%d expected=%d\n",
                                i, broker_handle, expected_broker);
                        setup_ok = 0;
                        break;
                    }
                }
                if (!setup_ok) {
                    sched_lock();
                    for (uint32_t i = gpu_output_provider_count; i > 0; --i) {
                        uint32_t index = i - 1U;
                        if (broker_handles[index] >= 0 &&
                            cap_revoke(wayland_demo,
                                       broker_handles[index],
                                       CAP_WRITE) != 0)
                            kprintf("gpu-output: broker rollback failed provider=%u\n",
                                    index);
                        if (endpoint_handles[index] >= 0 &&
                            cap_revoke(wayland_demo,
                                       endpoint_handles[index],
                                       CAP_READ | CAP_WRITE) != 0)
                            kprintf("gpu-output: endpoint rollback failed provider=%u\n",
                                    index);
                    }
                    sched_unlock();
                    gpu_output_optin = 0;
                    kprintf("gpu-output: handoff rolled back; retaining firmware framebuffer\n");
                } else {
                    kprintf("gpu-output: compositor received %u providers\n",
                            gpu_output_provider_count);
                }
            }
            if (audio_output_optin) {
                const int expected_endpoint = 3 +
                    (int)(gpu_output_provider_count * 2U);
                const int expected_broker = expected_endpoint + 1;
                int endpoint_handle = driver_manager_install_service_endpoint(
                    wayland_demo, audio_output_manifest_id,
                    audio_output_endpoint_slot,
                    DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT,
                    CAP_READ | CAP_WRITE);
                int broker_handle = endpoint_handle >= 0
                    ? memobj_broker_install(wayland_demo, 32U)
                    : -1;
                if (endpoint_handle != expected_endpoint ||
                    broker_handle != expected_broker) {
                    sched_lock();
                    if (broker_handle >= 0 &&
                        cap_revoke(wayland_demo, broker_handle, CAP_WRITE) != 0)
                        kprintf("audio-output: broker rollback failed\n");
                    if (endpoint_handle >= 0 &&
                        cap_revoke(wayland_demo, endpoint_handle,
                                   CAP_READ | CAP_WRITE) != 0)
                        kprintf("audio-output: endpoint rollback failed\n");
                    sched_unlock();
                    audio_output_optin = 0;
                    kprintf("audio-output: handoff failed; hardware audio disabled\n");
                } else {
                    kprintf("audio-output: compositor received private endpoint=%d and 32-page PCM broker=%d\n",
                            endpoint_handle, broker_handle);
                }
            }
            const char *driver_stop_test_image = 0;
            uint64_t driver_stop_test_size = 0;
            if (boot_module_find("user:windows-driver-stop-test",
                                 &driver_stop_test_image,
                                 &driver_stop_test_size) == 0) {
                uint64_t stop_test_entry = 0, stop_test_stack = 0;
                uint64_t stop_test_brk_base = 0, stop_test_brk_limit = 0;
                uint64_t stop_test_pml4 = load_elf64_user_image(
                    driver_stop_test_image, driver_stop_test_size,
                    "windows-driver-stop-test", &stop_test_entry,
                    &stop_test_stack, &stop_test_brk_base,
                    &stop_test_brk_limit);
                thread_t *stop_test_thread = stop_test_pml4
                    ? thread_create_user("windows-driver-stop-test",
                                         stop_test_entry, stop_test_stack,
                                         stop_test_pml4, 0, 0)
                    : 0;
                int stop_test_handle = stop_test_thread
                    ? cap_install(stop_test_thread, OBJ_ENDPOINT,
                                  driver_control_endpoint,
                                  CAP_READ | CAP_WRITE)
                    : -1;
                if (!stop_test_pml4 || !stop_test_thread ||
                    stop_test_handle != 0) {
                    kprintf("driver-stop-test: provisioning failed (pml4=%lu thread=%d handle=%d)\n",
                            stop_test_pml4, stop_test_thread ? 1 : 0,
                            stop_test_handle);
                } else if (thread_start(stop_test_thread) != 0) {
                    kprintf("driver-stop-test: thread start failed\n");
                } else {
                    kprintf("driver-stop-test: launched with driver-control endpoint handle %d\n",
                            stop_test_handle);
                }
            }
            endpoint_release(driver_control_endpoint);
        }
        int wayland_start_rc = thread_start(wayland_demo);
        if (wayland_start_rc != 0) {
            kprintf("wayland: compositor thread start failed rc=%d state=%u on_cpu=%u\n",
                    wayland_start_rc, (unsigned)wayland_demo->state,
                    (unsigned)wayland_demo->on_cpu);
            kpanic("failed to start authorized Wayland compositor");
        }
        wayland_demo_group = wayland_demo->group_id
            ? wayland_demo->group_id : wayland_demo->id;
        kprintf(wayland_session_mode
                    ? "wayland: launched persistent system compositor\n"
                    : "wayland: launched authorized compositor smoke\n");
    }

    /* The welcome window is an interactive test fixture. Normal desktop
     * sessions start with the shell and launch applications on request. */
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
        const char *launch_smoke_marker = 0;
        uint64_t launch_smoke_marker_size = 0;
        int app_launch_smoke = boot_module_find(
            "user:os-wayland-app-launch-smoke", &launch_smoke_marker,
            &launch_smoke_marker_size) == 0;
        const char *client_image = 0;
        uint64_t client_size = 0;
        if (start_welcome && boot_module_find("user:os-wayland-welcome", &client_image,
                             &client_size) == 0 && client_image &&
            client_size && (uintptr_t)client_image <=
                UINTPTR_MAX - client_size) {
            const char *execfn = "/system/apps/welcome";
            const char *argv[5] = { execfn, 0, 0, 0, 0 };
            uint64_t client_argc = 1;
            if (dock_focus_smoke)
                argv[client_argc++] = "--dock-smoke-primary";
            if (wayland_desktop_endpoint)
                argv[client_argc++] = "--desktop-endpoint=0";
            if (app_launch_smoke)
                argv[client_argc++] = "--launch-smoke";
            const char *pointer_smoke_image = 0;
            uint64_t pointer_smoke_size = 0;
            if (boot_module_find("test:wayland-pointer-settings", &pointer_smoke_image,
                                 &pointer_smoke_size) == 0)
                argv[client_argc++] = "--launch-settings-smoke";
            uint64_t entry = 0, stack = 0, brk_base = 0, brk_limit = 0;
            uint64_t pml4 = load_elf64_user_image_args(
                client_image, client_size, execfn, argv, client_argc, 0, 0,
                &entry, &stack, &brk_base, &brk_limit);
            thread_t *client = pml4
                ? thread_create_user("wayland-welcome", entry, stack,
                                     pml4, 0, 0)
                : 0;
            int client_endpoint_handle = client && wayland_desktop_endpoint
                ? cap_install(client, OBJ_ENDPOINT,
                              wayland_desktop_endpoint,
                              CAP_READ | CAP_WRITE)
                : -1;
            if (client && thread_set_linux_x86_64_abi(client) == 0 &&
                thread_set_linux_x86_64_brk(client, brk_base, brk_limit) == 0 &&
                client_endpoint_handle == 0 &&
                thread_set_linux_x86_64_vfs_rights(
                    client, THREAD_LINUX_VFS_READ) == 0 &&
                thread_set_linux_wayland_socket_rights(
                    client, THREAD_LINUX_WAYLAND_CONNECT) == 0 &&
                thread_start(client) == 0) {
                kprintf("wayland: launched isolated welcome client (no display/input authority)\n");
            } else {
                kprintf("wayland: welcome client could not be started\n");
            }
            if (wayland_desktop_endpoint) {
                endpoint_release(wayland_desktop_endpoint);
                wayland_desktop_endpoint = 0;
            }
            if (dock_focus_smoke) {
                if (!dock_secondary_image || !dock_secondary_size ||
                    (uintptr_t)dock_secondary_image >
                        UINTPTR_MAX - dock_secondary_size)
                    kpanic("Wayland Dock focus smoke module is invalid");
                const char *secondary_execfn =
                    "/system/apps/welcome-secondary";
                const char *secondary_argv[] = {
                    secondary_execfn, "--dock-smoke-secondary" };
                uint64_t secondary_entry = 0, secondary_stack = 0;
                uint64_t secondary_brk_base = 0, secondary_brk_limit = 0;
                uint64_t secondary_pml4 = load_elf64_user_image_args(
                    dock_secondary_image, dock_secondary_size,
                    secondary_execfn, secondary_argv, 2, 0, 0,
                    &secondary_entry, &secondary_stack,
                    &secondary_brk_base, &secondary_brk_limit);
                thread_t *secondary = secondary_pml4
                    ? thread_create_user("wayland-welcome-secondary",
                        secondary_entry, secondary_stack, secondary_pml4,
                        0, 0)
                    : 0;
                if (!secondary ||
                    thread_set_linux_x86_64_abi(secondary) != 0 ||
                    thread_set_linux_x86_64_brk(
                        secondary, secondary_brk_base,
                        secondary_brk_limit) != 0 ||
                    thread_set_linux_x86_64_vfs_rights(
                        secondary, THREAD_LINUX_VFS_READ) != 0 ||
                    thread_set_linux_wayland_socket_rights(
                        secondary, THREAD_LINUX_WAYLAND_CONNECT) != 0 ||
                    thread_start(secondary) != 0)
                    kpanic("failed to start Wayland Dock focus client");
                kprintf("wayland: launched secondary Dock focus client\n");
            }
        } else {
            if (start_welcome)
                kprintf("wayland: standalone welcome client module unavailable\n");
            if (wayland_desktop_endpoint) {
                endpoint_release(wayland_desktop_endpoint);
                wayland_desktop_endpoint = 0;
            }
        }
    }

    if (wayland_session_mode) {
        kprintf("wayland: persistent compositor owns framebuffer; skipping display demos\n");
    } else {
        static framebuffer_launcher_args_t launcher_args;
        launcher_args = (framebuffer_launcher_args_t) {
            .wayland_group = wayland_demo_group,
            .mesa_image = mesa_demo_image, .mesa_size = mesa_demo_size,
            .mesa_rc = mesa_module_rc,
            .sdl_image = sdl_demo_image, .sdl_size = sdl_demo_size,
            .sdl_rc = sdl_module_rc,
        };
        thread_t *launcher = thread_create("framebuffer-launcher",
                                           framebuffer_demo_launcher,
                                           &launcher_args);
        if (!launcher || thread_start(launcher) != 0)
            kpanic("failed to start framebuffer demo launcher");
    }

    while (!m4_done) {
        sched_yield();
    }
    kprintf("root task completed its IPC round-trip\n");

    kprintf("M4-OK\n");

    /* ---- M5: preemptive scheduling ---- */
    thread_t *spin_a = thread_create("spinner-a", spinner_a, 0);
    thread_t *spin_b = thread_create("spinner-b", spinner_b, 0);
    if (!spin_a || !spin_b || thread_start(spin_a) != 0 ||
        thread_start(spin_b) != 0) kpanic("failed to start spinners");

    uint64_t start = apic_ticks(), a1 = 0, b1 = 0, a2 = 0, b2 = 0;
    /* Other boot services can delay either worker under emulation. Require
     * progress from both after their first observation, within a bounded wait. */
    while (apic_ticks() - start < 1000) {
        a2 = __atomic_load_n(&count_a, __ATOMIC_RELAXED);
        b2 = __atomic_load_n(&count_b, __ATOMIC_RELAXED);
        if (a1 && b1 && a2 > a1 && b2 > b1) break;
        if (!a1) a1 = a2;
        if (!b1) b1 = b2;
        cpu_halt();
    }
    if (a1 && b1 && a2 > a1 && b2 > b1) {
        kprintf("preemption ok: a %lu -> %lu, b %lu -> %lu\n", a1, a2,
                b1, b2);
    } else {
        kpanic("preemption broken: a %lu -> %lu, b %lu -> %lu", a1, a2,
               b1, b2);
    }

    kprintf("M5-OK\n");

    /* ---- M6: root drives MemoryObject + irq_bind (runs concurrently) ---- */
    while (!m6_done) {
        sched_yield();
    }
    kprintf("M6-OK\n");

    /* ---- M7: userspace driver (own address space, COM2 I/O bitmap, IRQ cap) ---- */
    if (driver_manager_start_manifest(DRIVER_MANIFEST_UART) != 0)
        kpanic("driver manager failed to start UART manifest");

    {
        uint64_t last = 0;
        while (!m7_done) {
            if (apic_ticks() - last > 200) {
                last = apic_ticks();
                kprintf("m7 wait: ticks=%lu svc state=%d on_cpu=%d wp=%d",
                        last, svc->state, svc->on_cpu, svc->wake_pending);
                smp_debug_dump();
            }
            cpu_halt();
        }
    }
    kprintf("M7-OK\n");

    /* ---- M8: pointer validation + ep_call (driven by root) ---- */
    while (!m8_done) {
        sched_yield();
    }
    kprintf("M8-OK\n");

    /* ---- M9: SMP ---- */
    if (smp_cpu_count() < 2) {
        kprintf("smp: single CPU, multi-core check skipped\n");
    } else {
        uint64_t s = apic_ticks();
        while (apic_ticks() - s < 100) { /* ~1 s for threads to migrate */
            cpu_halt();
        }
        uint64_t mask = __atomic_load_n(&mask_a, __ATOMIC_RELAXED) |
                        __atomic_load_n(&mask_b, __ATOMIC_RELAXED);
        int used = __builtin_popcountll(mask);
        if (used >= 2) {
            kprintf("smp ok: spinners ran on %d cpus (mask %lx)\n", used,
                    mask);
        } else {
            kpanic("smp broken: spinners stayed on one cpu (mask %lx)", mask);
        }
    }

    __atomic_store_n(&spinner_stop, 1U, __ATOMIC_RELAXED);
    smp_progress_selftest();
    kprintf("M9-OK\n");

    /* Wait until the Linux-personality task has written and exited before
     * moving on; only keep its numeric ID because the scheduler reaps threads. */
    for (;;) {
        sched_lock();
        int linux_smoke_dead = sched_user_thread_dead_locked(linux_smoke_id);
        sched_unlock();
        if (linux_smoke_dead) break;
        cpu_halt();
    }
    kprintf("linux x86-64 write/exit syscall slice completed\n");

    /* The AHCI DMA probe now runs as an ordinary isolated driver. The kernel
     * only grants it its manifest-declared BAR pages and DMA buffers. */
    driver_manager_start_external_manifests();
    kprintf("M10 driver isolation active\n");
    const char *dbus_send_image = 0;
    uint64_t dbus_send_image_size = 0;
    if (boot_module_find("linux:dbus-send-smoke", &dbus_send_image,
                         &dbus_send_image_size) == 0) {
        const char *dbus_send_argv[] = {
            "dbus-send",
            "--bus=unix:path=/ext/dbus-smoke.sock",
            "--type=method_call",
            "--print-reply",
            "--dest=org.freedesktop.DBus",
            "/",
            "org.freedesktop.DBus.ListNames",
        };
        const char *dbus_send_envp[] = {
            "HOME=/", "LANG=C", "LC_ALL=C", "PATH=/bin",
        };
        uint64_t dbus_send_entry = 0, dbus_send_stack = 0;
        uint64_t dbus_send_brk_base = 0, dbus_send_brk_limit = 0;
        uint64_t dbus_send_pml4 = load_elf64_user_image_args(
            dbus_send_image, dbus_send_image_size, "/bin/dbus-send",
            dbus_send_argv, 7, dbus_send_envp, 4,
            &dbus_send_entry, &dbus_send_stack, &dbus_send_brk_base,
            &dbus_send_brk_limit);
        thread_t *dbus_send = dbus_send_pml4
            ? thread_create_user("linux-dbus-send-smoke",
                                 dbus_send_entry, dbus_send_stack,
                                 dbus_send_pml4, 0, 0)
            : 0;
        if (!dbus_send) {
            if (dbus_send_pml4) {
                kprintf("dbus-send-smoke: thread creation failed\n");
                vmm_destroy_addrspace(dbus_send_pml4);
            } else {
                kprintf("dbus-send-smoke: ELF load failed\n");
            }
            kprintf("dbus-send-smoke: user address space unavailable\n");
        } else if (thread_set_linux_x86_64_abi(dbus_send) != 0 ||
                   thread_set_linux_x86_64_vfs_rights(
                       dbus_send, THREAD_LINUX_VFS_READ |
                                      THREAD_LINUX_VFS_WRITE) != 0 ||
                   thread_set_linux_x86_64_brk(
                       dbus_send, dbus_send_brk_base,
                       dbus_send_brk_limit) != 0 ||
                   thread_start(dbus_send) != 0) {
            kpanic("failed to configure D-Bus client smoke task");
        } else {
            kprintf("dbus-send-smoke: launched D-Bus client probe\n");
        }
    }

    /* Keep the kernel services, supervisor and user tasks alive after the
     * boot-time verification sequence. Timer interrupts drive scheduling. */
    for (;;) cpu_halt();
}
