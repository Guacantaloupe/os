#ifndef OS_USER_DRIVER_COMPAT_WINDOWS_PE_H
#define OS_USER_DRIVER_COMPAT_WINDOWS_PE_H

#include <stdint.h>

#include "driver_compat_dbt.h"

#define DRIVER_COMPAT_WINDOWS_MAJOR_FUNCTION_COUNT 28U

/* A resolver may return a shim ID with this bit to request a synthetic
 * writable-free data symbol instead of a hostcall thunk. The low bits select
 * a bounded slot in the host-backed guest data area installed by the module
 * runner. This is intentionally separate from ordinary function shims. */
#define DRIVER_COMPAT_WINDOWS_IMPORT_DATA_FLAG 0x80000000U
#define DRIVER_COMPAT_WINDOWS_IMPORT_DATA_INDEX_MASK 0x00FFFFFFU
#define DRIVER_COMPAT_WINDOWS_DATA_IMPORT_MAX 16U
#define DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE 0x0000000180000000ULL
#define DRIVER_COMPAT_WINDOWS_DATA_GUEST_STRIDE 0x0000000000001000ULL

/* The resolver is the NT ABI profile's import allowlist. It must return a
 * stable DBT shim ID for every permitted import and fail closed otherwise. */
typedef int (*driver_compat_windows_import_resolver_t)(
    void *context, const char *module_name, const char *symbol_name,
    uint16_t ordinal, int by_ordinal, uint32_t *shim_id_out);

/* Trusted host-side record of guest offsets passed to DriverEntry. These are
 * offsets in the private DBT image, never host virtual addresses. */
typedef struct {
    uint64_t driver_object;
    uint64_t driver_extension;
    uint64_t registry_path;
    uint64_t hardware_database;
    uint64_t driver_entry;
} driver_compat_windows_entry_context_t;

/* Result collected after DriverEntry returns to the synthetic guest sentinel.
 * Callback values are guest offsets; null entries remain zero. */
typedef struct {
    int32_t ntstatus;
    uint32_t reserved;
    uint64_t add_device;
    uint64_t unload;
    uint64_t major_function[DRIVER_COMPAT_WINDOWS_MAJOR_FUNCTION_COUNT];
} driver_compat_windows_driver_entry_result_t;

/* Prepare one original AMD64 Native-subsystem PE driver for a per-driver DBT
 * guest. This maps headers/sections into a caller-owned RVA image, rebases
 * DIR64 pointers to guest RVA space, resolves imports only through the
 * allowlist callback, and emits executable ranges, memory permissions,
 * deduplicated hostcall IDs, and the DriverEntry RVA. It does not execute the
 * driver or provide NT kernel semantics. */
int driver_compat_windows_pe_prepare(
    const void *file_image, uint64_t file_size,
    uint8_t *mapped_image, uint32_t mapped_image_capacity,
    driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_capacity, uint32_t *code_range_count_out,
    driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_capacity, uint32_t *memory_region_count_out,
    uint32_t *hostcall_ids, uint32_t hostcall_capacity,
    uint32_t *hostcall_count_out, uint32_t *entry_rva_out,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context);

/* End-to-end image preparation into one isolated DBT instance. The instance
 * must be initialized and quiescent; an existing READY/HALTED/FAULTED image
 * is wiped before replacement. The image is rebased into guest RVA space and
 * left READY at DriverEntry; caller-owned storage remains caller-owned. */
int driver_compat_windows_pe_load(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size,
    uint64_t hostcall_profile_id,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context, uint32_t *entry_rva_out);

/* Same as driver_compat_windows_pe_load, plus deduplicating a small fixed
 * caller-supplied list of optional shim_ids into hostcall_ids before guest
 * initialization so each receives a verified guest hostcall thunk even when
 * not statically imported. Uses only per-call local metadata. */
int driver_compat_windows_pe_load_ex(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const void *file_image, uint64_t file_size,
    uint64_t hostcall_profile_id,
    driver_compat_windows_import_resolver_t import_resolver,
    void *resolver_context, uint32_t *entry_rva_out,
    const uint32_t *prealloc_shim_ids, uint32_t prealloc_shim_count);

/* Initialize an AMD64 PE load-config security cookie before guest entry.
 * `cookie` must come from the kernel CSPRNG; the helper applies the MSVC x64
 * 48-bit cookie representation and rejects zero/default results. Images
 * without this field return 0 unchanged; a seeded cookie returns 1. */
int driver_compat_windows_pe_initialize_security_cookie(
    driver_compat_x64_instance_t *instance, const void *file_image,
    uint64_t file_size, uint64_t cookie);

/* Construct bounded guest-owned x64 DRIVER_OBJECT, DRIVER_EXTENSION,
 * UNICODE_STRING and path data from a UTF-16 service name, then invoke the
 * verified DriverEntry using the Windows x64 ABI. The instance must be READY
 * with a mapped image and the entry RVA returned by driver_compat_windows_pe_load.
 * The context output contains guest offsets for later trusted inspection. */
int driver_compat_windows_pe_start_driver_entry(
    driver_compat_x64_instance_t *instance, uint32_t entry_rva,
    const uint16_t *service_name, uint32_t service_name_chars,
    uint64_t fuel, driver_compat_windows_entry_context_t *context_out);

/* Collect DriverEntry's NTSTATUS and installed callback pointers only after
 * the guest is HALTED. Non-null callbacks must resolve to verified guest code
 * boundaries before they are returned to the trusted manager. */
int driver_compat_windows_pe_collect_driver_entry(
    const driver_compat_x64_instance_t *instance,
    const driver_compat_windows_entry_context_t *entry_context,
    driver_compat_windows_driver_entry_result_t *result_out);

#endif
