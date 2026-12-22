#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver_compat_linux_shims.h"
#include <abi/driver_control.h>
#include <abi/netdev.h>
#include <abi/syscall.h>

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fputs("FAIL " message "\n", stderr); \
        return 1; \
    } \
} while (0)

uint64_t driver_compat_linux_test_timer_ticks(void) {
    return 1000U;
}

static int64_t random_test_result = DRIVER_COMPAT_LINUX_RSS_KEY_SIZE;
static uint32_t random_test_calls;

int64_t driver_compat_linux_test_random_bytes(uint8_t *buffer, size_t size) {
    ++random_test_calls;
    for (size_t i = 0; i < size; ++i) buffer[i] = (uint8_t)(i + 1U);
    return random_test_result;
}

static uint64_t host_netdev_link_syscall_result;
static uint32_t host_netdev_link_syscall_count;
static uint64_t host_netdev_link_syscall_args[4];

uint64_t driver_compat_linux_host_netdev_link_syscall(
    uint64_t number, uint64_t device, uint64_t endpoint, uint64_t up) {
    host_netdev_link_syscall_count++;
    host_netdev_link_syscall_args[0] = number;
    host_netdev_link_syscall_args[1] = device;
    host_netdev_link_syscall_args[2] = endpoint;
    host_netdev_link_syscall_args[3] = up;
    return host_netdev_link_syscall_result;
}

static int guest_call(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint32_t shim_id,
    const uint64_t arguments[6], uint64_t *result_out) {
    uint32_t index = UINT32_MAX;
    for (uint32_t i = 0; i < guest->hostcall_count; ++i)
        if (guest->hostcall_ids[i] == shim_id) index = i;
    if (index == UINT32_MAX || !result_out ||
        driver_compat_x64_restart(
            guest, guest->hostcall_thunk_start +
                index * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            128U) != 0) {
        return -1;
    }
    guest->gpr[DRIVER_COMPAT_X64_RDI] = arguments[0];
    guest->gpr[DRIVER_COMPAT_X64_RSI] = arguments[1];
    guest->gpr[DRIVER_COMPAT_X64_RDX] = arguments[2];
    guest->gpr[DRIVER_COMPAT_X64_RCX] = arguments[3];
    guest->gpr[DRIVER_COMPAT_X64_R8] = arguments[4];
    guest->gpr[DRIVER_COMPAT_X64_R9] = arguments[5];
    int saw_hostcall = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(guest);
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
            saw_hostcall = 1;
            break;
        }
        if (step == DRIVER_COMPAT_X64_STEP_FAULTED ||
            step == DRIVER_COMPAT_X64_STEP_HALTED)
            return -1;
    }
    int dispatch_result = saw_hostcall
        ? driver_compat_linux_shim_dispatch_hostcall(binding, guest) : -1;
    if (!saw_hostcall || dispatch_result != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < 8U &&
         guest->state == DRIVER_COMPAT_X64_RUNNING; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(guest);
        if (step == DRIVER_COMPAT_X64_STEP_FAULTED) return -1;
    }
    if (guest->state != DRIVER_COMPAT_X64_HALTED) return -1;
    *result_out = guest->gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

static int call_work(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint32_t id, uint64_t delay,
    uint64_t *result) {
    const uint64_t args[6] = {
        8192U, DRIVER_COMPAT_LINUX_SYSTEM_PERCPU_WQ_HANDLE,
        guest->code_size + 64U, delay, 0U, 0U,
    };
    return guest_call(binding, guest, id, args, result);
}

static int call_cancel(
    driver_compat_linux_shim_binding_t *binding,
    driver_compat_x64_instance_t *guest, uint64_t *result) {
    const uint64_t args[6] = {guest->code_size + 64U, 0U, 0U, 0U, 0U, 0U};
    return guest_call(
        binding, guest,
        DRIVER_COMPAT_LINUX_SHIM_CANCEL_DELAYED_WORK_SYNC,
        args, result);
}

static int write_u32(
    driver_compat_x64_instance_t *guest, uint64_t address, uint32_t value) {
    return driver_compat_x64_guest_copy_to(
        guest, address, &value, sizeof(value));
}

static int write_u64(
    driver_compat_x64_instance_t *guest, uint64_t address, uint64_t value) {
    return driver_compat_x64_guest_copy_to(
        guest, address, &value, sizeof(value));
}

static int read_u32(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t *value_out) {
    return driver_compat_x64_guest_copy_from(
        guest, address, value_out, sizeof(*value_out));
}

static int read_u64(
    const driver_compat_x64_instance_t *guest, uint64_t address,
    uint64_t *value_out) {
    return driver_compat_x64_guest_copy_from(
        guest, address, value_out, sizeof(*value_out));
}

static int guest_call_cond_resched_at(
    driver_compat_linux_shim_binding_t *binding,
    const driver_compat_x64_instance_t *base_guest, uint64_t return_address,
    uint64_t *result_out) {
    static driver_compat_x64_instance_t guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    uint32_t index = UINT32_MAX;
    if (!binding || !base_guest || !result_out) return -1;
    memcpy(&guest, base_guest, sizeof(guest));
    for (uint32_t i = 0; i < guest.hostcall_count; ++i)
        if (guest.hostcall_ids[i] ==
                DRIVER_COMPAT_LINUX_SHIM_COND_RESCHED_STATIC_CALL)
            index = i;
    int restart_rc = index == UINT32_MAX ? -1 : driver_compat_x64_restart(
            &guest, guest.hostcall_thunk_start +
                index * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE,
            128U);
    if (restart_rc != 0) {
        fprintf(stderr, "cond helper restart=%d index=%u count=%u\n",
                restart_rc, index, guest.hostcall_count);
        return -1;
    }
    int saw_hostcall = 0;
    for (uint32_t i = 0; i < 8U; ++i) {
        driver_compat_x64_step_t step = driver_compat_x64_step(&guest);
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
            saw_hostcall = 1;
            break;
        }
        if (step == DRIVER_COMPAT_X64_STEP_FAULTED ||
            step == DRIVER_COMPAT_X64_STEP_HALTED)
            return -1;
        if (i == 7U) return -1;
    }
    if (!saw_hostcall) return -1;
    uint64_t stack = (uint64_t)guest.code_size + 0x180U;
    guest.gpr[DRIVER_COMPAT_X64_RSP] = stack;
    int write_rc = write_u64(&guest, stack, return_address);
    int dispatch_rc = write_rc == 0
        ? driver_compat_linux_shim_dispatch_hostcall(binding, &guest) : -99;
    if (write_rc != 0 || dispatch_rc != 0) {
        fprintf(stderr, "cond helper write=%d dispatch=%d rsp=%llx gs=%llx state=%u\n",
            write_rc, dispatch_rc,
            (unsigned long long)guest.gpr[DRIVER_COMPAT_X64_RSP],
            (unsigned long long)guest.gs_base, guest.state);
        return -1;
    }
    *result_out = guest.gpr[DRIVER_COMPAT_X64_RAX];
    return 0;
}

static int prepare_kmalloc_trace_guest(
    driver_compat_linux_runner_context_t *context,
    driver_compat_x64_instance_t *guest, uint8_t *code,
    uint32_t code_capacity, uint8_t *data, uint32_t data_capacity,
    const uint32_t *imports, uint32_t import_count, uint64_t profile_id,
    uint32_t *code_size_out) {
    const uint32_t thunk_start = 32U;
    const uint32_t table_bytes =
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS * sizeof(uint64_t);
    const uint32_t token_bytes =
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS *
        DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
    uint32_t code_size = thunk_start + import_count *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    if (!guest || !code || !data || !imports || !code_size_out ||
        code_size > code_capacity ||
        table_bytes + token_bytes > data_capacity)
        return -1;
    memset(code, 0x90, code_capacity);
    code[16] = 0xC3U;
    memset(data, 0, data_capacity);
    for (uint32_t i = 0; i < import_count; ++i) {
        uint32_t offset = thunk_start +
            i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        code[offset] = 0x0FU;
        code[offset + 1U] = 0x0BU;
        for (uint32_t byte = 0; byte < sizeof(uint32_t); ++byte)
            code[offset + 2U + byte] = (uint8_t)(imports[i] >> (byte * 8U));
        code[offset + 6U] = 0xC3U;
    }
    for (uint32_t index = 0; index <
         DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TYPES *
         DRIVER_COMPAT_ELF64_KMALLOC_CACHE_BUCKETS; ++index) {
        uint64_t token = (uint64_t)code_size + table_bytes +
            (uint64_t)index * DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
        uint32_t table_offset = index * sizeof(uint64_t);
        uint32_t token_offset = table_bytes +
            index * DRIVER_COMPAT_ELF64_KMALLOC_CACHE_TOKEN_SIZE;
        memcpy(data + table_offset, &token, sizeof(token));
        data[token_offset] = 0x4BU;
        data[token_offset + 1U] = 0x4DU;
        data[token_offset + 2U] = 0x43U;
        data[token_offset + 3U] = 0x48U;
        memcpy(data + token_offset + 8U, &index, sizeof(index));
    }
    if (driver_compat_x64_init_protected(
            guest, code, code_size, data, data_capacity,
            table_bytes + token_bytes, imports, import_count) != 0 ||
        driver_compat_x64_start(guest, 1U, 32U) != 0 ||
        driver_compat_x64_step(guest) != DRIVER_COMPAT_X64_STEP_HALTED)
        return -1;
    guest->hostcall_profile_id = profile_id;
    if (context) context->guest_kmalloc_caches_address = guest->code_size;
    *code_size_out = code_size;
    return 0;
}

static int prepare_dql_state(
    driver_compat_x64_instance_t *guest, uint64_t address,
    uint32_t num_queued, uint32_t num_completed, uint32_t limit,
    uint32_t prev_ovlimit, uint32_t prev_num_queued,
    uint32_t prev_last_obj_cnt, uint32_t last_obj_cnt,
    uint32_t lowest_slack, uint32_t max_limit, uint32_t min_limit,
    uint32_t slack_hold_time, uint64_t slack_start_time) {
    return write_u32(guest, address + 0U, num_queued) == 0 &&
        write_u32(guest, address + 4U, 0U) == 0 &&
        write_u32(guest, address + 8U, last_obj_cnt) == 0 &&
        write_u32(guest, address + 64U, limit) == 0 &&
        write_u32(guest, address + 68U, num_completed) == 0 &&
        write_u32(guest, address + 72U, prev_ovlimit) == 0 &&
        write_u32(guest, address + 76U, prev_num_queued) == 0 &&
        write_u32(guest, address + 80U, prev_last_obj_cnt) == 0 &&
        write_u32(guest, address + 84U, lowest_slack) == 0 &&
        write_u64(guest, address + 88U, slack_start_time) == 0 &&
        write_u32(guest, address + 96U, max_limit) == 0 &&
        write_u32(guest, address + 100U, min_limit) == 0 &&
        write_u32(guest, address + 104U, slack_hold_time) == 0 ? 0 : -1;
}

static int synthetic_phys_base_contract_valid(void) {
    const uint64_t page_offset = UINT64_C(0xffff888000000000);
    const uint64_t start_kernel_map = UINT64_C(0xffffffff80000000);
    const uint64_t synthetic_phys_base =
        DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE;
    const uint64_t mapped_bytes =
        (uint64_t)DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX * 4096U;
    for (uint64_t offset = 0; offset < mapped_bytes; offset += 4096U) {
        uint64_t address = page_offset + offset;
        uint64_t y = address - start_kernel_map;
        if (address > y) return 0;
        uint64_t physical = y + (start_kernel_map - page_offset);
        if (physical != offset) return 0;
    }
    uint64_t image_address = start_kernel_map + UINT64_C(0x20000000);
    uint64_t image_y = image_address - start_kernel_map;
    if (image_address <= image_y) return 0;
    uint64_t image_physical = image_y + synthetic_phys_base;
    return image_physical / 4096U >= DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX;
}

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static const char cond_resched_name[] = "__SCT__cond_resched";
    static const char module_layout_name[] = "module_layout";
    static const char pcpu_hot_name[] = "pcpu_hot";
    static const char empty_namespace[] = "";
    static driver_compat_linux_kernel_symbol_crc_t symbols[3] = {
        {
            .name = cond_resched_name,
            .name_length = sizeof(cond_resched_name) - 1U,
            .crc = 0xc07351b3U,
            .name_space = empty_namespace,
            .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU,
        },
        {
            .name = module_layout_name,
            .name_length = sizeof(module_layout_name) - 1U,
            .name_space = empty_namespace,
            .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU,
        },
        {
            .name = pcpu_hot_name,
            .name_length = sizeof(pcpu_hot_name) - 1U,
            .crc = 1U,
            .name_space = empty_namespace,
#ifdef DRIVER_COMPAT_LINUX_HOST_TEST
            .percpu_offset = 0x100U,
#else
            .percpu_offset = 0x34340U,
#endif
        },
    };
    static driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version =
            DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = 0x680031U,
        .vermagic = vermagic,
        .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = symbols,
        .kernel_symbol_crc_count = 3U,
        .kernel_percpu_size = 0x38000U,
        .kernel_page_offset_base = 0xFFFF888000000000ULL,
        .kernel_vmemmap_base = 0xFFFFEA0000000000ULL,
        .kernel_phys_base = DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
        .kernel_struct_page_size = 64U,
        .kernel_struct_page_flags_offset = 0U,
        .kernel_struct_page_mapcount_offset = 48U,
        .kernel_struct_page_refcount_offset = 52U,
        .kernel_workqueue_nr_cpus = 8192U,
        .kernel_work_struct_size = 32U,
        .kernel_work_struct_data_offset = 0U,
        .kernel_work_struct_func_offset = 24U,
        .kernel_hz = 1000U,
        .kernel_delayed_work_size = 88U,
        .kernel_delayed_work_work_offset = 0U,
        .kernel_delayed_work_timer_offset = 32U,
        .kernel_delayed_work_wq_offset = 72U,
        .kernel_delayed_work_cpu_offset = 80U,
        .kernel_timer_list_size = 40U,
        .kernel_timer_list_entry_offset = 0U,
        .kernel_timer_list_expires_offset = 16U,
        .kernel_timer_list_function_offset = 24U,
        .kernel_timer_list_flags_offset = 32U,
        .kernel_hlist_node_size = 16U,
        .kernel_hlist_node_next_offset = 0U,
        .kernel_hlist_node_pprev_offset = 8U,
        .kernel_ethtool_link_mode_mask_nbits = 102U,
        .kernel_skb_layout = {
            .skb_size = 232U,
            .skb_next_offset = 0U,
            .skb_dev_offset = 16U,
            .skb_sk_offset = 24U,
            .skb_protocol_offset = 180U,
            .skb_mac_header_offset = 186U,
            .skb_pkt_type_offset = 128U,
            .skb_len_offset = 112U,
            .skb_data_len_offset = 116U,
            .skb_truesize_offset = 216U,
            .skb_tail_offset = 188U,
            .skb_end_offset = 192U,
            .skb_head_offset = 200U,
            .skb_data_offset = 208U,
            .skb_users_offset = 220U,
            .skb_destructor_offset = 96U,
            .skb_refdst_offset = 88U,
            .skb_nfct_offset = 104U,
            .skb_active_extensions_offset = 127U,
            .skb_cloned_flags_offset = 126U,
            .shared_info_size = 320U,
            .shared_info_flags_offset = 0U,
            .shared_info_nr_frags_offset = 2U,
            .shared_info_frag_list_offset = 8U,
            .shared_info_dataref_offset = 32U,
            .shared_info_destructor_arg_offset = 40U,
            .shared_info_frags_offset = 48U,
            .skb_frag_size = 16U,
            .skb_frag_page_offset = 0U,
            .skb_frag_len_offset = 8U,
            .skb_frag_offset_offset = 12U,
            .max_skb_frags = 17U,
            .skb_napi_id_offset = 160U,
            .napi_size = 400U,
            .napi_dev_offset = 56U,
            .net_device_size = 2512U,
            .net_device_dev_offset = 1464U,
            .net_device_phydev_offset = 2328U,
            .net_device_dev_addr_offset = 1072U,
            .net_device_dev_addr_shadow_offset = 2448U,
            .net_device_dev_addrs_offset = 936U,
            .net_device_broadcast_offset = 1104U,
            .net_device_addr_len_offset = 853U,
            .netdev_hw_addr_size = 104U,
            .netdev_hw_addr_node_offset = 16U,
            .netdev_hw_addr_list_offset = 0U,
            .netdev_hw_addr_addr_offset = 40U,
            .netdev_hw_addr_addr_size = 32U,
            .netdev_hw_addr_type_offset = 72U,
            .netdev_hw_addr_refcount_offset = 80U,
            .netdev_hw_addr_list_size = 32U,
            .netdev_hw_addr_list_count_offset = 16U,
            .netdev_hw_addr_list_tree_offset = 24U,
            .rb_node_size = 24U,
            .rb_node_parent_color_offset = 0U,
            .rb_node_right_offset = 8U,
            .rb_node_left_offset = 16U,
            .net_skb_pad = 64U,
            .net_ip_align = 0U,
            .l1_cache_bytes = 64U,
        },
        .kernel_dql_layout = {
            .size = 128U,
            .num_queued_offset = 0U,
            .adj_limit_offset = 4U,
            .last_obj_cnt_offset = 8U,
            .limit_offset = 64U,
            .num_completed_offset = 68U,
            .prev_ovlimit_offset = 72U,
            .prev_num_queued_offset = 76U,
            .prev_last_obj_cnt_offset = 80U,
            .lowest_slack_offset = 84U,
            .slack_start_time_offset = 88U,
            .max_limit_offset = 96U,
            .min_limit_offset = 100U,
            .slack_hold_time_offset = 104U,
        },
        .kernel_qdisc_layout = {
            .qdisc_size = 384U,
            .qdisc_state_offset = 216U,
            .qdisc_next_sched_offset = 232U,
            .qdisc_dequeue_offset = 8U,
            .netdev_queue_size = 384U,
            .netdev_queue_state_offset = 208U,
            .netdev_queue_qdisc_offset = 8U,
            .qdisc_scheduled_bit = 1U,
            .xmit_stopped_mask = 3U,
        },
        .kernel_napi_layout = {
            .napi_size = 400U,
            .napi_poll_list_offset = 0U,
            .napi_state_offset = 16U,
            .napi_defer_hard_irqs_count_offset = 28U,
            .napi_gro_bitmask_offset = 32U,
            .napi_list_owner_offset = 52U,
            .napi_dev_offset = 56U,
            .napi_rx_list_offset = 264U,
            .napi_rx_count_offset = 280U,
            .napi_skb_offset = 256U,
            .napi_id_offset = 284U,
            .gro_max_head = 304U,
            .net_device_size = 2512U,
            .net_device_state_offset = 352U,
            .net_device_carrier_up_count_offset = 752U,
            .net_device_carrier_down_count_offset = 756U,
            .net_device_napi_defer_hard_irqs_offset = 240U,
            .net_device_gro_flush_timeout_offset = 232U,
            .state_sched_mask = 1U,
            .state_missed_mask = 2U,
            .state_early_return_mask = 72U,
            .state_clear_mask = 643U,
        },
    };
    CHECK(profile.kernel_phys_base ==
              DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE &&
          synthetic_phys_base_contract_valid(),
          "phys_base synthetic mapping selects PAGE_OFFSET branch for every tracked page and keeps kernel image outside the page lease window");
    puts("PASS phys_base synthetic direct-map and unmapped-kernel-image contract");
    static driver_compat_linux_runner_context_t context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
        .virtual_irq_enabled = 1U,
    };
    static driver_compat_linux_shim_binding_t binding = {0};
    static driver_compat_x64_instance_t guest = DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t timestamp_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t tstamp_tx_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t io_rep_case_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_linux_runner_context_t invalid_dql_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_runner_context_t unregister_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t invalid_dql_binding = {0};
    static driver_compat_linux_shim_binding_t unregister_binding = {0};
    static driver_compat_x64_instance_t invalid_dql_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t unregister_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t bad_dev_addr_mod_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t code[0x20000] = {0x90U, 0xC3U};
    static uint8_t data[DRIVER_COMPAT_X64_DATA_MAX] = {0};
    static const uint32_t imports[] = {
        DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
        DRIVER_COMPAT_LINUX_SHIM_DELAYED_WORK_TIMER_FN,
        DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
        DRIVER_COMPAT_LINUX_SHIM_TIMER_DELETE_SYNC,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON,
        DRIVER_COMPAT_LINUX_SHIM_CANCEL_DELAYED_WORK_SYNC,
        DRIVER_COMPAT_LINUX_SHIM_MOD_DELAYED_WORK_ON,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_GET_FRAGS,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_ETHERDEV_MQS,
        DRIVER_COMPAT_LINUX_SHIM_DEV_ADDR_MOD,
        DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR,
        DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_GET_TS_INFO,
        DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
        DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
        DRIVER_COMPAT_LINUX_SHIM_PCI_WAKE_FROM_D3,
        DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
        DRIVER_COMPAT_LINUX_SHIM_PCI_SAVE_STATE,
        DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE,
        DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
        DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
        DRIVER_COMPAT_LINUX_SHIM_VFREE,
        DRIVER_COMPAT_LINUX_SHIM_KMALLOC,
        DRIVER_COMPAT_LINUX_SHIM_KFREE,
        DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_NAPI_ADD_WEIGHT,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_ENABLE,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_DISABLE,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP,
        DRIVER_COMPAT_LINUX_SHIM___NAPI_SCHEDULE,
        DRIVER_COMPAT_LINUX_SHIM_DISABLE_HARDIRQ,
        DRIVER_COMPAT_LINUX_SHIM_ENABLE_IRQ,
        DRIVER_COMPAT_LINUX_SHIM_PUT_DEVMAP_PAGE_REFS,
        DRIVER_COMPAT_LINUX_SHIM_FOLIO_PUT,
        DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
        DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        DRIVER_COMPAT_LINUX_SHIM_DQL_RESET,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_EXPAND_HEAD,
        DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_TX_WAKE_QUEUE,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_COMPLETE_DONE,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
        DRIVER_COMPAT_LINUX_SHIM_UNREGISTER_NETDEV,
        DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV,
        DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_TRIM,
        DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_RECEIVE,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_FRAG_ALIGN,
        DRIVER_COMPAT_LINUX_SHIM_PAGE_FRAG_FREE,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES,
        DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES,
        DRIVER_COMPAT_LINUX_SHIM_FREE_PAGES_STRUCT,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_BUILD_SKB,
        DRIVER_COMPAT_LINUX_SHIM_DYNAMIC_NETDEV_DBG,
        DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
        DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
        DRIVER_COMPAT_LINUX_SHIM_WARN_PRINTK,
        DRIVER_COMPAT_LINUX_SHIM_DEV_DRIVER_STRING,
        DRIVER_COMPAT_LINUX_SHIM_SKB_CLONE_TX_TIMESTAMP,
        DRIVER_COMPAT_LINUX_SHIM_SKB_TSTAMP_TX,
        DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PAD,
        DRIVER_COMPAT_LINUX_SHIM_SKB_COPY_BITS,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_PULL_TAIL,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON,
        DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
        DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP,
        DRIVER_COMPAT_LINUX_SHIM_COND_RESCHED_STATIC_CALL,
        DRIVER_COMPAT_LINUX_SHIM_IOWRITE16_REP_DENIED,
        DRIVER_COMPAT_LINUX_SHIM_IOREAD16_REP_DENIED,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_WORKQUEUE_KEY,
        DRIVER_COMPAT_LINUX_SHIM_DESTROY_WORKQUEUE,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON,
        DRIVER_COMPAT_LINUX_SHIM_CANCEL_WORK_SYNC,
        DRIVER_COMPAT_LINUX_SHIM_WORK_BUSY,
    };
    const uint32_t import_count =
        (uint32_t)(sizeof(imports) / sizeof(imports[0]));
    const uint32_t hostcall_thunk_start = 0x7000U;
    const uint32_t napi_poll_entry = 16U;
    const uint32_t code_size = hostcall_thunk_start + import_count *
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    const uint64_t delayed_work = code_size + 64U;
    uint64_t result = UINT64_MAX;

    CHECK(driver_compat_linux_shim_binding_init(
        &binding, &profile, &context) == 0,
        "bind exact Ubuntu timer profile");
    static driver_compat_linux_runner_context_t seed_failure_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    };
    CHECK(driver_compat_linux_shim_set_kmalloc_seed(
              &seed_failure_context, UINT64_C(0x1122334455667788), 7) != 0 &&
          seed_failure_context.random_kmalloc_seed_ready == 0U &&
          driver_compat_linux_shim_set_kmalloc_seed(
              &seed_failure_context, UINT64_C(0x1122334455667788), 8) == 0 &&
          seed_failure_context.random_kmalloc_seed_ready == 1U &&
          driver_compat_linux_shim_set_kmalloc_seed(
              &seed_failure_context, 9U, 8) != 0,
          "kmalloc random seed rejects short CSPRNG reads and rebinding");
    CHECK(driver_compat_linux_shim_set_kmalloc_seed(
              &context, UINT64_C(0x8a73cc5e492174d1), 8) == 0,
          "bind immutable random kmalloc seed from full CSPRNG output");
    for (uint32_t offset = 0U; offset < hostcall_thunk_start; ++offset)
        code[offset] = offset == napi_poll_entry ? 0xC3U : 0x90U;
    for (uint32_t i = 0; i < import_count; ++i) {
        uint32_t offset = hostcall_thunk_start +
            i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        code[offset] = 0x0FU;
        code[offset + 1U] = 0x0BU;
        for (uint32_t byte = 0; byte < sizeof(uint32_t); ++byte)
            code[offset + 2U + byte] =
                (uint8_t)(imports[i] >> (byte * 8U));
        code[offset + 6U] = 0xC3U;
    }
    int init_result = driver_compat_x64_init_protected(
        &guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0]));
    if (init_result != 0)
        fprintf(stderr, "guest init failed: result=%d state=%u fault=%u code=%u\\n",
                init_result, guest.state, guest.fault, guest.code_size);
    CHECK(init_result == 0,
        "initialize isolated guest with delayed-work imports");
    CHECK(driver_compat_x64_set_segment_bases(
              &guest, 0U, (uint64_t)code_size + 0x1000U, 0U) == 0,
          "set isolated guest GS base to synthetic per-CPU shadow");
    guest.hostcall_profile_id = binding.profile_id;
    const uint64_t pcpu_hot = guest.gs_base + 0x100U;
    CHECK(write_u32(&guest, pcpu_hot + 8U, UINT32_C(0x80000000)) == 0 &&
          write_u32(&guest, pcpu_hot + 12U, 0U) == 0,
          "initialize exact pcpu_hot preempt count and CPU number fields");
    guest.hostcall_profile_id = binding.profile_id;
    CHECK(driver_compat_x64_start(&guest, 1U, 32U) == 0,
          "start guest into halted state");
    CHECK(driver_compat_x64_step(&guest) == DRIVER_COMPAT_X64_STEP_HALTED,
          "halt setup entry");
    CHECK(guest_call_cond_resched_at(
              &binding, &guest, 0x100U, &result) == 0 && result == 0U,
          "static-call cond_resched returns no-reschedule at exact EEPROM loop site");
    CHECK(guest_call_cond_resched_at(
              &binding, &guest, 0x200U, &result) != 0,
          "static-call cond_resched rejects an unprofiled caller");
    CHECK(write_u32(&guest, pcpu_hot + 8U, UINT32_C(0x80000100)) == 0,
          "prepare atomic-context cond_resched rejection");
    CHECK(guest_call_cond_resched_at(
              &binding, &guest, 0x100U, &result) != 0,
          "static-call cond_resched rejects disabled-preemption context");
    CHECK(write_u32(&guest, pcpu_hot + 8U, UINT32_C(0x80000000)) == 0,
          "restore process-context preempt count");
    const uint64_t denied_rep_io_args[6] = {
        UINT64_C(0xffff888000060000), code_size + 0x300U, 1U, 0U, 0U, 0U
    };
    io_rep_case_guest = guest;
    int iowrite_denied = guest_call(&binding, &io_rep_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_IOWRITE16_REP_DENIED,
              denied_rep_io_args, &result) != 0 &&
          io_rep_case_guest.state == DRIVER_COMPAT_X64_FAULTED;
    io_rep_case_guest = guest;
    int ioread_denied = guest_call(&binding, &io_rep_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_IOREAD16_REP_DENIED,
              denied_rep_io_args, &result) != 0 &&
          io_rep_case_guest.state == DRIVER_COMPAT_X64_FAULTED;
    CHECK(iowrite_denied && ioread_denied,
          "legacy EEPROM repeated-I/O imports fail closed without a leased aperture");
    driver_compat_x64_destroy(&io_rep_case_guest);

    static driver_compat_x64_instance_t kmalloc_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t kmalloc_code[1024];
    static uint8_t kmalloc_data[8192];
    uint32_t kmalloc_code_size = 0U;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0,
          "prepare guest with read-only synthetic kmalloc cache table");
    const uint32_t kmalloc_table_bytes = 16U * 14U * sizeof(uint64_t);
    const uint32_t kmalloc_token_bytes = 16U * 14U * 16U;
    const uint32_t cache_index = 3U * 14U + 6U;
    const uint64_t valid_cache_token = (uint64_t)kmalloc_code_size +
        kmalloc_table_bytes + (uint64_t)cache_index * 16U;
    CHECK(kmalloc_guest.readonly_data_size ==
              kmalloc_table_bytes + kmalloc_token_bytes &&
          driver_compat_x64_guest_range_accessible(
              &kmalloc_guest, kmalloc_guest.code_size, sizeof(uint64_t),
              DRIVER_COMPAT_X64_MEMORY_WRITE) == 0,
          "cache token table is guest read-only");
    CHECK(guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token, 0x920U, 48U,
                                  0U, 0U, 0U}, &result) == 0 &&
          result != 0U && kmalloc_guest.heap_allocation_count == 1U &&
          kmalloc_guest.alias_region_count == 1U,
          "kmalloc_trace accepts exact read-only cache token/size/flags");
    while (kmalloc_guest.heap_allocation_count <
           DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX) {
        CHECK(guest_call(&binding, &kmalloc_guest,
                  DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
                  (const uint64_t[6]){valid_cache_token, 0x920U, 48U,
                                      0U, 0U, 0U}, &result) == 0 &&
              result != 0U,
              "tracked kmalloc allocation remains valid before quota edge");
    }
    CHECK(guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token, 0x920U, 48U,
                                  0U, 0U, 0U}, &result) == 0 &&
          result == 0U && kmalloc_guest.heap_allocation_count ==
              DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX,
          "kmalloc_trace returns NULL on bounded heap exhaustion");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token + 1U, 0x920U, 48U,
                                  0U, 0U, 0U}, &result) != 0 &&
          kmalloc_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          kmalloc_guest.heap_allocation_count == 0U,
          "kmalloc_trace rejects a forged non-token pointer without allocation");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token, 0xcc0U, 48U,
                                  0U, 0U, 0U}, &result) != 0 &&
          kmalloc_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          kmalloc_guest.heap_allocation_count == 0U,
          "kmalloc_trace rejects flags that do not match the pinned callsite");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token, 0x920U, 512U,
                                  0U, 0U, 0U}, &result) != 0 &&
          kmalloc_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          kmalloc_guest.heap_allocation_count == 0U,
          "kmalloc_trace rejects a cache token from the wrong size bucket");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC,
              (const uint64_t[6]){64U, 0xcc0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result != 0U &&
          kmalloc_guest.heap_allocation_count == 1U,
          "__kmalloc accepts measured e1000 GFP_KERNEL allocation and tracks it");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC,
              (const uint64_t[6]){64U, 0x800U, 0U, 0U, 0U, 0U},
              &result) != 0 && kmalloc_guest.state ==
              DRIVER_COMPAT_X64_FAULTED &&
          kmalloc_guest.heap_allocation_count == 0U,
          "__kmalloc rejects unmeasured GFP flags without allocating");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_linux_runner_context_t no_seed_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t no_seed_binding = {0};
    CHECK(driver_compat_linux_shim_binding_init(
              &no_seed_binding, &profile, &no_seed_context) == 0 &&
          prepare_kmalloc_trace_guest(
              &no_seed_context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              no_seed_binding.profile_id, &kmalloc_code_size) == 0 &&
          guest_call(&no_seed_binding, &kmalloc_guest,
              DRIVER_COMPAT_LINUX_SHIM_KMALLOC_TRACE,
              (const uint64_t[6]){valid_cache_token, 0x920U, 48U,
                                  0U, 0U, 0U}, &result) != 0 &&
          kmalloc_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          kmalloc_guest.heap_allocation_count == 0U,
          "kmalloc_trace fails closed when CSPRNG seed was unavailable");
    driver_compat_x64_destroy(&kmalloc_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    puts("PASS random kmalloc seed, read-only cache tokens, exact kmalloc_trace ABI, and allocation exhaustion");

    static driver_compat_x64_shared_heap_t shared_heap =
        DRIVER_COMPAT_X64_SHARED_HEAP_INIT;
    static uint8_t shared_backing[4096];
    static driver_compat_x64_instance_t shared_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(prepare_kmalloc_trace_guest(
              &context, &kmalloc_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          prepare_kmalloc_trace_guest(
              &context, &shared_guest, kmalloc_code, sizeof(kmalloc_code),
              kmalloc_data, sizeof(kmalloc_data), imports, import_count,
              binding.profile_id, &kmalloc_code_size) == 0 &&
          driver_compat_x64_shared_heap_init(
              &shared_heap, profile.kernel_page_offset_base + 0x40000000U,
              shared_backing, sizeof(shared_backing)) == 0 &&
          driver_compat_x64_shared_heap_attach(
              &shared_heap, &kmalloc_guest, 256U) == 0 &&
          driver_compat_x64_shared_heap_attach(
              &shared_heap, &shared_guest, 256U) == 0,
          "attach two isolated guests to a cooperative allocation arena");
    context.shared_heap = &shared_heap;
    CHECK(guest_call(&binding, &kmalloc_guest, DRIVER_COMPAT_LINUX_SHIM_KMALLOC,
              (const uint64_t[6]){64U, 0xcc0U}, &result) == 0 &&
          driver_compat_x64_shared_heap_contains(&shared_heap, result) &&
          kmalloc_guest.heap_allocation_count == 0U,
          "kmalloc uses the shared arena when configured");
    uint64_t shared_address = result;
    uint64_t shared_value = UINT64_C(0x1020304050607080), shared_read = 0U;
    CHECK(write_u64(&kmalloc_guest, shared_address, shared_value) == 0 &&
          read_u64(&shared_guest, shared_address, &shared_read) == 0 &&
          shared_read == shared_value &&
          guest_call(&binding, &shared_guest, DRIVER_COMPAT_LINUX_SHIM_KFREE,
              (const uint64_t[6]){shared_address}, &result) == 0 &&
          read_u64(&kmalloc_guest, shared_address, &shared_read) == 0 &&
          shared_read == 0U,
          "shared kmalloc pointers retain identity and can be freed by another member");
    CHECK(guest_call(&binding, &shared_guest, DRIVER_COMPAT_LINUX_SHIM_KMALLOC_ARRAY,
              (const uint64_t[6]){4U, 16U, 0xcc0U}, &result) == 0 &&
          driver_compat_x64_shared_heap_contains(&shared_heap, result) &&
          guest_call(&binding, &kmalloc_guest, DRIVER_COMPAT_LINUX_SHIM_KFREE,
              (const uint64_t[6]){result}, &result) == 0 &&
          shared_heap.allocation_count == 0U,
          "kmalloc_array and kfree use the same cooperative arena");
    context.shared_heap = NULL;
    CHECK(driver_compat_x64_shared_heap_detach(&shared_heap, &kmalloc_guest) == 0 &&
          driver_compat_x64_shared_heap_detach(&shared_heap, &shared_guest) == 0 &&
          driver_compat_x64_shared_heap_destroy(&shared_heap) == 0,
          "release shared arena after all members and allocations are gone");
    driver_compat_x64_destroy(&kmalloc_guest);
    driver_compat_x64_destroy(&shared_guest);
    kmalloc_guest = (driver_compat_x64_instance_t)DRIVER_COMPAT_X64_INSTANCE_INIT;
    puts("PASS cooperative Linux kmalloc, kmalloc_array, and cross-member kfree");

    static driver_compat_linux_runner_context_t sync_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .irq_cap_handle = 5U,
        .linux_irq_number = 44U,
        .endpoint_cap_handle = -1,
        .pci_device_bound = 1U,
        .pci_synthetic_device = 0xffff888000001000ULL,
    };
    static driver_compat_linux_shim_binding_t sync_binding = {0};
    static driver_compat_x64_instance_t sync_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static driver_compat_x64_instance_t sync_case_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
              &sync_binding, &profile, &sync_context) == 0 &&
          driver_compat_x64_init_protected(
              &sync_guest, code, code_size, data, sizeof(data), 0U,
              imports, sizeof(imports) / sizeof(imports[0])) == 0,
          "initialize exact leased IRQ synchronization profile");
    sync_guest.hostcall_profile_id = sync_binding.profile_id;
    sync_context.pci_synthetic_device = 16U;
    sync_context.pci_guest_device = 16U;
    sync_context.pci_layout_version = 1U;
    for (uint32_t i = 0U; i < 16U; ++i)
        sync_context.pci_test_config_space[i] = 0xA5000000U | i;
    CHECK(driver_compat_x64_start(&sync_guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&sync_guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
          "halt IRQ synchronization fixture guest");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
              (const uint64_t[6]){45U, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "synchronize_irq rejects a different IRQ number");
    sync_context.irq_cap_handle = UINT32_MAX;
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
              (const uint64_t[6]){44U, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "synchronize_irq rejects an IRQ without a leased vector");
    sync_context.irq_cap_handle = 5U;
    sync_context.irq_dispatch_depth = 1U;
    sync_context.irq_dispatch_number = 44U;
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
              (const uint64_t[6]){44U, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "synchronize_irq rejects self-wait inside the same active handler");
    sync_context.irq_dispatch_depth = 0U;
    sync_context.irq_dispatch_number = 0U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_SYNCHRONIZE_IRQ,
              (const uint64_t[6]){44U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U,
          "synchronize_irq succeeds for quiescent serialized assigned IRQ");
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
              (const uint64_t[6]){16U, 3U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U &&
          guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
              (const uint64_t[6]){16U, 4U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U,
          "pci_enable_wake accepts only exact e1000 D3 disable callsites while unprepared");
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_WAKE_FROM_D3,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U,
          "pci_wake_from_d3 delegates only the exact unprepared disable no-op");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_WAKE_FROM_D3,
              (const uint64_t[6]){16U, 1U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_wake_from_d3 rejects PME enable without a modeled power policy");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 3U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_set_power_state fails closed without a PCI/system power transition");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
              (const uint64_t[6]){16U, 3U, 1U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_enable_wake rejects unprofiled wake enable");
    sync_context.pci_wakeup_prepared = 1U;
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
              (const uint64_t[6]){16U, 3U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_enable_wake fails closed if wakeup state was prepared");
    sync_context.pci_wakeup_prepared = 0U;
    sync_context.pci_guest_device = 24U;
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_ENABLE_WAKE,
              (const uint64_t[6]){16U, 3U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_enable_wake rejects a PCI pointer other than the leased device");
    sync_context.pci_guest_device = 16U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SAVE_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U &&
          sync_context.pci_saved_config_valid == 1U &&
          sync_context.pci_saved_config_device == 16U &&
          sync_context.pci_saved_config_space[0] == 0xA5000000U &&
          sync_context.pci_saved_config_space[15] == 0xA500000FU,
          "pci_save_state snapshots exact config DWORDs from the assigned device");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SAVE_STATE,
              (const uint64_t[6]){24U, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          sync_context.pci_saved_config_device == 16U &&
          sync_context.pci_saved_config_space[15] == 0xA500000FU,
          "pci_save_state rejects wrong device without corrupting saved state");
    sync_context.pci_test_config_space[0] = 0x100e8086U;
    sync_context.pci_test_config_space[1] = 0x00100000U;
    sync_context.pci_test_config_space[13] = 0x40U;
    sync_context.pci_test_config_space[16] = 1U;
    sync_context.pci_test_config_space[17] = 0U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 && result == 0U,
          "pci_set_power_state accepts an observed D0 without a hardware write");
    sync_context.pci_test_config_space[17] = 3U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
          (int64_t)result == -95,
          "pci_set_power_state refuses a D3 to D0 transition");
    sync_context.pci_test_config_space[16] = 0x4005U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
          (int64_t)result == -5,
          "pci_set_power_state rejects cyclic capability lists");
    sync_context.pci_test_config_space[1] = 0U;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 && result == 0U,
          "pci_set_power_state accepts D0 on a device without PCI PM");
    sync_context.pci_test_config_space[0] = 0xffffffffU;
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){16U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
          (int64_t)result == -5,
          "pci_set_power_state rejects inaccessible PCI configuration");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_PCI_SET_POWER_STATE,
              (const uint64_t[6]){24U, 0U, 0U, 0U, 0U, 0U}, &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "pci_set_power_state rejects a foreign PCI device");
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE,
              (const uint64_t[6]){208U, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U &&
          sync_context.pci_wakeup_enabled == 0U,
          "device_set_wakeup_enable preserves the exact disabled wake policy");
    CHECK(guest_call(&sync_binding, &sync_guest,
              DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE,
              (const uint64_t[6]){208U, 1U, 0U, 0U, 0U, 0U},
              &result) == 0 && (int64_t)result == -95 &&
          sync_context.pci_wakeup_enabled == 0U,
          "device_set_wakeup_enable rejects unsupported wake-on-LAN enable");
    sync_case_guest = sync_guest;
    CHECK(guest_call(&sync_binding, &sync_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_DEVICE_SET_WAKEUP_ENABLE,
              (const uint64_t[6]){216U, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          sync_case_guest.state == DRIVER_COMPAT_X64_FAULTED &&
          sync_context.pci_wakeup_enabled == 0U,
          "device_set_wakeup_enable rejects a foreign device object");
    driver_compat_x64_destroy(&sync_guest);
    sync_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    driver_compat_x64_destroy(&sync_case_guest);
    sync_case_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    puts("PASS synchronize_irq exact PCI lease, quiescent executor, and self-wait rejection");

    const uint64_t etherdev_alloc_args[6] = {
        0x9b0U, 1U, 1U, 0U, 0U, 0U,
    };
    int etherdev_alloc_status = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_ETHERDEV_MQS,
        etherdev_alloc_args, &result);
    CHECK(etherdev_alloc_status == 0 && result != 0U &&
        (result & 31U) == 0U && context.netdev_lifecycle_count == 1U,
        "alloc_etherdev_mqs creates exact one-queue tracked owner");
    const uint64_t allocated_netdev = result;
    const uint64_t netdev_skb_args[6] = {
        allocated_netdev, 128U, 0U, 0U, 0U, 0U,
    };
    uint64_t netdev_skb = 0U, netdev_head = 0U, netdev_data = 0U;
    uint64_t netdev_owner = 0U;
    uint32_t netdev_tail = 0U;
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB,
        netdev_skb_args, &result) == 0 && result != 0U,
        "netdev allocator creates an owned skb");
    netdev_skb = result;
    CHECK(driver_compat_x64_guest_copy_from(&guest, netdev_skb + 200U,
            &netdev_head, sizeof(netdev_head)) == 0 &&
        driver_compat_x64_guest_copy_from(&guest, netdev_skb + 208U,
            &netdev_data, sizeof(netdev_data)) == 0 &&
        driver_compat_x64_guest_copy_from(&guest, netdev_skb + 16U,
            &netdev_owner, sizeof(netdev_owner)) == 0 &&
        driver_compat_x64_guest_copy_from(&guest, netdev_skb + 188U,
            &netdev_tail, sizeof(netdev_tail)) == 0 &&
        netdev_data == netdev_head + context.guest_skb_layout.net_skb_pad &&
        netdev_tail == context.guest_skb_layout.net_skb_pad &&
        netdev_owner == allocated_netdev,
        "netdev skb reserves headroom and retains its device");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        (const uint64_t[6]){netdev_skb, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        context.skb_allocation_count == 0U,
        "netdev skb releases its tracked allocations");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB,
        (const uint64_t[6]){0U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result != 0U, "netdev skb supports a null device and zero payload");
    netdev_skb = result;
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        (const uint64_t[6]){netdev_skb, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        context.skb_allocation_count == 0U, "release device-less netdev skb");
    puts("PASS netdev skb allocation, headroom, ownership, and release");
    driver_compat_linux_netdev_lifecycle_t *allocated_owner =
        &context.netdev_lifecycles[0];
    CHECK(allocated_owner->netdev_address == allocated_netdev &&
        allocated_owner->allocation_address == allocated_netdev &&
        allocated_owner->allocation_size == 5008U &&
        allocated_owner->tx_queue_count == 1U &&
        allocated_owner->rx_queue_count == 1U &&
        allocated_owner->tx_queue_address && allocated_owner->rx_queue_address &&
        allocated_owner->dev_addr_address,
        "alloc_etherdev_mqs retains every allocation needed for teardown");
    uint8_t allocated_name[5] = {0};
    uint64_t allocated_tx = 0U, allocated_rx = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 296U, allocated_name,
            sizeof(allocated_name)) == 0 &&
        memcmp(allocated_name, "eth%d", sizeof(allocated_name)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 24U, &allocated_tx,
            sizeof(allocated_tx)) == 0 &&
        allocated_tx == allocated_owner->tx_queue_address &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 224U, &allocated_rx,
            sizeof(allocated_rx)) == 0 &&
        allocated_rx == allocated_owner->rx_queue_address,
        "alloc_etherdev_mqs initializes measured name and queue pointers");
    uint64_t allocated_dev_addr = 0U;
    const uint64_t dev_addrs_head = allocated_netdev + 936U;
    const uint64_t dev_addrs_tree = allocated_netdev + 936U + 24U;
    const uint64_t hw_addr_node = allocated_owner->dev_addr_address + 16U;
    uint64_t list_next = 0U, list_prev = 0U, tree_root = 0U;
    uint64_t rb_parent_color = 0U;
    uint32_t address_count = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 1072U, &allocated_dev_addr,
            sizeof(allocated_dev_addr)) == 0 &&
        allocated_dev_addr == allocated_owner->dev_addr_address + 40U &&
        read_u64(&guest, dev_addrs_head, &list_next) == 0 &&
        read_u64(&guest, dev_addrs_head + 8U, &list_prev) == 0 &&
        list_next == allocated_owner->dev_addr_address &&
        list_prev == allocated_owner->dev_addr_address &&
        read_u32(&guest, allocated_netdev + 936U + 16U,
                 &address_count) == 0 && address_count == 1U &&
        read_u64(&guest, dev_addrs_tree, &tree_root) == 0 &&
        tree_root == hw_addr_node &&
        read_u64(&guest, hw_addr_node, &rb_parent_color) == 0 &&
        rb_parent_color == 1U,
        "netdev allocator creates one black-root LAN address entry");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR,
            (const uint64_t[6]){allocated_netdev, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && (int64_t)result == -99,
        "eth_validate_addr returns EADDRNOTAVAIL for the allocator's zero MAC");
    const uint64_t address_input = guest.code_size + 256U;
    const uint8_t valid_mac[6] = {0x02U, 0x11U, 0x22U, 0x33U, 0x44U, 0x55U};
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, address_input, valid_mac, sizeof(valid_mac)) == 0,
        "stage valid Ethernet address in writable guest data");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_DEV_ADDR_MOD,
            (const uint64_t[6]){allocated_netdev, 1U, address_input, 6U,
                                0U, 0U}, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        read_u64(&guest, dev_addrs_tree, &tree_root) == 0 &&
        tree_root == hw_addr_node,
        "dev_addr_mod rejects nonzero offset without changing owner tree");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_DEV_ADDR_MOD,
            (const uint64_t[6]){allocated_netdev, 0U, address_input, 6U,
                                0U, 0U}, &result) == 0 &&
        result == 0U,
        "dev_addr_mod updates tracked sole-address entry");
    uint8_t actual_mac[32] = {0}, shadow_mac[32] = {0};
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, allocated_dev_addr, actual_mac, sizeof(actual_mac)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 2448U, shadow_mac,
            sizeof(shadow_mac)) == 0 &&
        memcmp(actual_mac, valid_mac, sizeof(valid_mac)) == 0 &&
        memcmp(actual_mac, shadow_mac, sizeof(actual_mac)) == 0 &&
        read_u64(&guest, dev_addrs_tree, &tree_root) == 0 &&
        tree_root == hw_addr_node &&
        read_u64(&guest, hw_addr_node, &rb_parent_color) == 0 &&
        rb_parent_color == 1U,
        "dev_addr_mod mirrors address shadow and reinserts black singleton root");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR,
            (const uint64_t[6]){allocated_netdev, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && result == 0U,
        "eth_validate_addr accepts the tracked nonzero unicast MAC");
    const uint8_t multicast_mac[6] = {0x01U, 0x11U, 0x22U, 0x33U, 0x44U, 0x55U};
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_dev_addr, multicast_mac,
            sizeof(multicast_mac)) == 0 &&
          driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 2448U, multicast_mac,
            sizeof(multicast_mac)) == 0 &&
          guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETH_VALIDATE_ADDR,
            (const uint64_t[6]){allocated_netdev, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && (int64_t)result == -99 &&
          driver_compat_x64_guest_copy_to(
            &guest, allocated_dev_addr, valid_mac, sizeof(valid_mac)) == 0 &&
          driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 2448U, valid_mac,
            sizeof(valid_mac)) == 0,
        "eth_validate_addr rejects multicast and leaves the owner recoverable");
    const uint64_t allocated_napi = allocated_netdev + 0xc90U;
    const uint64_t add_napi_args[6] = {
        allocated_netdev, allocated_napi, napi_poll_entry, 64U, 0U, 0U,
    };
    int add_napi_status = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_NAPI_ADD_WEIGHT,
        add_napi_args, &result);
    CHECK(add_napi_status == 0 && result == 0U &&
        allocated_owner->napi_address == allocated_napi &&
        allocated_owner->napi_poll_address == napi_poll_entry &&
        allocated_owner->napi_weight == 64U,
        "netif_napi_add_weight links only the exact e1000 NAPI subobject");
    uint64_t allocated_napi_state = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        allocated_napi_state == 25U,
        "NAPI registration starts LISTED|SCHED|NPSVC");
    allocated_owner->state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED;
    uint32_t ts_info[11] = {0};
    const uint64_t ts_info_address =
        (guest.code_size + 0x8003U) & ~UINT64_C(3);
    uint32_t ts_read_cmd = UINT32_MAX, ts_read_flags = UINT32_MAX;
    uint32_t ts_read_phc = UINT32_MAX, ts_read_tx = UINT32_MAX;
    int ts_write_status, ts_call_status;
    ts_info[0] = 0x41U; /* ETHTOOL_GET_TS_INFO, initialized by the core. */
    ts_write_status = driver_compat_x64_guest_copy_to(
              &guest, ts_info_address, ts_info, sizeof(ts_info));
    ts_call_status = ts_write_status == 0 ? guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_GET_TS_INFO,
              (const uint64_t[6]){allocated_netdev, ts_info_address,
                                  0U, 0U, 0U, 0U}, &result) : -1;
    int ts_reads = read_u32(&guest, ts_info_address, &ts_read_cmd) == 0 &&
        read_u32(&guest, ts_info_address + 4U, &ts_read_flags) == 0 &&
        read_u32(&guest, ts_info_address + 8U, &ts_read_phc) == 0 &&
        read_u32(&guest, ts_info_address + 12U, &ts_read_tx) == 0;
    CHECK(ts_write_status == 0 && ts_call_status == 0 && result == 0U &&
          ts_reads && ts_read_cmd == 0x41U && ts_read_flags == 26U &&
          ts_read_phc == UINT32_MAX && ts_read_tx == 0U,
          "ethtool_op_get_ts_info reports software-only timestamps and no PHC");
    puts("PASS ethtool software timestamp flags, no-PHC result, and reserved-field preservation");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
              DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_GET_TS_INFO,
              (const uint64_t[6]){allocated_netdev, UINT64_MAX - 8U,
                                  0U, 0U, 0U, 0U}, &result) != 0 &&
          bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "ethtool_op_get_ts_info rejects an untrusted output range");
    const uint64_t attach_netdev_args[6] = {
        allocated_netdev, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH,
            attach_netdev_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 2U,
        "netif_device_attach sets PRESENT on the exact tracked stopped netdev");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH,
            attach_netdev_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 2U,
        "netif_device_attach is idempotent for an already-present netdev");
    allocated_napi_state = 1U; /* START without PRESENT requires queue wake. */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "prepare running detached netdev attach rejection");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_ATTACH,
            attach_netdev_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 1U,
        "netif_device_attach fails closed when a running device needs TX wake/watchdog");
    allocated_napi_state = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "restore attached stopped netdev state");
    const uint64_t detach_netdev_args[6] = {
        allocated_netdev, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH,
            detach_netdev_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 0U,
        "netif_device_detach clears PRESENT for the exact stopped netdev");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH,
            detach_netdev_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 0U,
        "netif_device_detach is idempotent after PRESENT is clear");
    allocated_napi_state = 3U; /* START|PRESENT */
    uint32_t detached_queue_state = 0U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_owner->tx_queue_address + 208U,
            &detached_queue_state, sizeof(detached_queue_state)) == 0,
        "prepare started netdev with a runnable TX queue");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_DEVICE_DETACH,
            detach_netdev_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 1U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_owner->tx_queue_address + 208U,
            &detached_queue_state, sizeof(detached_queue_state)) == 0 &&
        detached_queue_state == 1U,
        "netif_device_detach stops the one profiled TX queue before clearing PRESENT");
    allocated_napi_state = 2U;
    detached_queue_state = 0U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_owner->tx_queue_address + 208U,
            &detached_queue_state, sizeof(detached_queue_state)) == 0,
        "restore stopped attached netdev state after detach cases");
    context.dma_device_cap_handle = 5U;
    driver_compat_linux_netdev_bridge_init(
        &context.netdev_bridge, context.dma_device_cap_handle, 7U);
    CHECK(driver_compat_linux_netdev_bridge_test_bind(
            &context.netdev_bridge, allocated_netdev, 6) == 0,
        "prepare registered endpoint identity for carrier tests");
    ipc_msg_t netdev_admin_up = {
        .label = OS_NETDEV_ADMIN_EVENT_LABEL,
        .data = {1U, OS_NETDEV_ADMIN_UP, allocated_netdev},
        .cap_handle = -1,
    };
    ipc_msg_t wrong_admin_identity = netdev_admin_up;
    wrong_admin_identity.data[2]++;
    CHECK(driver_compat_linux_netdev_bridge_accept_admin_up(
            &context.netdev_bridge, &wrong_admin_identity) != 0 &&
        context.netdev_bridge.admin_state == OS_NETDEV_ADMIN_DOWN &&
        context.netdev_bridge.admin_sequence == 0U,
        "reject admin-up event for a different guest netdev identity");
    CHECK(driver_compat_linux_netdev_bridge_accept_admin_up(
            &context.netdev_bridge, &netdev_admin_up) == 0 &&
        context.netdev_bridge.admin_state == OS_NETDEV_ADMIN_UP &&
        context.netdev_bridge.admin_sequence == 1U,
        "accept one identity-bound kernel admin-up event");
    CHECK(driver_compat_linux_netdev_bridge_accept_admin_up(
            &context.netdev_bridge, &netdev_admin_up) != 0 &&
        context.netdev_bridge.admin_sequence == 1U,
        "reject replayed admin-up event without state change");
    ipc_msg_t netdev_admin_down = {
        .label = OS_DRIVER_CONTROL_LABEL,
        .data = {OS_DRIVER_CONTROL_NETDEV_ADMIN_DOWN_AND_STOP,
                 1U, allocated_netdev},
        .cap_handle = -1,
    };
    CHECK(driver_compat_linux_netdev_bridge_accept_admin_down(
            &context.netdev_bridge, &netdev_admin_down) == 1 &&
        context.netdev_bridge.admin_state == OS_NETDEV_ADMIN_DOWN &&
        context.netdev_bridge.admin_sequence == 2U,
        "admin-down event requires one paired ndo_stop callback");
    CHECK(driver_compat_linux_netdev_bridge_accept_admin_down(
            &context.netdev_bridge, &netdev_admin_down) < 0 &&
        context.netdev_bridge.admin_sequence == 2U,
        "reject replayed admin-down event without changing state");
    allocated_napi_state = 2U; /* PRESENT, carrier initially on. */
    uint32_t carrier_down_count = 7U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 756U, &carrier_down_count,
            sizeof(carrier_down_count)) == 0,
        "initialize exact netdev carrier state and counter");
    const uint64_t carrier_off_args[6] = {
        allocated_netdev, 0U, 0U, 0U, 0U, 0U,
    };
    host_netdev_link_syscall_result = 0U;
    CHECK(write_u32(&guest, pcpu_hot + 8U,
                    UINT32_C(0x80000200)) == 0 &&
          write_u32(&guest, pcpu_hot + 12U, 0U) == 0,
          "prepare paired bottom-half enable state");
    const uint64_t bh_enable_args[6] = {
        0x299U, 0x200U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP,
            bh_enable_args, &result) == 0 && result == 0U &&
        read_u32(&guest, pcpu_hot + 8U, &carrier_down_count) == 0 &&
        carrier_down_count == UINT32_C(0x80000000),
        "local_bh_enable_ip balances only the exact pcpu_hot 0x200 disable");
    CHECK(write_u32(&guest, pcpu_hot + 8U,
                    UINT32_C(0x80000200)) == 0 &&
          write_u32(&guest, pcpu_hot + 12U, 1U) == 0,
          "prepare wrong virtual CPU rejection");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP,
            bh_enable_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        read_u32(&guest, pcpu_hot + 8U, &carrier_down_count) == 0 &&
        carrier_down_count == UINT32_C(0x80000200),
        "local_bh_enable_ip rejects nonzero cpu_number without changing shadow");
    CHECK(write_u32(&guest, pcpu_hot + 12U, 0U) == 0 &&
          write_u32(&guest, pcpu_hot + 8U,
                    UINT32_C(0x80000200)) == 0,
          "restore paired bottom-half state after rejected CPU");
    bad_dev_addr_mod_guest = guest;
    const uint64_t wrong_bh_count_args[6] = {
        0x299U, 0x100U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_LOCAL_BH_ENABLE_IP,
            wrong_bh_count_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        read_u32(&guest, pcpu_hot + 8U, &carrier_down_count) == 0 &&
        carrier_down_count == UINT32_C(0x80000200),
        "local_bh_enable_ip rejects unsupported cnt and preserves preempt count");
    CHECK(write_u32(&guest, pcpu_hot + 8U,
                    UINT32_C(0x80000000)) == 0,
          "restore preempt count after local_bh_enable_ip negative cases");
    puts("PASS local_bh_enable_ip exact paired e1000 callsite and per-CPU state");
    host_netdev_link_syscall_count = 0U;
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF,
            carrier_off_args, &result) == 0 && result == 0U &&
        read_u64(&guest, allocated_netdev + 352U, &allocated_napi_state) == 0 &&
        read_u32(&guest, allocated_netdev + 756U, &carrier_down_count) == 0 &&
        allocated_napi_state == 6U && carrier_down_count == 8U &&
        host_netdev_link_syscall_count == 1U &&
        host_netdev_link_syscall_args[0] == SYS_NETDEV_SET_LINK_STATE &&
        host_netdev_link_syscall_args[1] == 5U &&
        host_netdev_link_syscall_args[2] == 6U &&
        host_netdev_link_syscall_args[3] == 0U,
        "netif_carrier_off commits exact state/count after identity-bound endpoint update");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            carrier_off_args, &result) == 0 && result == 0U &&
        host_netdev_link_syscall_count == 1U,
        "ethtool reports carrier down without changing link state");
    const uint64_t wrong_link_args[6] = {
        allocated_netdev + 1U, 0U, 0U, 0U, 0U, 0U,
    };
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            wrong_link_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "ethtool rejects an unowned net_device");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF,
            carrier_off_args, &result) == 0 && result == 0U &&
        read_u32(&guest, allocated_netdev + 756U, &carrier_down_count) == 0 &&
        carrier_down_count == 8U && host_netdev_link_syscall_count == 1U,
        "netif_carrier_off is idempotent without duplicate event/counter");
    allocated_napi_state = 2U;
    carrier_down_count = 8U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 756U, &carrier_down_count,
            sizeof(carrier_down_count)) == 0,
        "prepare endpoint rejection rollback test");
    host_netdev_link_syscall_result = (uint64_t)(int64_t)-1;
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_OFF,
            carrier_off_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        read_u64(&guest, allocated_netdev + 352U, &allocated_napi_state) == 0 &&
        read_u32(&guest, allocated_netdev + 756U, &carrier_down_count) == 0 &&
        allocated_napi_state == 2U && carrier_down_count == 8U,
        "netif_carrier_off leaves guest state unchanged when endpoint rejects link update");
    const uint64_t carrier_on_args[6] = {
        allocated_netdev, 0U, 0U, 0U, 0U, 0U,
    };
    allocated_napi_state = 6U; /* PRESENT|NOCARRIER */
    uint32_t carrier_up_count = 3U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 752U, &carrier_up_count,
            sizeof(carrier_up_count)) == 0,
        "initialize exact NOCARRIER state and carrier-up counter");
    host_netdev_link_syscall_count = 0U;
    host_netdev_link_syscall_result = 0U;
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON,
            carrier_on_args, &result) == 0 && result == 0U &&
        read_u64(&guest, allocated_netdev + 352U, &allocated_napi_state) == 0 &&
        read_u32(&guest, allocated_netdev + 752U, &carrier_up_count) == 0 &&
        allocated_napi_state == 2U && carrier_up_count == 4U &&
        host_netdev_link_syscall_count == 1U &&
        host_netdev_link_syscall_args[0] == SYS_NETDEV_SET_LINK_STATE &&
        host_netdev_link_syscall_args[1] == 5U &&
        host_netdev_link_syscall_args[2] == 6U &&
        host_netdev_link_syscall_args[3] == 1U,
        "netif_carrier_on commits exact state/count after endpoint link-up");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            carrier_on_args, &result) == 0 && result == 1U &&
        host_netdev_link_syscall_count == 1U,
        "ethtool reports carrier up without changing link state");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON,
            carrier_on_args, &result) == 0 && result == 0U &&
        read_u32(&guest, allocated_netdev + 752U, &carrier_up_count) == 0 &&
        carrier_up_count == 4U && host_netdev_link_syscall_count == 1U,
        "netif_carrier_on is idempotent without duplicate event/counter");
    allocated_napi_state = 6U;
    carrier_up_count = 4U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 752U, &carrier_up_count,
            sizeof(carrier_up_count)) == 0,
        "prepare carrier-on endpoint rejection case");
    host_netdev_link_syscall_result = (uint64_t)(int64_t)-1;
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_CARRIER_ON,
            carrier_on_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        read_u64(&guest, allocated_netdev + 352U, &allocated_napi_state) == 0 &&
        read_u32(&guest, allocated_netdev + 752U, &carrier_up_count) == 0 &&
        allocated_napi_state == 6U && carrier_up_count == 4U,
        "netif_carrier_on leaves guest state unchanged on endpoint rejection");
    host_netdev_link_syscall_result = 0U;
    allocated_napi_state = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_netdev + 352U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "restore carrier state after negative case");
    host_netdev_link_syscall_result = 0U;
    const uint64_t napi_lifecycle_args[6] = {
        allocated_napi, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_ENABLE,
            napi_lifecycle_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 16U,
        "napi_enable clears SCHED|NPSVC on the registered idle NAPI");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_ENABLE,
            napi_lifecycle_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 16U,
        "napi_enable rejects duplicate enable without changing state");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
            (const uint64_t[6]){10240U, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && result == UINT64_C(0xffffc90000000000) &&
        context.vmalloc_allocation_count == 1U &&
        context.vmalloc_allocations[0].requested_size == 10240U &&
        context.vmalloc_allocations[0].mapped_size == 12288U &&
        context.vmalloc_allocations[0].netdev_address == allocated_netdev,
        "vzalloc creates exact zeroed TX buffer-info mapping in vmalloc VA");
    const uint64_t tx_buffer_info = result;
    uint8_t zero_probe[32];
    memset(zero_probe, 0xA5, sizeof(zero_probe));
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, tx_buffer_info, zero_probe, sizeof(zero_probe)) == 0 &&
        memcmp(zero_probe, (const uint8_t[32]){0}, sizeof(zero_probe)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
            (const uint64_t[6]){tx_buffer_info, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && result == 1U,
        "vzalloc backing is zeroed and recognized as vmalloc memory");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
            (const uint64_t[6]){10240U, 0U, 0U, 0U, 0U, 0U},
            &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        context.vmalloc_allocation_count == 1U,
        "vzalloc rejects duplicate pinned ring ownership without changing the table");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_VFREE,
            (const uint64_t[6]){tx_buffer_info, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && result == 0U &&
        context.vmalloc_allocation_count == 0U,
        "vfree revokes only the tracked vmalloc owner alias");
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_VFREE,
            (const uint64_t[6]){tx_buffer_info, 0U, 0U, 0U, 0U, 0U},
            &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        context.vmalloc_allocation_count == 0U,
        "vfree rejects double-free and stale aliases");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
            (const uint64_t[6]){4096U, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && result == UINT64_C(0xffffc90000004000) &&
        context.vmalloc_allocation_count == 1U &&
        context.vmalloc_allocations[0].requested_size == 4096U,
        "vzalloc creates exact RX buffer-info page mapping after guard gap");
    CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_VFREE,
            (const uint64_t[6]){result, 0U, 0U, 0U, 0U, 0U},
            &result) == 0 && context.vmalloc_allocation_count == 0U,
        "vfree releases the tracked RX buffer-info mapping");
    uint64_t vmalloc_addresses[DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX];
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i) {
        CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
                (const uint64_t[6]){120U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
            result && !(result & 4095U) &&
            context.vmalloc_allocations[i].netdev_address == 0U,
            "vmalloc permits independent page-aligned allocations of equal size");
        vmalloc_addresses[i] = result;
    }
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
            (const uint64_t[6]){1U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 0U && context.vmalloc_allocation_count ==
            DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX,
        "vmalloc returns NULL on bounded allocation exhaustion");
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX; ++i)
        CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VFREE,
                (const uint64_t[6]){vmalloc_addresses[i], 0U, 0U, 0U, 0U, 0U},
                &result) == 0 && context.vmalloc_allocation_count ==
                    DRIVER_COMPAT_LINUX_VMALLOC_ALLOCATION_MAX - i - 1U,
            "vfree releases each independent vmalloc mapping");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VZALLOC,
            (const uint64_t[6]){8193U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result && context.vmalloc_allocations[0].mapped_size == 12288U &&
        context.vmalloc_allocations[0].netdev_address == 0U,
        "vzalloc accepts general sizes and rounds to pages");
    const uint64_t general_vzalloc = result;
    CHECK(driver_compat_x64_guest_copy_from(&guest, general_vzalloc,
            zero_probe, sizeof(zero_probe)) == 0 &&
        memcmp(zero_probe, (const uint8_t[32]){0}, sizeof(zero_probe)) == 0,
        "general vzalloc is zeroed");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VFREE,
            (const uint64_t[6]){general_vzalloc, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VFREE,
            (const uint64_t[6]){0U, 0U, 0U, 0U, 0U, 0U}, &result) == 0,
        "vfree releases general allocations and accepts NULL");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
            (const uint64_t[6]){0U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 0U && guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_VMALLOC,
            (const uint64_t[6]){UINT64_MAX, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 0U, "vmalloc rejects zero and oversized requests with NULL");
    const uint64_t schedule_napi_args[6] = {
        allocated_napi, 0U, 0U, 0U, 0U, 0U,
    };
    allocated_napi_state = 17U; /* LISTED | SCHED, enabled-but-already-scheduled. */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "prepare enabled scheduled NAPI for MISSED state check");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP,
        schedule_napi_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 19U,
        "napi_schedule_prep records MISSED when already scheduled");
    allocated_napi_state = 16U; /* napi_enable has cleared SCHED and NPSVC. */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP,
            schedule_napi_args, &result) == 0 && result == 1U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 17U,
        "napi_schedule_prep schedules an enabled NAPI instance");
    const uint64_t schedule_napi_now_args[6] = {
        allocated_napi, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM___NAPI_SCHEDULE,
        schedule_napi_now_args, &result) == 0 && result == 0U &&
        allocated_owner->napi_queue_state == 1U,
        "__napi_schedule queues exactly one tracked poll without reentrancy");
    uint64_t dequeued_napi = 0U;
    uint32_t dequeued_poll = 0U, dequeued_budget = 0U;
    CHECK(driver_compat_linux_shim_take_napi(
            &binding, &guest, &dequeued_napi, &dequeued_poll,
            &dequeued_budget) == 1 && dequeued_napi == allocated_napi &&
        dequeued_poll == napi_poll_entry && dequeued_budget == 64U &&
        allocated_owner->napi_queue_state == 2U,
        "NAPI runner dequeue validates and reserves the verified callback");
    CHECK(driver_compat_linux_shim_complete_napi(
            &binding, &guest, allocated_napi, 64U) == 0 &&
        allocated_owner->napi_queue_state == 1U,
        "full-budget NAPI poll is requeued for another serialized pass");
    CHECK(driver_compat_linux_shim_take_napi(
            &binding, &guest, &dequeued_napi, &dequeued_poll,
            &dequeued_budget) == 1 && dequeued_napi == allocated_napi,
        "requeued NAPI poll remains bounded to the same owner");
    allocated_napi_state = 16U; /* callback called napi_complete_done(). */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        driver_compat_linux_shim_complete_napi(
            &binding, &guest, allocated_napi, 1U) == 0 &&
        allocated_owner->napi_queue_state == 0U,
        "short NAPI poll completes only after Linux cleared SCHED");
    allocated_napi_state = 20U; /* LISTED | DISABLE */
    allocated_napi_state = 16U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_DISABLE,
            napi_lifecycle_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 25U,
        "napi_disable quiesces the serialized NAPI and restores SCHED|NPSVC");
    allocated_napi_state = 16U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "prepare enabled idle NAPI for queued-disable rejection");
    allocated_owner->napi_queue_state = 1U;
    bad_dev_addr_mod_guest = guest;
    CHECK(guest_call(&binding, &bad_dev_addr_mod_guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_DISABLE,
            napi_lifecycle_args, &result) != 0 &&
        bad_dev_addr_mod_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 16U,
        "napi_disable fails closed while a poll is queued");
    allocated_owner->napi_queue_state = 0U;
    allocated_napi_state = 20U; /* LISTED | DISABLE */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_SCHEDULE_PREP,
            schedule_napi_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0 && allocated_napi_state == 20U,
        "napi_schedule_prep refuses disabled NAPI without state change");
    allocated_owner->state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED;
    allocated_napi_state = 25U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, allocated_napi + 16U, &allocated_napi_state,
            sizeof(allocated_napi_state)) == 0,
        "restore idle pre-open NAPI state for free_netdev");
    const uint64_t free_allocated_netdev_args[6] = {
        allocated_netdev, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV,
        free_allocated_netdev_args, &result) == 0 && result == 0U &&
        context.netdev_lifecycle_count == 0U &&
        allocated_owner->active == 0U,
        "free_netdev releases only the unregistered tracked owner graph");
    puts("PASS alloc_etherdev_mqs/netif_napi_add_weight/NAPI schedule owner lifecycle");

    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_FRAG_ALIGN,
        (const uint64_t[6]){1920U, UINT32_MAX, 0U, 0U, 0U, 0U},
        &result) == 0 && result != 0U && context.page_frag_count == 1U &&
        context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED,
        "allocate and track exact e1000 page fragment");
    uint64_t rx_fragment = result;
    int frag_free_result = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_PAGE_FRAG_FREE,
        (const uint64_t[6]){rx_fragment + 64U, 0U, 0U, 0U, 0U, 0U},
        &result);
    if (frag_free_result != 0 || result != 0U || context.page_frag_count != 0U)
        fprintf(stderr, "frag free diag call=%d result=%llx count=%u state=%u\n",
                frag_free_result, (unsigned long long)result,
                context.page_frag_count, context.page_frags[0].state);
    CHECK(frag_free_result == 0 && result == 0U && context.page_frag_count == 0U,
        "free page-frag data pointer and release its tracked backing page");
    puts("PASS exact e1000 page-frag allocate/free ownership lifecycle");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_FRAG_ALIGN,
        (const uint64_t[6]){1920U, UINT32_MAX, 0U, 0U, 0U, 0U},
        &result) == 0 && result != 0U && context.page_frag_count == 1U,
        "allocate backing fragment for napi_build_skb test");
    uint64_t build_head = result;
    CHECK(driver_compat_linux_page_frag_dma_map(
        &context, build_head, 0x12345000U, 64U, 1522U, 2U, 0U) == 0,
        "attach DMA lease before napi_build_skb ownership");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_BUILD_SKB,
        (const uint64_t[6]){build_head, 1920U, 0U, 0U, 0U, 0U},
        &result) == 0 && result != 0U && context.skb_allocation_count == 1U &&
        context.skb_allocations[0].owner_kind ==
            DRIVER_COMPAT_LINUX_SKB_OWNER_PAGE_FRAG &&
        context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_PENDING_DMA,
        "construct skb with external DMA-owned fragment backing");
    uint64_t external_skb = result;
    uint8_t build_flags = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, result + profile.kernel_skb_layout.skb_cloned_flags_offset,
        &build_flags, 1U) == 0 && build_flags == 0x20U &&
        !(build_flags & 0xC0U),
        "set head_frag only; keep pfmemalloc and pp_recycle clear");
    CHECK(driver_compat_linux_page_frag_dma_unmap(
        &context, 0x12345000U) == 0 &&
        context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_SKB_CPU_OWNED &&
        !context.page_frags[0].dma_address,
        "unmap after napi_build_skb transfers backing to CPU-owned skb");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
        (const uint64_t[6]){external_skb, 64U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 0U && context.skb_allocation_count == 0U &&
        context.page_frag_count == 0U &&
        context.page_allocations[0].active == 0U,
        "skb head_frag release enters the last-page-reference path");
    puts("PASS napi_build_skb DMA-to-CPU refcount and final backing release");

    /* Exercise normal timer_list objects alongside the delayed-work path. */
    const uint64_t normal_timer = ((uint64_t)code_size + 0x10107U) & ~UINT64_C(7);
    const uint64_t second_timer = normal_timer + 64U;
    const uint64_t timer_init_args[6] = {
        normal_timer, napi_poll_entry, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
        timer_init_args, &result) == 0 && result == 0U &&
        guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
        (const uint64_t[6]){second_timer, napi_poll_entry, 0x00200000U, 0U, 0U, 0U},
        &result) == 0 && result == 0U,
        "initialize verified normal timers with supported flags");
    uint64_t target_now = UINT64_C(4294667296) + 10000U;
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
        (const uint64_t[6]){normal_timer, target_now + 5000U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 0U && context.timers[0].address == normal_timer,
        "mod_timer schedules a new absolute-jiffies timer");
    uint64_t timer_deadline = context.timers[0].deadline_ticks;
    uint64_t timer_address_taken = 0U;
    uint32_t timer_entry_taken = 0U;
    CHECK(timer_deadline == 1500U &&
        driver_compat_linux_shim_take_timer_at(&binding, &guest, timer_deadline - 1U,
            &timer_address_taken, &timer_entry_taken) == 0,
        "normal timer does not fire before its deadline");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
        (const uint64_t[6]){second_timer, target_now + 9000U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 0U,
        "schedule a second normal timer");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
        (const uint64_t[6]){normal_timer, target_now + 4000U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 1U,
        "mod_timer updates an existing timer and preserves both list entries");
    CHECK(context.timers[0].deadline_ticks == 1400U &&
          context.timers[1].deadline_ticks == 1900U,
        "mod_timer advances the deadline");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_TIMER_DELETE_SYNC,
        (const uint64_t[6]){normal_timer, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 1U &&
        guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_TIMER_DELETE_SYNC,
        (const uint64_t[6]){normal_timer, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 0U,
        "timer_delete_sync unlinks a non-head timer and reports pending state");
    CHECK(write_u64(&guest, second_timer + 24U, guest.hostcall_thunk_start) == 0 &&
        driver_compat_linux_shim_take_timer_at(&binding, &guest,
            context.timers[1].deadline_ticks, &timer_address_taken,
            &timer_entry_taken) < 0 &&
        write_u64(&guest, second_timer + 24U, napi_poll_entry) == 0,
        "timer dispatch rejects a modified hostcall callback");
    CHECK(driver_compat_linux_shim_take_timer_at(&binding, &guest,
        context.timers[1].deadline_ticks, &timer_address_taken, &timer_entry_taken) == 1 &&
        timer_address_taken == second_timer && timer_entry_taken == napi_poll_entry,
        "dequeue the verified callback and detach its timer node");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(driver_compat_linux_shim_complete_timer(
              &binding, &io_rep_case_guest, second_timer) < 0 &&
          context.timers[1].state == DRIVER_COMPAT_LINUX_TIMER_RUNNING,
          "a foreign image cannot complete a running timer");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_MOD_TIMER,
        (const uint64_t[6]){second_timer, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result == 0U && context.timers[1].rearmed == 1U &&
        driver_compat_linux_shim_complete_timer(&binding, &guest, second_timer) == 0 &&
        driver_compat_linux_shim_take_timer_at(&binding, &guest,
            context.timers[1].deadline_ticks, &timer_address_taken, &timer_entry_taken) == 1 &&
        driver_compat_linux_shim_complete_timer(&binding, &guest, second_timer) == 0 &&
        !context.timers[1].state,
        "a running timer can rearm itself and complete without retaining guest memory");
    puts("PASS normal timer scheduling, cancellation, callback validation and rearm");

    const uint64_t rss_buffer = normal_timer + 256U;
    const uint64_t rss_prefix = normal_timer + 320U;
    const uint64_t rss_args[6] = {
        rss_buffer, DRIVER_COMPAT_LINUX_RSS_KEY_SIZE, 0U, 0U, 0U, 0U,
    };
    io_rep_case_guest = guest;
    random_test_result = 7;
    CHECK(guest_call(&binding, &io_rep_case_guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL, rss_args, &result) != 0 &&
        !context.rss_key_initialized && random_test_calls == 1U,
        "short CSPRNG output never initializes the RSS key");
    random_test_result = DRIVER_COMPAT_LINUX_RSS_KEY_SIZE;
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL,
        rss_args, &result) == 0 && result == 0U && context.rss_key_initialized == 1U &&
        random_test_calls == 2U &&
        guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL,
        (const uint64_t[6]){rss_prefix, 40U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        random_test_calls == 2U,
        "RSS key uses a full CSPRNG response and is reused");
    uint8_t rss_full[DRIVER_COMPAT_LINUX_RSS_KEY_SIZE], rss_partial[40];
    CHECK(driver_compat_x64_guest_copy_from(&guest, rss_buffer, rss_full,
        sizeof(rss_full)) == 0 &&
        driver_compat_x64_guest_copy_from(&guest, rss_prefix, rss_partial,
        sizeof(rss_partial)) == 0 && !memcmp(rss_full, rss_partial, sizeof(rss_partial)) &&
        rss_full[0] == 1U && rss_full[51] == 52U,
        "RSS key copies the requested prefix");
    io_rep_case_guest = guest;
    CHECK(guest_call(&binding, &io_rep_case_guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_RSS_KEY_FILL,
        (const uint64_t[6]){rss_buffer, 53U, 0U, 0U, 0U, 0U}, &result) != 0 &&
        random_test_calls == 2U,
        "oversized RSS key requests fail closed");
    puts("PASS RSS key CSPRNG, reuse, prefix and bounds");

    uint64_t timer_callback = guest.hostcall_thunk_start +
        DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    const uint64_t init_timer_args[6] = {
        delayed_work + 32U, timer_callback, 0x00200000U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
        init_timer_args, &result) == 0 && result == 0U,
        "init_timer_key writes timer callback and TIMER_IRQSAFE flags");
    uint64_t timer_function = 0U;
    uint32_t timer_flags = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, delayed_work + 32U + 24U,
        &timer_function, sizeof(timer_function)) == 0 &&
        timer_function == timer_callback &&
        driver_compat_x64_guest_copy_from(
            &guest, delayed_work + 32U + 32U,
            &timer_flags, sizeof(timer_flags)) == 0 &&
        timer_flags == 0x00200000U,
        "guest timer fields match exact target ABI");
    uint64_t callback_entry = 1U;
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, delayed_work + 24U,
        &callback_entry, sizeof(callback_entry)) == 0,
        "install verified guest work callback");
    puts("PASS init_timer_key layout and callback validation");

    int queue_rc = call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON, 1U,
        &result);
    CHECK(queue_rc == 0 && result == 1U,
        "queue delayed work with one target jiffy");
    uint64_t first_deadline = context.work_items[0].deadline_ticks;
    CHECK(context.work_items[0].state ==
              DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED &&
          context.delayed_work_count == 1U && first_deadline != 0U,
          "one-jiffy work enters bounded timer queue");
    CHECK(context.work_items[0].owner_generation == guest.image_generation &&
          context.timer_runtime_owner_generation == guest.image_generation,
          "work and timer runtime retain the owning image generation");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(driver_compat_linux_shim_service_timers_at(
              &binding, &io_rep_case_guest, first_deadline) < 0 &&
          driver_compat_linux_shim_cleanup_timer_runtime(&binding, &guest) < 0 &&
          driver_compat_linux_shim_take_timer_at(
              &binding, &io_rep_case_guest, first_deadline,
              &timer_address_taken, &timer_entry_taken) < 0 &&
          call_cancel(&binding, &io_rep_case_guest, &result) < 0 &&
          context.work_items[0].state == DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED &&
          context.delayed_work_count == 1U,
          "a foreign image cannot service or cancel another image's delayed work");
    uint64_t linux_expires = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, delayed_work + 32U + 16U,
        &linux_expires, sizeof(linux_expires)) == 0 &&
        linux_expires >= UINT64_C(4294667296),
        "guest timer expiry uses target INITIAL_JIFFIES epoch");
    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON, 1U,
        &result) == 0 && result == 0U &&
          context.work_items[0].deadline_ticks == first_deadline,
          "duplicate delayed queue returns false without rescheduling");
    CHECK(driver_compat_linux_shim_service_timers_at(
        &binding, &guest, first_deadline - 1U) == 0 &&
        context.work_items[0].state ==
            DRIVER_COMPAT_LINUX_WORK_ITEM_DELAYED,
        "timer cannot expire before its monotonic deadline");
    CHECK(driver_compat_linux_shim_service_timers_at(
        &binding, &guest, first_deadline) == 0 &&
        context.work_items[0].state ==
            DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING &&
        context.delayed_work_count == 0U,
        "expired timer transfers work into FIFO pending state");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    uint64_t foreign_work = 0U;
    uint32_t foreign_callback = 0U;
    CHECK(driver_compat_linux_shim_take_work(
              &binding, &io_rep_case_guest, &foreign_work, &foreign_callback) == 0 &&
          foreign_work == 0U &&
          context.work_items[0].state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING,
          "a foreign image cannot take pending work");
    puts("PASS queue delay, duplicate handling, and exact expiry boundary");

    CHECK(call_cancel(&binding, &guest, &result) == 0 && result == 1U,
          "cancel expired but not yet running delayed work");
    uint64_t node_next = UINT64_MAX, node_pprev = UINT64_MAX;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, delayed_work + 32U, &node_next, sizeof(node_next)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, delayed_work + 40U, &node_pprev,
            sizeof(node_pprev)) == 0 && !node_next && !node_pprev,
        "cancelled timer node is detached from guest hlist");

    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON, 2000U,
        &result) == 0 && result == 1U,
        "queue long delayed work");
    uint64_t long_deadline = context.work_items[0].deadline_ticks;
    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_MOD_DELAYED_WORK_ON, 1U,
        &result) == 0 && result == 1U &&
          context.work_items[0].deadline_ticks < long_deadline,
        "mod_delayed_work_on advances existing deadline");
    uint64_t moved_deadline = context.work_items[0].deadline_ticks;
    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_MOD_DELAYED_WORK_ON, 0U,
        &result) == 0 && result == 1U &&
          context.work_items[0].state ==
              DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING &&
          context.delayed_work_count == 0U,
        "mod delay zero moves timer directly to pending work");
    CHECK(driver_compat_linux_shim_service_timers_at(
        &binding, &guest, moved_deadline) == 0 &&
        context.work_items[0].state ==
            DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING,
        "stale deadline does not re-expire rescheduled work");
    CHECK(call_cancel(&binding, &guest, &result) == 0 && result == 1U,
          "cancel immediate pending work");
    puts("PASS mod requeue, zero-delay transition, and pending cancellation");

    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON, 2000U,
        &result) == 0 && result == 1U,
        "queue work for pending-timer cancellation");
    CHECK(call_cancel(&binding, &guest, &result) == 0 && result == 1U &&
          context.delayed_work_count == 0U,
        "cancel delayed timer before expiry");

    const char queue_name[] = "test-work";
    const uint64_t queue_name_address = code_size + 0x500U;
    CHECK(driver_compat_x64_guest_copy_to(&guest, queue_name_address,
              queue_name, sizeof(queue_name)) == 0 &&
          guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_ALLOC_WORKQUEUE_KEY,
              (const uint64_t[6]){queue_name_address, 0U, 1U, 0U, 0U, 0U},
              &result) == 0 && result != 0U,
          "allocate an owned workqueue");
    const uint64_t queue_handle = result;
    const uint64_t queue_args[6] = {8192U, queue_handle, delayed_work, 0U, 0U, 0U};
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(guest_call(&binding, &io_rep_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_DESTROY_WORKQUEUE,
              (const uint64_t[6]){queue_handle, 0U, 0U, 0U, 0U, 0U}, &result) < 0 &&
          context.workqueues[0].active == 1U,
          "a foreign image cannot destroy a workqueue");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(guest_call(&binding, &io_rep_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON, queue_args, &result) < 0 &&
          context.work_items[0].state == DRIVER_COMPAT_LINUX_WORK_ITEM_IDLE,
          "a foreign image cannot queue work on the workqueue");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_QUEUE_WORK_ON,
              queue_args, &result) == 0 && result == 1U,
          "queue work on the owned workqueue");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(guest_call(&binding, &io_rep_case_guest, DRIVER_COMPAT_LINUX_SHIM_WORK_BUSY,
              (const uint64_t[6]){delayed_work, 0U, 0U, 0U, 0U, 0U}, &result) < 0,
          "a foreign image cannot inspect an owned work item");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(guest_call(&binding, &io_rep_case_guest,
              DRIVER_COMPAT_LINUX_SHIM_CANCEL_WORK_SYNC,
              (const uint64_t[6]){delayed_work, 0U, 0U, 0U, 0U, 0U}, &result) < 0 &&
          context.work_items[0].state == DRIVER_COMPAT_LINUX_WORK_ITEM_PENDING,
          "a foreign image cannot cancel owned work");
    uint64_t owned_work = 0U;
    uint32_t owned_callback = 0U;
    CHECK(driver_compat_linux_shim_take_work(
              &binding, &guest, &owned_work, &owned_callback) == 1 &&
          owned_work == delayed_work &&
          driver_compat_linux_shim_complete_work(&binding, &io_rep_case_guest,
              owned_work) < 0 &&
          driver_compat_linux_shim_complete_work(&binding, &guest, owned_work) == 0,
          "only the owning image can complete work");
    CHECK(guest_call(&binding, &guest, DRIVER_COMPAT_LINUX_SHIM_DESTROY_WORKQUEUE,
              (const uint64_t[6]){queue_handle, 0U, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U,
          "destroy the drained workqueue");
    puts("PASS workqueue, work, timer and image-generation ownership");

    const uint64_t dql_address = ((uint64_t)code_size + 259U) & ~UINT64_C(3);
    uint8_t dql_bytes[128];
    memset(dql_bytes, 0xA5, sizeof(dql_bytes));
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, dql_address, dql_bytes, sizeof(dql_bytes)) == 0,
        "prepare DQL state with nonzero sentinels");
    const uint64_t dql_args[6] = {dql_address, 0U, 0U, 0U, 0U, 0U};
    int dql_call_rc = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_DQL_RESET, dql_args, &result) == 0 &&
        result == 0U;
    CHECK(dql_call_rc,
        "dql_reset accepts exact target layout");
    uint32_t dql_value = UINT32_MAX;
    uint64_t dql_jiffies = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, dql_address + 4U, &dql_value, sizeof(dql_value)) == 0 &&
        dql_value == UINT32_C(0xA5A5A5A5),
        "dql_reset preserves adj_limit per target implementation");
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, dql_address + 64U, &dql_value, sizeof(dql_value)) == 0 &&
        dql_value == 0U,
        "dql_reset clears limit");
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, dql_address + 84U, &dql_value, sizeof(dql_value)) == 0 &&
        dql_value == UINT32_MAX &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 88U, &dql_jiffies,
            sizeof(dql_jiffies)) == 0 &&
        dql_jiffies >= UINT64_C(4294667296),
        "dql_reset initializes lowest slack and target jiffies epoch");
    const uint32_t dql_ten = 10U, dql_five = 5U, dql_zero = 0U;
    const uint32_t dql_hundred = 100U, dql_max_slack = UINT32_MAX;
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, dql_address + 0U, &dql_ten, sizeof(dql_ten)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 4U, &dql_ten, sizeof(dql_ten)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 8U, &dql_ten, sizeof(dql_ten)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 64U, &dql_five, sizeof(dql_five)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 68U, &dql_zero, sizeof(dql_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 72U, &dql_zero, sizeof(dql_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 76U, &dql_zero, sizeof(dql_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 80U, &dql_zero, sizeof(dql_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 84U, &dql_max_slack,
            sizeof(dql_max_slack)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 96U, &dql_hundred,
            sizeof(dql_hundred)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 100U, &dql_zero,
            sizeof(dql_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, dql_address + 104U, &dql_hundred,
            sizeof(dql_hundred)) == 0,
        "prepare exact DQL queue counters and configured bounds");
    const uint64_t dql_complete_args[6] = {
        dql_address, 10U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
        dql_complete_args, &result) == 0 && result == 0U,
        "dql_completed applies target starvation update");
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, dql_address + 64U, &dql_value, sizeof(dql_value)) == 0 &&
        dql_value == 15U &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 4U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == 25U &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 68U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == 10U,
        "dql_completed raises limit and advances adj_limit/completion count");

    context.monotonic_ticks = 100U;
    CHECK(prepare_dql_state(&guest, dql_address, 40U, 10U, 20U,
        0U, 20U, 0U, 5U, UINT32_MAX, 100U, 0U, 50U,
        UINT64_C(4294667296)) == 0,
        "prepare DQL continuously busy interval for slack decay");
    const uint64_t dql_partial_args[6] = {
        dql_address, 5U, 0U, 0U, 0U, 0U,
    };
    int slack_call_rc = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
        dql_partial_args, &result);
    CHECK(slack_call_rc == 0 && result == 0U,
        "dql_completed handles busy interval");
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, dql_address + 64U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == 10U &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 84U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == UINT32_MAX &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 84U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == UINT32_MAX,
        "dql_completed decays limit after hold time expires");

    context.monotonic_ticks = 0U;
    CHECK(prepare_dql_state(&guest, dql_address, 40U, 10U, 20U,
        0U, 20U, 0U, 5U, UINT32_MAX, 100U, 0U, 50U,
        UINT64_MAX - 10U) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
            dql_partial_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 64U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == 10U,
        "dql_completed uses wrap-safe jiffies hold-time comparison");

    CHECK(prepare_dql_state(&guest, dql_address, 0U, 0U, 5U,
        0U, 0U, 0U, 0U, UINT32_MAX, 40U, 30U, 50U, 0U) == 0,
        "prepare DQL clamp bounds");
    const uint64_t dql_zero_complete_args[6] = {
        dql_address, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
        dql_zero_complete_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, dql_address + 64U, &dql_value,
            sizeof(dql_value)) == 0 && dql_value == 30U,
        "dql_completed clamps limit to configured minimum");
    puts("PASS DQL slack decay, hold-time wrap, and limit clamp");

    const uint64_t alloc_args[6] = {128U, 0U, 0U, UINT32_MAX, 0U, 0U};
    int alloc_result = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB, alloc_args, &result);
    CHECK(alloc_result == 0 && result != 0U,
        "allocate a tracked linear skb with target layout");
    uint64_t skb = result;
    uint64_t skb_head = 0U;
    uint32_t skb_users = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 200U, &skb_head, sizeof(skb_head)) == 0 &&
        skb_head != 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 220U, &skb_users, sizeof(skb_users)) == 0 &&
        skb_users == 1U,
        "allocator establishes head and users ownership fields");
    const uint64_t unknown_skb_args[6] = {
        skb + 16U, 64U, 0U, 0U, 0U, 0U,
    };
    io_rep_case_guest = guest;
    CHECK(guest_call(&binding, &io_rep_case_guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
        unknown_skb_args, &result) != 0,
        "consume rejects non-owned skb addresses");
    /* The rejected hostcall faults this guest; restore a halted guest for the
     * remaining ownership checks using a fresh isolated instance. */
    CHECK(driver_compat_linux_shim_workqueues_quiescent(&binding),
          "old image has no live work or timers before releasing its context");
    io_rep_case_guest = guest;
    io_rep_case_guest.image_generation = UINT64_MAX;
    CHECK(driver_compat_linux_shim_cleanup_timer_runtime(
              &binding, &io_rep_case_guest) < 0 &&
          driver_compat_linux_shim_cleanup_timer_runtime(&binding, &guest) == 0,
          "only the owning image can release its idle timer runtime");
    driver_compat_x64_destroy(&guest);
    guest = (driver_compat_x64_instance_t)DRIVER_COMPAT_X64_INSTANCE_INIT;
    context.skb_allocation_count = 0U;
    context.skb_reserved = 0U;
    memset(context.skb_allocations, 0, sizeof(context.skb_allocations));
    CHECK(driver_compat_linux_shim_binding_init(
        &binding, &profile, &context) == 0,
        "rebind skb profile after fail-closed unknown pointer");
    int skb_init_result = driver_compat_x64_init_protected(
        &guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0]));
    CHECK(skb_init_result == 0,
        "initialize guest for skb owner checks");
    guest.hostcall_profile_id = binding.profile_id;
    CHECK(driver_compat_x64_start(&guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&guest) == DRIVER_COMPAT_X64_STEP_HALTED,
          "halt guest for skb owner checks");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_INIT_TIMER_KEY,
        init_timer_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_to(
            &guest, delayed_work + 24U, &callback_entry,
            sizeof(callback_entry)) == 0,
        "restore delayed-work ABI in the fresh guest instance");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB, alloc_args, &result) == 0 &&
        result != 0U,
        "allocate tracked skb for refcount validation");
    skb = result;
    uint32_t two_refs = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, skb + 220U, &two_refs, sizeof(two_refs)) == 0,
        "prepare shared skb refcount");
    const uint64_t napi_consume_args[6] = {skb, 64U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
        napi_consume_args, &result) == 0 && result == 0U,
        "NAPI consume drops one shared reference");
    skb_users = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 220U, &skb_users, sizeof(skb_users)) == 0 &&
        skb_users == 1U && context.skb_allocation_count == 1U,
        "shared reference keeps tracked skb allocations live");
    const uint64_t consume_args[6] = {skb, 0U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        consume_args, &result) == 0 && result == 0U &&
        context.skb_allocation_count == 0U,
        "final consume releases owned head and skb aliases");
    const uint64_t napi_address =
        ((uint64_t)code_size + 512U + 7U) & ~UINT64_C(7);
    const uint64_t device_address =
        ((uint64_t)code_size + 1024U + 7U) & ~UINT64_C(7);
    const uint64_t mac_address_pointer =
        ((uint64_t)code_size + 2048U + 7U) & ~UINT64_C(7);
    const uint8_t interface_mac[6] = {0x02U, 0x10U, 0x20U, 0x30U, 0x40U, 0x50U};
    const uint8_t broadcast_mac[6] = {
        0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU,
    };
    const uint8_t addr_len = 6U;
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, napi_address + 56U, &device_address,
        sizeof(device_address)) == 0,
        "prepare exact NAPI-to-device pointer");
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, device_address + 1072U, &mac_address_pointer,
        sizeof(mac_address_pointer)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, device_address + 853U, &addr_len, sizeof(addr_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, mac_address_pointer, interface_mac,
            sizeof(interface_mac)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, device_address + 1104U, broadcast_mac,
            sizeof(broadcast_mac)) == 0,
        "prepare exact net_device address and broadcast fields");
    const uint64_t napi_alloc_args[6] = {
        napi_address, 128U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
        napi_alloc_args, &result) == 0 && result != 0U,
        "NAPI allocator returns a tracked RX skb");
    skb = result;
    const uint64_t napi_skb_put_args[6] = {
        skb, 128U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
        napi_skb_put_args, &result) == 0 && result != 0U,
        "skb_put returns the owned NAPI buffer's previous tail pointer");
    uint64_t napi_skb_put_pointer = result;
    uint64_t napi_skb_dev = 0U;
    uint64_t napi_skb_head = 0U;
    uint64_t napi_skb_data = 0U;
    uint32_t napi_tail = 0U, napi_end = 0U, napi_true_size = 0U;
    uint32_t napi_len = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 16U, &napi_skb_dev, sizeof(napi_skb_dev)) == 0 &&
        napi_skb_dev == device_address &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 200U, &napi_skb_head,
            sizeof(napi_skb_head)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 208U, &napi_skb_data,
            sizeof(napi_skb_data)) == 0 &&
        napi_skb_data == napi_skb_head + 64U &&
        napi_skb_put_pointer == napi_skb_data &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 188U, &napi_tail, sizeof(napi_tail)) == 0 &&
        napi_tail == 192U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 112U, &napi_len, sizeof(napi_len)) == 0 &&
        napi_len == 128U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 192U, &napi_end, sizeof(napi_end)) == 0 &&
        napi_end == 192U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 216U, &napi_true_size,
            sizeof(napi_true_size)) == 0 &&
        napi_true_size == 768U,
        "skb_put advances NAPI RX tail/length within 64-byte-headroom buffer");
    const uint8_t napi_payload[] = {0x45U, 0x00U, 0x00U, 0x2AU};
    uint8_t napi_payload_readback[sizeof(napi_payload)] = {0};
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, napi_skb_put_pointer, napi_payload,
        sizeof(napi_payload)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, napi_skb_put_pointer, napi_payload_readback,
            sizeof(napi_payload_readback)) == 0 &&
        memcmp(napi_payload, napi_payload_readback,
               sizeof(napi_payload)) == 0,
        "skb_put data pointer receives and preserves RX packet bytes");
    puts("PASS skb_put range, tailroom, length, and RX data pointer");
    const uint64_t trim_args[6] = {skb, 80U, 0U, 0U, 0U, 0U};
    int trim_status = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM,
        trim_args, &result);
    CHECK(trim_status == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 188U, &napi_tail, sizeof(napi_tail)) == 0 &&
        napi_tail == 144U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 112U, &napi_len, sizeof(napi_len)) == 0 &&
        napi_len == 80U,
        "skb_trim shortens a tracked linear skb and moves tail to data+len");
    const uint64_t trim_no_grow_args[6] = {skb, 100U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM,
        trim_no_grow_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 188U, &napi_tail, sizeof(napi_tail)) == 0 &&
        napi_tail == 144U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 112U, &napi_len, sizeof(napi_len)) == 0 &&
        napi_len == 80U,
        "skb_trim request at/above len is a validated no-op");
    const uint8_t ethernet_header[14] = {
        0x02U, 0x10U, 0x20U, 0x30U, 0x40U, 0x50U,
        0x02U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU,
        0x08U, 0x00U,
    };
    const uint64_t eth_type_args[6] = {
        skb, device_address, 0U, 0U, 0U, 0U,
    };
    int eth_write_status = driver_compat_x64_guest_copy_to(
        &guest, napi_skb_data, ethernet_header,
        sizeof(ethernet_header));
    int eth_call_status = eth_write_status == 0 ? guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS,
            eth_type_args, &result) : -1;
    CHECK(eth_write_status == 0 && eth_call_status == 0 && result == 8U,
        "eth_type_trans parses and returns Ethernet-II protocol");
    uint64_t eth_skb_dev = 0U, eth_skb_data = 0U;
    uint16_t eth_protocol = 0U, eth_mac_header = 0U;
    uint32_t eth_len = 0U;
    uint8_t eth_pkt_type = 0xFFU;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 16U, &eth_skb_dev, sizeof(eth_skb_dev)) == 0 &&
        eth_skb_dev == device_address &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 180U, &eth_protocol, sizeof(eth_protocol)) == 0 &&
        eth_protocol == 8U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 186U, &eth_mac_header,
            sizeof(eth_mac_header)) == 0 && eth_mac_header == 64U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 128U, &eth_pkt_type, sizeof(eth_pkt_type)) == 0 &&
        (eth_pkt_type & 7U) == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 208U, &eth_skb_data, sizeof(eth_skb_data)) == 0 &&
        eth_skb_data == napi_skb_data + 14U &&
        driver_compat_x64_guest_copy_from(
            &guest, skb + 112U, &eth_len, sizeof(eth_len)) == 0 &&
        eth_len == 66U,
        "eth_type_trans sets dev/mac/protocol/host type and pulls L2 header");
    puts("PASS eth_type_trans Ethernet-II parsing and host packet classification");
    const uint32_t expected_napi_id = 0x1234U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, napi_address + 284U, &expected_napi_id,
            sizeof(expected_napi_id)) == 0,
        "set pinned NAPI ID for napi_get_frags");
    const uint64_t get_frags_args[6] = {
        napi_address, 0U, 0U, 0U, 0U, 0U,
    };
    const uint32_t skb_count_before_frags = context.skb_allocation_count;
    int get_frags_status = guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_GET_FRAGS,
        get_frags_args, &result);
    CHECK(get_frags_status == 0 && result != 0U &&
        context.skb_allocation_count == skb_count_before_frags + 1U,
        "napi_get_frags allocates one tracked GRO skb when slot is empty");
    uint64_t frags_skb = result, napi_frags_skb = 0U, frags_dev = 0U;
    uint32_t frags_napi_id = 0U, frags_tail = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
            &guest, napi_address + 256U, &napi_frags_skb,
            sizeof(napi_frags_skb)) == 0 && napi_frags_skb == frags_skb &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 16U, &frags_dev, sizeof(frags_dev)) == 0 &&
            frags_dev == device_address &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 160U, &frags_napi_id,
            sizeof(frags_napi_id)) == 0 &&
            frags_napi_id == expected_napi_id &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 188U, &frags_tail,
            sizeof(frags_tail)) == 0 && frags_tail == 64U,
        "napi_get_frags sets napi->skb, device, id, and NAPI headroom");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_GET_FRAGS,
        get_frags_args, &result) == 0 && result == frags_skb &&
        context.skb_allocation_count == skb_count_before_frags + 1U,
        "napi_get_frags reuses only its tracked existing skb");
    context.netdev_lifecycle_count = 1U;
    context.netdev_lifecycles[0] = (driver_compat_linux_netdev_lifecycle_t){
        .netdev_address = device_address,
        .state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED,
        .active = 1U,
    };
    uint64_t jumbo_page = 0U, jumbo_page_handle = 0U;
    uint64_t jumbo_head = 0U, jumbo_end = 0U, jumbo_truesize = 0U;
    const uint32_t jumbo_len = 4000U;
    const uint64_t alloc_page_args[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    int jumbo_page_alloc_rc = guest_call(
        &binding, &guest, DRIVER_COMPAT_LINUX_SHIM_ALLOC_PAGES,
        alloc_page_args, &result);
    jumbo_page_handle = result;
    uint32_t jumbo_page_slot = UINT32_MAX;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_PAGE_ALLOCATION_MAX; ++i)
        if (context.page_allocations[i].active == 1U &&
            context.page_allocations[i].guest_page_handle == jumbo_page_handle) {
            jumbo_page_slot = i;
            jumbo_page = context.page_allocations[i].guest_address;
            break;
        }
    CHECK(jumbo_page_alloc_rc == 0 && jumbo_page && jumbo_page_handle &&
        jumbo_page_slot != UINT32_MAX,
        "allocate exact tracked RX page and struct-page aliases");
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, frags_skb + 200U, &jumbo_head, sizeof(jumbo_head)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 192U, &jumbo_end, sizeof(uint32_t)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 216U, &jumbo_truesize,
            sizeof(uint32_t)) == 0,
        "read napi_get_frags head layout before jumbo trim");
    uint64_t jumbo_shared = jumbo_head + jumbo_end;
    uint64_t jumbo_frag = jumbo_shared + 48U;
    const uint8_t page_flags[8] = {0};
    const int32_t page_mapcount = -1;
    const uint32_t page_refcount = 1U;
    const uint32_t zero_u32 = 0U, one_u32 = 1U;
    const uint32_t initial_skb_len = 0U;
    int jumbo_seed_rc =
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_page_handle, page_flags, sizeof(page_flags)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_page_handle + 48U, &page_mapcount,
            sizeof(page_mapcount)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_page_handle + 52U, &page_refcount,
            sizeof(page_refcount)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_shared + 2U, &one_u32, sizeof(uint8_t)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_shared + 32U, &one_u32, sizeof(one_u32)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_frag, &jumbo_page_handle,
            sizeof(jumbo_page_handle)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_frag + 8U, &jumbo_len, sizeof(jumbo_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_frag + 12U, &zero_u32, sizeof(zero_u32)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 112U, &jumbo_len, sizeof(jumbo_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 116U, &jumbo_len, sizeof(jumbo_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 216U,
            &(uint32_t){(uint32_t)jumbo_truesize + 4096U},
            sizeof(uint32_t)) == 0;
    context.page_allocations[jumbo_page_slot].dma_iova = 0x200000U;
    context.page_allocations[jumbo_page_slot].dma_offset = 0U;
    context.page_allocations[jumbo_page_slot].dma_size = 4096U;
    context.page_allocations[jumbo_page_slot].dma_direction = 2U;
    context.page_allocations[jumbo_page_slot].dma_state = 2U;
    const uint64_t jumbo_trim_args[6] = {
        frags_skb, jumbo_len - 4U, 0U, 0U, 0U, 0U,
    };
    int jumbo_trim_rc = jumbo_seed_rc ? guest_call(
        &binding, &guest, DRIVER_COMPAT_LINUX_SHIM_PSKB_TRIM,
        jumbo_trim_args, &result) : -1;
    uint32_t jumbo_observed = 0U, frag_len_after_trim = 0U;
    CHECK(jumbo_trim_rc == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 112U, &jumbo_observed,
            sizeof(jumbo_observed)) == 0 && jumbo_observed == jumbo_len - 4U &&
        driver_compat_x64_guest_copy_from(
            &guest, frags_skb + 116U, &jumbo_observed,
            sizeof(jumbo_observed)) == 0 && jumbo_observed == jumbo_len - 4U &&
        driver_compat_x64_guest_copy_from(
            &guest, jumbo_frag + 8U, &frag_len_after_trim,
            sizeof(frag_len_after_trim)) == 0 &&
        frag_len_after_trim == jumbo_len - 4U &&
        context.page_allocations[jumbo_page_slot].skb_frag_refs == 1U,
        "___pskb_trim strips exactly the four-byte FCS from a CPU-owned final frag");
    puts("PASS ___pskb_trim exact e1000 FCS trim on tracked CPU-owned page fragment");
    context.page_allocations[jumbo_page_slot].skb_frag_refs = 0U;
    context.page_allocations[jumbo_page_slot].dma_state = 2U;
    /* Restore napi_get_frags to its empty GRO state before exercising the
     * ordinary owner release path below. */
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, jumbo_shared, (const uint8_t[320]){0}, 320U) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, jumbo_shared + 32U, &one_u32, sizeof(one_u32)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 112U, &initial_skb_len,
            sizeof(initial_skb_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 116U, &initial_skb_len,
            sizeof(initial_skb_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, frags_skb + 216U, &jumbo_truesize,
            sizeof(uint32_t)) == 0,
        "restore napi_get_frags metadata after exact trim test");
    const uint64_t free_page_args[6] = {
        jumbo_page_handle, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(write_u32(&guest,
              jumbo_page_handle + context.guest_struct_page_refcount_offset,
              0U) == 0 &&
        guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_FOLIO_PUT,
        free_page_args, &result) == 0 && result == 0U &&
        context.page_allocations[jumbo_page_slot].active == 0U,
        "__folio_put releases tracked jumbo page only after final ref and DMA lease");
    puts("PASS __folio_put exact order-0 page release and ownership cleanup");
    const uint64_t free_frags_args[6] = {
        frags_skb, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        free_frags_args, &result) == 0 && result == 0U,
        "release napi_get_frags tracked skb");
    napi_frags_skb = 0U;
    CHECK(driver_compat_x64_guest_copy_to(
            &guest, napi_address + 256U, &napi_frags_skb,
            sizeof(napi_frags_skb)) == 0,
        "clear NAPI skb slot after tracked release");
    puts("PASS napi_get_frags exact pinned allocation and reuse semantics");
    for (uint8_t expected_packet_type = 1U;
         expected_packet_type <= 3U; ++expected_packet_type) {
        const uint64_t class_alloc_args[6] = {
            napi_address, 64U, 0U, 0U, 0U, 0U,
        };
        CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
            class_alloc_args, &result) == 0 && result != 0U,
            "allocate tracked skb for packet-type classification");
        uint64_t class_skb = result;
        const uint64_t class_put_args[6] = {
            class_skb, 64U, 0U, 0U, 0U, 0U,
        };
        CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
            class_put_args, &result) == 0 && result != 0U,
            "reserve Ethernet frame for packet-type classification");
        uint8_t class_header[14] = {
            0U, 0U, 0U, 0U, 0U, 0U,
            0x02U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU,
            0x08U, 0x00U,
        };
        if (expected_packet_type == 1U) {
            memcpy(class_header, broadcast_mac, sizeof(broadcast_mac));
        } else if (expected_packet_type == 2U) {
            const uint8_t multicast[6] = {
                0x01U, 0x00U, 0x5EU, 0x00U, 0x00U, 0x01U,
            };
            memcpy(class_header, multicast, sizeof(multicast));
        } else {
            const uint8_t otherhost[6] = {
                0x02U, 0x99U, 0x88U, 0x77U, 0x66U, 0x55U,
            };
            memcpy(class_header, otherhost, sizeof(otherhost));
        }
        uint64_t class_data = result;
        CHECK(driver_compat_x64_guest_copy_to(
            &guest, class_data, class_header, sizeof(class_header)) == 0 &&
            guest_call(&binding, &guest,
                DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS,
                (const uint64_t[6]){class_skb, device_address,
                                    0U, 0U, 0U, 0U}, &result) == 0 &&
            result == 8U,
            "eth_type_trans parses Ethernet-II packet class");
        uint8_t class_pkt_type = 0xFFU;
        CHECK(driver_compat_x64_guest_copy_from(
            &guest, class_skb + 128U, &class_pkt_type,
            sizeof(class_pkt_type)) == 0 &&
            (class_pkt_type & 7U) == expected_packet_type,
            "eth_type_trans sets broadcast/multicast/otherhost packet type");
        CHECK(guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
            (const uint64_t[6]){class_skb, 64U, 0U, 0U, 0U, 0U},
            &result) == 0,
            "consume packet-type classification skb");
    }
    puts("PASS eth_type_trans broadcast/multicast/otherhost classification");
    puts("PASS skb_trim linear range, ownership, and no-grow semantics");
    const uint64_t napi_consume_args2[6] = {skb, 64U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_CONSUME_SKB,
        napi_consume_args2, &result) == 0 && result == 0U &&
        context.skb_allocation_count == 0U,
        "NAPI RX skb consume releases tracked linear allocations");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
        alloc_args, &result) == 0 && result != 0U,
        "allocate tracked skb for pskb expansion");
    skb = result;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 200U, &skb_head, sizeof(skb_head)) == 0,
        "read source skb head alias");
    const uint8_t skb_payload[] = {0x34U, 0x12U, 0xA5U, 0x5AU};
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, skb_head + 8U, skb_payload, sizeof(skb_payload)) == 0,
        "set owned linear skb bytes before reallocation");
    const uint64_t expand_args[6] = {skb, 0U, 0U, 0x820U, 0U, 0U};
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_EXPAND_HEAD,
        expand_args, &result) == 0 && (int64_t)result == 0,
        "pskb_expand_head handles exact no-size-change private skb call");
    uint64_t expanded_head = 0U;
    uint8_t copied_payload[sizeof(skb_payload)] = {0};
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, skb + 200U, &expanded_head, sizeof(expanded_head)) == 0 &&
        expanded_head != skb_head &&
        driver_compat_x64_guest_copy_from(
            &guest, expanded_head + 8U, copied_payload,
            sizeof(copied_payload)) == 0 &&
        memcmp(copied_payload, skb_payload, sizeof(skb_payload)) == 0,
        "pskb_expand_head copies payload and rebases tracked head");
    const uint64_t expanded_consume_args[6] = {
        skb, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB,
        expanded_consume_args, &result) == 0 && result == 0U &&
        context.skb_allocation_count == 0U,
        "expanded skb owner frees replacement head exactly once");
    puts("PASS linear skb allocation, refcounted consume, and ownership rejection");

    puts("PASS NAPI skb device/headroom/alignment/truesize semantics");
    puts("PASS exact dql_reset fields, preserved adj_limit, and jiffies epoch");
    puts("PASS exact dql_completed starvation/limit update");
    puts("PASS pskb_expand_head exact e1000 no-size-change copy/rebase");

    const uint64_t qdisc_address =
        ((uint64_t)code_size + 1023U + 7U) & ~UINT64_C(7);
    const uint64_t txq_address = qdisc_address + 512U;
    const uint64_t qdisc_pointer = qdisc_address;
    const uint32_t running_queue_state = 0U;
    const uint32_t stopped_queue_state = 1U;
    const uint64_t schedule_args[6] = {
        txq_address, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, txq_address + 8U, &qdisc_pointer,
        sizeof(qdisc_pointer)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, txq_address + 208U, &running_queue_state,
            sizeof(running_queue_state)) == 0,
        "prepare exact netdev_queue with running state and qdisc");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE,
        schedule_args, &result) == 0 && result == 0U &&
        context.qdisc_schedule_count == 1U,
        "schedule qdisc once into bounded runner queue");
    uint64_t qdisc_state = 0U;
    uint64_t qdisc_next = UINT64_MAX;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, qdisc_address + 216U, &qdisc_state,
        sizeof(qdisc_state)) == 0 && (qdisc_state & 1U) != 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, qdisc_address + 232U, &qdisc_next,
            sizeof(qdisc_next)) == 0 && qdisc_next == 0U,
        "schedule sets Linux qdisc bit and next_sched linkage");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE,
        schedule_args, &result) == 0 && result == 0U &&
        context.qdisc_schedule_count == 1U,
        "duplicate qdisc schedule is de-duplicated");
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, txq_address + 208U, &stopped_queue_state,
        sizeof(stopped_queue_state)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_SCHEDULE_QUEUE,
            schedule_args, &result) == 0 && result == 0U &&
        context.qdisc_schedule_count == 1U,
        "stopped tx queue exits before qdisc scheduling");
    const uint32_t driver_and_stack_stopped = 3U;
    const uint64_t wake_args[6] = {
        txq_address, 0U, 0U, 0U, 0U, 0U,
    };
    uint32_t queue_state_after_wake = UINT32_MAX;
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, txq_address + 208U, &driver_and_stack_stopped,
        sizeof(driver_and_stack_stopped)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NETIF_TX_WAKE_QUEUE,
            wake_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, txq_address + 208U, &queue_state_after_wake,
            sizeof(queue_state_after_wake)) == 0 &&
        queue_state_after_wake == 2U && context.qdisc_schedule_count == 1U,
        "wake clears only DRV_XOFF and queues already scheduled qdisc once");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NETIF_TX_WAKE_QUEUE,
        wake_args, &result) == 0 && result == 0U &&
        context.qdisc_schedule_count == 1U,
        "wake without DRV_XOFF has no effect");
    puts("PASS exact qdisc scheduling state, de-duplication, and XOFF guard");

    const uint64_t napi_complete_address =
        ((uint64_t)code_size + 3071U + 7U) & ~UINT64_C(7);
    const uint64_t napi_device_address = napi_complete_address + 512U;
    const uint64_t napi_self = napi_complete_address;
    const uint64_t napi_rx_head = napi_complete_address + 264U;
    const uint64_t napi_state_scheduled = 1U;
    const uint64_t napi_state_npsvc = 8U;
    const uint64_t napi_zero = 0U;
    const uint32_t napi_zero32 = 0U;
    const uint32_t napi_list_owner_none = UINT32_MAX;
    const uint64_t napi_complete_args[6] = {
        napi_complete_address, 1U, 0U, 0U, 0U, 0U,
    };
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, napi_complete_address, &napi_self, sizeof(napi_self)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 8U, &napi_self, sizeof(napi_self)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 16U, &napi_state_scheduled,
            sizeof(napi_state_scheduled)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 28U, &napi_zero32,
            sizeof(napi_zero32)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 32U, &napi_zero, sizeof(napi_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 52U, &napi_list_owner_none,
            sizeof(napi_list_owner_none)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 56U, &napi_device_address,
            sizeof(napi_device_address)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 256U, &napi_zero, sizeof(napi_zero)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_rx_head, &napi_rx_head, sizeof(napi_rx_head)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_rx_head + 8U, &napi_rx_head,
            sizeof(napi_rx_head)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &guest, napi_complete_address + 280U, &napi_zero32,
            sizeof(napi_zero32)) == 0,
        "prepare exact empty NAPI state and initialized lists");
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_COMPLETE_DONE,
        napi_complete_args, &result) == 0 && result == 1U,
        "complete empty Ubuntu NAPI poll and clear scheduled state");
    uint64_t napi_state_after = UINT64_MAX;
    CHECK(driver_compat_x64_guest_copy_from(
        &guest, napi_complete_address + 16U, &napi_state_after,
        sizeof(napi_state_after)) == 0 && napi_state_after == 0U,
        "NAPI completion clears SCHED for empty poll lists");
    const uint64_t napi_early_args[6] = {
        napi_complete_address, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(driver_compat_x64_guest_copy_to(
        &guest, napi_complete_address + 16U, &napi_state_npsvc,
        sizeof(napi_state_npsvc)) == 0 &&
        guest_call(&binding, &guest,
            DRIVER_COMPAT_LINUX_SHIM_NAPI_COMPLETE_DONE,
            napi_early_args, &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &guest, napi_complete_address + 16U, &napi_state_after,
            sizeof(napi_state_after)) == 0 && napi_state_after == 8U,
        "NPSVC completion returns false without changing state");
    puts("PASS bounded NAPI completion state transitions and early return");

    CHECK(call_work(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_QUEUE_DELAYED_WORK_ON, 1U,
        &result) == 0 && result == 1U,
        "queue work for running-cancel guard");
    uint64_t running_deadline = context.work_items[0].deadline_ticks;
    CHECK(driver_compat_linux_shim_service_timers_at(
        &binding, &guest, running_deadline) == 0,
        "expire work before running-cancel guard");
    uint64_t work_address = 0U;
    uint32_t callback = 0U;
    CHECK(driver_compat_linux_shim_take_work(
        &binding, &guest, &work_address, &callback) == 1 &&
        work_address == delayed_work && callback == callback_entry,
        "take serialized work callback");
    const uint64_t cancel_args[6] = {
        delayed_work, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &guest,
        DRIVER_COMPAT_LINUX_SHIM_CANCEL_DELAYED_WORK_SYNC,
        cancel_args, &result) != 0 &&
          guest.state == DRIVER_COMPAT_X64_FAULTED,
        "synchronous self-cancel fails closed for running callback");
    puts("PASS delayed cancellation and running self-cancel fail-closed");

    CHECK(driver_compat_linux_shim_binding_init(
        &invalid_dql_binding, &profile, &invalid_dql_context) == 0,
        "bind exact DQL profile for invalid-count test");
    CHECK(driver_compat_x64_init_protected(
        &invalid_dql_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize isolated guest for invalid DQL count");
    invalid_dql_guest.hostcall_profile_id = invalid_dql_binding.profile_id;
    CHECK(driver_compat_x64_start(&invalid_dql_guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&invalid_dql_guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
        "halt invalid-count guest");
    const uint64_t invalid_dql_address =
        ((uint64_t)code_size + 259U) & ~UINT64_C(3);
    CHECK(prepare_dql_state(&invalid_dql_guest, invalid_dql_address,
        1U, 0U, 10U, 0U, 0U, 0U, 1U, UINT32_MAX,
        100U, 0U, 50U, UINT64_C(4294667296)) == 0,
        "prepare DQL state with one queued object");
    const uint64_t invalid_dql_args[6] = {
        invalid_dql_address, 2U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&invalid_dql_binding, &invalid_dql_guest,
        DRIVER_COMPAT_LINUX_SHIM_DQL_COMPLETED,
        invalid_dql_args, &result) != 0 &&
        invalid_dql_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "dql_completed rejects completion counts beyond queued objects");
    puts("PASS invalid DQL completion count fails closed");

    CHECK(driver_compat_linux_shim_binding_init(
        &unregister_binding, &profile, &unregister_context) == 0,
        "bind exact netdev profile for unregister boundary");
    CHECK(driver_compat_x64_init_protected(
        &unregister_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize guest for unregistered netdev rejection");
    unregister_guest.hostcall_profile_id = unregister_binding.profile_id;
    CHECK(driver_compat_x64_start(&unregister_guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&unregister_guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
        "halt guest for netdev lifecycle test");
    const uint64_t unregistered_dev =
        ((uint64_t)code_size + 5000U + 7U) & ~UINT64_C(7);
    const uint64_t unregistered_netdev_ops = 2U;
    CHECK(driver_compat_x64_guest_copy_to(
        &unregister_guest, unregistered_dev + 8U,
        &unregistered_netdev_ops, sizeof(unregistered_netdev_ops)) == 0,
        "prepare ABI-sized guest net_device pointer fields");
    const uint64_t unregister_args[6] = {
        unregistered_dev, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&unregister_binding, &unregister_guest,
        DRIVER_COMPAT_LINUX_SHIM_UNREGISTER_NETDEV,
        unregister_args, &result) != 0 &&
        unregister_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "unregister without tracked endpoint lifecycle fails closed");
    puts("PASS netdev unregister rejects untracked lifecycle");

    driver_compat_x64_destroy(&unregister_guest);
    unregister_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_x64_init_protected(
        &unregister_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize guest for untracked free_netdev rejection");
    unregister_guest.hostcall_profile_id = unregister_binding.profile_id;
    CHECK(driver_compat_x64_start(&unregister_guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&unregister_guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
        "halt untracked free_netdev guest");
    const uint64_t free_args[6] = {
        unregistered_dev, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&unregister_binding, &unregister_guest,
        DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV,
        free_args, &result) != 0 &&
        unregister_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "free_netdev rejects unknown and double-freed pointers");
    puts("PASS netdev free rejects untracked/double-free pointer");

    driver_compat_x64_destroy(&unregister_guest);
    unregister_guest = (driver_compat_x64_instance_t)
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    unregister_context.netdev_lifecycle_count = 1U;
    unregister_context.netdev_lifecycles[0] =
        (driver_compat_linux_netdev_lifecycle_t){
            .netdev_address = unregistered_dev,
            .state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED,
            .active = 1U,
        };
    CHECK(driver_compat_x64_init_protected(
        &unregister_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize guest for registered netdev free rejection");
    unregister_guest.hostcall_profile_id = unregister_binding.profile_id;
    CHECK(driver_compat_x64_start(&unregister_guest, 1U, 32U) == 0 &&
          driver_compat_x64_step(&unregister_guest) ==
              DRIVER_COMPAT_X64_STEP_HALTED,
        "halt registered free_netdev guest");
    CHECK(guest_call(&unregister_binding, &unregister_guest,
        DRIVER_COMPAT_LINUX_SHIM_FREE_NETDEV,
        free_args, &result) != 0 &&
        unregister_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "free_netdev rejects registered net_device ownership");
    puts("PASS netdev free rejects registered ownership");
    static driver_compat_linux_runner_context_t trim_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t trim_binding = {0};
    static driver_compat_x64_instance_t trim_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
        &trim_binding, &profile, &trim_context) == 0 &&
        driver_compat_x64_init_protected(
            &trim_guest, code, code_size, data, sizeof(data), 0U,
            imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize isolated guest for nonlinear skb trim rejection");
    trim_guest.hostcall_profile_id = trim_binding.profile_id;
    CHECK(driver_compat_x64_start(&trim_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&trim_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "halt isolated nonlinear skb trim guest");
    const uint64_t final_alloc_args[6] = {64U, 0U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&trim_binding, &trim_guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
        final_alloc_args, &result) == 0 && result != 0U,
        "allocate tracked skb for nonlinear trim rejection");
    uint64_t nonlinear_skb = result;
    const uint64_t invalid_trim_args[6] = {
        nonlinear_skb, 16U, 0U, 0U, 0U, 0U,
    };
    CHECK(write_u32(&trim_guest, nonlinear_skb + 116U, 1U) == 0 &&
        guest_call(&trim_binding, &trim_guest,
            DRIVER_COMPAT_LINUX_SHIM_SKB_TRIM,
            invalid_trim_args, &result) != 0 &&
        trim_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "skb_trim rejects nonlinear tracked skb state fail closed");
    puts("PASS skb_trim rejects nonlinear skb state");
    driver_compat_x64_destroy(&trim_guest);
    static driver_compat_linux_runner_context_t pad_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t pad_binding = {0};
    static driver_compat_x64_instance_t pad_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
        &pad_binding, &profile, &pad_context) == 0 &&
        driver_compat_x64_init_protected(
            &pad_guest, code, code_size, data, sizeof(data), 0U,
            imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&pad_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&pad_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize isolated guest for Ethernet minimum-frame padding");
    pad_guest.hostcall_profile_id = pad_binding.profile_id;
    CHECK(guest_call(&pad_binding, &pad_guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
        (const uint64_t[6]){128U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result != 0U,
        "allocate exact tracked skb for __skb_pad");
    uint64_t pad_skb = result;
    CHECK(guest_call(&pad_binding, &pad_guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
        (const uint64_t[6]){pad_skb, 20U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result != 0U,
        "create short linear Ethernet frame for __skb_pad");
    uint64_t pad_tail = 0U, pad_data = 0U;
    uint32_t pad_len = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &pad_guest, pad_skb + 188U, &pad_tail, sizeof(uint32_t)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &pad_guest, pad_skb + 208U, &pad_data, sizeof(pad_data)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &pad_guest, pad_skb + 112U, &pad_len, sizeof(pad_len)) == 0 &&
        pad_len == 20U && pad_tail >= 20U,
        "read tracked skb data/tail before padding");
    uint8_t canary[40];
    memset(canary, 0xA5, sizeof(canary));
    CHECK(driver_compat_x64_guest_copy_to(
        &pad_guest, pad_data + pad_len, canary, sizeof(canary)) == 0 &&
        guest_call(&pad_binding, &pad_guest,
            DRIVER_COMPAT_LINUX_SHIM_SKB_PAD,
            (const uint64_t[6]){pad_skb, 40U, 1U, 0U, 0U, 0U},
            &result) == 0 && result == 0U,
        "__skb_pad zeroes Ethernet minimum-frame tail without changing length");
    uint8_t padded[40];
    uint32_t tail_after = 0U, len_after = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &pad_guest, pad_data + pad_len, padded, sizeof(padded)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &pad_guest, pad_skb + 188U, &tail_after, sizeof(tail_after)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &pad_guest, pad_skb + 112U, &len_after, sizeof(len_after)) == 0 &&
        tail_after == pad_tail && len_after == pad_len,
        "verify __skb_pad preserves skb tail and length");
    for (uint32_t i = 0; i < sizeof(padded); ++i)
        if (padded[i] != 0U) {
            fputs("FAIL __skb_pad zero fill\n", stderr);
            return 1;
        }
    puts("PASS __skb_pad exact linear ETH_ZLEN zero-fill fast path");
    uint8_t copy_source[20], copied_result[4] = {0};
    for (uint32_t i = 0; i < sizeof(copy_source); ++i)
        copy_source[i] = (uint8_t)(0x40U + i);
    uint64_t copy_destination =
        pad_guest.gpr[DRIVER_COMPAT_X64_RSP] - 32U;
    CHECK(driver_compat_x64_guest_copy_to(
        &pad_guest, pad_data, copy_source, sizeof(copy_source)) == 0 &&
        guest_call(&pad_binding, &pad_guest,
            DRIVER_COMPAT_LINUX_SHIM_SKB_COPY_BITS,
            (const uint64_t[6]){pad_skb, 14U, copy_destination, 4U, 0U, 0U},
            &result) == 0 && result == 0U &&
        driver_compat_x64_guest_copy_from(
            &pad_guest, copy_destination, copied_result,
            sizeof(copied_result)) == 0 &&
        memcmp(copied_result, copy_source + 14U, sizeof(copied_result)) == 0,
        "skb_copy_bits copies exact linear Ethernet header slice to guest stack");
    CHECK(guest_call(&pad_binding, &pad_guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_COPY_BITS,
        (const uint64_t[6]){pad_skb, 18U, copy_destination, 4U, 0U, 0U},
        &result) != 0 && pad_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "skb_copy_bits rejects reads crossing skb length");
    puts("PASS skb_copy_bits tracked linear copy and range rejection");
    driver_compat_x64_destroy(&pad_guest);
    static driver_compat_linux_runner_context_t pskb_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t pskb_binding = {0};
    static driver_compat_x64_instance_t pskb_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
        &pskb_binding, &profile, &pskb_context) == 0 &&
        driver_compat_x64_init_protected(
            &pskb_guest, code, code_size, data, sizeof(data), 0U,
            imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&pskb_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&pskb_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize isolated guest for __pskb_pull_tail bounds");
    pskb_guest.hostcall_profile_id = pskb_binding.profile_id;
    CHECK(guest_call(&pskb_binding, &pskb_guest,
        DRIVER_COMPAT_LINUX_SHIM_ALLOC_SKB,
        (const uint64_t[6]){128U, 0U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result != 0U,
        "allocate tracked skb for __pskb_pull_tail");
    uint64_t pskb = result;
    CHECK(guest_call(&pskb_binding, &pskb_guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
        (const uint64_t[6]){pskb, 16U, 0U, 0U, 0U, 0U}, &result) == 0 &&
        result != 0U,
        "initialize linear skb payload for __pskb_pull_tail");
    uint64_t pskb_head = 0U;
    uint32_t pskb_tail = 0U;
    int pskb_read_status = driver_compat_x64_guest_copy_from(
        &pskb_guest, pskb + 200U, &pskb_head, sizeof(pskb_head));
    int pskb_tail_status = driver_compat_x64_guest_copy_from(
        &pskb_guest, pskb + 188U, &pskb_tail, sizeof(pskb_tail));
    int pskb_call_status = guest_call(&pskb_binding, &pskb_guest,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_PULL_TAIL,
        (const uint64_t[6]){pskb, 0U, 0U, 0U, 0U, 0U}, &result);
    CHECK(pskb_read_status == 0 && pskb_tail_status == 0 &&
        pskb_call_status == 0 && result == pskb_head + pskb_tail,
        "__pskb_pull_tail delta zero returns validated tail pointer");
    puts("PASS __pskb_pull_tail exact linear zero-delta path");
    CHECK(guest_call(&pskb_binding, &pskb_guest,
        DRIVER_COMPAT_LINUX_SHIM_PSKB_PULL_TAIL,
        (const uint64_t[6]){pskb, 1U, 0U, 0U, 0U, 0U}, &result) != 0 &&
        pskb_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "__pskb_pull_tail rejects untracked nonlinear fragment reads");
    puts("PASS __pskb_pull_tail fails closed for positive fragment pull");
    driver_compat_x64_destroy(&pskb_guest);
    static driver_compat_linux_runner_context_t eth_vlan_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t eth_vlan_binding = {0};
    static driver_compat_x64_instance_t eth_vlan_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
        &eth_vlan_binding, &profile, &eth_vlan_context) == 0 &&
        driver_compat_x64_init_protected(
            &eth_vlan_guest, code, code_size, data, sizeof(data), 0U,
            imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize isolated guest for VLAN eth_type_trans rejection");
    eth_vlan_guest.hostcall_profile_id = eth_vlan_binding.profile_id;
    CHECK(driver_compat_x64_start(&eth_vlan_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&eth_vlan_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "halt isolated VLAN eth_type_trans guest");
    const uint64_t eth_vlan_napi = ((uint64_t)code_size + 512U + 7U) &
                                   ~UINT64_C(7);
    const uint64_t eth_vlan_dev = ((uint64_t)code_size + 1024U + 7U) &
                                  ~UINT64_C(7);
    const uint64_t eth_vlan_mac = ((uint64_t)code_size + 2048U + 7U) &
                                  ~UINT64_C(7);
    CHECK(driver_compat_x64_guest_copy_to(
        &eth_vlan_guest, eth_vlan_napi + 56U, &eth_vlan_dev,
        sizeof(eth_vlan_dev)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &eth_vlan_guest, eth_vlan_dev + 1072U, &eth_vlan_mac,
            sizeof(eth_vlan_mac)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &eth_vlan_guest, eth_vlan_dev + 853U, &addr_len,
            sizeof(addr_len)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &eth_vlan_guest, eth_vlan_mac, interface_mac,
            sizeof(interface_mac)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &eth_vlan_guest, eth_vlan_dev + 1104U, broadcast_mac,
            sizeof(broadcast_mac)) == 0,
        "prepare VLAN guest net_device and NAPI pointers");
    const uint64_t eth_vlan_alloc_args[6] = {
        eth_vlan_napi, 64U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&eth_vlan_binding, &eth_vlan_guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
        eth_vlan_alloc_args, &result) == 0 && result != 0U,
        "allocate tracked skb for VLAN rejection");
    uint64_t eth_vlan_skb = result;
    const uint64_t eth_vlan_put_args[6] = {
        eth_vlan_skb, 64U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&eth_vlan_binding, &eth_vlan_guest,
        DRIVER_COMPAT_LINUX_SHIM_SKB_PUT,
        eth_vlan_put_args, &result) == 0 && result != 0U,
        "build VLAN test frame span");
    uint64_t eth_vlan_data = result;
    const uint8_t vlan_header[14] = {
        0x02U, 0x10U, 0x20U, 0x30U, 0x40U, 0x50U,
        0x02U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU,
        0x81U, 0x00U,
    };
    CHECK(driver_compat_x64_guest_copy_to(
        &eth_vlan_guest, eth_vlan_data, vlan_header,
        sizeof(vlan_header)) == 0,
        "write tagged VLAN Ethernet frame");
    uint64_t eth_vlan_old_data = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &eth_vlan_guest, eth_vlan_skb + 208U, &eth_vlan_old_data,
        sizeof(eth_vlan_old_data)) == 0 &&
        guest_call(&eth_vlan_binding, &eth_vlan_guest,
            DRIVER_COMPAT_LINUX_SHIM_ETH_TYPE_TRANS,
            (const uint64_t[6]){eth_vlan_skb, eth_vlan_dev, 0U, 0U, 0U, 0U},
            &result) != 0 && eth_vlan_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "eth_type_trans rejects VLAN-tagged skb without pretending to parse it");
    uint64_t eth_vlan_after_data = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &eth_vlan_guest, eth_vlan_skb + 208U, &eth_vlan_after_data,
        sizeof(eth_vlan_after_data)) == 0 &&
        eth_vlan_after_data == eth_vlan_old_data,
        "VLAN rejection leaves skb data pointer unchanged");
    puts("PASS eth_type_trans rejects VLAN frames fail-closed");
    driver_compat_x64_destroy(&eth_vlan_guest);
    static driver_compat_linux_runner_context_t gro_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .endpoint_cap_handle = -1,
    };
    static driver_compat_linux_shim_binding_t gro_binding = {0};
    static driver_compat_x64_instance_t gro_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_linux_shim_binding_init(
        &gro_binding, &profile, &gro_context) == 0 &&
        driver_compat_x64_init_protected(
            &gro_guest, code, code_size, data, sizeof(data), 0U,
            imports, sizeof(imports) / sizeof(imports[0])) == 0,
        "initialize isolated guest for NAPI GRO handoff rejection");
    gro_guest.hostcall_profile_id = gro_binding.profile_id;
    CHECK(driver_compat_x64_start(&gro_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&gro_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "halt isolated NAPI GRO guest");
    const uint64_t gro_napi = ((uint64_t)code_size + 512U + 7U) &
                              ~UINT64_C(7);
    const uint64_t gro_dev = ((uint64_t)code_size + 1024U + 7U) &
                             ~UINT64_C(7);
    CHECK(driver_compat_x64_guest_copy_to(
        &gro_guest, gro_napi + 56U, &gro_dev, sizeof(gro_dev)) == 0,
        "prepare NAPI device association for GRO boundary");
    const uint64_t gro_alloc_args[6] = {gro_napi, 64U, 0U, 0U, 0U, 0U};
    CHECK(guest_call(&gro_binding, &gro_guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_ALLOC_SKB,
        gro_alloc_args, &result) == 0 && result != 0U,
        "allocate tracked NAPI skb for GRO handoff rejection");
    uint64_t gro_skb = result;
    uint64_t gro_data_before = 0U;
    uint32_t gro_len_before = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &gro_guest, gro_skb + 208U, &gro_data_before,
        sizeof(gro_data_before)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &gro_guest, gro_skb + 112U, &gro_len_before,
            sizeof(gro_len_before)) == 0,
        "capture skb state before unsupported GRO handoff");
    CHECK(guest_call(&gro_binding, &gro_guest,
        DRIVER_COMPAT_LINUX_SHIM_NAPI_GRO_RECEIVE,
        (const uint64_t[6]){gro_napi, gro_skb, 0U, 0U, 0U, 0U},
        &result) != 0 && gro_guest.state == DRIVER_COMPAT_X64_FAULTED &&
        gro_context.skb_allocation_count == 1U,
        "NAPI GRO handoff fails closed without endpoint bridge");
    uint64_t gro_data_after = 0U;
    uint32_t gro_len_after = 0U;
    CHECK(driver_compat_x64_guest_copy_from(
        &gro_guest, gro_skb + 208U, &gro_data_after,
        sizeof(gro_data_after)) == 0 &&
        driver_compat_x64_guest_copy_from(
            &gro_guest, gro_skb + 112U, &gro_len_after,
            sizeof(gro_len_after)) == 0 &&
        gro_data_after == gro_data_before && gro_len_after == gro_len_before,
        "failed GRO handoff preserves skb owner and packet bounds");
    puts("PASS napi_gro_receive refuses unsupported endpoint handoff");

    static driver_compat_linux_runner_context_t frag_context = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .guest_page_size = 4096U,
        .guest_struct_page_size = 64U,
    };
    frag_context.guest_skb_layout = profile.kernel_skb_layout;
    frag_context.guest_napi_layout = profile.kernel_napi_layout;
    frag_context.page_allocations[0] = (driver_compat_linux_page_allocation_t){
        .guest_address = profile.kernel_page_offset_base + 0x1000U,
        .guest_page_handle = profile.kernel_vmemmap_base + 64U,
        .size = 4096U,
        .order = 0U,
        .active = 1U,
    };
    CHECK(driver_compat_linux_page_frag_record_create(
        &frag_context, frag_context.page_allocations[0].guest_address,
        frag_context.page_allocations[0].guest_page_handle, 1920U, 0U) == 0 &&
        frag_context.page_frag_count == 1U &&
        frag_context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED &&
        frag_context.page_frags[0].reference_count == 1U,
        "construct exact-profile RX fragment owner record");
    CHECK(driver_compat_linux_page_frag_record_create(
        &frag_context, frag_context.page_allocations[0].guest_address,
        frag_context.page_allocations[0].guest_page_handle, 1920U, 0U) != 0 &&
        frag_context.page_frag_count == 1U,
        "reject duplicate fragment owner without changing table");
    CHECK(driver_compat_linux_page_frag_dma_map(
        &frag_context, frag_context.page_allocations[0].guest_address,
        0x100000U, 64U, 1522U, 2U, 0U) == 0 &&
        frag_context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_DMA_DEVICE,
        "map only exact DMA_FROM_DEVICE RX fragment tuple");
    CHECK(driver_compat_linux_page_frag_dma_map(
        &frag_context, frag_context.page_allocations[0].guest_address,
        0x100001U, 64U, 1522U, 2U, 0U) != 0 &&
        driver_compat_linux_page_frag_dma_unmap(
            &frag_context, 0x100001U) != 0,
        "reject duplicate map and mismatched/double unmap");
    CHECK(driver_compat_linux_page_frag_record_destroy(
        &frag_context, frag_context.page_allocations[0].guest_address) != 0 &&
        frag_context.page_frag_count == 1U,
        "refuse to destroy a fragment while DMA owns its backing page");
    CHECK(driver_compat_linux_page_frag_dma_unmap(
        &frag_context, 0x100000U) == 0 &&
        frag_context.page_frags[0].state ==
            DRIVER_COMPAT_LINUX_PAGE_FRAG_CPU_OWNED,
        "successful DMA unmap transfers fragment ownership to CPU");
    frag_context.page_frags[0].state =
        DRIVER_COMPAT_LINUX_PAGE_FRAG_ALLOCATED;
    CHECK(driver_compat_linux_page_frag_record_destroy(
        &frag_context, frag_context.page_allocations[0].guest_address) == 0 &&
        frag_context.page_frag_count == 0U &&
        frag_context.page_frags[0].active == 0U,
        "destroy only an allocated fragment owner record");
    CHECK(driver_compat_linux_page_frag_record_destroy(
        &frag_context, frag_context.page_allocations[0].guest_address) != 0,
        "reject duplicate fragment record destruction");
    frag_context.guest_skb_layout.net_skb_pad = 32U;
    CHECK(driver_compat_linux_page_frag_record_create(
        &frag_context, frag_context.page_allocations[0].guest_address,
        frag_context.page_allocations[0].guest_page_handle, 1920U, 0U) != 0,
        "reject RX fragment construction outside exact skb profile");
    puts("PASS page-fragment constructor, DMA lease ordering, unmap, and profile gate");

    static driver_compat_x64_instance_t ddebug_guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_x64_init_protected(
        &ddebug_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&ddebug_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&ddebug_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize isolated dynamic-debug guest");
    ddebug_guest.hostcall_profile_id = binding.profile_id;
    const uint64_t direct_map_probe[6] = {
        profile.kernel_page_offset_base + 0x1000U, 0U, 0U, 0U, 0U, 0U,
    };
    CHECK(guest_call(&binding, &ddebug_guest,
        DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
        direct_map_probe, &result) == 0 && result == 0U,
        "classify measured direct-map page-frag address as non-vmalloc");
    CHECK(guest_call(&binding, &ddebug_guest,
        DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
        (const uint64_t[6]){UINT64_C(0xffffc90000000000), 0U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 1U &&
        guest_call(&binding, &ddebug_guest,
        DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
        (const uint64_t[6]){UINT64_C(0xffffe8ffffffffff), 0U, 0U, 0U, 0U, 0U},
        &result) == 0 && result == 1U,
        "classify exact pinned vmalloc range endpoints");
    CHECK(guest_call(&binding, &ddebug_guest,
        DRIVER_COMPAT_LINUX_SHIM_IS_VMALLOC_ADDR,
        (const uint64_t[6]){0x12345000U, 0U, 0U, 0U, 0U, 0U},
        &result) != 0 && ddebug_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "fail closed for canonical but unknown virtual addresses");
    driver_compat_x64_destroy(&ddebug_guest);
    ddebug_guest = (driver_compat_x64_instance_t)DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_x64_init_protected(
        &ddebug_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&ddebug_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&ddebug_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "restore isolated guest after vmalloc unknown-address rejection");
    ddebug_guest.hostcall_profile_id = binding.profile_id;
    puts("PASS is_vmalloc_addr direct-map, exact range, and unknown-address gate");
    uint64_t bad_format = ddebug_guest.code_size + 7000U;
    const char unsupported_format[] = "unsafe %n";
    CHECK(driver_compat_x64_guest_copy_to(
        &ddebug_guest, bad_format, unsupported_format,
        sizeof(unsupported_format)) == 0 &&
        guest_call(&binding, &ddebug_guest,
            DRIVER_COMPAT_LINUX_SHIM_DEV_ERR,
            (const uint64_t[6]){ddebug_guest.code_size + 6800U,
                                bad_format, 0U, 0U, 0U, 0U},
            &result) != 0 && ddebug_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "dev_err rejects unsupported format without vararg passthrough");
    driver_compat_x64_destroy(&ddebug_guest);
    ddebug_guest = (driver_compat_x64_instance_t)DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_x64_init_protected(
        &ddebug_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&ddebug_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&ddebug_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "restore isolated guest after dev_err rejection");
    ddebug_guest.hostcall_profile_id = binding.profile_id;
    puts("PASS _dev_err format rejects unsafe conversions");
    uint64_t ddebug = ddebug_guest.code_size + 6144U;
    uint64_t ddebug_format = ddebug_guest.code_size + 6208U;
    const char ddebug_text[] = "test %u";
    uint64_t ddebug_flags_addr = ddebug + 35U;
    uint8_t disabled_flags = 0U;
    uint8_t enabled_flags = 1U;
    int ddebug_setup = driver_compat_x64_guest_copy_to(
        &ddebug_guest, ddebug + 24U, &ddebug_format, sizeof(ddebug_format)) == 0 &&
        driver_compat_x64_guest_copy_to(
            &ddebug_guest, ddebug_flags_addr, &disabled_flags, 1U) == 0 &&
        driver_compat_x64_guest_copy_to(
            &ddebug_guest, ddebug_format, ddebug_text, sizeof(ddebug_text)) == 0;
    int ddebug_call = ddebug_setup ? guest_call(&binding, &ddebug_guest,
            DRIVER_COMPAT_LINUX_SHIM_DYNAMIC_NETDEV_DBG,
            (const uint64_t[6]){ddebug, 0U, ddebug_format,
                                0xBAD00000U, 0xBAD00001U, 0xBAD00002U},
            &result) : -1;
    if (ddebug_setup == 0 || ddebug_call != 0 || result != 0U)
        fprintf(stderr, "ddebug diag setup=%d call=%d result=%llu state=%u profile=%u\n",
                ddebug_setup, ddebug_call, (unsigned long long)result,
                ddebug_guest.state, context.guest_ethtool_link_mode_mask_nbits);
    CHECK(ddebug_setup && ddebug_call == 0 && result == 0U,
        "disabled dynamic debug validates descriptor and ignores varargs");
    CHECK(driver_compat_x64_guest_copy_to(
        &ddebug_guest, ddebug_flags_addr, &enabled_flags, 1U) == 0 &&
        guest_call(&binding, &ddebug_guest,
            DRIVER_COMPAT_LINUX_SHIM_DYNAMIC_NETDEV_DBG,
            (const uint64_t[6]){ddebug, 0U, ddebug_format,
                                0U, 0U, 0U}, &result) != 0 &&
        ddebug_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "enabled dynamic debug fails closed without format adapter");
    puts("PASS __dynamic_netdev_dbg disabled flags and enabled fail-closed policy");
    const char warning_format[] = "warning %n";
    uint64_t warning_format_address = ddebug_guest.code_size + 7000U;
    CHECK(driver_compat_x64_guest_copy_to(
        &ddebug_guest, warning_format_address, warning_format,
        sizeof(warning_format)) == 0 &&
        guest_call(&binding, &ddebug_guest,
            DRIVER_COMPAT_LINUX_SHIM_WARN_PRINTK,
            (const uint64_t[6]){warning_format_address, 0U, 0U, 0U, 0U, 0U},
            &result) != 0 && ddebug_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "__warn_printk shares bounded formatter and rejects %n");
    puts("PASS __warn_printk void ABI and bounded format rejection");
    CHECK(driver_compat_x64_init_protected(
        &timestamp_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&timestamp_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&timestamp_guest) ==
            DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize guest for TX timestamp behavior tests");
    timestamp_guest.hostcall_profile_id = binding.profile_id;
    uint64_t timestamp_skb = timestamp_guest.code_size + 7000U;
    uint64_t timestamp_netdev = timestamp_guest.code_size + 4096U;
    int timestamp_null_setup = write_u64(&timestamp_guest, timestamp_skb + 24U, 0U) == 0 &&
        write_u64(&timestamp_guest, timestamp_skb + 16U, 0U) == 0;
    int timestamp_null_call = timestamp_null_setup ? guest_call(
        &binding, &timestamp_guest, DRIVER_COMPAT_LINUX_SHIM_SKB_CLONE_TX_TIMESTAMP,
        (const uint64_t[6]){timestamp_skb, 0U, 0U, 0U, 0U, 0U}, &result) : -1;
    if (!timestamp_null_setup || timestamp_null_call != 0 || result != 0U)
        fprintf(stderr, "timestamp null setup=%d call=%d result=%llu state=%u count=%u\n",
                timestamp_null_setup, timestamp_null_call,
                (unsigned long long)result, timestamp_guest.state,
                context.skb_allocation_count);
    CHECK(timestamp_null_setup && timestamp_null_call == 0 && result == 0U,
          "TX timestamp returns without side effects for a socketless skb");
    context.netdev_lifecycles[0] =
        (driver_compat_linux_netdev_lifecycle_t){
            .netdev_address = timestamp_netdev,
            .state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_ALLOCATED,
            .active = 1U,
        };
    context.netdev_lifecycle_count = 1U;
    CHECK(write_u64(&timestamp_guest, timestamp_skb + 24U, 1U) == 0 &&
          write_u64(&timestamp_guest, timestamp_skb + 16U, timestamp_netdev) == 0 &&
          write_u64(&timestamp_guest, timestamp_netdev + 2328U, 1U) == 0 &&
          guest_call(&binding, &timestamp_guest,
              DRIVER_COMPAT_LINUX_SHIM_SKB_CLONE_TX_TIMESTAMP,
              (const uint64_t[6]){timestamp_skb, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 && timestamp_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "TX timestamp rejects active PHY timestamp path without clone support");
    puts("PASS skb_clone_tx_timestamp null path and active-PHY fail-closed path");
    CHECK(driver_compat_x64_init_protected(
        &tstamp_tx_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&tstamp_tx_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&tstamp_tx_guest) ==
            DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize guest for skb_tstamp_tx behavior tests");
    tstamp_tx_guest.hostcall_profile_id = binding.profile_id;
    uint64_t tstamp_tx_skb =
        (tstamp_tx_guest.code_size + 7007U) & ~UINT64_C(7);
    CHECK(write_u64(&tstamp_tx_guest, tstamp_tx_skb + 24U, 0U) == 0 &&
          guest_call(&binding, &tstamp_tx_guest,
              DRIVER_COMPAT_LINUX_SHIM_SKB_TSTAMP_TX,
              (const uint64_t[6]){tstamp_tx_skb, UINT64_MAX, 0U, 0U, 0U, 0U},
              &result) == 0 && result == 0U,
          "skb_tstamp_tx ignores hwtstamp for socketless skb as Linux does");
    puts("PASS skb_tstamp_tx socketless no-op path");
    for (uint32_t i = 0; i < 10U; ++i)
        CHECK(guest_call(&binding, &tstamp_tx_guest,
                  DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT,
                  (const uint64_t[6]){0U}, &result) == 0 && result == 1U,
              "net_ratelimit permits the configured initial burst");
    CHECK(guest_call(&binding, &tstamp_tx_guest,
              DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT,
              (const uint64_t[6]){0U}, &result) == 0 && result == 0U,
          "net_ratelimit suppresses calls after the burst");
    context.monotonic_ticks += 5001U;
    CHECK(guest_call(&binding, &tstamp_tx_guest,
              DRIVER_COMPAT_LINUX_SHIM_NET_RATELIMIT,
              (const uint64_t[6]){0U}, &result) == 0 && result == 1U,
          "net_ratelimit refills after five seconds plus one tick");
    puts("PASS net_ratelimit burst, suppression, and interval refill");
    CHECK(write_u64(&tstamp_tx_guest, tstamp_tx_skb + 24U, 1U) == 0 &&
          guest_call(&binding, &tstamp_tx_guest,
              DRIVER_COMPAT_LINUX_SHIM_SKB_TSTAMP_TX,
              (const uint64_t[6]){tstamp_tx_skb, 0U, 0U, 0U, 0U, 0U},
              &result) != 0 &&
          tstamp_tx_guest.state == DRIVER_COMPAT_X64_FAULTED,
          "skb_tstamp_tx rejects socket-backed path without error-queue ABI");
    puts("PASS skb_tstamp_tx socket-backed fail-closed path");
    CHECK(guest_call(&binding, &guest,
              DRIVER_COMPAT_LINUX_SHIM_PUT_DEVMAP_PAGE_REFS,
              (const uint64_t[6]){context.guest_vmemmap_base, 1U, 0U, 0U, 0U, 0U},
              &result) != 0 && guest.state == DRIVER_COMPAT_X64_FAULTED,
          "devmap page ref helper rejects without a dev_pagemap lease");
    puts("PASS devmap managed page release fails closed without device-page ownership");
    driver_compat_x64_destroy(&timestamp_guest);
    timestamp_guest = (driver_compat_x64_instance_t)DRIVER_COMPAT_X64_INSTANCE_INIT;
    CHECK(driver_compat_x64_init_protected(
        &timestamp_guest, code, code_size, data, sizeof(data), 0U,
        imports, sizeof(imports) / sizeof(imports[0])) == 0 &&
        driver_compat_x64_start(&timestamp_guest, 1U, 32U) == 0 &&
        driver_compat_x64_step(&timestamp_guest) == DRIVER_COMPAT_X64_STEP_HALTED,
        "initialize guest for foreign netdev rejection");
    timestamp_guest.hostcall_profile_id = binding.profile_id;
    CHECK(guest_call(&binding, &timestamp_guest,
        DRIVER_COMPAT_LINUX_SHIM_NETDEV_ALLOC_SKB,
        (const uint64_t[6]){UINT64_MAX, 128U, 0U, 0U, 0U, 0U}, &result) != 0 &&
        timestamp_guest.state == DRIVER_COMPAT_X64_FAULTED,
        "netdev skb allocation rejects a foreign device");
    driver_compat_x64_destroy(&gro_guest);
    driver_compat_x64_destroy(&invalid_dql_guest);
    driver_compat_x64_destroy(&unregister_guest);
    driver_compat_x64_destroy(&ddebug_guest);
    driver_compat_x64_destroy(&timestamp_guest);
    driver_compat_x64_destroy(&tstamp_tx_guest);
    driver_compat_x64_destroy(&guest);
    return 0;
}
