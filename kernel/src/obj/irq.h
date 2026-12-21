#ifndef KERNEL_IRQ_H
#define KERNEL_IRQ_H

#include <stdint.h>
#include <abi/irq.h>

/* Irq object: binds a hardware interrupt line (GSI) to an endpoint.
 * Interrupts become messages (docs/design.md §1): the ISR never runs a
 * driver, it delivers a message to whoever holds the endpoint. */

struct endpoint;

#define IRQ_MSG_TIMEOUT (UINT64_MAX - 1)
#define IRQ_MSG_DRIVER_EXIT (UINT64_MAX - 2)
#define IRQ_MSG_STORM (UINT64_MAX - 3)
#define IRQ_MSG_DMA_FAULT (UINT64_MAX - 4)
#define IRQ_MSG_START_TIMEOUT (UINT64_MAX - 5)
#define IRQ_MSG_EVENT_TAG OS_ABI_IRQ_EVENT_TAG
#define IRQ_ACK_DEADLINE_TICKS 500ULL
#define IRQ_START_DEADLINE_TICKS 500ULL
/* IRQs are counted against the 10 ms scheduler tick. Quarantine a driver
 * before a broken device can consume a large fraction of a CPU in interrupt
 * context. */
#define IRQ_STORM_LIMIT_PER_TICK 128U
#define IRQ_GSI_SLOT_COUNT 24U
#define IRQ_MSI_SLOT_COUNT 8U
#define IRQ_SLOT_COUNT (IRQ_GSI_SLOT_COUNT + IRQ_MSI_SLOT_COUNT)

typedef struct irq_obj {
    /* Number of live capability entries referring to this static IRQ slot.
     * Do not recycle the slot while a caller can still revoke a stale cap. */
    uint32_t cap_refs;
    uint32_t line;   /* architecture interrupt identifier */
    uint32_t gsi;
    uint32_t vector; /* IDT vector */
    uint8_t route_flags; /* IOAPIC polarity/trigger mode on x86 */
    uint8_t msi;
    uint8_t msix;
    uint8_t route_failed; /* hardware could not be safely masked */
    uint8_t pci_bus, pci_dev, pci_fn;
    uint32_t pci_identity;
    uint32_t msix_table_index;
    uint32_t msix_table_entries;
    uint64_t msix_table_phys;
    void *device_irq_source; /* AArch64 PCI INTx source; otherwise null. */
    struct endpoint *ep;
    uint64_t pending; /* one coalesced event while receiver was behind */
    uint64_t pending_since;
    uint64_t owner_id;
    int delivered;
    int timeout_notified;
    int timeout_report_pending;
    int timeout_was_startup;
    uint64_t timeout_age;
    uint64_t timeout_owner_id;
    uint64_t exit_owner_id;
    int quarantined;
    int restart_pending; /* trusted restart authorization awaiting irq_bind */
    int exit_report_pending;
    int backpressure_masked;
    int in_use;
    int storm_report_pending;
    uint64_t storm_window_tick;
    uint64_t start_deadline;
    uint32_t storm_count;
    int start_pending;
    int device_quarantine_pending;
    int route_failed_kill_pending;
    uint64_t message_address; /* Last successfully programmed MSI destination. */
} irq_obj_t;

/* Caller holds the scheduler lock. One tick is 10 ms on both current ports. */
static inline int irq_note_event_locked(irq_obj_t *irq, uint64_t now) {
    if (irq->storm_window_tick != now) {
        irq->storm_window_tick = now;
        irq->storm_count = 0;
    }
    if (irq->storm_count < UINT32_MAX) irq->storm_count++;
    return irq->storm_count > IRQ_STORM_LIMIT_PER_TICK;
}

struct thread;
/* Kernel policy installs a capability for one specific interrupt line. */
int irq_cap_install(struct thread *t, uint32_t line, uint8_t rights);
/* Install an IRQ as a child of its Device authority so revoking the Device
 * capability also revokes/quarantines the associated interrupt. */
int irq_cap_install_for_device(struct thread *t, int device_handle,
                               uint32_t line, uint8_t rights);
/* Allocate one of the bounded kernel MSI vectors as a child of the PCI cap. */
int irq_msi_cap_install_for_device(struct thread *t, int device_handle,
                                   uint8_t rights, uint32_t mode);
/* Snapshot only a live message route owned by this thread. */
int irq_msi_info(struct thread *t, int irq_handle, os_irq_msi_info_t *info);
/* Arm/cancel the bounded startup interval before starting a driver thread. */
int irq_driver_starting(struct thread *t, int irq_handle);
void irq_driver_start_cancel(struct thread *t, int irq_handle);
/* Bind the IRQ capability behind `irq_handle` to endpoint `ep_handle`. */
int irq_bind(struct thread *t, int irq_handle, int ep_handle);
/* Mask and detach a quiescent, caller-owned IRQ without quarantining it. */
int irq_unbind(struct thread *t, int irq_handle);
/* Driver acknowledges an event after servicing the device. */
int irq_ack(struct thread *t, int irq_handle);
/* Trusted manager binds its notification endpoint for IRQ deadlines. */
void irq_set_supervisor(struct endpoint *ep);
void irq_watchdog_tick(uint64_t now);
/* Enable runtime VT-d fault handling after boot-time DMA verification. */
void irq_iommu_fault_monitor_enable(void);
/* Revocation hook. Caller holds the scheduler lock. */
void irq_cap_revoke(uint8_t type, void *object, uint8_t rights);
/* Capability object reference released when an IRQ cap loses all rights. */
void irq_cap_release(uint8_t type, void *object);
/* Manager-only predicate; caller must hold the scheduler lock. */
int irq_restart_ready_locked(uint32_t line);
/* Record a failed trusted restart attempt; scheduler lock must be held. */
void irq_restart_failed_locked(uint32_t line);

/* C entry from the asm stubs (irq_stubs.S). */
void irq_dispatch(uint32_t line);

/* Start the PIT channel 0 at `hz` (demo interrupt source for IRQ0). */
void pit_start(uint32_t hz);

#endif
