#ifndef OS_USER_DRIVER_COMPAT_LINUX_GROUP_H
#define OS_USER_DRIVER_COMPAT_LINUX_GROUP_H

/*
 * Linux .ko module groups are disabled.
 *
 * The existing design gives every member its own external_guest_memory
 * region, while group_export_dispatch forwards raw guest pointers and structs
 * between those regions.  Linux kernel modules share one address space, so
 * those arguments are not valid in the callee.  The single shared
 * driver_compat_linux_runner_context_t is also keyed by guest addresses
 * (PCI/MMIO/DMA/work/locks/pages) without a member owner, so multiple guest
 * instances collide and teardown cannot attribute state safely.
 *
 * Do not enable this header from the runner or packager until a real shared
 * guest VM, per-member ownership/accounting, and pointer translation exist and
 * are validated.  The group API below remains for the future implementation
 * only; driver_compat_linux_group_prepare() fails closed.
 */
#define DRIVER_COMPAT_LINUX_GROUP_SUPPORTED 0U
#if defined(OS_LINUX_DRIVER_GROUP)
#error "Linux .ko module groups are disabled: shared guest address-space and ownership-scoped accounting are not implemented"
#endif

#include <stdint.h>
#include "driver_compat_linux_shims.h"

#define DRIVER_COMPAT_LINUX_GROUP_PROFILE_ABI_VERSION 2U
#define DRIVER_COMPAT_LINUX_GROUP_MODULE_MAX 4U
#define DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX \
    DRIVER_COMPAT_LINUX_GROUP_SHIM_ID_MAX
#define DRIVER_COMPAT_LINUX_GROUP_ROLE_MAX 32U
#define DRIVER_COMPAT_LINUX_GROUP_VERSION_MAX 64U
#define DRIVER_COMPAT_LINUX_GROUP_NAME_MAX 64U
#define DRIVER_COMPAT_LINUX_GROUP_NAMESPACE_MAX 64U
#define DRIVER_COMPAT_LINUX_GROUP_MEMORY_BASE 0x900000000ULL
#define DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_MAX 32U
#define DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_PAGES 4096U
#define DRIVER_COMPAT_LINUX_GROUP_MAX_TOTAL_PAGES 32768U
#define DRIVER_COMPAT_LINUX_GROUP_CALLBACK_MAX_DEPTH 8U
#define DRIVER_COMPAT_LINUX_GROUP_EXPORT_GPL_ONLY 0x1U
#define DRIVER_COMPAT_LINUX_GROUP_MODULE_REQUIRED 0x1U
#define DRIVER_COMPAT_LINUX_GROUP_SYMBOL_OBJECT 1U
#define DRIVER_COMPAT_LINUX_GROUP_SYMBOL_FUNCTION 2U
#define DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_GUEST_BASE 0x20000000ULL
#define DRIVER_COMPAT_LINUX_GROUP_SHARED_DATA_MAX_BYTES (16U * 1024U * 1024U)

typedef struct {
    const char *role;
    uint32_t role_length;
    uint64_t offset;
    uint64_t size;
    uint32_t image_capacity;
    uint32_t flags;
    const char *expected_version;
    uint32_t expected_version_length;
    uint32_t reserved;
} driver_compat_linux_group_module_profile_t;

typedef struct {
    const char *name;
    uint32_t name_length;
    uint32_t provider_index;
    uint32_t crc;
    uint32_t flags;
    const char *name_space;
    uint32_t namespace_length;
    uint32_t symbol_type;
    uint32_t symbol_size;
    uint32_t shared_data_alignment;
    uint32_t shared_data_offset;
    uint32_t shared_data_permissions;
} driver_compat_linux_group_export_profile_t;

typedef struct {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t group_id;
    const driver_compat_linux_group_module_profile_t *modules;
    uint32_t module_count;
    uint32_t reserved;
    const driver_compat_linux_group_export_profile_t *exports;
    uint32_t export_count;
    uint32_t reserved2;
} driver_compat_linux_group_profile_t;

typedef struct driver_compat_linux_group_export {
    const char *name;
    uint32_t name_length;
    uint32_t provider_index;
    uint32_t crc;
    uint32_t flags;
    const char *name_space;
    uint32_t namespace_length;
    uint32_t shim_id;
    uint32_t guest_offset;
    uint32_t symbol_type;
    uint32_t resolved;
    uint32_t symbol_size;
    uint32_t shared_data_alignment;
    uint32_t shared_data_offset;
    uint32_t shared_data_permissions;
    uint32_t reserved;
    uint64_t shared_guest_address;
} driver_compat_linux_group_export_t;

typedef struct {
    uint64_t virtual_base;
    uint32_t cap_handle;
    uint32_t pages;
    uint32_t mapped;
    uint32_t reserved;
} driver_compat_linux_group_segment_t;

typedef enum {
    DRIVER_COMPAT_LINUX_GROUP_EMPTY = 0,
    DRIVER_COMPAT_LINUX_GROUP_LOADING,
    DRIVER_COMPAT_LINUX_GROUP_LOADED,
    DRIVER_COMPAT_LINUX_GROUP_INITIALIZING,
    DRIVER_COMPAT_LINUX_GROUP_ACTIVE,
    DRIVER_COMPAT_LINUX_GROUP_STOPPING,
    DRIVER_COMPAT_LINUX_GROUP_STOPPED,
    DRIVER_COMPAT_LINUX_GROUP_FAILED,
} driver_compat_linux_group_state_t;

typedef driver_compat_linux_module_step_result_t
(*driver_compat_linux_group_step_fn_t)(
    void *context, driver_compat_linux_module_t *module);

typedef struct {
    driver_compat_x64_instance_t instance;
    driver_compat_linux_module_t module;
    const driver_compat_linux_group_module_profile_t *profile;
    uint8_t *guest_memory;
    uint32_t guest_memory_capacity;
    uint8_t *instruction_boundaries;
    uint32_t instruction_boundary_capacity;
    uint32_t image_capacity;
    uint32_t loaded;
    uint32_t reserved;
} driver_compat_linux_group_member_t;

typedef struct {
    uint32_t state;
    uint32_t callback_depth;
    uint32_t loaded_count;
    uint32_t initialized_count;
    uint32_t failed_index;
    uint32_t reserved;
    const driver_compat_linux_group_profile_t *profile;
    driver_compat_linux_shim_binding_t *binding;
    driver_compat_linux_runner_context_t *runner;
    const uint8_t *bundle;
    uint64_t bundle_size;
    uint32_t guest_memory_broker_cap;
    uint32_t guest_heap_size;
    uint32_t segment_count;
    uint32_t reserved2;
    driver_compat_linux_group_segment_t
        segments[DRIVER_COMPAT_LINUX_GROUP_MEMORY_SEGMENT_MAX];
    driver_compat_linux_group_member_t
        members[DRIVER_COMPAT_LINUX_GROUP_MODULE_MAX];
    driver_compat_linux_group_export_t
        exports[DRIVER_COMPAT_LINUX_GROUP_EXPORT_MAX];
    uint8_t *scratch_code;
    uint8_t *scratch_data;
    uint32_t scratch_capacity;
    uint32_t reserved3;
    uint8_t *shared_data;
    uint32_t shared_data_capacity;
    uint32_t shared_data_guest_base;
    uint32_t shared_data_alias_count;
    uint32_t reserved4;
    driver_compat_linux_group_step_fn_t step;
    void *step_context;
} driver_compat_linux_group_t;

#define DRIVER_COMPAT_LINUX_GROUP_INIT {0}

/* Disabled: unconditionally returns -1 without touching the caller's profile,
 * binding, runner, or bundle.  The former implementation validated the exact
 * profile/bundle, allocated a separate private guest image per module from the
 * caller's Memory Broker, and loaded every module in dependency order.  That
 * layout is unsafe because raw cross-member pointers cannot cross separate
 * external_guest_memory instances and the shared runner context has no member
 * ownership.  Do not remove this failure until the shared-VM work is complete. */
int driver_compat_linux_group_prepare(
    driver_compat_linux_group_t *group,
    const driver_compat_linux_group_profile_t *profile,
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_linux_runner_context_t *runner,
    const uint8_t *bundle, uint64_t bundle_size,
    uint32_t guest_heap_size, uint32_t guest_memory_broker_cap,
    driver_compat_linux_group_step_fn_t step, void *step_context);

/* Start and run every module init hook in profile order under one bounded
 * deadline. On failure the caller must call group_stop_active(), then resource
 * cleanup, then group_destroy(). */
int driver_compat_linux_group_initialize(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context);

/* Run exit hooks in reverse profile order and stop all active members. Does
 * not destroy instances, so the caller can still revoke shared runner
 * resources against the dependency-root instance. */
int driver_compat_linux_group_stop_all(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context);

/* Best-effort reverse-order exit of members that are still active after an
 * initialization failure. Uninitialized members are left for destroy. */
int driver_compat_linux_group_stop_active(
    driver_compat_linux_group_t *group, uint64_t fuel,
    uint64_t deadline_ticks, driver_compat_linux_group_step_fn_t step,
    void *step_context);

/* Destroy every remaining member in reverse profile order and release all
 * group guest memory/capabilities in reverse allocation order. */
int driver_compat_linux_group_destroy(driver_compat_linux_group_t *group);

const driver_compat_linux_module_t *driver_compat_linux_group_module_at(
    const driver_compat_linux_group_t *group, uint32_t index);
driver_compat_x64_instance_t *driver_compat_linux_group_instance_at(
    driver_compat_linux_group_t *group, uint32_t index);

#endif
