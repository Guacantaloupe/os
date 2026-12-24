#ifndef KERNEL_ABI_WIN64_PROCESS_H
#define KERNEL_ABI_WIN64_PROCESS_H

#include <stddef.h>
#include <stdint.h>

#define WIN64_LOADER_MODULE_LIMIT 64U
#define WIN64_TLS_CALLBACK_LIMIT 32U

/* The subset of the Win64 process environment installed by this kernel.
 * Keep these layouts shared by the kernel initializer and user shim. */
typedef struct {
    uint64_t exception_list;
    uint64_t stack_base;
    uint64_t stack_limit;
    uint64_t subsystem_tib;
    uint64_t fiber_data;
    uint64_t arbitrary_user_pointer;
    uint64_t self;
    uint64_t environment_pointer;
    uint64_t process_id;
    uint64_t thread_id;
    uint64_t active_rpc_handle;
    uint64_t thread_local_storage;
    uint64_t peb;
    uint32_t last_error_value;
    uint32_t owned_critical_sections;
} win64_teb_prefix_t;

typedef struct {
    uint16_t length;
    uint16_t maximum_length;
    uint32_t reserved;
    uint64_t buffer;
} win64_unicode_string_t;

typedef struct {
    win64_unicode_string_t dos_path;
    uint64_t handle;
} win64_current_directory_t;

typedef struct {
    uint32_t maximum_length;
    uint32_t length;
    uint32_t flags;
    uint32_t debug_flags;
    uint64_t console_handle;
    uint32_t console_flags;
    uint32_t reserved;
    uint64_t standard_input;
    uint64_t standard_output;
    uint64_t standard_error;
    win64_current_directory_t current_directory;
    win64_unicode_string_t dll_path;
    win64_unicode_string_t image_path_name;
    win64_unicode_string_t command_line;
    uint64_t environment;
} win64_process_parameters_t;

typedef struct {
    uint8_t inherited_address_space;
    uint8_t read_image_file_options;
    uint8_t being_debugged;
    uint8_t bit_field;
    uint32_t reserved;
    uint64_t mutant;
    uint64_t image_base_address;
    uint64_t loader_data;
    uint64_t process_parameters;
    uint64_t subsystem_data;
    uint64_t process_heap;
} win64_peb_prefix_t;

typedef struct {
    const char *name;
    uint64_t image_base;
    uint64_t entry_point;
    uint32_t image_size;
    uint32_t initialization_order;
    uint8_t is_dll;
} win64_loaded_image_t;

typedef struct {
    uint64_t image_base;
    uint64_t callback;
} win64_tls_callback_t;

typedef struct {
    uint64_t flink;
    uint64_t blink;
} win64_list_entry_t;

typedef struct {
    uint32_t length;
    uint8_t initialized;
    uint8_t reserved[3];
    uint64_t ss_handle;
    win64_list_entry_t in_load_order_module_list;
    win64_list_entry_t in_memory_order_module_list;
    win64_list_entry_t in_initialization_order_module_list;
    uint64_t entry_in_progress;
    uint8_t shutdown_in_progress;
    uint8_t reserved2[7];
    uint64_t shutdown_thread_id;
} win64_ldr_data_t;

typedef struct {
    win64_list_entry_t in_load_order_links;
    win64_list_entry_t in_memory_order_links;
    win64_list_entry_t in_initialization_order_links;
    uint64_t dll_base;
    uint64_t entry_point;
    uint32_t size_of_image;
    uint32_t reserved;
    win64_unicode_string_t full_dll_name;
    win64_unicode_string_t base_dll_name;
    uint32_t flags;
    uint16_t load_count;
    uint16_t tls_index;
    win64_list_entry_t hash_links;
} win64_ldr_data_table_entry_t;

_Static_assert(offsetof(win64_teb_prefix_t, self) == 0x30 &&
                   offsetof(win64_teb_prefix_t, process_id) == 0x40 &&
                   offsetof(win64_teb_prefix_t, peb) == 0x60 &&
                   offsetof(win64_teb_prefix_t, last_error_value) == 0x68 &&
                   sizeof(win64_teb_prefix_t) == 0x70,
               "Win64 TEB prefix layout mismatch");
_Static_assert(offsetof(win64_process_parameters_t, current_directory) == 0x38 &&
                   offsetof(win64_process_parameters_t, image_path_name) == 0x60 &&
                   offsetof(win64_process_parameters_t, command_line) == 0x70 &&
                   offsetof(win64_process_parameters_t, environment) == 0x80 &&
                   sizeof(win64_process_parameters_t) == 0x88,
               "Win64 process parameters layout mismatch");
_Static_assert(offsetof(win64_peb_prefix_t, image_base_address) == 0x10 &&
                   offsetof(win64_peb_prefix_t, process_parameters) == 0x20 &&
                   offsetof(win64_peb_prefix_t, process_heap) == 0x30 &&
                   sizeof(win64_peb_prefix_t) == 0x38,
               "Win64 PEB prefix layout mismatch");
_Static_assert(offsetof(win64_ldr_data_t, in_load_order_module_list) == 0x10 &&
                   offsetof(win64_ldr_data_t,
                            in_memory_order_module_list) == 0x20 &&
                   offsetof(win64_ldr_data_t,
                            in_initialization_order_module_list) == 0x30 &&
                   sizeof(win64_ldr_data_t) == 0x58,
               "Win64 loader data layout mismatch");
_Static_assert(offsetof(win64_ldr_data_table_entry_t, dll_base) == 0x30 &&
                   offsetof(win64_ldr_data_table_entry_t, entry_point) == 0x38 &&
                   offsetof(win64_ldr_data_table_entry_t, size_of_image) == 0x40 &&
                   offsetof(win64_ldr_data_table_entry_t, full_dll_name) == 0x48 &&
                   offsetof(win64_ldr_data_table_entry_t, base_dll_name) == 0x58 &&
                   sizeof(win64_ldr_data_table_entry_t) == 0x80,
               "Win64 loader table entry layout mismatch");

#endif
