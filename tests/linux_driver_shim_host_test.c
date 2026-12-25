#include <stdio.h>
#include <string.h>

#define OS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1 1
#define OS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1 1
/* Exercise the private import resolver with the production policy code. */
#include "../kernel/user/driver_compat_linux_shims.c"

static int test_lock_record_reuse(void) {
    static driver_compat_x64_instance_t guest;
    static driver_compat_linux_runner_context_t runner = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
        .virtual_irq_enabled = 1U,
    };
    static const uint8_t code[] = {0x90U, 0xc3U};
    static const uint8_t data[4096] = {0};
    uint64_t result = 0;
    uint32_t word = 0;
    int status = 1;
    if (driver_compat_x64_init_protected(&guest, code, sizeof(code), data,
            sizeof(data), 0U, NULL, 0U) != 0)
        return 1;
    guest.state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    guest.rflags = LINUX_X86_RFLAGS_RESERVED | LINUX_X86_RFLAGS_IF;
    guest.gpr[DRIVER_COMPAT_X64_RSI] = 4000U;
    /* Visit more distinct locks than any of the three bookkeeping tables. */
    for (uint32_t i = 0; i < 192U; ++i) {
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 16U + i * 16U;
        if (shim_mutex_init_common(&runner,
                DRIVER_COMPAT_LINUX_SHIM_MUTEX_INIT_GENERIC, &guest, &result) ||
            shim_mutex_acquire(&runner, DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK,
                               &guest, &result) ||
            shim_mutex_destroy(&runner, 0U, &guest, &result) == 0 ||
            shim_mutex_acquire(&runner, DRIVER_COMPAT_LINUX_SHIM_MUTEX_TRYLOCK,
                               &guest, &result) || result != 0U ||
            shim_mutex_unlock(&runner, 0U, &guest, &result) ||
            shim_mutex_is_locked(&runner, 0U, &guest, &result) || result != 0U)
            goto done;
        if (shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK,
                                    &guest, &result) ||
            shim_spinlock_operation(&runner,
                DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK_IRQSAVE, &guest, &result) ||
            result != 0U || !runner.virtual_irq_enabled ||
            !(guest.rflags & LINUX_X86_RFLAGS_IF) ||
            shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK,
                                    &guest, &result))
            goto done;
        if (shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_LOCK,
                                  &guest, &result) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_LOCK,
                                  &guest, &result) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_WRITE_TRYLOCK,
                                  &guest, &result) || result != 0U ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK,
                                  &guest, &result) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_UNLOCK,
                                  &guest, &result) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK,
                                  &guest, &result) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK,
                                  &guest, &result))
            goto done;
    }
    {
        uint64_t outer_flags, inner_flags;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 16U;
        if (shim_spinlock_operation(&runner,
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE, &guest, &outer_flags) ||
            runner.virtual_irq_enabled || (guest.rflags & LINUX_X86_RFLAGS_IF))
            goto done;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 32U;
        if (shim_spinlock_operation(&runner,
                DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK_IRQSAVE, &guest, &inner_flags))
            goto done;
        guest.gpr[DRIVER_COMPAT_X64_RSI] = inner_flags;
        if (shim_spinlock_operation(&runner,
                DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE, &guest, &result) ||
            runner.virtual_irq_enabled || (guest.rflags & LINUX_X86_RFLAGS_IF))
            goto done;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 16U;
        guest.gpr[DRIVER_COMPAT_X64_RSI] = outer_flags;
        if (shim_spinlock_operation(&runner,
                DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK_IRQRESTORE, &guest, &result) ||
            !runner.virtual_irq_enabled || !(guest.rflags & LINUX_X86_RFLAGS_IF))
            goto done;
    }
    /* A failed trylock on a word changed directly by the guest retains no slot. */
    for (uint32_t i = 0; i < 192U; ++i) {
        uint64_t address = 16U + i * 16U;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = address;
        word = 1U;
        if (driver_compat_x64_guest_copy_to(&guest, address, &word, sizeof(word)) ||
            shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK,
                                    &guest, &result) || result != 0U)
            goto done;
        word = 0xffU;
        if (driver_compat_x64_guest_copy_to(&guest, address, &word, sizeof(word)) ||
            shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK,
                                  &guest, &result) || result != 0U)
            goto done;
        word = 0U;
        if (driver_compat_x64_guest_copy_to(&guest, address, &word, sizeof(word)))
            goto done;
    }
    /* Full tables retain held locks, and busy trylocks still return failure. */
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i) {
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 16U + i * 16U;
        if (shim_mutex_acquire(&runner, DRIVER_COMPAT_LINUX_SHIM_MUTEX_LOCK,
                               &guest, &result) ||
            shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_LOCK,
                                    &guest, &result))
            goto done;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 1200U + i * 16U;
        if (shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_WRITE_LOCK,
                                  &guest, &result))
            goto done;
    }
    word = 1U;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 3008U;
    if (driver_compat_x64_guest_copy_to(&guest, 3008U, &word, sizeof(word)) ||
        shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_TRYLOCK,
                                &guest, &result) || result != 0U)
        goto done;
    word = 0xffU;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 3024U;
    if (driver_compat_x64_guest_copy_to(&guest, 3024U, &word, sizeof(word)) ||
        shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_READ_TRYLOCK,
                              &guest, &result) || result != 0U)
        goto done;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i) {
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 16U + i * 16U;
        if (shim_mutex_unlock(&runner, 0U, &guest, &result) ||
            shim_spinlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_SPIN_UNLOCK,
                                    &guest, &result))
            goto done;
        guest.gpr[DRIVER_COMPAT_X64_RDI] = 1200U + i * 16U;
        if (shim_rwlock_operation(&runner, DRIVER_COMPAT_LINUX_SHIM_WRITE_UNLOCK,
                                  &guest, &result))
            goto done;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_MUTEX_MAX; ++i)
        if (runner.mutexes[i].guest_address) goto done;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_SPINLOCK_MAX; ++i)
        if (runner.spinlocks[i].guest_address) goto done;
    for (uint32_t i = 0; i < DRIVER_COMPAT_LINUX_RWLOCK_MAX; ++i)
        if (runner.rwlocks[i].guest_address) goto done;
    status = 0;
done:
    driver_compat_x64_destroy(&guest);
    return status;
}

static uint32_t pcie_read_calls;

static int test_textsearch_registry(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_linux_shim_binding_t *binding) {
    static driver_compat_x64_instance_t guest;
    static driver_compat_linux_runner_context_t other = {
        .abi_version = DRIVER_COMPAT_LINUX_RUNNER_CONTEXT_ABI_VERSION,
    };
    static const uint8_t code[] = {0x90U, 0x90U, 0xc3U};
    static const uint8_t data[4096] = {0};
    static const char name[] = "kmp";
    linux_guest_ts_ops_t ops = {
        .name = 64U, .init = 1U, .find = 2U,
        .get_pattern = 1U, .get_pattern_len = 2U,
    };
    uint64_t result = UINT64_MAX, generation;
    int status = 1;
    if (driver_compat_x64_init_protected(&guest, code, sizeof(code), data,
            sizeof(data), 0U, 0, 0U) != 0)
        return 1;
    generation = guest.image_generation;
    guest.hostcall_profile_id = binding->profile_id;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 256U;
    if (!generation ||
        driver_compat_x64_guest_copy_to(&guest, 64U, name, sizeof(name)) != 0 ||
        driver_compat_x64_guest_copy_to(&guest, 256U, &ops, sizeof(ops)) != 0 ||
        driver_compat_x64_guest_copy_to(&guest, 384U, &ops, sizeof(ops)) != 0)
        goto done;
    if (shim_textsearch_register(runner, 0U, &guest, &result) != 0 || result ||
        shim_textsearch_register(runner, 0U, &guest, &result) != 0 ||
        result != (uint64_t)(int64_t)-17)
        goto done;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 384U;
    if (shim_textsearch_register(runner, 0U, &guest, &result) != 0 ||
        result != (uint64_t)(int64_t)-17 ||
        shim_textsearch_register(&other, 0U, &guest, &result) != 0 || result)
        goto done;
    ops.find = 4095U;
    if (driver_compat_x64_guest_copy_to(&guest, 384U, &ops, sizeof(ops)) != 0 ||
        shim_textsearch_register(runner, 0U, &guest, &result) != 0 ||
        result != (uint64_t)(int64_t)-22)
        goto done;
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 256U;
    guest.image_generation = generation + 1U;
    if (shim_textsearch_unregister(runner, 0U, &guest, &result) != 0 ||
        result != (uint64_t)(int64_t)-2)
        goto done;
    guest.image_generation = generation;
    if (shim_textsearch_unregister(runner, 0U, &guest, &result) != 0 || result ||
        shim_textsearch_unregister(runner, 0U, &guest, &result) != 0 ||
        result != (uint64_t)(int64_t)-2)
        goto done;
    if (shim_textsearch_register(runner, 0U, &guest, &result) != 0 || result)
        goto done;
    guest.state = DRIVER_COMPAT_X64_HALTED;
    if (driver_compat_linux_shim_cleanup_textsearch(binding, &guest) != 0 ||
        runner->textsearch[0].guest_ops ||
        !other.textsearch[0].guest_ops ||
        other.textsearch[0].owner_generation != generation)
        goto done;
    status = 0;
done:
    guest.image_generation = generation;
    driver_compat_x64_destroy(&guest);
    return status;
}

#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
static int test_dma_instance_ownership(
    driver_compat_linux_runner_context_t *runner,
    const driver_compat_linux_shim_binding_t *binding) {
    static driver_compat_x64_instance_t owner, other;
    uint64_t offset = UINT64_MAX;
    owner.image_generation = 101U;
    other.image_generation = 102U;
    owner.hostcall_profile_id = binding->profile_id;
    owner.state = DRIVER_COMPAT_X64_HALTED;
    runner->dma_device_cap_handle = 6U;
    runner->dma_broker_cap_handle = 7U;
    runner->dma_max_address_bits = 48U;
    runner->dma_streaming_address_bits = 48U;
    runner->dma_coherent_address_bits = 48U;
    runner->dma_allocations[0] = (driver_compat_linux_dma_allocation_t){
        .owner_generation = owner.image_generation, .guest_base = 0x1000U,
        .iova = 0x8000U, .requested_size = 0x100U, .active = 1U,
        .mapping_kind = LINUX_DMA_MAPPING_STREAMING,
    };
    runner->dma_allocations[1] = (driver_compat_linux_dma_allocation_t){
        .owner_generation = other.image_generation, .guest_base = 0x2000U,
        .iova = 0x9000U, .requested_size = 0x100U, .active = 1U,
        .mapping_kind = LINUX_DMA_MAPPING_COHERENT,
    };
    runner->dma_active_count = 2U;
    runner->dma_bus_master_requested = 1U;
    runner->dma_bus_master_enabled = 1U;
    if (!binding_valid(binding) || !linux_dma_profile_valid(runner) ||
        linux_dma_allocation_find(runner, &owner, 0x1000U) !=
            &runner->dma_allocations[0] ||
        linux_dma_allocation_find(runner, &other, 0x1000U) ||
        linux_dma_allocation_find_iova(runner, &owner, 0x9000U) ||
        linux_dma_allocation_find_iova(runner, &other, 0x9000U) !=
            &runner->dma_allocations[1] ||
        linux_dma_allocation_find_iova_range(
            runner, &owner, 0x8010U, 0xf0U, &offset) !=
            &runner->dma_allocations[0] || offset != 0x10U ||
        linux_dma_allocation_find_iova_range(
            runner, &other, 0x8010U, 1U, &offset) ||
        linux_dma_allocation_find_iova_range(
            runner, &owner, 0x8010U, 0xf1U, &offset) ||
        linux_dma_record_release(runner, &other, &runner->dma_allocations[0]) == 0)
        return 1;
    if (driver_compat_linux_shim_cleanup_dma(binding, &owner) == 0 ||
        runner->dma_active_count != 2U || !runner->dma_bus_master_requested ||
        !runner->dma_bus_master_enabled || !runner->dma_allocations[0].active ||
        !runner->dma_allocations[1].active)
        return 2;
    owner.image_generation = 0U;
    runner->dma_allocations[0].owner_generation = 0U;
    if (linux_dma_allocation_find(runner, &owner, 0x1000U)) return 3;
    return 0;
}
#endif

static int test_device_log_exports(void) {
    static const char *const names[] = {
        "_dev_err", "_dev_info", "_dev_notice", "_dev_warn",
    };
    for (uint32_t n = 0; n < sizeof(names) / sizeof(names[0]); ++n) {
        uint32_t matches = 0U;
        for (uint32_t i = 0; i < BUILTIN_EXPORT_COUNT; ++i) {
            const driver_compat_linux_shim_export_t *entry = &builtin_exports[i];
            if (bounded_string_matches(names[n], (uint32_t)strlen(names[n]),
                                       entry->name, entry->name_length)) {
                if (entry->shim_id != DRIVER_COMPAT_LINUX_SHIM_DEV_ERR ||
                    entry->handler != shim_dev_err) return 1;
                ++matches;
            }
        }
        if (matches != 1U) return 1;
    }
    return 0;
}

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

static int test_string_section_tail(void) {
    static driver_compat_x64_instance_t guest =
        DRIVER_COMPAT_X64_INSTANCE_INIT;
    static uint8_t image[18] = {
        0x90U,
        'h', 'e', 'l', 'l', 'o', 0,
        'w', 'o', 'r', 'l', 'd', 0,
        'h', 'e', 'l', 'l', 'o',
    };
    static const driver_compat_x64_code_range_t code[] = {
        { .guest_offset = 0U, .size = 1U },
    };
    static const driver_compat_x64_memory_region_t regions[] = {
        { .guest_offset = 0U, .size = 1U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_EXECUTE },
        { .guest_offset = 1U, .size = 6U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ },
        { .guest_offset = 7U, .size = 6U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ },
        { .guest_offset = 13U, .size = 5U,
          .permissions = DRIVER_COMPAT_X64_MEMORY_READ },
    };
    uint64_t length = 0, result = 0;
    if (driver_compat_x64_init_mapped(
            &guest, image, sizeof(image), code,
            sizeof(code) / sizeof(code[0]), regions,
            sizeof(regions) / sizeof(regions[0]), NULL, 0U) != 0) {
        fputs("FAIL section-tail: mapped init\n", stderr);
        return 1;
    }
    /* A short string that ends at the final byte of its RO region must not
     * require a fixed 256-byte readable window past the section boundary. */
    if (shim_guest_string_length(&guest, 1U, 64U, 1, &length) != 0 ||
        length != 5U) {
        fprintf(stderr, "FAIL section-tail: length=%llu\n",
                (unsigned long long)length);
        return 2;
    }
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 1U;
    guest.gpr[DRIVER_COMPAT_X64_RSI] = 7U;
    if (shim_strcmp(NULL, 0U, &guest, &result) != 0 || result == 0U) {
        fprintf(stderr, "FAIL section-tail: compare=%llu\n",
                (unsigned long long)result);
        return 3;
    }
    guest.gpr[DRIVER_COMPAT_X64_RSI] = 1U;
    if (shim_strcmp(NULL, 0U, &guest, &result) != 0 || result != 0U) {
        fprintf(stderr, "FAIL section-tail: self compare=%llu\n",
                (unsigned long long)result);
        return 4;
    }
    /* A string that reaches the end of the mapped image without a NUL still
     * fails closed instead of accepting an unterminated comparison. */
    guest.gpr[DRIVER_COMPAT_X64_RDI] = 13U;
    guest.gpr[DRIVER_COMPAT_X64_RSI] = 1U;
    if (shim_strcmp(NULL, 0U, &guest, &result) == 0) {
        fputs("FAIL section-tail: unterminated region accepted\n", stderr);
        return 5;
    }
    driver_compat_x64_destroy(&guest);
    return 0;
}

int main(void) {
    if (test_lock_record_reuse() != 0) {
        fputs("FAIL Linux lock record reuse\n", stderr);
        return 12;
    }
    puts("PASS Linux lock record reuse and failed trylock IRQ state");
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
    {
        driver_compat_linux_link_policy_t policy = {0};
        uint8_t digest[32] = {0};
        const uint8_t file[] = {1};
        if (driver_compat_linux_shim_link_policy_init(&binding, &policy) ||
            policy.context != &binding || policy.resolve_import != resolve_import ||
            policy.kernel_has_symbol(policy.context, symbols[0].name, symbols[0].name_length) != 1 ||
            policy.kernel_has_symbol(policy.context, "missing", 7) != 0 ||
            policy.validate_module(policy.context, file, sizeof(file), digest)) return 13;
        digest[0] = 1;
        if (!policy.validate_module(policy.context, file, sizeof(file), digest)) return 14;
        binding.group_module_count = 1;
        if (!driver_compat_linux_shim_link_policy_init(&binding, &policy)) return 15;
        binding.group_module_count = 0;
    }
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
    if (test_device_log_exports() != 0) {
        fputs("FAIL device log export ABI\n", stderr);
        return 9;
    }
    puts("PASS device log exports use the bounded device logging ABI");
    if (test_textsearch_registry(&runner, &binding) != 0) {
        fputs("FAIL textsearch registry ownership and validation\n", stderr);
        return 11;
    }
    puts("PASS textsearch registry ownership and validation");
    if (test_string_section_tail() != 0) {
        fputs("FAIL string helper section-tail reads\n", stderr);
        return 13;
    }
    puts("PASS string helpers accept RO-region tail strings and fail closed without NUL");
#ifdef OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE
    if (test_dma_instance_ownership(&runner, &binding) != 0) {
        fputs("FAIL DMA instance ownership\n", stderr);
        return 10;
    }
    puts("PASS DMA instance ownership and mixed-owner cleanup rejection");
#endif
    return 0;
}
