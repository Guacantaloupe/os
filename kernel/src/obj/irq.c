#include "irq.h"

#include "../arch/x86_64/acpi.h"
#include "../arch/x86_64/apic.h"
#include "../arch/x86_64/idt.h"
#include "../io.h"
#include "../kprintf.h"
#include "../sched/sched.h"
#include "cap.h"
#include "device.h"
#include "endpoint.h"
#include "../iommu/dma.h"
#include "../arch/x86_64/pci.h"

#define IRQ_BASE_VECTOR 48 /* 0x30 */
#define MAX_IRQ_LINES IRQ_SLOT_COUNT
_Static_assert(APIC_TIMER_VECTOR < IRQ_BASE_VECTOR ||
                   APIC_TIMER_VECTOR >= IRQ_BASE_VECTOR + MAX_IRQ_LINES,
               "APIC timer vector must not overlap user IRQ vectors");

static irq_obj_t irq_table[MAX_IRQ_LINES];
static endpoint_t *supervisor_endpoint;

#define IOMMU_FAULT_QUEUE_CAPACITY 256U
#define IOMMU_FAULTS_PER_TICK 16U
typedef struct {
    uint64_t address;
    uint16_t source_id;
    uint32_t reason;
} iommu_fault_event_t;
static iommu_fault_event_t iommu_fault_queue[IOMMU_FAULT_QUEUE_CAPACITY];
static uint32_t iommu_fault_head;
static uint32_t iommu_fault_count;
static int iommu_fault_monitor_enabled;
static int iommu_fault_overflow_quarantined;
static int iommu_fault_overflow_report_pending;

/* From irq_stubs.S: per-line stubs and their address table. */
extern void (*const irq_stub_table[MAX_IRQ_LINES])(void);

static int irq_route_set(irq_obj_t *irq, int enabled) {
    if (!irq) return -1;
    if (irq->msi) {
#if defined(__x86_64__)
        uint32_t apic_id = enabled ? apic_current_lapic_id() : 0U;
        int result;
        if (irq->msix)
            result = pci_msix_set_enabled(
                irq->pci_bus, irq->pci_dev, irq->pci_fn,
                irq->pci_identity, irq->msix_table_phys,
                irq->msix_table_entries, irq->msix_table_index,
                (uint8_t)irq->vector, enabled);
        else
            result = pci_msi_set_enabled(irq->pci_bus, irq->pci_dev, irq->pci_fn,
                                         irq->pci_identity,
                                         (uint8_t)irq->vector, enabled);
        if (result == 0 && enabled)
            irq->message_address = 0xFEE00000ULL | ((uint64_t)apic_id << 12);
        return result;
#else
        return -1;
#endif
    }
    if (irq->line >= IRQ_GSI_SLOT_COUNT) return -1;
    return ioapic_redirect(irq->gsi, irq->vector, enabled ? 0 : 1,
                           irq->route_flags);
}

int irq_msi_info(struct thread *t, int irq_handle, os_irq_msi_info_t *info) {
    if (!t || !info || irq_handle < 0 || (uint32_t)irq_handle >= CAP_TABLE_SIZE)
        return -1;
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_READ);
    if (!irq || irq->owner_id != t->id || !irq->in_use || !irq->msi ||
        irq->quarantined || irq->route_failed || !irq->message_address) {
        sched_unlock();
        return -1;
    }
    *info = (os_irq_msi_info_t){
        .size = sizeof(*info), .version = OS_IRQ_MSI_INFO_VERSION,
        .message_id = irq->msix ? irq->msix_table_index : 0U,
        .mode = irq->msix ? OS_IRQ_MSI_MODE_MSIX : OS_IRQ_MSI_MODE_MSI,
        .message_address = irq->message_address,
        .message_data = irq->vector, .interrupt_vector = irq->vector,
    };
    sched_unlock();
    return 0;
}

void irq_dispatch(uint32_t line) {
    static int announced;
    static int announced_msi;
    if (!announced) {
        announced = 1;
        kprintf("irq_dispatch: first interrupt on line %lu\n", (uint64_t)line);
    }
    if (line >= IRQ_GSI_SLOT_COUNT && line < MAX_IRQ_LINES &&
        !announced_msi) {
        announced_msi = 1;
        irq_obj_t *msi_irq = &irq_table[line];
        kprintf("irq_dispatch: first MSI line %lu vector %lu in_use %u ep %p\n",
                (uint64_t)line, (uint64_t)msi_irq->vector,
                (uint64_t)msi_irq->in_use, (void *)msi_irq->ep);
    }
    if (line >= MAX_IRQ_LINES) {
        apic_eoi();
        return;
    }
    irq_obj_t *irq = &irq_table[line];
    uint64_t irq_flags = sched_lock_irqsave();
    if (irq->route_failed) {
        int repeated = irq_note_event_locked(irq, apic_ticks());
        uint32_t vector = irq->vector;
        sched_unlock_irqrestore(irq_flags);
        apic_eoi();
        if (repeated)
            kpanic("quarantined IRQ route %u vector %u still firing",
                   line, vector);
        return;
    }
    if (irq->in_use && irq->ep &&
        irq_note_event_locked(irq, apic_ticks())) {
        uint64_t owner_id = irq->owner_id;
        irq->storm_report_pending = 1;
        irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
        (void)sched_kill_user_group_locked(owner_id);
        int killed_current = sched_current() &&
                             sched_current()->state == THREAD_DEAD;
        sched_unlock_irqrestore(irq_flags);
        apic_eoi();
        if (killed_current) sched_tick();
        return;
    }
    if (irq->in_use && irq->ep && !irq->pending) {
        ipc_msg_t msg = { .label = line,
                          .data = { 0, 0, IRQ_MSG_EVENT_TAG },
                          .cap_handle = -1 };
        irq->pending = 1;
        irq->pending_since = apic_ticks();
        irq->delivered = 0;
        irq->timeout_notified = 0;
        if (!irq->backpressure_masked) {
            if (irq_route_set(irq, 0) != 0) {
                uint64_t owner_id = irq->owner_id;
                irq->device_quarantine_pending = 1;
                irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
                (void)sched_kill_user_group_locked(owner_id);
                int killed_current = sched_current() &&
                                     sched_current()->state == THREAD_DEAD;
                sched_unlock_irqrestore(irq_flags);
                apic_eoi();
                if (killed_current) sched_tick();
                return;
            }
            irq->backpressure_masked = 1;
        }
        if (endpoint_try_deliver_locked(irq->ep, &msg))
            irq->delivered = 1;
    }
    sched_unlock_irqrestore(irq_flags);
    apic_eoi();
}

void irq_set_supervisor(struct endpoint *ep) {
    sched_lock();
    supervisor_endpoint = ep;
    sched_unlock();
}

void irq_iommu_fault_monitor_enable(void) {
    sched_lock();
    iommu_fault_monitor_enabled = 1;
    sched_unlock();
}

static void iommu_fault_watchdog_locked(void) {
    if (!iommu_fault_monitor_enabled) return;

    /* Overflow means the requester identity of one or more faults was lost.
     * Retire every active domain and permanently reject new DMA domains. */
    if (iommu_fault_overflow_pending() && !iommu_fault_overflow_quarantined) {
        device_quarantine_all();
        iommu_fault_overflow_quarantined = 1;
        iommu_fault_overflow_report_pending = 1;
        iommu_fault_overflow_clear();
    }

    /* Preserve details through supervisor backpressure. Never clear a pending
     * backend record if the local event queue cannot retain it. */
    if (iommu_fault_count == IOMMU_FAULT_QUEUE_CAPACITY) {
        uint64_t address;
        uint32_t reason;
        uint16_t source_id;
        uint32_t record_index;
        if (iommu_fault_pending(&address, &reason, &source_id,
                              &record_index)) {
            uint64_t owner_id = device_quarantine_requester(
                (uint8_t)(source_id >> 8),
                (uint8_t)((source_id >> 3) & 0x1F),
                (uint8_t)(source_id & 7));
            if (owner_id) {
                device_quarantine_owner(owner_id);
                (void)sched_kill_user_group_locked(owner_id);
            }
        }
    }
    for (uint32_t processed = 0;
         processed < IOMMU_FAULTS_PER_TICK &&
         iommu_fault_count < IOMMU_FAULT_QUEUE_CAPACITY;
         ++processed) {
        uint64_t address;
        uint32_t reason;
        uint16_t source_id;
        uint32_t record_index;
        if (!iommu_fault_pending(&address, &reason, &source_id,
                               &record_index)) break;

        uint8_t bus = (uint8_t)(source_id >> 8);
        uint8_t dev = (uint8_t)((source_id >> 3) & 0x1F);
        uint8_t fn = (uint8_t)(source_id & 7);
        uint64_t owner_id = device_quarantine_requester(bus, dev, fn);
        if (owner_id) {
            device_quarantine_owner(owner_id);
            (void)sched_kill_user_group_locked(owner_id);
        }

        uint32_t tail = (iommu_fault_head + iommu_fault_count) %
                        IOMMU_FAULT_QUEUE_CAPACITY;
        iommu_fault_queue[tail].address = address;
        iommu_fault_queue[tail].reason = reason;
        iommu_fault_queue[tail].source_id = source_id;
        iommu_fault_count++;
        iommu_fault_clear(record_index);
    }

    if (iommu_fault_overflow_report_pending &&
        iommu_fault_count < IOMMU_FAULT_QUEUE_CAPACITY) {
        uint32_t tail = (iommu_fault_head + iommu_fault_count) %
                        IOMMU_FAULT_QUEUE_CAPACITY;
        iommu_fault_queue[tail].address = 0;
        iommu_fault_queue[tail].reason = UINT32_MAX;
        iommu_fault_queue[tail].source_id = UINT16_MAX;
        iommu_fault_count++;
        iommu_fault_overflow_report_pending = 0;
    }

    for (uint32_t notified = 0;
         notified < IOMMU_FAULTS_PER_TICK && iommu_fault_count &&
         supervisor_endpoint;
         ++notified) {
        const iommu_fault_event_t *fault =
            &iommu_fault_queue[iommu_fault_head];
        ipc_msg_t msg = { .label = IRQ_MSG_DMA_FAULT,
                          .data = { fault->source_id, fault->address,
                                    fault->reason },
                          .cap_handle = -1 };
        if (endpoint_notify_locked(supervisor_endpoint, &msg) != 0) break;
        iommu_fault_head = (iommu_fault_head + 1) %
                           IOMMU_FAULT_QUEUE_CAPACITY;
        iommu_fault_count--;
    }
}

void irq_watchdog_tick(uint64_t now) {
    if (!sched_current()) return;
    uint64_t irq_flags = sched_lock_irqsave();
    iommu_fault_watchdog_locked();
    for (uint32_t i = 0; i < MAX_IRQ_LINES; ++i) {
        irq_obj_t *irq = &irq_table[i];
        if (irq->device_quarantine_pending) {
            irq->device_quarantine_pending = 0;
            device_quarantine_owner(irq->owner_id);
        }
        if (irq->route_failed_kill_pending) {
            irq->route_failed_kill_pending = 0;
            (void)sched_kill_user_group_locked(irq->owner_id);
        }
        if (irq->start_pending && !irq->in_use &&
            now >= irq->start_deadline) {
            irq->start_pending = 0;
            irq->timeout_age = now - irq->start_deadline;
            irq->timeout_owner_id = irq->owner_id;
            irq->timeout_report_pending = 1;
            irq->timeout_was_startup = 1;
            irq->timeout_notified = 0;
            irq->quarantined = 1;
            device_quarantine_owner(irq->timeout_owner_id);
            (void)sched_kill_user_group_locked(irq->timeout_owner_id);
        }
        if (irq->in_use && irq->pending && !irq->quarantined &&
            now >= irq->pending_since &&
            now - irq->pending_since >= IRQ_ACK_DEADLINE_TICKS) {
            irq->timeout_age = now - irq->pending_since;
            irq->timeout_owner_id = irq->owner_id;
            irq->timeout_report_pending = 1;
            irq->timeout_was_startup = 0;
            irq->timeout_notified = 0;
            /* Fail closed: quarantine the line at the deadline, before
             * attempting to notify userspace. Only trusted reauthorization
             * may allow another binding.
             */
            irq->quarantined = 1;
            irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
            irq->device_quarantine_pending = 0;
            device_quarantine_owner(irq->timeout_owner_id);
            (void)sched_kill_user_group_locked(irq->timeout_owner_id);
        }
        if (irq->timeout_report_pending && !irq->timeout_notified &&
            supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->timeout_owner_id)) {
            ipc_msg_t msg = { .label = irq->timeout_was_startup
                                        ? IRQ_MSG_START_TIMEOUT
                                        : IRQ_MSG_TIMEOUT,
                              .data = { irq->line, irq->timeout_owner_id,
                                        irq->timeout_age },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0) {
                irq->timeout_notified = 1;
                irq->timeout_report_pending = 0;
                irq->timeout_was_startup = 0;
            }
        }
        if (irq->exit_report_pending && supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->exit_owner_id)) {
            ipc_msg_t msg = { .label = IRQ_MSG_DRIVER_EXIT,
                              .data = { irq->line, irq->exit_owner_id, 0 },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0)
                irq->exit_report_pending = 0;
        }
        if (irq->storm_report_pending && supervisor_endpoint &&
            sched_user_thread_quiesced_locked(irq->owner_id)) {
            ipc_msg_t msg = { .label = IRQ_MSG_STORM,
                              .data = { irq->line, irq->owner_id,
                                        irq->storm_count },
                              .cap_handle = -1 };
            if (endpoint_notify_locked(supervisor_endpoint, &msg) == 0)
                irq->storm_report_pending = 0;
        }
    }
    sched_unlock_irqrestore(irq_flags);
}

int irq_cap_install(struct thread *t, uint32_t line, uint8_t rights) {
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    /* The IRQ owner ID is also the stable root/group ID used by watchdog
     * quarantine and restart quiescence. Never bind it to a child ID. */
    if (!t || group_id != t->id || line >= IRQ_GSI_SLOT_COUNT ||
        (rights & CAP_WRITE) == 0) return -1;
    sched_lock();
    irq_obj_t *irq = &irq_table[line];
    if (irq->in_use || irq->cap_refs || irq->route_failed) {
        sched_unlock();
        return -1;
    }
    irq->line = line;
    irq->vector = IRQ_BASE_VECTOR + line;
    int was_quarantined = irq->quarantined;
    int handle = cap_install(t, OBJ_IRQ, irq, rights);
    if (handle >= 0) {
        irq->cap_refs++;
        irq->owner_id = t->id;
        irq->restart_pending = was_quarantined;
        irq->start_pending = 0;
        irq->quarantined = 0;
        if (!irq->timeout_report_pending) {
            irq->timeout_notified = 0;
            irq->timeout_was_startup = 0;
        }
        irq->storm_count = 0;
        irq->storm_window_tick = apic_ticks();
        irq->device_quarantine_pending = 0;
        irq->route_failed_kill_pending = 0;
    }
    sched_unlock();
    return handle;
}

int irq_cap_install_for_device(struct thread *t, int device_handle,
                               uint32_t line, uint8_t rights) {
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    if (!t || group_id != t->id || line >= IRQ_GSI_SLOT_COUNT ||
        (rights & CAP_WRITE) == 0 ||
        device_irq_line_authorized(t, device_handle, line) != 0) return -1;
    sched_lock();
    irq_obj_t *irq = &irq_table[line];
    if (irq->in_use || irq->cap_refs || irq->route_failed) {
        sched_unlock();
        return -1;
    }
    irq->line = line;
    irq->vector = IRQ_BASE_VECTOR + line;
    int was_quarantined = irq->quarantined;
    int handle = cap_install_derived(
        t, device_handle, OBJ_IRQ, irq, rights, OBJ_DEVICE,
        CAP_READ | CAP_WRITE);
    if (handle >= 0) {
        irq->cap_refs++;
        irq->owner_id = t->id;
        irq->restart_pending = was_quarantined;
        irq->start_pending = 0;
        irq->quarantined = 0;
        if (!irq->timeout_report_pending) {
            irq->timeout_notified = 0;
            irq->timeout_was_startup = 0;
        }
        irq->storm_count = 0;
        irq->storm_window_tick = apic_ticks();
        irq->device_quarantine_pending = 0;
        irq->route_failed_kill_pending = 0;
    }
    sched_unlock();
    return handle;
}

int irq_msi_cap_install_for_device(struct thread *t, int device_handle,
                                   uint8_t rights, uint32_t mode) {
    uint64_t group_id = t && t->group_id ? t->group_id : (t ? t->id : 0);
    uint8_t bus, dev, fn;
    uint32_t identity;
    uint64_t msix_table_phys = 0;
    uint32_t msix_table_entries = 0;
    if (!t || group_id != t->id || !(rights & CAP_WRITE) ||
        mode > OS_IRQ_MSI_MODE_MSIX ||
        device_msi_authorized(t, device_handle, &bus, &dev, &fn,
                              &identity, &msix_table_phys,
                              &msix_table_entries) != 0) return -1;
    if (mode == OS_IRQ_MSI_MODE_AUTO)
        mode = msix_table_entries ? OS_IRQ_MSI_MODE_MSIX
                                  : OS_IRQ_MSI_MODE_MSI;
    if (mode == OS_IRQ_MSI_MODE_MSIX && !msix_table_entries) return -1;
    if (mode == OS_IRQ_MSI_MODE_MSI) {
        msix_table_phys = 0;
        msix_table_entries = 0;
    }
    sched_lock();
    uint32_t slot = IRQ_SLOT_COUNT;
    uint32_t table_index = UINT32_MAX;
    uint32_t table_limit = msix_table_entries < IRQ_MSI_SLOT_COUNT
        ? msix_table_entries : IRQ_MSI_SLOT_COUNT;
    uint8_t used_table_indices[IRQ_MSI_SLOT_COUNT] = {0};
    for (uint32_t i = IRQ_GSI_SLOT_COUNT; i < IRQ_SLOT_COUNT; ++i) {
        irq_obj_t *candidate = &irq_table[i];
        int same_device = candidate->msi && candidate->pci_bus == bus &&
            candidate->pci_dev == dev && candidate->pci_fn == fn;
        if (same_device) {
            if (candidate->route_failed) {
                sched_unlock();
                return -1;
            }
            if (!msix_table_entries || !candidate->msix) {
                if (candidate->in_use || candidate->cap_refs ||
                    !sched_user_thread_quiesced_locked(candidate->owner_id) ||
                    candidate->exit_report_pending ||
                    candidate->timeout_report_pending ||
                    candidate->storm_report_pending) {
                    sched_unlock();
                    return -1;
                }
                slot = i;
                break;
            }
            int retired = candidate->quarantined && !candidate->cap_refs &&
                sched_user_thread_quiesced_locked(candidate->owner_id) &&
                !candidate->exit_report_pending &&
                !candidate->timeout_report_pending &&
                !candidate->storm_report_pending;
            if (!retired &&
                candidate->msix_table_index < IRQ_MSI_SLOT_COUNT)
                used_table_indices[candidate->msix_table_index] = 1;
        }
        if (!candidate->in_use && !candidate->cap_refs &&
            !candidate->route_failed &&
            (!candidate->quarantined ||
             (sched_user_thread_quiesced_locked(candidate->owner_id) &&
              !candidate->exit_report_pending &&
              !candidate->timeout_report_pending &&
              !candidate->storm_report_pending))) {
            slot = i;
            if (!msix_table_entries) break;
        }
    }
    if (msix_table_entries) {
        slot = IRQ_SLOT_COUNT;
        for (uint32_t i = IRQ_GSI_SLOT_COUNT; i < IRQ_SLOT_COUNT; ++i) {
            irq_obj_t *candidate = &irq_table[i];
            if (!candidate->in_use && !candidate->cap_refs &&
                !candidate->route_failed &&
                (!candidate->quarantined ||
                 (sched_user_thread_quiesced_locked(candidate->owner_id) &&
                  !candidate->exit_report_pending &&
                  !candidate->timeout_report_pending &&
                  !candidate->storm_report_pending))) {
                slot = i;
                break;
            }
        }
        for (uint32_t i = 0; i < table_limit; ++i) {
            if (!used_table_indices[i]) {
                table_index = i;
                break;
            }
        }
    }
    if (slot == IRQ_SLOT_COUNT) {
        sched_unlock();
        return -1;
    }
    if (msix_table_entries && table_index == UINT32_MAX) {
        sched_unlock();
        return -1;
    }
    /* Do not touch a live device's interrupt configuration until this
     * request has passed the same-device and global IRQ-slot checks above.
     * In particular, a second MSI request must not disable the first live
     * one before it is rejected. */
    if (mode == OS_IRQ_MSI_MODE_MSI &&
        pci_msi_set_enabled(bus, dev, fn, identity,
                            PCI_MSI_VECTOR_BASE, 0) != 0) {
        sched_unlock();
        return -1;
    }
    irq_obj_t *irq = &irq_table[slot];
    irq->quarantined = 0;
    irq->in_use = 0;
    irq->ep = 0;
    irq->pending = 0;
    irq->pending_since = 0;
    irq->delivered = 0;
    irq->backpressure_masked = 1;
    irq->timeout_notified = 0;
    irq->timeout_report_pending = 0;
    irq->timeout_was_startup = 0;
    irq->storm_report_pending = 0;
    irq->exit_report_pending = 0;
    irq->exit_owner_id = 0;
    irq->device_quarantine_pending = 0;
    irq->route_failed_kill_pending = 0;
    irq->line = slot;
    irq->vector = PCI_MSI_VECTOR_BASE + (slot - IRQ_GSI_SLOT_COUNT);
    irq->msi = 1;
    irq->msix = msix_table_entries != 0;
    irq->pci_bus = bus;
    irq->pci_dev = dev;
    irq->pci_fn = fn;
    irq->pci_identity = identity;
    irq->msix_table_index = table_index == UINT32_MAX ? 0 : table_index;
    irq->msix_table_phys = msix_table_phys;
    irq->msix_table_entries = msix_table_entries;
    irq->message_address = 0U;
    irq->storm_count = 0;
    irq->storm_window_tick = apic_ticks();
    if (irq->msix && pci_msix_set_enabled(
            bus, dev, fn, identity, msix_table_phys, msix_table_entries,
            irq->msix_table_index, (uint8_t)irq->vector, 0) != 0) {
        *irq = (irq_obj_t){ .line = slot };
        sched_unlock();
        return -1;
    }
    int handle = cap_install_derived(t, device_handle, OBJ_IRQ, irq, rights,
                                     OBJ_DEVICE, CAP_READ | CAP_WRITE);
    if (handle >= 0) {
        irq->cap_refs++;
        irq->owner_id = t->id;
        irq->restart_pending = 0;
        irq->start_pending = 0;
        irq->quarantined = 0;
        irq->storm_count = 0;
        irq->storm_window_tick = apic_ticks();
        irq->device_quarantine_pending = 0;
        irq->route_failed_kill_pending = 0;
    } else {
        *irq = (irq_obj_t){ .line = slot };
    }
    sched_unlock();
    return handle;
}

int irq_driver_starting(struct thread *t, int irq_handle) {
    if (!t) return -1;
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || irq->in_use || irq->quarantined ||
        irq->route_failed) {
        sched_unlock();
        return -1;
    }
    irq->start_deadline = apic_ticks() + IRQ_START_DEADLINE_TICKS;
    irq->start_pending = 1;
    sched_unlock();
    return 0;
}

void irq_driver_start_cancel(struct thread *t, int irq_handle) {
    if (!t || irq_handle < 0 ||
        (uint32_t)irq_handle >= CAP_TABLE_SIZE) return;
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (irq && irq->owner_id == t->id && !irq->in_use)
        irq->start_pending = 0;
    sched_unlock();
}

int irq_bind(struct thread *t, int irq_handle, int ep_handle) {
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->line >= MAX_IRQ_LINES || irq->in_use ||
        irq->quarantined || irq->owner_id != t->id) {
        sched_unlock();
        return -1;
    }
    endpoint_t *ep = cap_resolve_rights(t, ep_handle, OBJ_ENDPOINT, CAP_WRITE);
    if (!ep || ep->irq) {
        sched_unlock();
        return -1;
    }

    uint32_t line = irq->line;
    endpoint_hold(ep);
    if (!irq->msi) irq->vector = IRQ_BASE_VECTOR + line;
    irq->ep = ep;
    ep->irq = irq;

    uint32_t gsi = UINT32_MAX;
    uint8_t route_flags = 0;
    if (!irq->msi && (line >= IRQ_GSI_SLOT_COUNT ||
        acpi_irq_route(line, &gsi, &route_flags) != 0)) {
        irq->ep = 0;
        ep->irq = 0;
        endpoint_release(ep);
        sched_unlock();
        return -1;
    }
    for (uint32_t i = 0; !irq->msi && i < IRQ_GSI_SLOT_COUNT; ++i) {
        if (i != line && irq_table[i].in_use && !irq_table[i].msi &&
            irq_table[i].gsi == gsi) {
            irq->ep = 0;
            ep->irq = 0;
            endpoint_release(ep);
            sched_unlock();
            return -1;
        }
    }
    irq->gsi = gsi;
    irq->route_flags = route_flags;
    irq->pending = 0;
    irq->pending_since = 0;
    irq->owner_id = t->id;
    irq->delivered = 0;
    if (!irq->timeout_report_pending) irq->timeout_notified = 0;
    irq->backpressure_masked = 1;
    irq->in_use = 1;
    idt_set_gate(irq->vector, (void *)irq_stub_table[line], 0);
    if (irq_route_set(irq, 1) != 0) {
        /* A failed enable can still have reached the device/APIC. Verify a
         * best-effort mask before detaching the endpoint. If masking fails,
         * quarantine the route and defer owner teardown until no capability
         * revoke traversal can be active. */
        int mask_failed = irq_route_set(irq, 0) != 0;
        if (mask_failed) {
            irq->route_failed = 1;
            irq->quarantined = 1;
            irq->device_quarantine_pending = 1;
            if (!sched_user_thread_quiesced_locked(irq->owner_id))
                irq->route_failed_kill_pending = 1;
        }
        irq->ep = 0;
        irq->in_use = 0;
        irq->backpressure_masked = 1;
        irq->pending = 0;
        irq->pending_since = 0;
        irq->delivered = 0;
        ep->irq = 0;
        endpoint_release(ep);
        sched_unlock();
        return -1;
    }
    irq->backpressure_masked = 0;
    irq->restart_pending = 0;
    irq->start_pending = 0;
    kprintf("irq_bind: line %lu (gsi %lu) -> vector %lu, endpoint %p\n",
            (uint64_t)line, (uint64_t)gsi, (uint64_t)irq->vector, (void *)ep);

    if (!irq->msi && line == 0) {
        pit_start(100); /* demo source: PIT channel 0 at 100 Hz */
    }
    sched_unlock();
    return 0;
}

int irq_ack(struct thread *t, int irq_handle) {
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || irq->quarantined ||
        !irq->in_use || !irq->pending ||
        !irq->delivered) {
        sched_unlock();
        return -1;
    }
    if (irq->backpressure_masked) {
        if (irq_route_set(irq, 1) != 0) {
            sched_unlock();
            return -1;
        }
        irq->backpressure_masked = 0;
    }
    irq->pending = 0;
    irq->pending_since = 0;
    irq->delivered = 0;
    irq->timeout_notified = 0;
    sched_unlock();
    return 0;
}

int irq_unbind(struct thread *t, int irq_handle) {
    sched_lock();
    irq_obj_t *irq = cap_resolve_rights(t, irq_handle, OBJ_IRQ, CAP_WRITE);
    if (!irq || irq->owner_id != t->id || !irq->in_use || !irq->ep ||
        irq->quarantined || irq->pending || irq->delivered ||
        irq->timeout_report_pending || irq->storm_report_pending ||
        irq->device_quarantine_pending || irq->restart_pending ||
        irq->start_pending) {
        sched_unlock();
        return -1;
    }
    if (irq_route_set(irq, 0) != 0) {
        irq->route_failed = 1;
        irq->device_quarantine_pending = 1;
        irq->quarantined = 1;
        uint64_t owner_id = irq->owner_id;
        irq_cap_revoke(OBJ_IRQ, irq, CAP_WRITE);
        (void)sched_kill_user_group_locked(owner_id);
        sched_unlock();
        return -1;
    }
    irq->backpressure_masked = 1;
    endpoint_irq_unbind_locked(irq->ep, irq);
    irq->ep = 0;
    irq->pending = 0;
    irq->pending_since = 0;
    irq->delivered = 0;
    irq->timeout_notified = 0;
    irq->in_use = 0;
    sched_unlock();
    return 0;
}

void irq_cap_revoke(uint8_t type, void *object, uint8_t rights) {
    if (type != OBJ_IRQ || !(rights & CAP_WRITE) || !object) return;
    irq_obj_t *irq = object;
    /* An unbound capability that never entered startup has not exposed an
     * active interrupt path, so partial manifest-install cleanup must not
     * quarantine it. Once startup is armed, owner exit quarantines the line
     * and reports the failure so a policy-authorized restart can proceed. */
    if (!irq->in_use) {
        int owner_dead = sched_user_thread_dead_locked(irq->owner_id);
        int startup_exit = irq->start_pending && owner_dead;
        int notify_exit = irq->restart_pending ||
                          startup_exit;
        if (owner_dead) irq->start_pending = 0;
        if (irq->restart_pending || startup_exit) {
            irq->quarantined = 1;
            if (startup_exit) {
                if (irq_route_set(irq, 0) != 0) {
                    irq->route_failed = 1;
                    irq->device_quarantine_pending = 1;
                    /* The root can be dead while a worker is still running.
                     * A failed mask must stop the whole group, but defer that
                     * teardown until the capability revoke walk has ended. */
                    if (!sched_user_thread_quiesced_locked(irq->owner_id))
                        irq->route_failed_kill_pending = 1;
                }
                irq->backpressure_masked = 1;
            }
            irq->restart_pending = 0;
        }
        if (notify_exit && !irq->timeout_report_pending) {
            irq->exit_owner_id = irq->owner_id;
            irq->exit_report_pending = 1;
        }
        if (irq->msi && !irq->quarantined && !startup_exit) {
            irq->msi = 0;
            irq->msix = 0;
            irq->msix_table_index = 0;
            irq->msix_table_entries = 0;
            irq->msix_table_phys = 0;
            irq->pci_identity = 0;
        }
        return;
    }
    irq->restart_pending = 0;
    if (irq->timeout_report_pending || irq->storm_report_pending)
        irq->device_quarantine_pending = 1;
    int report_exit = !irq->timeout_report_pending &&
                      !irq->storm_report_pending;
    uint64_t owner_id = irq->owner_id;
    irq->quarantined = 1;
    if (irq_route_set(irq, 0) != 0) {
        irq->route_failed = 1;
        irq->device_quarantine_pending = 1;
    }
    endpoint_irq_unbind_locked(irq->ep, irq);
    irq->ep = 0;
    irq->pending = 0;
    if (!irq->timeout_report_pending) irq->pending_since = 0;
    irq->delivered = 0;
    if (!irq->timeout_report_pending) irq->timeout_notified = 0;
    irq->backpressure_masked = 1;
    irq->in_use = 0;
    /* Never kill a group from a capability revoke hook. A revoke traversal
     * may already be walking the same group's capability roots; recursively
     * dropping those roots can overfill its bounded work stack. Defer the
     * stop to the IRQ watchdog, after this traversal has returned. */
    if (irq->route_failed &&
        !sched_user_thread_quiesced_locked(owner_id))
        irq->route_failed_kill_pending = 1;
    if (report_exit) {
        irq->exit_owner_id = owner_id;
        irq->exit_report_pending = 1;
    }
}

void irq_cap_release(uint8_t type, void *object) {
    if (type != OBJ_IRQ || !object) return;
    irq_obj_t *irq = object;
    if (!irq->cap_refs) {
        kpanic("IRQ capability reference underflow line=%u", irq->line);
    }
    irq->cap_refs--;
}

int irq_restart_ready_locked(uint32_t line) {
    if (line >= MAX_IRQ_LINES) return 0;
    const irq_obj_t *irq = &irq_table[line];
    return irq->quarantined && !irq->route_failed && !irq->in_use && !irq->ep &&
           sched_user_thread_quiesced_locked(irq->owner_id);
}

void irq_restart_failed_locked(uint32_t line) {
    if (line >= MAX_IRQ_LINES) return;
    irq_obj_t *irq = &irq_table[line];
    if (!irq->quarantined || irq->route_failed || irq->in_use || irq->ep) return;
    irq->exit_owner_id = irq->owner_id;
    irq->exit_report_pending = 1;
}

void pit_start(uint32_t hz) {
    uint32_t divisor = 1193182 / hz;
    outb(0x43, 0x36); /* ch0, lobyte/hibyte, mode 3 */
    outb(0x40, divisor & 0xFF);
    outb(0x40, divisor >> 8);
}
