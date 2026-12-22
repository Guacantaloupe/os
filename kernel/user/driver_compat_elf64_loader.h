#ifndef OS_USER_DRIVER_COMPAT_ELF64_LOADER_H
#define OS_USER_DRIVER_COMPAT_ELF64_LOADER_H

#include <stdint.h>
#include "driver_compat_dbt.h"

#define DRIVER_COMPAT_ELF64_MAX_SECTIONS 1024U
#define DRIVER_COMPAT_ELF64_FILE_MAX (64U * 1024U * 1024U)
#define DRIVER_COMPAT_ELF64_SYMBOL_MAX (1U << 18)
#define DRIVER_COMPAT_ELF64_RELOCATION_MAX (1U << 18)
#define DRIVER_COMPAT_ELF64_IMPORT_MAX DRIVER_COMPAT_X64_HOSTCALL_MAX
#define DRIVER_COMPAT_ELF64_VERSION_MAX DRIVER_COMPAT_X64_HOSTCALL_MAX
#define DRIVER_COMPAT_ELF64_SYMBOL_NAME_MAX 256U
#define DRIVER_COMPAT_ELF64_VERMAGIC_MAX 256U
#define DRIVER_COMPAT_ELF64_IMPORT_NAMESPACE_MAX 64U
#define DRIVER_COMPAT_ELF64_NAMESPACE_NAME_MAX 128U
#define DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX 64U
#define DRIVER_COMPAT_ELF64_EXPORT_MAX 64U
#define DRIVER_COMPAT_ELF64_ENTRY_ABSENT UINT32_MAX

/* Resolver results: 0 means resolved, RESOLVE_ABSENT means the symbol is
 * genuinely absent from the target ABI, and negative values mean denial or
 * unsupported ABI. Do not report policy rejection as ABSENT. */
#define DRIVER_COMPAT_ELF64_RESOLVE_ABSENT 1

typedef struct {
    const char *name;
    uint32_t name_length;
} driver_compat_elf64_string_view_t;

typedef struct {
    uint32_t gpl_compatible;
    uint32_t imported_namespace_count;
    /* Exact .modinfo version= value, when the module records one. */
    const char *module_version;
    uint32_t module_version_length;
    uint32_t has_module_version;
    uint32_t reserved;
    driver_compat_elf64_string_view_t
        imported_namespaces[DRIVER_COMPAT_ELF64_IMPORT_NAMESPACE_MAX];
} driver_compat_elf64_module_metadata_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t symbol_type;
    uint32_t guest_offset;
    uint32_t symbol_size;
    uint32_t reserved;
} driver_compat_elf64_export_t;

/* Return 0 and a valid shim ID when resolved, RESOLVE_ABSENT only when the
 * target ABI has no provider for this name, or a negative error for denied/
 * unsupported imports. The loader uses ABSENT only for weak ELF imports. */
typedef int (*driver_compat_elf64_import_resolver_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *shim_id);

/* The per-CPU and kernel-data resolvers use the same result convention:
 * 0 resolves the requested ABI object, RESOLVE_ABSENT means no provider exists
 * in the target ABI, and negative values reject/deny the reference. */
typedef int (*driver_compat_elf64_percpu_resolver_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *percpu_offset);

#define DRIVER_COMPAT_ELF64_KERNEL_DATA_PAGE_OFFSET_BASE 0U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_VMEMMAP_BASE 1U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_SYSTEM_PERCPU_WQ 2U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_JIFFIES 3U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_PHYS_BASE 4U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_RANDOM_KMALLOC_SEED 5U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_KMALLOC_CACHES 6U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_SYSTEM_STATE 7U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_INT 8U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_OPS_UINT 9U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_PARAM_ARRAY_OPS 10U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_HUGETLB_STATIC_KEY 11U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_DEVMAP_STATIC_KEY 12U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_CTYPE 13U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK 14U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS 15U
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT 16U
/* Ubuntu 6.8 x86-64 uses CONFIG_NR_CPUS=8192. */
#define DRIVER_COMPAT_ELF64_CPU_MASK_BYTES (8192U / 8U)
#define DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES 16U
#define DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS 14U
#define DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE 16U
/* Group-only kernel-data resolver result: value_out is the address of a
 * profile-validated shared STT_OBJECT mapping, not a local data-slot index. */
#define DRIVER_COMPAT_ELF64_KERNEL_DATA_SHARED_ADDRESS UINT32_MAX

typedef int (*driver_compat_elf64_kernel_data_resolver_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *slot_out, uint64_t *value_out);

typedef int (*driver_compat_elf64_symbol_crc_validator_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    uint32_t module_crc);

/* Optional module-group filter. Return 1 to retain the defined symbol in
 * image_info->exports, 0 to ignore it, or -1 to reject the module. */
typedef int (*driver_compat_elf64_export_filter_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length);

/* Optional shared-image linker. Symbol types use the ELF STT values. Return
 * 0 for an authorized provider, 1 when no provider exists, or a negative value
 * to deny the import. The resolver must enforce provider type, namespace and
 * license policy. Versioned imports still pass the CRC validator. */
typedef int (*driver_compat_elf64_link_symbol_resolver_t)(
    void *context, const char *symbol_name, uint32_t symbol_name_length,
    uint32_t symbol_type,
    const driver_compat_elf64_module_metadata_t *module_metadata,
    uint32_t *guest_address_out);

typedef struct {
    uint32_t guest_base;
    /* Offset of this module's per-CPU template in the common GS area.
     * Kernel-wide per-CPU imports retain their profile-defined offsets. */
    uint32_t percpu_base;
    driver_compat_elf64_link_symbol_resolver_t resolve_symbol;
    void *context;
} driver_compat_elf64_link_options_t;

/* A helper thunk is emitted when the corresponding imported thunk is used. */
typedef struct {
    uint32_t imported_id;
    uint32_t helper_id;
} driver_compat_elf64_hostcall_dependency_t;

typedef struct {
    uint32_t code_size;
    uint32_t readonly_data_size;
    uint32_t data_size;
    uint32_t init_offset;
    uint32_t exit_offset;
    uint32_t hostcall_thunk_start;
    uint32_t hostcall_count;
    uint32_t hostcall_ids[DRIVER_COMPAT_ELF64_IMPORT_MAX];
    /* Guest data offset and size of the GS_BASE-relative per-CPU image. */
    uint32_t percpu_offset;
    uint32_t percpu_size;
    /* Module-owned subrange of the per-CPU template, relative to data_output.
     * Kernel-wide per-CPU storage precedes this range and is shared by modules. */
    uint32_t module_percpu_offset;
    uint32_t module_percpu_size;
    uint32_t module_percpu_alignment;
    /* Read-only guest data offsets for resolved kernel data slots. */
    uint32_t kernel_data_slot_offsets[
        DRIVER_COMPAT_ELF64_KERNEL_DATA_SLOT_COUNT];
    /* Exact .modinfo version= value; zero length when absent. */
    char module_version[DRIVER_COMPAT_ELF64_MODULE_VERSION_MAX];
    uint32_t module_version_length;
    uint32_t export_count;
    uint32_t reserved;
    /* Filtered defined global/weak symbols. Names point into the input ELF
     * image and remain valid only while that image is mapped. */
    driver_compat_elf64_export_t exports[DRIVER_COMPAT_ELF64_EXPORT_MAX];
} driver_compat_elf64_image_info_t;

/* Lay out and relocate a bounded Linux x86-64 ELF64 ET_REL module. The
 * caller supplies an exact target vermagic and policy-controlled resolvers
 * for function imports, explicitly profiled per-CPU imports, and the fixed
 * kernel layout data slots declared above. The
 * function resolver returns a stable ABI shim ID, never a code or host
 * address; each imported function is redirected to a DBT hostcall thunk.
 * The per-CPU resolver returns a guest GS-relative offset from the exact
 * target kernel's per-CPU profile. The kernel-data resolver may resolve only
 * the two declared layout slots, which the loader copies into guest
 * read-only data; every other data import remains rejected.
 * With a `modversions` vermagic token, the loader also requires basic or
 * extended module version sections and validates the CRC for each actual
 * imported symbol plus the required `module_layout` compatibility record.
 * The resolver receives module metadata so it can enforce GPL-only and
 * namespace policy for actual imports. It must be
 * deterministic and side-effect-free because relocations can repeat a
 * symbol. Unsupported section or relocation types fail closed. Code/data
 * buffers must not overlap input or one another. */
int driver_compat_elf64_load_linux_x86_64(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Filtered variant used by a coordinated module group. Only named, defined
 * global/weak exports accepted by export_filter are returned in image_info. */
int driver_compat_elf64_load_linux_x86_64_filtered(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context,
    void *resolver_context, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Relocate one module into a shared guest image. Output buffers and image
 * metadata remain module-relative. Place code at guest_base and data directly
 * after code_size in the final image. The caller owns image composition,
 * executable permissions, per-CPU template placement, thunk routing, and
 * provider lifetime. The base must
 * satisfy every allocated section's alignment. No guest is started here. */
int driver_compat_elf64_link_linux_x86_64(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter, void *export_filter_context,
    void *resolver_context, const driver_compat_elf64_link_options_t *link,
    uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Shared-image variant with the same ABI helper thunks as the single-module
 * loader. Helper IDs must be authorized by the eventual hostcall dispatcher. */
int driver_compat_elf64_link_linux_x86_64_with_helpers(
    const uint8_t *file, uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter, void *export_filter_context,
    void *resolver_context, const driver_compat_elf64_link_options_t *link,
    const driver_compat_elf64_hostcall_dependency_t *dependencies,
    uint32_t dependency_count, uint8_t *code_output, uint32_t code_capacity,
    uint8_t *data_output, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* Rewrite a linked module's import thunks to jump to the canonical DBT thunk
 * block appended by driver_compat_x64_init_mapped(). broker_guest_base must
 * equal that mapped image's size and broker_ids must be passed in the same
 * order to the DBT initializer. All thunks are validated before any write. */
int driver_compat_elf64_link_hostcall_thunks(
    uint8_t *code, uint32_t code_capacity, uint32_t module_guest_base,
    const driver_compat_elf64_image_info_t *image_info,
    uint32_t broker_guest_base, const uint32_t *broker_ids, uint32_t broker_count);

/* Parse, relocate, copy into a protected DBT guest, and validate every guest
 * instruction and static branch before returning a READY instance. The input
 * file pointer is read-only and used only during this call; after success, the
 * caller may unmap its source image capability. A module's exact .data..percpu
 * section gets its own guest-local template and GS_BASE; kernel-global per-CPU
 * imports require an exact profile-derived layout. Initialize the destination
 * with DRIVER_COMPAT_X64_INSTANCE_INIT and keep it quiescent. Scratch buffers
 * are erased after a successful copy. The caller still owns the ABI/import
 * policy and must not start without matching shims. */
int driver_compat_elf64_load_linux_x86_64_instance(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    void *resolver_context, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

int driver_compat_elf64_load_linux_x86_64_instance_filtered(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context,
    void *resolver_context, uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info);

/* A helper thunk is emitted when the corresponding imported thunk is used.
 * Helpers are supplied by the ABI personality and have no ELF symbol. */
int driver_compat_elf64_load_linux_x86_64_instance_with_helpers(
    driver_compat_x64_instance_t *instance, const uint8_t *file,
    uint64_t file_size, const char *expected_vermagic,
    driver_compat_elf64_import_resolver_t resolve_import,
    driver_compat_elf64_percpu_resolver_t resolve_percpu,
    driver_compat_elf64_kernel_data_resolver_t resolve_kernel_data,
    uint32_t kernel_percpu_size,
    driver_compat_elf64_symbol_crc_validator_t validate_symbol_crc,
    driver_compat_elf64_export_filter_t export_filter,
    void *export_filter_context, void *resolver_context,
    uint8_t *code_scratch, uint32_t code_capacity,
    uint8_t *data_scratch, uint32_t data_capacity,
    driver_compat_elf64_image_info_t *image_info,
    const driver_compat_elf64_hostcall_dependency_t *dependencies,
    uint32_t dependency_count);

#endif
