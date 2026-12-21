#include <stdio.h>

/* Exercise the private import resolver with the production policy code. */
#include "../kernel/user/driver_compat_linux_shims.c"

static uint32_t pcie_read_calls;

static int test_skb_reason_exports(void) {
    static const struct {
        const char *name;
        uint32_t length;
    } names[] = {
        {"kfree_skb_reason", sizeof("kfree_skb_reason") - 1U},
        {"dev_kfree_skb_any_reason", sizeof("dev_kfree_skb_any_reason") - 1U},
        {"dev_kfree_skb_irq_reason", sizeof("dev_kfree_skb_irq_reason") - 1U},
    };
    for (uint32_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n) {
        uint32_t matches = 0U;
        for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
            const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
            if (entry->name_length == names[n].length &&
                linux_bytes_equal((const uint8_t *)entry->name,
                                  (const uint8_t *)names[n].name,
                                  names[n].length)) {
                if (entry->shim_id != DRIVER_COMPAT_LINUX_SHIM_CONSUME_SKB ||
                    entry->handler != shim_consume_skb)
                    return 1;
                ++matches;
            }
        }
        if (matches != 1U) return 1;
    }
    return 0;
}
static int pcie_test_read(uint64_t device, uint16_t offset, uint8_t width,
                          uint32_t *value) {
    pcie_read_calls++;
    if (device != 5U || offset != 0x5cU || width != 32U) return -1;
    *value = 0x12345678U;
    return 0;
}

static int test_pcie_capabilities(driver_compat_linux_runner_context_t *runner) {
    uint32_t value = UINT32_MAX;
    static driver_compat_x64_instance_t guest;
    static const uint8_t code[] = {0x90U, 0xc3U};
    static const uint8_t data[4096] = {0};
    uint64_t result = UINT64_MAX;
    if (linux_pcie_read_register(5U, 0x50U, 0x02U, 0x0c, 32U,
            pcie_test_read, &value) != 0U || value != 0x12345678U ||
        pcie_read_calls != 1U) return 1;
    if (linux_pcie_read_register(5U, 0x50U, 0x02U, 0x12, 16U,
            pcie_test_read, &value) != LINUX_PCIBIOS_DEVICE_NOT_FOUND ||
        value != 0U || pcie_read_calls != 2U) return 2;
    if (linux_pcie_read_register(5U, 0xfcU, 0x02U, 0x0c, 32U,
            pcie_test_read, &value) != LINUX_PCIBIOS_DEVICE_NOT_FOUND ||
        value != 0U || pcie_read_calls != 2U) return 3;
    if (linux_pcie_read_register(5U, 0x50U, 0x42U, 0x1a, 16U,
            pcie_test_read, &value) != 0U || value != 0x40U ||
        pcie_read_calls != 2U) return 4;
    if (linux_pcie_read_register(5U, 0x50U, 0x02U, 0x1a, 16U,
            pcie_test_read, &value) != 0U || value != 0U ||
        pcie_read_calls != 2U) return 5;
    if (linux_pcie_read_register(5U, 0x50U, 0x142U, 0x1a, 16U,
            pcie_test_read, &value) != LINUX_PCIBIOS_DEVICE_NOT_FOUND ||
        pcie_read_calls != 3U ||
        linux_pcie_register_action(0x142U, 0x1a) != 1 ||
        linux_pcie_register_action(0x01U, 0x2c) != 0 ||
        linux_pcie_register_action(0x02U, 0x2c) != 1 ||
        linux_pcie_register_action(0xa2U, 0x1c) != 1 ||
        linux_pcie_register_action(0xa2U, 0x0c) != 0) return 6;
    if (driver_compat_x64_init_protected(&guest, code, sizeof(code), data,
            sizeof(data), 0U, 0, 0U) != 0) return 7;
    runner->pci_layout_version = 1U;
    runner->pci_synthetic_device = 64U;
    runner->mmio_device_cap_handle = 5U;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 64U;
    guest.gpr[DRIVER_COMPAT_X64_RSI] = 3U;
    guest.gpr[DRIVER_COMPAT_X64_RDX] = 80U;
    value = UINT32_MAX;
    if (driver_compat_x64_guest_copy_to(&guest, 80U, &value, 4U) != 0 ||
        shim_pcie_capability_read_word(runner, 0U, &guest, &result) != 0 ||
        result != LINUX_PCIBIOS_BAD_REGISTER_NUMBER ||
        driver_compat_x64_guest_copy_from(&guest, 80U, &value, 4U) != 0 ||
        value != 0xffff0000U) return 8;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 65U;
    if (shim_pcie_capability_read_dword(runner, 0U, &guest, &result) != 0 ||
        result != LINUX_PCIBIOS_DEVICE_NOT_FOUND) return 9;
    driver_compat_x64_destroy(&guest);
    return 0;
}

static int test_ethtool_link(driver_compat_linux_runner_context_t *runner,
                             driver_compat_linux_shim_binding_t *binding) {
    static driver_compat_x64_instance_t guest;
    static const uint8_t code[] = {0x90U, 0xc3U};
    static const uint8_t data[4096] = {0};
    const uint64_t netdev = 64U;
    uint64_t state = 6U, result = UINT64_MAX;
    if (driver_compat_x64_init_protected(&guest, code, sizeof(code), data,
            sizeof(data), 0U, 0, 0U) != 0)
        return 1;
    runner->kernel_hz = 1000U;
    runner->guest_napi_layout = (driver_compat_linux_napi_layout_t){
        .napi_size = 400U, .napi_poll_list_offset = 0U,
        .napi_state_offset = 16U, .napi_defer_hard_irqs_count_offset = 28U,
        .napi_gro_bitmask_offset = 32U, .napi_list_owner_offset = 52U,
        .napi_dev_offset = 56U, .napi_rx_list_offset = 264U,
        .napi_rx_count_offset = 280U, .napi_skb_offset = 256U,
        .napi_id_offset = 284U, .gro_max_head = 304U,
        .net_device_size = 2512U, .net_device_state_offset = 352U,
        .net_device_carrier_up_count_offset = 752U,
        .net_device_carrier_down_count_offset = 756U,
        .net_device_napi_defer_hard_irqs_offset = 240U,
        .net_device_gro_flush_timeout_offset = 232U,
        .state_sched_mask = 1U, .state_missed_mask = 2U,
        .state_early_return_mask = 72U, .state_clear_mask = 643U,
    };
    runner->active_binding = binding;
    runner->netdev_bridge.netdev_identity = netdev;
    runner->netdev_lifecycle_count = 1U;
    runner->netdev_lifecycles[0] = (driver_compat_linux_netdev_lifecycle_t){
        .netdev_address = netdev,
        .state = DRIVER_COMPAT_LINUX_NETDEV_LIFECYCLE_REGISTERED, .active = 1U,
    };
    guest.gpr[DRIVER_COMPAT_X64_RDI] = netdev;
    if (driver_compat_x64_guest_copy_to(&guest, netdev + 352U,
            &state, sizeof(state)) != 0 ||
        shim_ethtool_op_get_link(runner, DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            &guest, &result) != 0 || result != 0U)
        return 2;
    state = 2U;
    if (driver_compat_x64_guest_copy_to(&guest, netdev + 352U,
            &state, sizeof(state)) != 0 ||
        shim_ethtool_op_get_link(runner, DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            &guest, &result) != 0 || result != 1U)
        return 3;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = netdev + 1U;
    if (shim_ethtool_op_get_link(runner, DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            &guest, &result) == 0)
        return 4;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = netdev;
    runner->netdev_bridge.netdev_identity = netdev + 1U;
    if (shim_ethtool_op_get_link(runner, DRIVER_COMPAT_LINUX_SHIM_ETHTOOL_OP_GET_LINK,
            &guest, &result) == 0)
        return 5;
    driver_compat_x64_destroy(&guest);
    runner->active_binding = 0;
    return 0;
}

int main(void) {
    static const char vermagic[] =
        "6.8.0-31-generic SMP preempt mod_unload modversions ";
    static driver_compat_linux_kernel_symbol_crc_t symbols[] = {
        {.name = "__cpu_online_mask", .name_length = 17U,
         .crc = UINT32_C(0x5a5a2271), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
        {.name = "nr_cpu_ids", .name_length = 10U,
         .crc = UINT32_C(0x017de3d5), .name_space = "",
         .percpu_offset = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_NOT_PERCPU},
    };
    static driver_compat_linux_shim_profile_t profile = {
        .struct_size = sizeof(profile),
        .registry_abi_version = DRIVER_COMPAT_LINUX_SHIM_REGISTRY_ABI_VERSION,
        .profile_id = UINT64_C(0x680031),
        .vermagic = vermagic, .vermagic_length = sizeof(vermagic) - 1U,
        .kernel_symbol_crcs = symbols, .kernel_symbol_crc_count = 2U,
        .kernel_page_offset_base = UINT64_C(0xffff888000000000),
        .kernel_vmemmap_base = UINT64_C(0xffffea0000000000),
        .kernel_phys_base = DRIVER_COMPAT_LINUX_SYNTHETIC_PHYS_BASE,
        .kernel_struct_page_flags_offset = UINT32_MAX,
        .kernel_struct_page_mapcount_offset = UINT32_MAX,
        .kernel_struct_page_refcount_offset = UINT32_MAX,
        .kernel_work_struct_size = 32U,
        .kernel_work_struct_data_offset = 0U,
        .kernel_work_struct_func_offset = 24U,
        .kernel_workqueue_nr_cpus = 8192U,
        .kernel_delayed_work_work_offset = UINT32_MAX,
        .kernel_delayed_work_timer_offset = UINT32_MAX,
        .kernel_delayed_work_wq_offset = UINT32_MAX,
        .kernel_delayed_work_cpu_offset = UINT32_MAX,
        .kernel_timer_list_entry_offset = UINT32_MAX,
        .kernel_timer_list_expires_offset = UINT32_MAX,
        .kernel_timer_list_function_offset = UINT32_MAX,
        .kernel_timer_list_flags_offset = UINT32_MAX,
        .kernel_hlist_node_next_offset = UINT32_MAX,
        .kernel_hlist_node_pprev_offset = UINT32_MAX,
    };
    static driver_compat_linux_runner_context_t runner = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    };
    driver_compat_linux_shim_binding_t binding = {0};
    driver_compat_elf64_module_metadata_t metadata = {.gpl_compatible = 1U};
    uint32_t slot;
    uint64_t value;
    if (driver_compat_linux_shim_binding_init(&binding, &profile, &runner) != 0)
        return 1;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (resolve_kernel_data_import(&binding, symbols[i].name,
                symbols[i].name_length, &metadata, &slot, &value) != 0 ||
            slot != (i == 0U ? DRIVER_COMPAT_ELF64_KERNEL_DATA_CPU_ONLINE_MASK
                             : DRIVER_COMPAT_ELF64_KERNEL_DATA_NR_CPU_IDS) ||
            value != 1U)
            return 2;
    }
    runner.workqueue_nr_cpus = 4U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 3;
    runner.workqueue_nr_cpus = 8192U;
    symbols[0].crc ^= 1U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 4;
    symbols[0].crc ^= 1U;
    symbols[0].flags = DRIVER_COMPAT_LINUX_KERNEL_SYMBOL_GPL_ONLY;
    metadata.gpl_compatible = 0U;
    if (resolve_kernel_data_import(&binding, symbols[0].name,
            symbols[0].name_length, &metadata, &slot, &value) == 0)
        return 5;
    puts("PASS pinned virtual CPU data and profile policy gates");
    if (test_ethtool_link(&runner, &binding) != 0) {
        fputs("FAIL ethtool link state validation\n", stderr);
        return 6;
    }
    puts("PASS ethtool carrier state and device ownership");
    if (test_pcie_capabilities(&runner) != 0) {
        fputs("FAIL PCIe capability register access\n", stderr);
        return 7;
    }
    puts("PASS PCIe capability register policy and error handling");
    if (test_skb_reason_exports() != 0) {
        fputs("FAIL skb reason export ABI\n", stderr);
        return 8;
    }
    puts("PASS skb reason exports use the owned-skb consume ABI");
    return 0;
}
