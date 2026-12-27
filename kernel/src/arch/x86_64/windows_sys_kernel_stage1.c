/*
 * Stage-1 in-kernel Windows .sys loader for the OS x86-64 kernel.
 *
 * Scope and honesty:
 * - This is the first true Ring 0 Windows driver execution path. It parses a
 *   bounded PE32+ AMD64 Native-subsystem image, copies sections into a
 *   supervisor-only executable mapping, applies DIR64 relocations, resolves a
 *   fixed ntoskrnl import table to Windows-x64-ABI kernel shims, calls
 *   DriverEntry with a minimal DRIVER_OBJECT, invokes one CREATE /
 *   DEVICE_CONTROL / CLOSE device path, and calls DriverUnload.
 * - It is NOT a general NT I/O manager. There is no object namespace, PnP,
 *   power, IRP queue, MDL/direct I/O, cancellation, thread/IRQL context, WDF,
 *   DMA, or interrupt integration. It accepts only the three imports used by
 *   tests/fixtures/windows_wdm_ioctl_driver.c and only unnamed devices.
 * - Mapping is deliberately W^X after loading. The synthetic fixture is
 *   compiled integer-only so the kernel's -mgeneral-regs-only build does not
 *   carry unmanaged XMM state across the Windows ABI call.
 */

#include "windows_sys_kernel_stage1.h"
#include "pe.h"

#include "../../boot.h"
#include "../../kprintf.h"
#include "../../mm/kmalloc.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../rng.h"
#include "../../string.h"

#define NT_MS_ABI __attribute__((ms_abi))
#define STAGE1_IMAGE_MAX_BYTES (16ULL * 1024ULL * 1024ULL)
#define STAGE1_MAX_DEVICES 4U
#define STAGE1_MAX_DEVICE_EXTENSION 0x10000U
#define STAGE1_MAX_POOL_ALLOCATIONS 64U
#define STAGE1_POOL_MAX_BYTES (1ULL * 1024ULL * 1024ULL)
#define STAGE1_SERVICE_PATH_MAX 128U
#define STAGE1_DRIVER_OBJECT_SIZE 0x150U
#define STAGE1_DEVICE_OBJECT_SIZE 0x150U
#define STAGE1_FILE_OBJECT_SIZE 0xD8U
#define STAGE1_IRP_SIZE 0xD0U
#define STAGE1_IO_STACK_SIZE 0x48U
#define STAGE1_DIR64_TYPE 10U
#define STAGE1_SECTION_WRITE 0x80000000U
#define STAGE1_SECTION_EXECUTE 0x20000000U
#define STAGE1_IMAGE_FILE_EXECUTABLE 0x0002U
#define STAGE1_IO_TYPE_DEVICE 3U
#define STAGE1_IO_TYPE_DRIVER 4U
#define STAGE1_IO_TYPE_FILE 5U
#define STAGE1_IO_TYPE_IRP 6U
#define STAGE1_DO_DEVICE_INITIALIZING 0x00000080U
#define STAGE1_DO_EXCLUSIVE 0x00000001U
#define STAGE1_IRP_MJ_CREATE 0U
#define STAGE1_IRP_MJ_CLOSE 2U
#define STAGE1_IRP_MJ_READ 3U
#define STAGE1_IRP_MJ_WRITE 4U
#define STAGE1_IRP_MJ_QUERY_INFORMATION 5U
#define STAGE1_IRP_MJ_DEVICE_CONTROL 14U
#define STAGE1_IOCTL_WDM_XOR 0x00222004U
#define STAGE1_IOCTL_WDM_UNKNOWN 0x00222008U
#define STAGE1_WDM_XOR_BYTES 8U
#define STAGE1_WDM_XOR_MASK 0x5AU
#define STAGE1_NULL_TEST_BYTES 8U
#define STAGE1_NULL_STANDARD_INFO_BYTES 0x18U
#define STAGE1_NULL_STANDARD_INFO_CLASS 5U
#define STAGE1_SYSTEM_BUFFER_BYTES 32U

/* Load-config/security state needed by real stock Null.sys. */
#define STAGE1_LOAD_CONFIG_DIRECTORY 10U
#define STAGE1_LOAD_CONFIG_SIZE_FIELD_END 4U
#define STAGE1_LOAD_CONFIG_SECURITY_COOKIE_OFFSET 0x58U
#define STAGE1_LOAD_CONFIG_SECURITY_COOKIE_END 0x60U
#define STAGE1_SECURITY_COOKIE_DEFAULT 0x00002B992DDFA232ULL
#define STAGE1_SECURITY_COOKIE_MASK 0x0000FFFFFFFFFFFFULL
#define STAGE1_SE_EXPORTS_DATA_SIZE 0x400U
#define STAGE1_SE_EXPORTS_TABLE_OFFSET 0x80U
#define STAGE1_SE_EXPORTS_SID_BASE 0x300U
#define STAGE1_SE_EXPORTS_SID_STRIDE 0x20U
#define STAGE1_SECURITY_DESCRIPTOR_SIZE 40U
#define STAGE1_SECURITY_DESCRIPTOR_REVISION 1U
#define STAGE1_ACL_HEADER_SIZE 8U
#define STAGE1_ACE_HEADER_SIZE 8U
#define STAGE1_SID_HEADER_SIZE 8U
#define STAGE1_SID_MAX_SUBAUTHORITIES 15U
#define STAGE1_SID_MAX_SIZE \
    (STAGE1_SID_HEADER_SIZE + STAGE1_SID_MAX_SUBAUTHORITIES * 4U)
#define STAGE1_UNICODE_MAX_BYTES 4096U
#define STAGE1_ACL_REVISION 2U
#define STAGE1_ACL_REVISION_DS 4U
#define STAGE1_SE_OWNER_DEFAULTED 0x0001U
#define STAGE1_SE_GROUP_DEFAULTED 0x0002U
#define STAGE1_SE_DACL_PRESENT 0x0004U
#define STAGE1_SE_DACL_DEFAULTED 0x0008U
#define STAGE1_SE_SACL_PRESENT 0x0010U
#define STAGE1_SE_SACL_DEFAULTED 0x0020U
#define STAGE1_SE_SELF_RELATIVE 0x8000U
#define STAGE1_SECURITY_INFORMATION_SUPPORTED 0x0000001FU
#define STAGE1_POOL_FLAG_UNINITIALIZED 0x00000002U
#define STAGE1_POOL_FLAG_NON_PAGED 0x00000040U
#define STAGE1_POOL_FLAG_PAGED 0x00000100U

/* Kernel builds use the shared stage-1 kernel-module mapping arena. The host
 * logic harness overrides this address so the same loader source can run
 * against a host VirtualAlloc mapping. */
#ifndef STAGE1_KERNEL_IMAGE_BASE
#define STAGE1_KERNEL_IMAGE_BASE VMM_KERNEL_MODULE_BASE
#endif

#define STAGE1_STATUS_SUCCESS ((int32_t)0x00000000U)
#define STAGE1_STATUS_PENDING ((int32_t)0x00000103U)
#define STAGE1_STATUS_END_OF_FILE ((int32_t)0xC0000011U)
#define STAGE1_STATUS_INVALID_DEVICE_REQUEST ((int32_t)0xC0000010U)
#define STAGE1_STATUS_INVALID_PARAMETER ((int32_t)0xC000000DU)
#define STAGE1_STATUS_INSUFFICIENT_RESOURCES ((int32_t)0xC000009AU)
#define STAGE1_STATUS_NOT_SUPPORTED ((int32_t)0xC00000BBU)
#define STAGE1_STATUS_BUFFER_TOO_SMALL ((int32_t)0xC0000023U)
#define STAGE1_STATUS_UNKNOWN_REVISION ((int32_t)0xC0000058U)
#define STAGE1_STATUS_INVALID_SECURITY_DESCR ((int32_t)0xC000007AU)
#define STAGE1_STATUS_INVALID_ACL ((int32_t)0xC0000077U)
#define STAGE1_STATUS_INVALID_SID ((int32_t)0xC0000078U)

#define STAGE1_NT_SUCCESS(status) ((int32_t)(status) >= 0)

enum {
    STAGE1_OK = 0,
    STAGE1_ERR_BUSY = -1,
    STAGE1_ERR_ARGUMENT = -2,
    STAGE1_ERR_PE = -3,
    STAGE1_ERR_SUBSYSTEM = -4,
    STAGE1_ERR_ENTRY = -5,
    STAGE1_ERR_SECTION = -6,
    STAGE1_ERR_WX = -7,
    STAGE1_ERR_ALLOC = -8,
    STAGE1_ERR_RELOCATION = -9,
    STAGE1_ERR_IMPORT = -10,
    STAGE1_ERR_PROTECT = -11,
    STAGE1_ERR_DRIVER_OBJECT = -12,
    STAGE1_ERR_ENTRY_STATUS = -13,
    STAGE1_ERR_CALLBACKS = -14,
    STAGE1_ERR_DISPATCH = -15,
    STAGE1_ERR_IRP_RESULT = -16,
    STAGE1_ERR_UNLOAD = -17,
    STAGE1_ERR_UNMAP = -18,
    STAGE1_ERR_COOKIE = -19,
    STAGE1_ERR_SECURITY = -20,
};

typedef int32_t (NT_MS_ABI *stage1_driver_entry_fn)(void *driver_object,
                                                    void *registry_path);
typedef void (NT_MS_ABI *stage1_driver_unload_fn)(void *driver_object);
typedef int32_t (NT_MS_ABI *stage1_driver_dispatch_fn)(void *device_object,
                                                       void *irp);

typedef struct {
    uint8_t *ptr;
    uint64_t size;
    uint32_t tag;
} stage1_pool_allocation_t;

typedef struct {
    int active;
    int fault;
    uint8_t *image_base;
    uint64_t image_size;
    uint64_t image_pages;
    pe64_image_info_t info;
    uint8_t *driver_object;
    uint8_t *devices[STAGE1_MAX_DEVICES];
    uint32_t device_count;
    uint8_t *current_irp;
    int irp_completed;
    stage1_pool_allocation_t pool[STAGE1_MAX_POOL_ALLOCATIONS];
    uint32_t pool_count;
} stage1_state_t;

typedef struct {
    uint32_t dispatch_status;
    uint32_t reserved;
    int32_t io_status;
    uint32_t io_reserved;
    uint64_t information;
} stage1_request_result_t;

static stage1_state_t g_stage1;

/* Synthetic SE_EXPORTS data slot for stock drivers that import SeExports.
 * Layout matches the Ring 3 compatibility data slot: offset 0 is the
 * SeExports pointer variable, the table starts at +0x80, and SIDs are at
 * +0x300 with a 0x20-byte stride. */
static _Alignas(16) uint8_t stage1_se_exports_data[STAGE1_SE_EXPORTS_DATA_SIZE];

static uint16_t stage1_read_u16(const uint8_t *bytes) {
    return (uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U);
}

static uint32_t stage1_read_u32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) |
        ((uint32_t)bytes[2] << 16U) | ((uint32_t)bytes[3] << 24U);
}

static uint64_t stage1_read_u64(const uint8_t *bytes) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8U; ++i)
        value |= (uint64_t)bytes[i] << (i * 8U);
    return value;
}

static void stage1_write_u16(uint8_t *bytes, uint16_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

static void stage1_write_u32(uint8_t *bytes, uint32_t value) {
    for (uint32_t i = 0; i < 4U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static void stage1_write_u64(uint8_t *bytes, uint64_t value) {
    for (uint32_t i = 0; i < 8U; ++i)
        bytes[i] = (uint8_t)(value >> (i * 8U));
}

static void stage1_fxsave(void *state) {
    __asm__ volatile("fxsave64 (%0)" : : "r"(state) : "memory");
}

static void stage1_fxrstor(const void *state) {
    __asm__ volatile("fxrstor64 (%0)" : : "r"(state) : "memory");
}

static int stage1_pointer_in_image(uint64_t address) {
    uint64_t base = (uint64_t)(uintptr_t)g_stage1.image_base;
    if (!g_stage1.active || !base || address < base) return 0;
    return address - base < g_stage1.image_size;
}

static int stage1_pointer_in_exec_section(uint64_t address) {
    uint64_t base = (uint64_t)(uintptr_t)g_stage1.image_base;
    if (!stage1_pointer_in_image(address)) return 0;
    uint64_t offset = address - base;
    for (uint32_t i = 0; i < g_stage1.info.section_count; ++i) {
        const pe64_section_t *section = &g_stage1.info.sections[i];
        if (!(section->characteristics & STAGE1_SECTION_EXECUTE)) continue;
        uint32_t size = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        if (offset >= section->virtual_address &&
            offset - section->virtual_address < size)
            return 1;
    }
    return 0;
}

static int stage1_device_known(const uint8_t *device) {
    for (uint32_t i = 0; i < g_stage1.device_count; ++i)
        if (g_stage1.devices[i] == device) return 1;
    return 0;
}

static int stage1_kernel_module_name(const char *name) {
    static const char *const aliases[] = {
        "ntoskrnl.exe", "ntkrnlmp.exe", "ntkrnlpa.exe", "ntkrpamp.exe",
    };
    if (!name) return 0;
    for (uint32_t a = 0; a < sizeof(aliases) / sizeof(aliases[0]); ++a) {
        uint32_t i = 0;
        for (;; ++i) {
            char left = name[i];
            char right = aliases[a][i];
            if (left >= 'A' && left <= 'Z') left = (char)(left + 32);
            if (right >= 'A' && right <= 'Z') right = (char)(right + 32);
            if (left != right) break;
            if (!left) return 1;
        }
    }
    return 0;
}

static int stage1_ascii_equal(const char *left, const char *right) {
    if (!left || !right) return 0;
    for (uint32_t i = 0;; ++i) {
        if (left[i] != right[i]) return 0;
        if (!left[i]) return 1;
    }
}

static stage1_pool_allocation_t *stage1_pool_find(uint64_t address,
                                                   uint64_t length) {
    if (!length) length = 1U;
    for (uint32_t i = 0; i < g_stage1.pool_count; ++i) {
        stage1_pool_allocation_t *allocation = &g_stage1.pool[i];
        uint64_t base = (uint64_t)(uintptr_t)allocation->ptr;
        if (!allocation->ptr || address < base) continue;
        if (address - base > allocation->size) continue;
        if (length > allocation->size - (address - base)) continue;
        return allocation;
    }
    return 0;
}

static int stage1_range_readable(uint64_t address, uint64_t length) {
    if (!address) return length == 0;
    if (!length) return 1;
    if (stage1_pointer_in_image(address)) {
        uint64_t base = (uint64_t)(uintptr_t)g_stage1.image_base;
        return length <= g_stage1.image_size - (address - base);
    }
    if (stage1_pool_find(address, length)) return 1;
    uint64_t se_base = (uint64_t)(uintptr_t)stage1_se_exports_data;
    if (address >= se_base && address - se_base <= sizeof(stage1_se_exports_data) &&
        length <= sizeof(stage1_se_exports_data) - (address - se_base))
        return 1;
    return 0;
}

static uint64_t stage1_readable_span(uint64_t address) {
    if (stage1_pointer_in_image(address)) {
        uint64_t base = (uint64_t)(uintptr_t)g_stage1.image_base;
        return g_stage1.image_size - (address - base);
    }
    stage1_pool_allocation_t *allocation = stage1_pool_find(address, 1U);
    if (allocation)
        return allocation->size - (address - (uint64_t)(uintptr_t)allocation->ptr);
    uint64_t se_base = (uint64_t)(uintptr_t)stage1_se_exports_data;
    if (address >= se_base && address - se_base <= sizeof(stage1_se_exports_data))
        return sizeof(stage1_se_exports_data) - (address - se_base);
    return 0;
}

static int stage1_read_sid(const void *sid, uint8_t *sid_out,
                           uint32_t *length_out) {
    if (!sid || !sid_out || !length_out) return 1;
    uint64_t address = (uint64_t)(uintptr_t)sid;
    if (!stage1_range_readable(address, STAGE1_SID_HEADER_SIZE)) return 1;
    const uint8_t *header = (const uint8_t *)sid;
    if (header[0] != 1U || header[1] > STAGE1_SID_MAX_SUBAUTHORITIES) return 1;
    uint32_t length = STAGE1_SID_HEADER_SIZE +
                      (uint32_t)header[1] * 4U;
    if (!stage1_range_readable(address, length)) return 1;
    memcpy(sid_out, sid, length);
    *length_out = length;
    return 0;
}

static stage1_pool_allocation_t *stage1_pool_add(uint8_t *ptr, uint64_t size,
                                                 uint32_t tag) {
    if (!ptr || !size || g_stage1.pool_count >= STAGE1_MAX_POOL_ALLOCATIONS)
        return 0;
    stage1_pool_allocation_t *allocation =
        &g_stage1.pool[g_stage1.pool_count++];
    allocation->ptr = ptr;
    allocation->size = size;
    allocation->tag = tag;
    return allocation;
}

static void stage1_pool_remove(stage1_pool_allocation_t *allocation) {
    if (!allocation) return;
    uint32_t index = (uint32_t)(allocation - g_stage1.pool);
    if (index >= g_stage1.pool_count) return;
    g_stage1.pool[index] = g_stage1.pool[g_stage1.pool_count - 1U];
    g_stage1.pool_count--;
}

typedef struct {
    uint8_t subauthority_count;
    uint64_t authority;
    uint32_t subauthorities[2];
} stage1_sid_spec_t;

typedef struct {
    uint32_t field_offset;
    uint32_t sid_index;
} stage1_se_field_t;

static const stage1_sid_spec_t stage1_se_sids[] = {
    {1U, 1U, {0U, 0U}},          /* Everyone (S-1-1-0) */
    {1U, 5U, {18U, 0U}},         /* SYSTEM (S-1-5-18) */
    {2U, 5U, {32U, 544U}},       /* BUILTIN\Administrators */
    {2U, 5U, {32U, 545U}},       /* BUILTIN\Users */
    {1U, 5U, {11U, 0U}},         /* Authenticated Users */
    {1U, 5U, {12U, 0U}},         /* RESTRICTED */
    {2U, 15U, {2U, 1U}},         /* ALL APPLICATION PACKAGES */
    {1U, 16U, {0x2000U, 0U}},    /* Medium Mandatory Level */
};

static const stage1_se_field_t stage1_se_fields[] = {
    {0xC0U, 0U},
    {0x108U, 1U},
    {0x110U, 1U},
    {0x158U, 4U},
    {0x1E0U, 7U},
    {0x208U, 2U},
    {0x258U, 6U},
};

static void stage1_se_exports_prepare(void) {
    uint64_t base = (uint64_t)(uintptr_t)stage1_se_exports_data;
    memset(stage1_se_exports_data, 0, sizeof(stage1_se_exports_data));
    stage1_write_u64(stage1_se_exports_data,
                     base + STAGE1_SE_EXPORTS_TABLE_OFFSET);
    for (uint32_t i = 0; i < sizeof(stage1_se_sids) / sizeof(stage1_se_sids[0]);
         ++i) {
        const stage1_sid_spec_t *spec = &stage1_se_sids[i];
        uint8_t *slot = stage1_se_exports_data + STAGE1_SE_EXPORTS_SID_BASE +
                        i * STAGE1_SE_EXPORTS_SID_STRIDE;
        slot[0] = 1U;
        slot[1] = spec->subauthority_count;
        for (uint32_t byte = 0; byte < 6U; ++byte)
            slot[2U + byte] =
                (uint8_t)(spec->authority >> ((5U - byte) * 8U));
        for (uint32_t sub = 0; sub < spec->subauthority_count; ++sub)
            stage1_write_u32(slot + 8U + sub * 4U, spec->subauthorities[sub]);
    }
    for (uint32_t i = 0; i < sizeof(stage1_se_fields) / sizeof(stage1_se_fields[0]);
         ++i) {
        const stage1_se_field_t *field = &stage1_se_fields[i];
        stage1_write_u64(stage1_se_exports_data +
                             STAGE1_SE_EXPORTS_TABLE_OFFSET +
                             field->field_offset,
                         base + STAGE1_SE_EXPORTS_SID_BASE +
                             field->sid_index * STAGE1_SE_EXPORTS_SID_STRIDE);
    }
}

static int stage1_initialize_security_cookie(
    uint8_t *image_base, uint64_t image_size, const pe64_image_info_t *info) {
    uint64_t image_base_address = (uint64_t)(uintptr_t)image_base;
    uint32_t directory_rva;
    uint32_t directory_size;
    uint32_t load_config_size;
    uint64_t cookie_va;
    uint64_t cookie_rva;
    uint64_t cookie = 0;
    int generated = 0;
    if (!image_base || !image_size || !info) return -1;
    directory_rva = info->directories[STAGE1_LOAD_CONFIG_DIRECTORY].rva;
    directory_size = info->directories[STAGE1_LOAD_CONFIG_DIRECTORY].size;
    if (!directory_rva && !directory_size) return 0;
    if (!directory_rva || directory_size < STAGE1_LOAD_CONFIG_SIZE_FIELD_END ||
        directory_rva > image_size ||
        STAGE1_LOAD_CONFIG_SIZE_FIELD_END > image_size - directory_rva)
        return -1;
    load_config_size = stage1_read_u32(image_base + directory_rva);
    if (load_config_size < STAGE1_LOAD_CONFIG_SIZE_FIELD_END ||
        load_config_size > directory_size)
        return -1;
    if (load_config_size < STAGE1_LOAD_CONFIG_SECURITY_COOKIE_END) return 0;
    if (directory_size < STAGE1_LOAD_CONFIG_SECURITY_COOKIE_END ||
        STAGE1_LOAD_CONFIG_SECURITY_COOKIE_END >
            image_size - directory_rva)
        return -1;
    cookie_va = stage1_read_u64(image_base + directory_rva +
                                STAGE1_LOAD_CONFIG_SECURITY_COOKIE_OFFSET);
    if (!cookie_va) return 0;
    if (cookie_va < image_size) {
        cookie_rva = cookie_va;
    } else if (cookie_va >= image_base_address &&
               cookie_va - image_base_address < image_size) {
        cookie_rva = cookie_va - image_base_address;
    } else if (cookie_va >= info->preferred_base &&
               cookie_va - info->preferred_base < image_size) {
        cookie_rva = cookie_va - info->preferred_base;
    } else {
        return -1;
    }
    if ((cookie_rva & 7U) != 0U || cookie_rva > image_size ||
        sizeof(cookie) > image_size - cookie_rva)
        return -1;
    if (cookie_rva < (uint64_t)directory_rva + directory_size &&
        directory_rva < cookie_rva + sizeof(cookie))
        return -1;
    for (uint32_t attempt = 0; attempt < 4U; ++attempt) {
        if (kernel_rng_bytes(&cookie, sizeof(cookie)) != 0) return -1;
        cookie &= STAGE1_SECURITY_COOKIE_MASK;
        if (cookie != 0U && cookie != STAGE1_SECURITY_COOKIE_DEFAULT) {
            generated = 1;
            break;
        }
    }
    if (!generated) return -1;
    stage1_write_u64(image_base + cookie_rva, cookie);
    return 0;
}

static int32_t NT_MS_ABI stage1_io_create_device(
    void *driver_object, uint32_t extension_size, void *device_name,
    uint32_t device_type, uint32_t characteristics, uint8_t exclusive,
    void **device_object_out);
static void NT_MS_ABI stage1_io_delete_device(void *device_object);
static void NT_MS_ABI stage1_io_complete_request(void *irp,
                                                 uint8_t priority_boost);
static void NT_MS_ABI stage1_mm_page_entire_driver(void);
static int32_t NT_MS_ABI stage1_rtl_init_unicode_string(void *destination,
                                                        const void *source);
static int32_t NT_MS_ABI stage1_rtl_create_security_descriptor(void *descriptor,
                                                               uint32_t revision);
static int32_t NT_MS_ABI stage1_rtl_set_owner_security_descriptor(
    void *descriptor, void *owner, uint32_t defaulted);
static int32_t NT_MS_ABI stage1_rtl_set_group_security_descriptor(
    void *descriptor, void *group, uint32_t defaulted);
static int32_t NT_MS_ABI stage1_rtl_set_dacl_security_descriptor(
    void *descriptor, uint32_t present, void *acl, uint32_t defaulted);
static int32_t NT_MS_ABI stage1_rtl_set_sacl_security_descriptor(
    void *descriptor, uint32_t present, void *acl, uint32_t defaulted);
static uint32_t NT_MS_ABI stage1_rtl_length_sid(const void *sid);
static int32_t NT_MS_ABI stage1_rtl_create_acl(void *acl, uint32_t length,
                                              uint32_t revision);
static int32_t NT_MS_ABI stage1_rtl_add_access_allowed_ace(
    void *acl, uint32_t revision, uint32_t access_mask, const void *sid);
static int32_t NT_MS_ABI stage1_rtl_add_mandatory_ace(
    void *acl, uint32_t revision, uint32_t ace_flags, const void *sid,
    uint8_t ace_type, uint32_t access_mask);
static int32_t NT_MS_ABI stage1_ob_set_security_object_by_pointer(
    void *object, uint32_t information, void *descriptor);
static void *NT_MS_ABI stage1_ex_allocate_pool2(uint32_t flags,
                                                uint64_t bytes, uint32_t tag);
static void NT_MS_ABI stage1_ex_free_pool_with_tag(void *ptr, uint32_t tag);
static int32_t NT_MS_ABI stage1_rtl_query_feature_configuration_change_stamp(void);
static int32_t NT_MS_ABI stage1_rtl_register_feature_configuration_change_notification(void);
static int32_t NT_MS_ABI stage1_rtl_query_feature_configuration(void);
static int32_t NT_MS_ABI stage1_rtl_register_feature_usage_provider(void);
static int32_t NT_MS_ABI stage1_rtl_unregister_feature_usage_provider(void);
static int32_t NT_MS_ABI stage1_rtl_unregister_feature_configuration_change_notification(void);
static int32_t NT_MS_ABI stage1_rtl_arm_feature_usage_provider_flush_notification(void);
static int32_t NT_MS_ABI stage1_rtl_record_feature_usage(void);
static int32_t NT_MS_ABI stage1_rtl_notify_feature_usage(void);

typedef struct {
    const char *name;
    uintptr_t address;
} stage1_import_t;

static const stage1_import_t stage1_imports[] = {
    {"IoCreateDevice", (uintptr_t)&stage1_io_create_device},
    {"IoDeleteDevice", (uintptr_t)&stage1_io_delete_device},
    {"IofCompleteRequest", (uintptr_t)&stage1_io_complete_request},
    {"MmPageEntireDriver", (uintptr_t)&stage1_mm_page_entire_driver},
    {"RtlInitUnicodeString", (uintptr_t)&stage1_rtl_init_unicode_string},
    {"RtlCreateSecurityDescriptor", (uintptr_t)&stage1_rtl_create_security_descriptor},
    {"RtlSetOwnerSecurityDescriptor", (uintptr_t)&stage1_rtl_set_owner_security_descriptor},
    {"RtlSetGroupSecurityDescriptor", (uintptr_t)&stage1_rtl_set_group_security_descriptor},
    {"RtlSetDaclSecurityDescriptor", (uintptr_t)&stage1_rtl_set_dacl_security_descriptor},
    {"RtlSetSaclSecurityDescriptor", (uintptr_t)&stage1_rtl_set_sacl_security_descriptor},
    {"RtlLengthSid", (uintptr_t)&stage1_rtl_length_sid},
    {"RtlCreateAcl", (uintptr_t)&stage1_rtl_create_acl},
    {"RtlAddAccessAllowedAce", (uintptr_t)&stage1_rtl_add_access_allowed_ace},
    {"RtlAddMandatoryAce", (uintptr_t)&stage1_rtl_add_mandatory_ace},
    {"ObSetSecurityObjectByPointer", (uintptr_t)&stage1_ob_set_security_object_by_pointer},
    {"ExAllocatePool2", (uintptr_t)&stage1_ex_allocate_pool2},
    {"ExFreePoolWithTag", (uintptr_t)&stage1_ex_free_pool_with_tag},
    {"RtlQueryFeatureConfigurationChangeStamp", (uintptr_t)&stage1_rtl_query_feature_configuration_change_stamp},
    {"RtlRegisterFeatureConfigurationChangeNotification", (uintptr_t)&stage1_rtl_register_feature_configuration_change_notification},
    {"RtlQueryFeatureConfiguration", (uintptr_t)&stage1_rtl_query_feature_configuration},
    {"RtlRegisterFeatureUsageProvider", (uintptr_t)&stage1_rtl_register_feature_usage_provider},
    {"RtlUnregisterFeatureUsageProvider", (uintptr_t)&stage1_rtl_unregister_feature_usage_provider},
    {"RtlUnregisterFeatureConfigurationChangeNotification", (uintptr_t)&stage1_rtl_unregister_feature_configuration_change_notification},
    {"RtlArmFeatureUsageProviderFlushNotification", (uintptr_t)&stage1_rtl_arm_feature_usage_provider_flush_notification},
    {"RtlRecordFeatureUsage", (uintptr_t)&stage1_rtl_record_feature_usage},
    {"RtlNotifyFeatureUsage", (uintptr_t)&stage1_rtl_notify_feature_usage},
    {"SeExports", (uintptr_t)stage1_se_exports_data},
};

static uint64_t stage1_import_lookup(const char *symbol) {
    if (!symbol) return 0;
    for (uint32_t i = 0; i < sizeof(stage1_imports) / sizeof(stage1_imports[0]);
         ++i)
        if (stage1_ascii_equal(symbol, stage1_imports[i].name))
            return (uint64_t)stage1_imports[i].address;
    return 0;
}

static int32_t NT_MS_ABI stage1_io_create_device(
    void *driver_object, uint32_t extension_size, void *device_name,
    uint32_t device_type, uint32_t characteristics, uint8_t exclusive,
    void **device_object_out) {
    if (device_object_out) *device_object_out = 0;
    if (!g_stage1.active || !g_stage1.driver_object ||
        driver_object != g_stage1.driver_object)
        return STAGE1_STATUS_INVALID_PARAMETER;
    if (!device_object_out)
        return STAGE1_STATUS_INVALID_PARAMETER;
    if (device_name) {
        const uint8_t *name = (const uint8_t *)device_name;
        uint16_t length = (uint16_t)(name[0] | ((uint16_t)name[1] << 8U));
        uint16_t maximum_length =
            (uint16_t)(name[2] | ((uint16_t)name[3] << 8U));
        uint64_t buffer = stage1_read_u64(name + 8U);
        if ((length & 1U) != 0U || (maximum_length & 1U) != 0U ||
            length > maximum_length ||
            (length && !stage1_range_readable(buffer, length)))
            return STAGE1_STATUS_INVALID_PARAMETER;
    }
    if (g_stage1.device_count >= STAGE1_MAX_DEVICES ||
        extension_size > STAGE1_MAX_DEVICE_EXTENSION)
        return STAGE1_STATUS_INSUFFICIENT_RESOURCES;
    uint64_t total = (uint64_t)STAGE1_DEVICE_OBJECT_SIZE + extension_size;
    if (total > UINT32_MAX || total > (uint64_t)SIZE_MAX)
        return STAGE1_STATUS_INSUFFICIENT_RESOURCES;
    uint8_t *device = (uint8_t *)kmalloc((size_t)total);
    if (!device) return STAGE1_STATUS_INSUFFICIENT_RESOURCES;
    memset(device, 0, (size_t)total);
    uint8_t *driver = (uint8_t *)driver_object;
    uint64_t old_head = stage1_read_u64(driver + 8U);
    if (old_head && !stage1_device_known((const uint8_t *)(uintptr_t)old_head)) {
        kfree(device);
        return STAGE1_STATUS_INVALID_PARAMETER;
    }
    stage1_write_u16(device, (uint16_t)STAGE1_IO_TYPE_DEVICE);
    stage1_write_u16(device + 2U, (uint16_t)STAGE1_DEVICE_OBJECT_SIZE);
    stage1_write_u64(device + 8U, (uint64_t)(uintptr_t)driver_object);
    stage1_write_u64(device + 16U, old_head);
    stage1_write_u32(device + 0x30U,
        STAGE1_DO_DEVICE_INITIALIZING |
        (exclusive ? STAGE1_DO_EXCLUSIVE : 0U));
    stage1_write_u32(device + 0x34U, characteristics);
    stage1_write_u64(device + 0x40U, extension_size
        ? (uint64_t)(uintptr_t)(device + STAGE1_DEVICE_OBJECT_SIZE) : 0U);
    stage1_write_u32(device + 0x48U, device_type);
    device[0x4CU] = 1U; /* StackSize */
    stage1_write_u64(driver + 8U, (uint64_t)(uintptr_t)device);
    g_stage1.devices[g_stage1.device_count++] = device;
    *device_object_out = device;
    return STAGE1_STATUS_SUCCESS;
}

static void NT_MS_ABI stage1_io_delete_device(void *device_object) {
    uint8_t *device = (uint8_t *)device_object;
    if (!g_stage1.active || !device || !g_stage1.driver_object) {
        g_stage1.fault = 1;
        return;
    }
    uint32_t index = g_stage1.device_count;
    for (uint32_t i = 0; i < g_stage1.device_count; ++i)
        if (g_stage1.devices[i] == device) {
            index = i;
            break;
        }
    if (index == g_stage1.device_count ||
        stage1_read_u64(device + 8U) !=
            (uint64_t)(uintptr_t)g_stage1.driver_object) {
        g_stage1.fault = 1;
        return;
    }
    uint8_t *driver = g_stage1.driver_object;
    uint64_t link = (uint64_t)(uintptr_t)(driver + 8U);
    uint64_t current = stage1_read_u64(driver + 8U);
    int unlinked = 0;
    for (uint32_t count = 0; count < STAGE1_MAX_DEVICES + 1U; ++count) {
        if (current == (uint64_t)(uintptr_t)device) {
            stage1_write_u64((uint8_t *)(uintptr_t)link,
                             stage1_read_u64(device + 16U));
            unlinked = 1;
            break;
        }
        if (!current ||
            !stage1_device_known((const uint8_t *)(uintptr_t)current))
            break;
        link = current + 16U;
        current = stage1_read_u64((const uint8_t *)(uintptr_t)current + 16U);
    }
    if (!unlinked) {
        g_stage1.fault = 1;
        return;
    }
    g_stage1.devices[index] =
        g_stage1.devices[g_stage1.device_count - 1U];
    g_stage1.device_count--;
    kfree(device);
}

static void NT_MS_ABI stage1_io_complete_request(void *irp,
                                                 uint8_t priority_boost) {
    (void)priority_boost;
    if (!g_stage1.active || !irp || irp != (void *)g_stage1.current_irp ||
        g_stage1.irp_completed) {
        g_stage1.fault = 1;
        return;
    }
    if (stage1_read_u32((const uint8_t *)irp + 0x30U) ==
        (uint32_t)STAGE1_STATUS_PENDING) {
        g_stage1.fault = 1;
        return;
    }
    g_stage1.irp_completed = 1;
}

static void NT_MS_ABI stage1_mm_page_entire_driver(void) {
}

static int32_t NT_MS_ABI stage1_rtl_query_feature_configuration_change_stamp(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_register_feature_configuration_change_notification(void) {
    return STAGE1_STATUS_NOT_SUPPORTED;
}

static int32_t NT_MS_ABI stage1_rtl_query_feature_configuration(void) {
    return STAGE1_STATUS_NOT_SUPPORTED;
}

static int32_t NT_MS_ABI stage1_rtl_register_feature_usage_provider(void) {
    return STAGE1_STATUS_NOT_SUPPORTED;
}

static int32_t NT_MS_ABI stage1_rtl_unregister_feature_usage_provider(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_unregister_feature_configuration_change_notification(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_arm_feature_usage_provider_flush_notification(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_record_feature_usage(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_notify_feature_usage(void) {
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_init_unicode_string(void *destination,
                                                        const void *source) {
    if (!destination) return STAGE1_STATUS_INVALID_PARAMETER;
    uint16_t length = 0;
    uint16_t maximum_length = 0;
    uint64_t buffer = 0;
    if (source) {
        uint64_t source_address = (uint64_t)(uintptr_t)source;
        uint64_t span = stage1_readable_span(source_address);
        if (span < 2U) {
            memset(destination, 0, 16U);
            return STAGE1_STATUS_INVALID_PARAMETER;
        }
        uint64_t limit = span;
        if (limit > STAGE1_UNICODE_MAX_BYTES) limit = STAGE1_UNICODE_MAX_BYTES;
        limit &= ~1ULL;
        const uint8_t *bytes = (const uint8_t *)source;
        uint64_t length_bytes = 0;
        while (length_bytes + 2U <= limit) {
            if (bytes[length_bytes] == 0U && bytes[length_bytes + 1U] == 0U)
                break;
            length_bytes += 2U;
        }
        length = (uint16_t)length_bytes;
        maximum_length =
            (uint16_t)(length_bytes + 2U <= 0xFFFFU ? length_bytes + 2U
                                                    : length_bytes);
        buffer = source_address;
    }
    uint8_t descriptor[16];
    memset(descriptor, 0, sizeof(descriptor));
    stage1_write_u16(descriptor, length);
    stage1_write_u16(descriptor + 2U, maximum_length);
    stage1_write_u64(descriptor + 8U, buffer);
    memcpy(destination, descriptor, sizeof(descriptor));
    return STAGE1_STATUS_SUCCESS;
}

static int stage1_read_security_descriptor(
    const void *address, uint8_t descriptor[STAGE1_SECURITY_DESCRIPTOR_SIZE],
    int require_absolute, int32_t *status_out) {
    if (!status_out || !descriptor) return -1;
    if (!address) {
        *status_out = STAGE1_STATUS_INVALID_PARAMETER;
        return 0;
    }
    memcpy(descriptor, address, STAGE1_SECURITY_DESCRIPTOR_SIZE);
    if (descriptor[0] != STAGE1_SECURITY_DESCRIPTOR_REVISION) {
        *status_out = STAGE1_STATUS_UNKNOWN_REVISION;
        return 0;
    }
    if (require_absolute &&
        (stage1_read_u16(descriptor + 2U) & STAGE1_SE_SELF_RELATIVE) != 0U) {
        *status_out = STAGE1_STATUS_INVALID_SECURITY_DESCR;
        return 0;
    }
    *status_out = STAGE1_STATUS_SUCCESS;
    return 0;
}

static int32_t NT_MS_ABI stage1_rtl_create_security_descriptor(
    void *descriptor, uint32_t revision) {
    if (!descriptor) return STAGE1_STATUS_INVALID_PARAMETER;
    if (revision != STAGE1_SECURITY_DESCRIPTOR_REVISION)
        return STAGE1_STATUS_UNKNOWN_REVISION;
    memset(descriptor, 0, STAGE1_SECURITY_DESCRIPTOR_SIZE);
    ((uint8_t *)descriptor)[0] = STAGE1_SECURITY_DESCRIPTOR_REVISION;
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_set_owner_security_descriptor(
    void *descriptor_address, void *owner, uint32_t defaulted) {
    uint8_t descriptor[STAGE1_SECURITY_DESCRIPTOR_SIZE];
    int32_t status = STAGE1_STATUS_SUCCESS;
    if (stage1_read_security_descriptor(descriptor_address, descriptor, 1,
                                        &status) != 0 ||
        status != STAGE1_STATUS_SUCCESS)
        return status;
    uint16_t control = stage1_read_u16(descriptor + 2U);
    control &= (uint16_t)~STAGE1_SE_OWNER_DEFAULTED;
    if (defaulted & 0xFFU) control |= STAGE1_SE_OWNER_DEFAULTED;
    stage1_write_u16(descriptor + 2U, control);
    stage1_write_u64(descriptor + 8U, (uint64_t)(uintptr_t)owner);
    memcpy(descriptor_address, descriptor, sizeof(descriptor));
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_set_group_security_descriptor(
    void *descriptor_address, void *group, uint32_t defaulted) {
    uint8_t descriptor[STAGE1_SECURITY_DESCRIPTOR_SIZE];
    int32_t status = STAGE1_STATUS_SUCCESS;
    if (stage1_read_security_descriptor(descriptor_address, descriptor, 1,
                                        &status) != 0 ||
        status != STAGE1_STATUS_SUCCESS)
        return status;
    uint16_t control = stage1_read_u16(descriptor + 2U);
    control &= (uint16_t)~STAGE1_SE_GROUP_DEFAULTED;
    if (defaulted & 0xFFU) control |= STAGE1_SE_GROUP_DEFAULTED;
    stage1_write_u16(descriptor + 2U, control);
    stage1_write_u64(descriptor + 16U, (uint64_t)(uintptr_t)group);
    memcpy(descriptor_address, descriptor, sizeof(descriptor));
    return STAGE1_STATUS_SUCCESS;
}

static int32_t stage1_set_acl_security_descriptor(
    void *descriptor_address, uint32_t present, void *acl,
    uint32_t defaulted, int sacl) {
    uint8_t descriptor[STAGE1_SECURITY_DESCRIPTOR_SIZE];
    int32_t status = STAGE1_STATUS_SUCCESS;
    if (stage1_read_security_descriptor(descriptor_address, descriptor, 1,
                                        &status) != 0 ||
        status != STAGE1_STATUS_SUCCESS)
        return status;
    uint16_t present_bit = sacl ? STAGE1_SE_SACL_PRESENT
                                : STAGE1_SE_DACL_PRESENT;
    uint16_t defaulted_bit = sacl ? STAGE1_SE_SACL_DEFAULTED
                                  : STAGE1_SE_DACL_DEFAULTED;
    uint32_t pointer_offset = sacl ? 24U : 32U;
    uint16_t control = stage1_read_u16(descriptor + 2U);
    control &= (uint16_t)~present_bit;
    control &= (uint16_t)~defaulted_bit;
    if (present & 0xFFU) control |= present_bit;
    if (defaulted & 0xFFU) control |= defaulted_bit;
    stage1_write_u16(descriptor + 2U, control);
    stage1_write_u64(descriptor + pointer_offset,
                     (present & 0xFFU) ? (uint64_t)(uintptr_t)acl : 0U);
    memcpy(descriptor_address, descriptor, sizeof(descriptor));
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_set_dacl_security_descriptor(
    void *descriptor, uint32_t present, void *acl, uint32_t defaulted) {
    return stage1_set_acl_security_descriptor(descriptor, present, acl,
                                              defaulted, 0);
}

static int32_t NT_MS_ABI stage1_rtl_set_sacl_security_descriptor(
    void *descriptor, uint32_t present, void *acl, uint32_t defaulted) {
    return stage1_set_acl_security_descriptor(descriptor, present, acl,
                                              defaulted, 1);
}

static uint32_t NT_MS_ABI stage1_rtl_length_sid(const void *sid) {
    uint8_t sid_copy[STAGE1_SID_MAX_SIZE];
    uint32_t length = 0;
    if (stage1_read_sid(sid, sid_copy, &length) != 0) return 0;
    return length;
}

static int32_t NT_MS_ABI stage1_rtl_create_acl(void *acl, uint32_t length,
                                              uint32_t revision) {
    if (!acl || length < STAGE1_ACL_HEADER_SIZE || length > UINT16_MAX ||
        (revision != STAGE1_ACL_REVISION && revision != STAGE1_ACL_REVISION_DS))
        return STAGE1_STATUS_INVALID_PARAMETER;
    if (!stage1_pool_find((uint64_t)(uintptr_t)acl, length))
        return STAGE1_STATUS_INVALID_PARAMETER;
    uint8_t header[STAGE1_ACL_HEADER_SIZE];
    memset(header, 0, sizeof(header));
    header[0] = (uint8_t)revision;
    stage1_write_u16(header + 2U, (uint16_t)length);
    memcpy(acl, header, sizeof(header));
    return STAGE1_STATUS_SUCCESS;
}

static int32_t stage1_acl_append_ace(void *acl, uint8_t ace_type,
                                     uint8_t ace_flags, uint32_t access_mask,
                                     const uint8_t *sid,
                                     uint32_t sid_length) {
    if (!acl || !sid || sid_length < STAGE1_SID_HEADER_SIZE ||
        sid_length > STAGE1_SID_MAX_SIZE)
        return STAGE1_STATUS_INVALID_PARAMETER;
    stage1_pool_allocation_t *allocation =
        stage1_pool_find((uint64_t)(uintptr_t)acl, STAGE1_ACL_HEADER_SIZE);
    if (!allocation) return STAGE1_STATUS_INVALID_ACL;
    uint8_t header[STAGE1_ACL_HEADER_SIZE];
    memcpy(header, acl, sizeof(header));
    uint8_t revision = header[0];
    uint16_t acl_size = stage1_read_u16(header + 2U);
    uint16_t ace_count = stage1_read_u16(header + 4U);
    if ((revision != STAGE1_ACL_REVISION && revision != STAGE1_ACL_REVISION_DS) ||
        acl_size < STAGE1_ACL_HEADER_SIZE || acl_size > allocation->size ||
        ace_count > (uint32_t)(acl_size - STAGE1_ACL_HEADER_SIZE) / 4U)
        return STAGE1_STATUS_INVALID_ACL;
    uint32_t used = STAGE1_ACL_HEADER_SIZE;
    const uint8_t *acl_bytes = (const uint8_t *)acl;
    for (uint32_t i = 0; i < ace_count; ++i) {
        if (acl_size - used < STAGE1_ACE_HEADER_SIZE)
            return STAGE1_STATUS_INVALID_ACL;
        uint16_t ace_size = stage1_read_u16(acl_bytes + used + 2U);
        if (ace_size < STAGE1_ACE_HEADER_SIZE || ace_size > acl_size - used)
            return STAGE1_STATUS_INVALID_ACL;
        used += ace_size;
    }
    uint32_t new_ace_size = STAGE1_ACE_HEADER_SIZE + sid_length;
    if (ace_count == UINT16_MAX || new_ace_size > UINT16_MAX ||
        new_ace_size > (uint32_t)acl_size - used)
        return STAGE1_STATUS_BUFFER_TOO_SMALL;
    uint8_t *destination = (uint8_t *)acl + used;
    destination[0] = ace_type;
    destination[1] = ace_flags;
    stage1_write_u16(destination + 2U, (uint16_t)new_ace_size);
    stage1_write_u32(destination + 4U, access_mask);
    memcpy(destination + 8U, sid, sid_length);
    stage1_write_u16(header + 4U, (uint16_t)(ace_count + 1U));
    memcpy(acl, header, sizeof(header));
    return STAGE1_STATUS_SUCCESS;
}

static int32_t NT_MS_ABI stage1_rtl_add_access_allowed_ace(
    void *acl, uint32_t revision, uint32_t access_mask, const void *sid) {
    if (revision != STAGE1_ACL_REVISION && revision != STAGE1_ACL_REVISION_DS)
        return STAGE1_STATUS_INVALID_PARAMETER;
    uint8_t sid_copy[STAGE1_SID_MAX_SIZE];
    uint32_t sid_length = 0;
    if (stage1_read_sid(sid, sid_copy, &sid_length) != 0)
        return STAGE1_STATUS_INVALID_SID;
    return stage1_acl_append_ace(acl, 0U, 0U, access_mask, sid_copy,
                                 sid_length);
}

static int32_t NT_MS_ABI stage1_rtl_add_mandatory_ace(
    void *acl, uint32_t revision, uint32_t ace_flags, const void *sid,
    uint8_t ace_type, uint32_t access_mask) {
    if (revision != STAGE1_ACL_REVISION && revision != STAGE1_ACL_REVISION_DS)
        return STAGE1_STATUS_INVALID_PARAMETER;
    uint8_t sid_copy[STAGE1_SID_MAX_SIZE];
    uint32_t sid_length = 0;
    if (stage1_read_sid(sid, sid_copy, &sid_length) != 0)
        return STAGE1_STATUS_INVALID_SID;
    return stage1_acl_append_ace(acl, ace_type, (uint8_t)ace_flags,
                                 access_mask, sid_copy, sid_length);
}

static int32_t NT_MS_ABI stage1_ob_set_security_object_by_pointer(
    void *object, uint32_t information, void *descriptor_address) {
    uint8_t descriptor[STAGE1_SECURITY_DESCRIPTOR_SIZE];
    int32_t status = STAGE1_STATUS_SUCCESS;
    if (!object || !descriptor_address ||
        (information & ~STAGE1_SECURITY_INFORMATION_SUPPORTED) != 0U)
        return STAGE1_STATUS_INVALID_PARAMETER;
    if (stage1_read_security_descriptor(descriptor_address, descriptor, 0,
                                        &status) != 0)
        return status;
    return status;
}

static void *NT_MS_ABI stage1_ex_allocate_pool2(uint32_t flags,
                                                uint64_t bytes, uint32_t tag) {
    if (!bytes || !tag || bytes > STAGE1_POOL_MAX_BYTES) return 0;
    uint32_t required = flags;
    if (required != STAGE1_POOL_FLAG_NON_PAGED &&
        required != STAGE1_POOL_FLAG_PAGED &&
        required != (STAGE1_POOL_FLAG_NON_PAGED | STAGE1_POOL_FLAG_UNINITIALIZED) &&
        required != (STAGE1_POOL_FLAG_PAGED | STAGE1_POOL_FLAG_UNINITIALIZED))
        return 0;
    uint8_t *allocation = (uint8_t *)kmalloc((size_t)bytes);
    if (!allocation) return 0;
    if (!(required & STAGE1_POOL_FLAG_UNINITIALIZED))
        memset(allocation, 0, (size_t)bytes);
    if (!stage1_pool_add(allocation, bytes, tag)) {
        kfree(allocation);
        return 0;
    }
    return allocation;
}

static void NT_MS_ABI stage1_ex_free_pool_with_tag(void *ptr, uint32_t tag) {
    if (!ptr) return;
    stage1_pool_allocation_t *allocation =
        stage1_pool_find((uint64_t)(uintptr_t)ptr, 1U);
    if (!allocation || (uint64_t)(uintptr_t)ptr !=
                           (uint64_t)(uintptr_t)allocation->ptr) {
        g_stage1.fault = 1;
        return;
    }
    if (tag != 0U && tag != allocation->tag) {
        g_stage1.fault = 1;
        return;
    }
    stage1_pool_remove(allocation);
    kfree(ptr);
}

typedef struct {
    uint64_t delta;
    uint32_t count;
} stage1_relocation_context_t;

typedef struct {
    uint32_t count;
} stage1_import_context_t;

static int stage1_relocation_visitor(void *opaque, uint32_t target_rva,
                                     uint16_t type) {
    stage1_relocation_context_t *context = opaque;
    if (!context || type != STAGE1_DIR64_TYPE ||
        (uint64_t)target_rva + 8U > g_stage1.image_size)
        return -1;
    uint8_t *target = g_stage1.image_base + target_rva;
    uint64_t value = stage1_read_u64(target);
    stage1_write_u64(target, value + context->delta);
    context->count++;
    return 0;
}

static int stage1_import_visitor(void *opaque, const char *module_name,
                                 const char *symbol_name, uint16_t ordinal,
                                 uint32_t iat_rva) {
    stage1_import_context_t *context = opaque;
    (void)ordinal;
    if (!context || !module_name || !symbol_name ||
        !stage1_kernel_module_name(module_name) ||
        (uint64_t)iat_rva + 8U > g_stage1.image_size ||
        (iat_rva & 7U) != 0U)
        return -1;
    uint64_t address = stage1_import_lookup(symbol_name);
    if (!address) return -1;
    stage1_write_u64(g_stage1.image_base + iat_rva, address);
    context->count++;
    return 0;
}

static int stage1_dispatch(uint8_t *irp, uint8_t *file_object,
                           uint8_t *driver_object, uint8_t *device_object,
                           uint32_t major_function, uint32_t control_code,
                           uint32_t input_bytes, uint32_t output_bytes,
                           uint8_t *system_buffer,
                           stage1_request_result_t *result) {
    if (!irp || !file_object || !driver_object || !device_object || !result)
        return -1;
    if (major_function != STAGE1_IRP_MJ_CREATE &&
        major_function != STAGE1_IRP_MJ_CLOSE &&
        major_function != STAGE1_IRP_MJ_READ &&
        major_function != STAGE1_IRP_MJ_WRITE &&
        major_function != STAGE1_IRP_MJ_QUERY_INFORMATION &&
        major_function != STAGE1_IRP_MJ_DEVICE_CONTROL)
        return -1;
    memset(irp, 0, STAGE1_IRP_SIZE + STAGE1_IO_STACK_SIZE);
    stage1_write_u16(irp, (uint16_t)STAGE1_IO_TYPE_IRP);
    stage1_write_u16(irp + 2U, (uint16_t)STAGE1_IRP_SIZE);
    stage1_write_u64(irp + 0x18U, (uint64_t)(uintptr_t)system_buffer);
    stage1_write_u64(irp + 0xB8U,
                     (uint64_t)(uintptr_t)(irp + STAGE1_IRP_SIZE));
    irp[0x42U] = 1U; /* StackCount */
    irp[0x43U] = 1U; /* CurrentLocation */
    uint8_t *stack = irp + STAGE1_IRP_SIZE;
    stack[0] = (uint8_t)major_function;
    stage1_write_u64(stack + 0x28U, (uint64_t)(uintptr_t)device_object);
    stage1_write_u64(stack + 0x30U, (uint64_t)(uintptr_t)file_object);
    if (major_function == STAGE1_IRP_MJ_DEVICE_CONTROL) {
        stage1_write_u32(stack + 0x08U, output_bytes);
        stage1_write_u32(stack + 0x10U, input_bytes);
        stage1_write_u32(stack + 0x18U, control_code);
    } else if (major_function == STAGE1_IRP_MJ_READ) {
        stage1_write_u32(stack + 0x08U, output_bytes);
    } else if (major_function == STAGE1_IRP_MJ_WRITE) {
        stage1_write_u32(stack + 0x08U, input_bytes);
    } else if (major_function == STAGE1_IRP_MJ_QUERY_INFORMATION) {
        stage1_write_u32(stack + 0x08U, output_bytes);
        stage1_write_u32(stack + 0x10U, control_code);
    }
    uint64_t callback_address = stage1_read_u64(
        driver_object + 0x70U +
        (uint64_t)major_function * 8U);
    if (!stage1_pointer_in_exec_section(callback_address)) return -1;
    stage1_driver_dispatch_fn callback =
        (stage1_driver_dispatch_fn)(uintptr_t)callback_address;
    g_stage1.current_irp = irp;
    g_stage1.irp_completed = 0;
    g_stage1.fault = 0;
    int32_t dispatch_status = callback(device_object, irp);
    if (g_stage1.fault || !g_stage1.irp_completed) return -1;
    g_stage1.current_irp = 0;
    result->dispatch_status = (uint32_t)dispatch_status;
    result->io_status = (int32_t)stage1_read_u32(irp + 0x30U);
    result->information = stage1_read_u64(irp + 0x38U);
    return 0;
}

int windows_sys_kernel_stage1_load(const void *file_image, uint64_t file_size) {
    static const char service_path[] =
        "\\Registry\\Machine\\System\\CurrentControlSet\\Services\\WdmIoctl";
    pe64_image_info_t info;
    uint8_t *image_base = 0;
    uint8_t *driver_object = 0;
    uint8_t *irp = 0;
    uint8_t *file_object = 0;
    uint8_t *system_buffer = 0;
    uint64_t pages = 0;
    uint64_t image_phys = 0;
    _Alignas(16) uint8_t xmm_state[512];
    int xmm_saved = 0;
    int rc = STAGE1_OK;

    if (g_stage1.active) return STAGE1_ERR_BUSY;
    if (!file_image || !file_size || file_size > STAGE1_IMAGE_MAX_BYTES)
        return STAGE1_ERR_ARGUMENT;
    memset(&g_stage1, 0, sizeof(g_stage1));
    if (pe64_inspect_image(file_image, file_size, &info) != 0)
        return STAGE1_ERR_PE;
    if (info.subsystem != PE64_SUBSYSTEM_NATIVE)
        return STAGE1_ERR_SUBSYSTEM;
    if (!(info.characteristics & STAGE1_IMAGE_FILE_EXECUTABLE) ||
        !info.entry_rva || info.entry_rva >= info.image_size ||
        !info.image_size || info.image_size > STAGE1_IMAGE_MAX_BYTES ||
        info.headers_size > info.image_size)
        return STAGE1_ERR_ENTRY;
    for (uint32_t i = 0; i < info.section_count; ++i) {
        const pe64_section_t *section = &info.sections[i];
        uint32_t size = section->virtual_size > section->raw_size
            ? section->virtual_size : section->raw_size;
        if (size && (uint64_t)section->virtual_address + size >
                        info.image_size)
            return STAGE1_ERR_SECTION;
        if ((section->characteristics & STAGE1_SECTION_WRITE) &&
            (section->characteristics & STAGE1_SECTION_EXECUTE))
            return STAGE1_ERR_WX;
    }

    pages = ((uint64_t)info.image_size + PAGE_SIZE - 1ULL) / PAGE_SIZE;
    image_phys = pmm_alloc_frames(pages);
    if (!image_phys) return STAGE1_ERR_ALLOC;
    if (vmm_map_kernel_module_range(STAGE1_KERNEL_IMAGE_BASE, image_phys,
                                    pages) != 0) {
        pmm_free_frames(image_phys, pages);
        return STAGE1_ERR_ALLOC;
    }
    image_base = (uint8_t *)(uintptr_t)STAGE1_KERNEL_IMAGE_BASE;
    g_stage1.active = 1;
    g_stage1.image_base = image_base;
    g_stage1.image_size = info.image_size;
    g_stage1.image_pages = pages;
    g_stage1.info = info;

    memset(image_base, 0, (size_t)(pages * PAGE_SIZE));
    memcpy(image_base, file_image, info.headers_size);
    for (uint32_t i = 0; i < info.section_count; ++i) {
        const pe64_section_t *section = &info.sections[i];
        if (section->raw_size)
            memcpy(image_base + section->virtual_address,
                   (const uint8_t *)file_image + section->raw_offset,
                   section->raw_size);
    }
    if (!stage1_pointer_in_exec_section(
            (uint64_t)(uintptr_t)image_base + info.entry_rva)) {
        rc = STAGE1_ERR_ENTRY;
        goto done;
    }

    stage1_relocation_context_t relocation = {
        .delta = (uint64_t)(uintptr_t)image_base - info.preferred_base,
        .count = 0U,
    };
    if (pe64_visit_relocations(file_image, file_size, &info,
                               stage1_relocation_visitor, &relocation) != 0) {
        rc = STAGE1_ERR_RELOCATION;
        goto done;
    }
    stage1_se_exports_prepare();
    stage1_import_context_t imports = {0};
    if (pe64_visit_imports(file_image, file_size, &info,
                           stage1_import_visitor, &imports) != 0 ||
        !imports.count) {
        rc = STAGE1_ERR_IMPORT;
        goto done;
    }
    if (stage1_initialize_security_cookie(image_base, info.image_size,
                                         &info) != 0) {
        rc = STAGE1_ERR_COOKIE;
        goto done;
    }

    for (uint64_t page = 0; page < pages; ++page) {
        uint64_t page_start = page * PAGE_SIZE;
        uint64_t page_end = page_start + PAGE_SIZE;
        int writable = 0;
        int executable = 0;
        for (uint32_t s = 0; s < info.section_count; ++s) {
            const pe64_section_t *section = &info.sections[s];
            uint32_t size = section->virtual_size > section->raw_size
                ? section->virtual_size : section->raw_size;
            uint64_t start = section->virtual_address;
            uint64_t end = start + size;
            if (size && start < page_end && end > page_start) {
                if (section->characteristics & STAGE1_SECTION_WRITE)
                    writable = 1;
                if (section->characteristics & STAGE1_SECTION_EXECUTE)
                    executable = 1;
            }
        }
        if (writable && executable) {
            rc = STAGE1_ERR_WX;
            goto done;
        }
        if (vmm_protect_kernel_module_range(
                (uint64_t)(uintptr_t)image_base + page_start, 1U,
                writable, executable) != 0) {
            kprintf("windows-sys-kernel-stage1: protect rejected page=%lu "
                    "virt=%lx writable=%d executable=%d\n",
                    (uint64_t)page,
                    (uint64_t)(uintptr_t)image_base + page_start,
                    writable, executable);
            rc = STAGE1_ERR_PROTECT;
            goto done;
        }
    }

    driver_object = (uint8_t *)kmalloc(STAGE1_DRIVER_OBJECT_SIZE);
    if (!driver_object) {
        rc = STAGE1_ERR_ALLOC;
        goto done;
    }
    memset(driver_object, 0, STAGE1_DRIVER_OBJECT_SIZE);
    stage1_write_u16(driver_object, (uint16_t)STAGE1_IO_TYPE_DRIVER);
    stage1_write_u16(driver_object + 2U,
                     (uint16_t)STAGE1_DRIVER_OBJECT_SIZE);
    stage1_write_u64(driver_object + 0x18U, (uint64_t)(uintptr_t)image_base);
    stage1_write_u64(driver_object + 0x20U, info.image_size);
    g_stage1.driver_object = driver_object;

    uint16_t registry_chars[STAGE1_SERVICE_PATH_MAX];
    uint32_t registry_length = 0;
    while (service_path[registry_length] &&
           registry_length + 1U < STAGE1_SERVICE_PATH_MAX) {
        registry_chars[registry_length] =
            (uint16_t)(uint8_t)service_path[registry_length];
        registry_length++;
    }
    registry_chars[registry_length] = 0U;
    uint8_t registry_path[16];
    memset(registry_path, 0, sizeof(registry_path));
    stage1_write_u16(registry_path, (uint16_t)(registry_length * 2U));
    stage1_write_u16(registry_path + 2U,
                     (uint16_t)(registry_length * 2U + 2U));
    stage1_write_u64(registry_path + 8U,
                     (uint64_t)(uintptr_t)registry_chars);

    stage1_driver_entry_fn entry =
        (stage1_driver_entry_fn)(uintptr_t)(image_base + info.entry_rva);
    stage1_fxsave(xmm_state);
    xmm_saved = 1;
    int32_t entry_status = entry(driver_object, registry_path);
    if (!STAGE1_NT_SUCCESS(entry_status)) {
        rc = STAGE1_ERR_ENTRY_STATUS;
        goto done;
    }

    uint8_t *device_object =
        (uint8_t *)(uintptr_t)stage1_read_u64(driver_object + 8U);
    if (!device_object || !stage1_device_known(device_object)) {
        rc = STAGE1_ERR_CALLBACKS;
        goto done;
    }
    for (uint32_t i = 0; i < g_stage1.device_count; ++i) {
        uint32_t flags = stage1_read_u32(g_stage1.devices[i] + 0x30U);
        stage1_write_u32(g_stage1.devices[i] + 0x30U,
                         flags & ~STAGE1_DO_DEVICE_INITIALIZING);
    }

    uint64_t unload_address = stage1_read_u64(driver_object + 0x68U);
    uint64_t create_address = stage1_read_u64(driver_object + 0x70U);
    uint64_t close_address = stage1_read_u64(driver_object + 0x80U);
    uint64_t read_address = stage1_read_u64(driver_object + 0x88U);
    uint64_t write_address = stage1_read_u64(driver_object + 0x90U);
    uint64_t query_address = stage1_read_u64(driver_object + 0x98U);
    uint64_t control_address = stage1_read_u64(driver_object + 0xE0U);
    if (!stage1_pointer_in_exec_section(unload_address) ||
        !stage1_pointer_in_exec_section(create_address) ||
        !stage1_pointer_in_exec_section(close_address) ||
        (read_address && !stage1_pointer_in_exec_section(read_address)) ||
        (write_address && !stage1_pointer_in_exec_section(write_address)) ||
        (query_address && !stage1_pointer_in_exec_section(query_address)) ||
        (control_address && !stage1_pointer_in_exec_section(control_address)) ||
        (!control_address &&
         !(read_address && write_address && query_address))) {
        rc = STAGE1_ERR_CALLBACKS;
        goto done;
    }

    irp = (uint8_t *)kmalloc(STAGE1_IRP_SIZE + STAGE1_IO_STACK_SIZE);
    file_object = (uint8_t *)kmalloc(STAGE1_FILE_OBJECT_SIZE);
    system_buffer = (uint8_t *)kmalloc(STAGE1_SYSTEM_BUFFER_BYTES);
    if (!irp || !file_object || !system_buffer) {
        rc = STAGE1_ERR_ALLOC;
        goto done;
    }
    memset(system_buffer, 0, STAGE1_SYSTEM_BUFFER_BYTES);
    memset(file_object, 0, STAGE1_FILE_OBJECT_SIZE);
    stage1_write_u16(file_object, (uint16_t)STAGE1_IO_TYPE_FILE);
    stage1_write_u16(file_object + 2U, (uint16_t)STAGE1_FILE_OBJECT_SIZE);
    stage1_write_u64(file_object + 8U, (uint64_t)(uintptr_t)device_object);

    stage1_request_result_t result;
    memset(&result, 0, sizeof(result));
    if (stage1_dispatch(irp, file_object, driver_object, device_object,
                        STAGE1_IRP_MJ_CREATE, 0U, 0U, 0U, 0,
                        &result) != 0 ||
        result.dispatch_status != (uint32_t)STAGE1_STATUS_SUCCESS ||
        result.io_status != STAGE1_STATUS_SUCCESS) {
        rc = STAGE1_ERR_DISPATCH;
        goto done;
    }

    if (control_address) {
        for (uint32_t i = 0; i < STAGE1_WDM_XOR_BYTES; ++i)
            system_buffer[i] = (uint8_t)(0x40U + i);
        memset(&result, 0, sizeof(result));
        if (stage1_dispatch(irp, file_object, driver_object, device_object,
                            STAGE1_IRP_MJ_DEVICE_CONTROL, STAGE1_IOCTL_WDM_XOR,
                            STAGE1_WDM_XOR_BYTES, STAGE1_WDM_XOR_BYTES,
                            system_buffer, &result) != 0 ||
            result.dispatch_status != (uint32_t)STAGE1_STATUS_SUCCESS ||
            result.io_status != STAGE1_STATUS_SUCCESS ||
            result.information != STAGE1_WDM_XOR_BYTES) {
            rc = STAGE1_ERR_DISPATCH;
            goto done;
        }
        for (uint32_t i = 0; i < STAGE1_WDM_XOR_BYTES; ++i)
            if (system_buffer[i] !=
                (uint8_t)((0x40U + i) ^ STAGE1_WDM_XOR_MASK)) {
                rc = STAGE1_ERR_IRP_RESULT;
                goto done;
            }

        for (uint32_t i = 0; i < STAGE1_WDM_XOR_BYTES; ++i)
            system_buffer[i] = (uint8_t)(0x60U + i);
        memset(&result, 0, sizeof(result));
        if (stage1_dispatch(irp, file_object, driver_object, device_object,
                            STAGE1_IRP_MJ_DEVICE_CONTROL,
                            STAGE1_IOCTL_WDM_UNKNOWN,
                            STAGE1_WDM_XOR_BYTES, STAGE1_WDM_XOR_BYTES,
                            system_buffer, &result) != 0 ||
            result.dispatch_status !=
                (uint32_t)STAGE1_STATUS_INVALID_DEVICE_REQUEST ||
            result.io_status != STAGE1_STATUS_INVALID_DEVICE_REQUEST ||
            result.information != 0U) {
            rc = STAGE1_ERR_IRP_RESULT;
            goto done;
        }
    }

    /* Stock Null.sys path: the dispatch routine handles CREATE/CLOSE,
     * READ (END_OF_FILE), WRITE (Information = length) and
     * QUERY_INFORMATION(FileStandardInformation, class 5). */
    if (read_address && write_address && query_address) {
        for (uint32_t i = 0; i < STAGE1_NULL_TEST_BYTES; ++i)
            system_buffer[i] = (uint8_t)(0x20U + i);
        memset(&result, 0, sizeof(result));
        if (stage1_dispatch(irp, file_object, driver_object, device_object,
                            STAGE1_IRP_MJ_WRITE, 0U,
                            STAGE1_NULL_TEST_BYTES, 0U, system_buffer,
                            &result) != 0 ||
            result.dispatch_status != (uint32_t)STAGE1_STATUS_SUCCESS ||
            result.io_status != STAGE1_STATUS_SUCCESS ||
            result.information != STAGE1_NULL_TEST_BYTES) {
            rc = STAGE1_ERR_IRP_RESULT;
            goto done;
        }

        memset(system_buffer, 0, STAGE1_SYSTEM_BUFFER_BYTES);
        memset(&result, 0, sizeof(result));
        if (stage1_dispatch(irp, file_object, driver_object, device_object,
                            STAGE1_IRP_MJ_READ, 0U, 0U,
                            STAGE1_NULL_TEST_BYTES, system_buffer,
                            &result) != 0 ||
            result.dispatch_status !=
                (uint32_t)STAGE1_STATUS_END_OF_FILE ||
            result.io_status != STAGE1_STATUS_END_OF_FILE ||
            result.information != 0U) {
            rc = STAGE1_ERR_IRP_RESULT;
            goto done;
        }

        memset(system_buffer, 0, STAGE1_SYSTEM_BUFFER_BYTES);
        memset(&result, 0, sizeof(result));
        if (stage1_dispatch(irp, file_object, driver_object, device_object,
                            STAGE1_IRP_MJ_QUERY_INFORMATION,
                            STAGE1_NULL_STANDARD_INFO_CLASS, 0U,
                            STAGE1_NULL_STANDARD_INFO_BYTES, system_buffer,
                            &result) != 0 ||
            result.dispatch_status != (uint32_t)STAGE1_STATUS_SUCCESS ||
            result.io_status != STAGE1_STATUS_SUCCESS ||
            result.information != STAGE1_NULL_STANDARD_INFO_BYTES ||
            stage1_read_u64(system_buffer) != 0U ||
            stage1_read_u64(system_buffer + 8U) != 0U ||
            stage1_read_u32(system_buffer + 16U) != 1U ||
            stage1_read_u16(system_buffer + 20U) != 0U) {
            rc = STAGE1_ERR_IRP_RESULT;
            goto done;
        }
    }

    memset(&result, 0, sizeof(result));
    if (stage1_dispatch(irp, file_object, driver_object, device_object,
                        STAGE1_IRP_MJ_CLOSE, 0U, 0U, 0U, 0,
                        &result) != 0 ||
        result.dispatch_status != (uint32_t)STAGE1_STATUS_SUCCESS ||
        result.io_status != STAGE1_STATUS_SUCCESS) {
        rc = STAGE1_ERR_DISPATCH;
        goto done;
    }

    stage1_driver_unload_fn unload =
        (stage1_driver_unload_fn)(uintptr_t)unload_address;
    unload(driver_object);
    if (g_stage1.fault || g_stage1.device_count != 0U ||
        g_stage1.pool_count != 0U ||
        stage1_read_u64(driver_object + 8U) != 0U) {
        rc = STAGE1_ERR_UNLOAD;
        goto done;
    }
    rc = STAGE1_OK;

done:
    if (xmm_saved) {
        stage1_fxrstor(xmm_state);
        xmm_saved = 0;
    }
    g_stage1.active = 0;
    for (uint32_t i = 0; i < g_stage1.device_count; ++i)
        kfree(g_stage1.devices[i]);
    for (uint32_t i = 0; i < g_stage1.pool_count; ++i)
        kfree(g_stage1.pool[i].ptr);
    if (system_buffer) kfree(system_buffer);
    if (file_object) kfree(file_object);
    if (irp) kfree(irp);
    if (driver_object) kfree(driver_object);
    if (image_base) {
        if (vmm_unmap_kernel_module_range(
                (uint64_t)(uintptr_t)image_base, pages) == 0)
            pmm_free_frames(image_phys, pages);
        else if (rc == STAGE1_OK)
            rc = STAGE1_ERR_UNMAP;
    }
    memset(&g_stage1, 0, sizeof(g_stage1));
    return rc;
}

void windows_sys_kernel_stage1_boot_selftest(void) {
    static const char *const tags[] = {
        "windows-sys:null",
        "windows-sys:wdm-ioctl",
    };
    const char *image = 0;
    uint64_t image_size = 0;
    const char *selected_tag = 0;
    for (uint32_t i = 0; i < sizeof(tags) / sizeof(tags[0]); ++i) {
        if (boot_module_find(tags[i], &image, &image_size) == 0) {
            selected_tag = tags[i];
            break;
        }
    }
    if (!selected_tag) return;
    int rc = windows_sys_kernel_stage1_load(image, image_size);
    if (rc != STAGE1_OK) {
        kprintf("windows-sys-kernel-stage1: FAIL code=%d\n", rc);
    } else if (stage1_ascii_equal(selected_tag, "windows-sys:null")) {
        kprintf("windows-sys-kernel-stage1: PASS ring0 stock Null.sys "
                "DriverEntry/DRIVER_OBJECT/CREATE/WRITE/READ/"
                "QUERY_INFORMATION/CLOSE/DriverUnload\n");
    } else {
        kprintf("windows-sys-kernel-stage1: PASS ring0 PE32+ DriverEntry/"
                "DRIVER_OBJECT/CREATE/DEVICE_CONTROL/CLOSE/DriverUnload\n");
    }
}
