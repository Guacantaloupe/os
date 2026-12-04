#include "cherryusb_ehci_dma.h"
#include "cherryusb_ring3_osal.h"

#define DMA_LEASE_FREE 0U
#define DMA_LEASE_LIVE 1U
#define DMA_LEASE_QUARANTINED 2U
#define DMA_LEASE_RELEASING 3U

static uint64_t provider_current_cap(uint64_t source_cap) {
#if defined(CONFIG_ZINNIA_RING3_OSAL)
    return cherryusb_ring3_osal_cap_for_current_thread(source_cap);
#else
    return source_cap;
#endif
}

static void provider_lock(cherryusb_ehci_dma_provider_t *provider) {
    while (__atomic_exchange_n(&provider->lock, 1U, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&provider->lock, __ATOMIC_RELAXED)) {
#if defined(__x86_64__)
            __asm__ volatile("pause" ::: "memory");
#elif defined(__aarch64__)
            __asm__ volatile("yield" ::: "memory");
#endif
        }
    }
}

static void provider_unlock(cherryusb_ehci_dma_provider_t *provider) {
    __atomic_store_n(&provider->lock, 0U, __ATOMIC_RELEASE);
}

static int add_overflow_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return 1;
    *out = a + b;
    return 0;
}

static int align_up_u64(uint64_t value, uint64_t alignment, uint64_t *out) {
    uint64_t mask = alignment - 1U;
    if (!alignment || (alignment & mask) || value > UINT64_MAX - mask)
        return -1;
    *out = (value + mask) & ~mask;
    return 0;
}

static int provider_find_gap(cherryusb_ehci_dma_provider_t *provider,
                             uint64_t span_bytes, uint64_t alignment,
                             uint64_t *base_out) {
    uint64_t arena_end;
    if (!base_out || add_overflow_u64(provider->virtual_base,
                                      provider->virtual_bytes,
                                      &arena_end))
        return -1;
    uint64_t candidate;
    if (align_up_u64(provider->virtual_base, alignment, &candidate) != 0)
        return -1;

    for (uint32_t attempt = 0;
         attempt <= CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++attempt) {
        uint64_t candidate_end;
        if (candidate > arena_end ||
            add_overflow_u64(candidate, span_bytes, &candidate_end) ||
            candidate_end > arena_end)
            return -1;

        uint64_t overlap_end = 0;
        int found_overlap = 0;
        for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
            const cherryusb_ehci_dma_slot_t *slot = &provider->slots[i];
            if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) ==
                    DMA_LEASE_FREE || !slot->reserved_bytes)
                continue;
            uint64_t start = slot->reserved_base;
            uint64_t end;
            if (add_overflow_u64(start, slot->reserved_bytes, &end))
                return -1;
            if (candidate < end && start < candidate_end &&
                (!found_overlap || end < overlap_end)) {
                overlap_end = end;
                found_overlap = 1;
            }
        }
        if (!found_overlap) {
            *base_out = candidate;
            return 0;
        }
        if (align_up_u64(overlap_end, alignment, &candidate) != 0)
            return -1;
    }
    return -1;
}

static int provider_region_validate(
    cherryusb_ehci_dma_provider_t *provider,
    const struct usbh_ehci_dma_region *region, uint64_t offset,
    uint64_t length, uint32_t required_access,
    cherryusb_ehci_dma_slot_t **slot_out) {
    if (!provider || !region || !region->private_data[0] || !length ||
        !__atomic_load_n(&provider->initialized, __ATOMIC_ACQUIRE) ||
        offset > region->length || length > region->length - offset)
        return -1;

    uint64_t token = region->private_data[0];
    for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
        cherryusb_ehci_dma_slot_t *slot = &provider->slots[i];
        if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) !=
                DMA_LEASE_LIVE ||
            __atomic_load_n(&slot->token, __ATOMIC_ACQUIRE) != token)
            continue;
        __atomic_add_fetch(&slot->active_syncs, 1U, __ATOMIC_ACQUIRE);
        if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) !=
                DMA_LEASE_LIVE ||
            __atomic_load_n(&slot->token, __ATOMIC_ACQUIRE) != token) {
            __atomic_sub_fetch(&slot->active_syncs, 1U, __ATOMIC_RELEASE);
            return -1;
        }
        if (!slot->mapping.cpu_mapped || !slot->mapping.dma_mapped ||
            slot->requested_bytes != region->length ||
            region->cpu_address !=
                (void *)(uintptr_t)slot->mapping.virtual_base ||
            region->iova != slot->mapping.iova ||
            slot->access != region->private_data[1] ||
            (slot->access & required_access) != required_access) {
            __atomic_sub_fetch(&slot->active_syncs, 1U, __ATOMIC_RELEASE);
            return -1;
        }

        uint64_t iova;
        const void *cpu = (const void *)(uintptr_t)(
            slot->mapping.virtual_base + offset);
        if (driver_dma_iova_for_range(&slot->mapping, cpu, length,
                                      &iova) != 0 ||
            offset > UINT64_MAX - region->iova ||
            iova != region->iova + offset) {
            __atomic_sub_fetch(&slot->active_syncs, 1U, __ATOMIC_RELEASE);
            return -1;
        }
        if (slot_out) *slot_out = slot;
        return 0;
    }
    return -1;
}

static void provider_region_release_ref(cherryusb_ehci_dma_slot_t *slot) {
    if (slot)
        __atomic_sub_fetch(&slot->active_syncs, 1U, __ATOMIC_RELEASE);
}

static int provider_allocate(void *opaque, uint64_t length,
                             uint64_t alignment, uint32_t access,
                             struct usbh_ehci_dma_region *region) {
    cherryusb_ehci_dma_provider_t *provider = opaque;
    if (!region) return -1;
    *region = (struct usbh_ehci_dma_region){0};
    if (!provider || !__atomic_load_n(&provider->initialized,
                                      __ATOMIC_ACQUIRE) ||
        !length || length > CHERRYUSB_EHCI_DMA_MAX_BYTES ||
        !alignment || (alignment & (alignment - 1U)) ||
        alignment > CHERRYUSB_EHCI_DMA_MAX_ALIGNMENT ||
        !access || (access & ~(USBH_EHCI_DMA_DEVICE_READ |
                               USBH_EHCI_DMA_DEVICE_WRITE)))
        return -1;

    if (provider->address_bits != 32U ||
        length > UINT64_MAX - (CHERRYUSB_EHCI_DMA_PAGE_SIZE - 1U))
        return -1;
    uint64_t pages = (length + CHERRYUSB_EHCI_DMA_PAGE_SIZE - 1U) /
                     CHERRYUSB_EHCI_DMA_PAGE_SIZE;
    uint64_t alignment_pages = alignment <= CHERRYUSB_EHCI_DMA_PAGE_SIZE
        ? 1U : alignment / CHERRYUSB_EHCI_DMA_PAGE_SIZE;
    if (alignment > CHERRYUSB_EHCI_DMA_PAGE_SIZE &&
        alignment % CHERRYUSB_EHCI_DMA_PAGE_SIZE)
        return -1;
    uint64_t span_bytes = pages * CHERRYUSB_EHCI_DMA_PAGE_SIZE;
    uint64_t owner_thread_id = syscall0(SYS_THREAD_ID_SELF);
    if (owner_thread_id == UINT64_MAX || !owner_thread_id) return -1;

    provider_lock(provider);
    uint32_t slot_index = CHERRYUSB_EHCI_DMA_MAX_REGIONS;
    for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
        if (__atomic_load_n(&provider->slots[i].state, __ATOMIC_ACQUIRE) ==
            DMA_LEASE_FREE) {
            slot_index = i;
            break;
        }
    }
    uint64_t virtual_base = 0;
    if (slot_index == CHERRYUSB_EHCI_DMA_MAX_REGIONS ||
        provider_find_gap(provider, span_bytes, alignment, &virtual_base) != 0 ||
        !provider->next_token) {
        provider_unlock(provider);
        return -1;
    }

    cherryusb_ehci_dma_slot_t *slot = &provider->slots[slot_index];
    driver_dma_buffer_init(&slot->mapping);
    slot->reserved_base = virtual_base;
    slot->reserved_bytes = span_bytes;
    slot->requested_bytes = length;
    slot->owner_thread_id = owner_thread_id;
    uint64_t token = provider->next_token++;
    __atomic_store_n(&slot->token, token, __ATOMIC_RELAXED);
    slot->access = access;
    __atomic_store_n(&slot->active_syncs, 0U, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->state, DMA_LEASE_QUARANTINED, __ATOMIC_RELEASE);
    provider_unlock(provider);

    driver_dma_direction_t direction =
        access == USBH_EHCI_DMA_DEVICE_READ ? DRIVER_DMA_TO_DEVICE :
        access == USBH_EHCI_DMA_DEVICE_WRITE ? DRIVER_DMA_FROM_DEVICE :
        DRIVER_DMA_BIDIRECTIONAL;
    driver_dma_buffer_t mapping = DRIVER_DMA_BUFFER_INITIALIZER;
    uint64_t broker_cap = provider_current_cap(provider->broker_cap);
    uint64_t device_cap = provider_current_cap(provider->device_cap);
    if (broker_cap == UINT64_MAX || device_cap == UINT64_MAX) {
        provider_lock(provider);
        slot->reserved_base = 0;
        slot->reserved_bytes = 0;
        slot->requested_bytes = 0;
        slot->owner_thread_id = 0;
        slot->access = 0;
        __atomic_store_n(&slot->token, 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&slot->active_syncs, 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->state, DMA_LEASE_FREE, __ATOMIC_RELEASE);
        provider_unlock(provider);
        return -1;
    }
    int rc = 0;
    uint64_t object_cap = syscall2(SYS_MEMOBJ_CREATE, broker_cap, pages);
    if (object_cap == UINT64_MAX) {
        rc = -1;
    } else {
        mapping.object_cap = object_cap;
        mapping.device_cap = device_cap;
        mapping.virtual_base = virtual_base;
        mapping.pages = pages;
        mapping.alignment_pages = alignment_pages;
        mapping.dma_offset_pages = 0;
        mapping.dma_pages = pages;
        mapping.cpu_map_flags = MEMOBJ_MAP_WRITE;
        if (syscall3(SYS_MEMOBJ_MAP, object_cap, virtual_base,
                     MEMOBJ_MAP_WRITE) != 0) {
            rc = -1;
            if (syscall2(SYS_CAP_REVOKE, object_cap,
                         CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
                mapping = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
        } else {
            mapping.cpu_mapped = 1;
        }
    }
    if (rc == 0 && driver_dma_buffer_map_direction_ex(
                       &mapping, device_cap, direction, 32U) != 0) {
        rc = -1;
        if (mapping.object_cap != UINT64_MAX &&
            syscall2(SYS_CAP_REVOKE, mapping.object_cap,
                     CAP_READ | CAP_WRITE | CAP_GRANT) == 0)
            mapping = (driver_dma_buffer_t)DRIVER_DMA_BUFFER_INITIALIZER;
    }

    provider_lock(provider);
    slot->mapping = mapping;
    if (rc != 0) {
        if (mapping.object_cap == UINT64_MAX) {
            slot->reserved_base = 0;
            slot->reserved_bytes = 0;
            slot->requested_bytes = 0;
            slot->owner_thread_id = 0;
            slot->access = 0;
            __atomic_store_n(&slot->token, 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&slot->active_syncs, 0U, __ATOMIC_RELAXED);
            __atomic_store_n(&slot->state, DMA_LEASE_FREE, __ATOMIC_RELEASE);
            provider_unlock(provider);
            return -1;
        }
        region->cpu_address = mapping.cpu_mapped
            ? (void *)(uintptr_t)mapping.virtual_base : NULL;
        region->iova = mapping.iova;
        region->length = length;
        region->private_data[0] = token;
        region->private_data[1] = slot->access;
        provider_unlock(provider);
        return -1;
    }

    region->cpu_address = (void *)(uintptr_t)mapping.virtual_base;
    region->iova = mapping.iova;
    region->length = length;
    region->private_data[0] = token;
    region->private_data[1] = slot->access;
    __atomic_store_n(&slot->state, DMA_LEASE_LIVE, __ATOMIC_RELEASE);
    provider_unlock(provider);
    return 0;
}

static int provider_release(void *opaque,
                            struct usbh_ehci_dma_region *region) {
    cherryusb_ehci_dma_provider_t *provider = opaque;
    if (!provider || !region || !region->private_data[0] ||
        !__atomic_load_n(&provider->initialized, __ATOMIC_ACQUIRE))
        return -1;

    provider_lock(provider);
    for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
        cherryusb_ehci_dma_slot_t *slot = &provider->slots[i];
        uint32_t state = __atomic_load_n(&slot->state, __ATOMIC_ACQUIRE);
        if (state == DMA_LEASE_FREE ||
            __atomic_load_n(&slot->token, __ATOMIC_ACQUIRE) !=
                region->private_data[0])
            continue;
        if (state == DMA_LEASE_RELEASING) {
            provider_unlock(provider);
            return -1;
        }
        if (slot->requested_bytes != region->length ||
            slot->access != region->private_data[1] ||
            (slot->mapping.cpu_mapped && region->cpu_address !=
                (void *)(uintptr_t)slot->mapping.virtual_base) ||
            region->iova != slot->mapping.iova) {
            provider_unlock(provider);
            return -1;
        }
        __atomic_store_n(&slot->state, DMA_LEASE_RELEASING,
                         __ATOMIC_RELEASE);
        provider_unlock(provider);

        while (__atomic_load_n(&slot->active_syncs, __ATOMIC_ACQUIRE) != 0)
            (void)syscall1(SYS_YIELD, 0);

        if (syscall3(SYS_GROUP_MEMOBJ_REVOKE, slot->owner_thread_id,
                     slot->mapping.object_cap,
                     CAP_READ | CAP_WRITE | CAP_GRANT) != 0) {
            provider_lock(provider);
            __atomic_store_n(&slot->state, DMA_LEASE_QUARANTINED,
                             __ATOMIC_RELEASE);
            provider_unlock(provider);
            return -1;
        }
        provider_lock(provider);
        driver_dma_buffer_init(&slot->mapping);
        slot->reserved_base = 0;
        slot->reserved_bytes = 0;
        slot->requested_bytes = 0;
        slot->owner_thread_id = 0;
        slot->access = 0;
        __atomic_store_n(&slot->active_syncs, 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&slot->token, 0U, __ATOMIC_RELEASE);
        __atomic_store_n(&slot->state, DMA_LEASE_FREE, __ATOMIC_RELEASE);
        *region = (struct usbh_ehci_dma_region){0};
        provider_unlock(provider);
        return 0;
    }
    provider_unlock(provider);
    return -1;
}

static int provider_sync_for_device(
    void *opaque, const struct usbh_ehci_dma_region *region,
    uint64_t offset, uint64_t length) {
    cherryusb_ehci_dma_provider_t *provider = opaque;
    cherryusb_ehci_dma_slot_t *slot = NULL;
    if (!region || provider_region_validate(
            provider, region, offset, length,
            (uint32_t)region->private_data[1], &slot) != 0)
        return -1;
    uint64_t device_cap = provider_current_cap(provider->device_cap);
    int rc = device_cap == UINT64_MAX ? -1 : (int)syscall5(
        SYS_DMA_SYNC, device_cap, slot->mapping.iova, offset, length,
        DMA_SYNC_FOR_DEVICE);
    provider_region_release_ref(slot);
    return rc == 0 ? 0 : -1;
}

static int provider_sync_for_cpu(
    void *opaque, const struct usbh_ehci_dma_region *region,
    uint64_t offset, uint64_t length) {
    cherryusb_ehci_dma_provider_t *provider = opaque;
    cherryusb_ehci_dma_slot_t *slot = NULL;
    if (!region || provider_region_validate(
            provider, region, offset, length,
            (uint32_t)region->private_data[1], &slot) != 0)
        return -1;
    uint64_t device_cap = provider_current_cap(provider->device_cap);
    int rc = device_cap == UINT64_MAX ? -1 : (int)syscall5(
        SYS_DMA_SYNC, device_cap, slot->mapping.iova, offset, length,
        DMA_SYNC_FOR_CPU);
    provider_region_release_ref(slot);
    return rc == 0 ? 0 : -1;
}

static int provider_set_bus_master(void *opaque, bool enabled) {
    cherryusb_ehci_dma_provider_t *provider = opaque;
    if (!provider ||
        !__atomic_load_n(&provider->initialized, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&provider->bound, __ATOMIC_ACQUIRE))
        return -1;

    if (enabled) {
        int have_live_lease = 0;
        provider_lock(provider);
        for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
            if (provider->slots[i].state == DMA_LEASE_LIVE) {
                have_live_lease = 1;
                break;
            }
        }
        provider_unlock(provider);
        if (!have_live_lease) return -1;
    }

    uint64_t device_cap = provider_current_cap(provider->device_cap);
    if (device_cap == UINT64_MAX ||
        (int64_t)syscall2(SYS_DEVICE_BUS_MASTER, device_cap,
                          enabled ? 1U : 0U) != 0)
        return -1;
    __atomic_store_n(&provider->bus_master_enabled, enabled ? 1U : 0U,
                     __ATOMIC_RELEASE);
    return 0;
}

static const struct usbh_ehci_dma_ops g_provider_ops = {
    .abi_version = USBH_EHCI_DMA_ABI_VERSION,
    .set_bus_master = provider_set_bus_master,
    .allocate = provider_allocate,
    .release = provider_release,
    .sync_for_device = provider_sync_for_device,
    .sync_for_cpu = provider_sync_for_cpu,
};

int cherryusb_ehci_dma_provider_init(
    cherryusb_ehci_dma_provider_t *provider, uint64_t broker_cap,
    uint64_t device_cap, uint64_t virtual_base, uint64_t virtual_bytes,
    uint8_t address_bits) {
    if (!provider || broker_cap >= CAP_HANDLE_LIMIT ||
        device_cap >= CAP_HANDLE_LIMIT ||
        virtual_base < CHERRYUSB_EHCI_DMA_PAGE_SIZE ||
        (virtual_base & (CHERRYUSB_EHCI_DMA_PAGE_SIZE - 1U)) ||
        !virtual_bytes ||
        (virtual_bytes & (CHERRYUSB_EHCI_DMA_PAGE_SIZE - 1U)) ||
        virtual_base >= 0x0000800000000000ULL ||
        virtual_bytes > 0x0000800000000000ULL - virtual_base ||
        address_bits != 32U)
        return -1;
    *provider = (cherryusb_ehci_dma_provider_t){0};
    provider->broker_cap = broker_cap;
    provider->device_cap = device_cap;
    provider->virtual_base = virtual_base;
    provider->virtual_bytes = virtual_bytes;
    provider->next_token = 1;
    provider->address_bits = address_bits;
    for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i)
        driver_dma_buffer_init(&provider->slots[i].mapping);
    __atomic_store_n(&provider->initialized, 1U, __ATOMIC_RELEASE);
    return 0;
}

int cherryusb_ehci_dma_provider_register(
    cherryusb_ehci_dma_provider_t *provider, uint8_t busid) {
    if (!provider || !__atomic_load_n(&provider->initialized,
                                      __ATOMIC_ACQUIRE) || provider->bound)
        return -1;
    if (usbh_ehci_register_dma_ops(busid, &g_provider_ops, provider) != 0)
        return -1;
    provider->busid = busid;
    provider->bound = 1;
    return 0;
}

int cherryusb_ehci_dma_provider_fini(
    cherryusb_ehci_dma_provider_t *provider) {
    if (!provider || !__atomic_load_n(&provider->initialized,
                                      __ATOMIC_ACQUIRE))
        return -1;
    if (__atomic_load_n(&provider->bus_master_enabled, __ATOMIC_ACQUIRE) &&
        provider_set_bus_master(provider, false) != 0)
        return -1;
    provider_lock(provider);
    for (uint32_t i = 0; i < CHERRYUSB_EHCI_DMA_MAX_REGIONS; ++i) {
        if (provider->slots[i].state != DMA_LEASE_FREE) {
            provider_unlock(provider);
            return -1;
        }
    }
    if (provider->bound &&
        usbh_ehci_register_dma_ops((uint8_t)provider->busid, NULL, NULL) != 0) {
        provider_unlock(provider);
        return -1;
    }
    provider->bound = 0;
    provider->initialized = 0;
    provider_unlock(provider);
    return 0;
}
