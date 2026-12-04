#include <stdint.h>

#include "acpi.h"
#include <acpi.h>
#include "../../io.h"
#include "../../kprintf.h"
#include "../../mm/kmalloc.h"
#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../sched/sched.h"
#include "../../sync.h"
#include "acpi_tables.h"
#include "platform_irq.h"
#if defined(__aarch64__)
#include "pci.h"
#endif

static ACPI_PHYSICAL_ADDRESS rsdp_physical_address;
static uint64_t hhdm_offset;
static uint32_t expected_sci_interrupt = UINT32_MAX;
static int qemu_ged_mmio_enabled;
#define AARCH64_QEMU_GED_REGISTER 0x09080000ULL
#define AARCH64_QEMU_GED_REGISTER_SIZE 4U
#if defined(__aarch64__)
extern uint64_t apic_ticks(void);
#endif
#if defined(__x86_64__)
#include "apic.h"
#include "idt.h"
#include "pci.h"
#define ACPI_OSL_INTERRUPT_COUNT 8U
#define ACPI_OSL_VECTOR_BASE 0xD0U

typedef struct {
    ACPI_OSD_HANDLER routine;
    void *context;
    uint32_t interrupt_number;
    uint32_t gsi;
    uint8_t route_flags;
    uint32_t active;
    int retiring;
} acpi_os_irq_t;

static acpi_os_irq_t acpi_os_irqs[ACPI_OSL_INTERRUPT_COUNT];
static spinlock_t acpi_os_irq_lock = SPINLOCK_INIT;
extern void (*const acpi_os_irq_stub_table[ACPI_OSL_INTERRUPT_COUNT])(void);

static void acpi_os_irq_dispatch(uint32_t slot,
                                 interrupt_frame_t *frame) {
    ACPI_OSD_HANDLER handler = 0;
    void *context = 0;
    if (slot < ACPI_OSL_INTERRUPT_COUNT) {
        uint64_t flags = spin_lock_irqsave(&acpi_os_irq_lock);
        acpi_os_irq_t *irq = &acpi_os_irqs[slot];
        if (irq->routine && !irq->retiring) {
            if (irq->active == UINT32_MAX)
                kpanic("ACPICA interrupt active count overflow");
            handler = irq->routine;
            context = irq->context;
            irq->active++;
        }
        spin_unlock_irqrestore(&acpi_os_irq_lock, flags);
    }
    if (handler) {
        (void)handler(context);
        uint64_t flags = spin_lock_irqsave(&acpi_os_irq_lock);
        if (!acpi_os_irqs[slot].active)
            kpanic("ACPICA interrupt active count underflow");
        acpi_os_irqs[slot].active--;
        spin_unlock_irqrestore(&acpi_os_irq_lock, flags);
    }
    apic_eoi();
    idt_restore_user_gs(frame);
}

#define ACPI_OS_IRQ_HANDLER(number) \
    ISR void acpi_os_irq_interrupt_##number(interrupt_frame_t *frame) { \
        acpi_os_irq_dispatch(number, frame); \
    }
ACPI_OS_IRQ_HANDLER(0)
ACPI_OS_IRQ_HANDLER(1)
ACPI_OS_IRQ_HANDLER(2)
ACPI_OS_IRQ_HANDLER(3)
ACPI_OS_IRQ_HANDLER(4)
ACPI_OS_IRQ_HANDLER(5)
ACPI_OS_IRQ_HANDLER(6)
ACPI_OS_IRQ_HANDLER(7)
#undef ACPI_OS_IRQ_HANDLER
#endif

typedef thread_waiter_node_t acpi_os_sem_waiter_t;

enum { ACPI_WAIT_NONE = 0, ACPI_WAIT_SEM = 1, ACPI_WAIT_DRAIN = 2 };

typedef struct acpi_os_semaphore {
    spinlock_t lock;
    UINT32 max_units;
    UINT32 units;
    acpi_os_sem_waiter_t *waiters;
} acpi_os_semaphore_t;

#define ACPI_OS_WORK_LIMIT 64U
#define ACPI_OS_MMIO_MAP_MAX_BYTES (16ULL * 1024 * 1024)
typedef struct {
    ACPI_OSD_EXEC_CALLBACK function;
    void *context;
} acpi_os_work_t;

static spinlock_t execute_lock = SPINLOCK_INIT;
static acpi_os_work_t execute_queue[ACPI_OS_WORK_LIMIT];
static uint32_t execute_head;
static uint32_t execute_count;
static uint32_t execute_active;
static thread_t *execute_worker;
static acpi_os_sem_waiter_t *execute_drain_waiters;

static void acpi_waiter_remove(acpi_os_sem_waiter_t **head,
                               acpi_os_sem_waiter_t *waiter) {
    acpi_os_sem_waiter_t **link = head;
    while (*link && *link != waiter) link = &(*link)->next;
    if (*link) *link = waiter->next;
    waiter->next = 0;
    waiter->queued = 0;
}

static void acpi_waiter_clear(acpi_os_sem_waiter_t *waiter) {
    waiter->next = 0;
    waiter->object = 0;
    waiter->kind = ACPI_WAIT_NONE;
    waiter->granted = 0;
    waiter->queued = 0;
}

void acpica_os_thread_exit_locked(thread_t *thread) {
    if (!thread) return;
    acpi_os_sem_waiter_t *waiter = &thread->acpica_waiter;
    if (waiter->queued) {
        if (waiter->kind == ACPI_WAIT_SEM && waiter->object) {
            acpi_os_semaphore_t *sem = waiter->object;
            uint64_t flags = spin_lock_irqsave(&sem->lock);
            acpi_waiter_remove(&sem->waiters, waiter);
            if (sem->units)
                for (acpi_os_sem_waiter_t *next = sem->waiters; next;
                     next = next->next)
                    sched_wake_locked(next->thread);
            spin_unlock_irqrestore(&sem->lock, flags);
        } else if (waiter->kind == ACPI_WAIT_DRAIN) {
            uint64_t flags = spin_lock_irqsave(&execute_lock);
            acpi_waiter_remove(&execute_drain_waiters, waiter);
            spin_unlock_irqrestore(&execute_lock, flags);
        }
    }
    acpi_waiter_clear(waiter);
}

static uint64_t acpi_read_tsc(void) {
#if defined(__x86_64__)
    uint32_t lo, hi;
    __asm__ volatile("lfence\n\trdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
#else
    uint64_t value;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(value) :: "memory");
    return value;
#endif
}

static void acpi_execute_worker(void *unused) {
    (void)unused;
    for (;;) {
        acpi_os_work_t work = {0, 0};
        sched_lock();
        uint64_t flags = spin_lock_irqsave(&execute_lock);
        if (execute_count) {
            work = execute_queue[execute_head];
            execute_head = (execute_head + 1) % ACPI_OS_WORK_LIMIT;
            --execute_count;
            ++execute_active;
        } else {
            execute_worker->state = THREAD_BLOCKED;
        }
        spin_unlock_irqrestore(&execute_lock, flags);

        if (!work.function) {
            /* Queue-empty check and block are atomic with producer wakeups. */
            schedule_locked();
            continue;
        }
        sched_unlock();
        work.function(work.context);
        sched_lock();
        flags = spin_lock_irqsave(&execute_lock);
        --execute_active;
        if (!execute_count && !execute_active) {
            for (acpi_os_sem_waiter_t *waiter = execute_drain_waiters;
                 waiter; waiter = waiter->next)
                sched_wake_locked(waiter->thread);
        }
        spin_unlock_irqrestore(&execute_lock, flags);
        sched_unlock();
    }
}

/* Limine supplies the RSDP pointer; the platform bootstrap converts it to a
 * physical address and publishes it before ACPICA initialization. */
void acpica_osl_set_rsdp(uint64_t physical_address) {
    rsdp_physical_address = physical_address;
}

void acpica_osl_set_hhdm(uint64_t offset) {
    hhdm_offset = offset;
}

void acpica_osl_set_sci_interrupt(uint32_t interrupt_number) {
    expected_sci_interrupt = interrupt_number;
}

void acpica_osl_set_qemu_ged_mmio(int enabled) {
    qemu_ged_mmio_enabled = enabled == 1;
}

ACPI_STATUS AcpiOsInitialize(void) {
    if (execute_worker) return AE_OK;
    if (!sched_current()) return AE_ERROR;
    execute_worker = thread_create("acpi-work", acpi_execute_worker, 0);
    if (!execute_worker) return AE_NO_MEMORY;
    if (thread_start(execute_worker) != 0) {
        (void)sched_stop_kernel_thread(execute_worker->id);
        execute_worker = 0;
        return AE_ERROR;
    }
    return AE_OK;
}

ACPI_STATUS AcpiOsPredefinedOverride(const ACPI_PREDEFINED_NAMES *init_value,
                                    ACPI_STRING *new_value) {
    (void)init_value;
    if (!new_value) return AE_BAD_PARAMETER;
    *new_value = 0;
    return AE_OK;
}

ACPI_STATUS AcpiOsTableOverride(ACPI_TABLE_HEADER *existing_table,
                                ACPI_TABLE_HEADER **new_table) {
    (void)existing_table;
    if (!new_table) return AE_BAD_PARAMETER;
    *new_table = 0;
    return AE_OK;
}

ACPI_STATUS AcpiOsPhysicalTableOverride(ACPI_TABLE_HEADER *existing_table,
                                        ACPI_PHYSICAL_ADDRESS *new_address,
                                        UINT32 *new_table_length) {
    (void)existing_table;
    if (!new_address || !new_table_length) return AE_BAD_PARAMETER;
    *new_address = 0;
    *new_table_length = 0;
    return AE_OK;
}

void AcpiOsVprintf(const char *format, va_list args) {
    if (format) kvprintf(format, args);
}

void ACPI_INTERNAL_VAR_XFACE AcpiOsPrintf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    AcpiOsVprintf(format, args);
    va_end(args);
}

void AcpiOsRedirectOutput(void *destination) {
    (void)destination; /* Kernel ACPI diagnostics always use the serial log. */
}

ACPI_STATUS AcpiOsSignal(UINT32 function, void *info) {
    if (function == ACPI_SIGNAL_FATAL) {
        ACPI_SIGNAL_FATAL_INFO *fatal = info;
        if (!fatal) return AE_BAD_PARAMETER;
        kpanic("ACPICA fatal signal type=%lu code=%lu argument=%lu",
               (uint64_t)fatal->Type, (uint64_t)fatal->Code,
               (uint64_t)fatal->Argument);
    }
    if (function == ACPI_SIGNAL_BREAKPOINT) {
        kprintf("ACPICA requested breakpoint: %s\n",
                info ? (const char *)info : "(no message)");
        return AE_OK;
    }
    return AE_BAD_PARAMETER;
}

ACPI_STATUS AcpiOsEnterSleep(UINT8 sleep_state, UINT32 register_a,
                             UINT32 register_b) {
    (void)sleep_state;
    (void)register_a;
    (void)register_b;
    /* ACPI sleep requires coordinated CPU/device quiescence and wake routing. */
    return AE_SUPPORT;
}

ACPI_STATUS AcpiOsInstallInterruptHandler(UINT32 interrupt_number,
                                         ACPI_OSD_HANDLER service_routine,
                                         void *context) {
#if defined(__aarch64__)
    if (!service_routine || expected_sci_interrupt == UINT32_MAX ||
        interrupt_number != expected_sci_interrupt) return AE_BAD_PARAMETER;
    return aarch64_platform_irq_handler_install(
               interrupt_number, service_routine, context) == 0
               ? AE_OK : AE_NOT_EXIST;
#else
    uint32_t gsi = UINT32_MAX;
    uint8_t route_flags = 0;
    if (!service_routine) return AE_BAD_PARAMETER;
    if (interrupt_number == expected_sci_interrupt) {
        if (expected_sci_interrupt == UINT32_MAX ||
            acpi_sci_route(interrupt_number, &gsi, &route_flags) != 0)
            return AE_BAD_PARAMETER;
    } else if (acpi_irq_route(interrupt_number, &gsi, &route_flags) != 0) {
        return AE_BAD_PARAMETER;
    }

    uint64_t irq_lock_flags = spin_lock_irqsave(&acpi_os_irq_lock);
    uint32_t slot = ACPI_OSL_INTERRUPT_COUNT;
    for (uint32_t i = 0; i < ACPI_OSL_INTERRUPT_COUNT; ++i) {
        if (!acpi_os_irqs[i].routine && !acpi_os_irqs[i].retiring &&
            !acpi_os_irqs[i].active && slot == ACPI_OSL_INTERRUPT_COUNT)
            slot = i;
        if ((acpi_os_irqs[i].routine || acpi_os_irqs[i].retiring) &&
            (acpi_os_irqs[i].interrupt_number == interrupt_number ||
             acpi_os_irqs[i].gsi == gsi)) {
            spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
            return AE_ALREADY_EXISTS;
        }
    }
    if (slot == ACPI_OSL_INTERRUPT_COUNT) {
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        return AE_LIMIT;
    }

    uint32_t vector = ACPI_OSL_VECTOR_BASE + slot;
    if (ioapic_redirect(gsi, vector, 1, route_flags) != 0) {
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        return AE_NOT_EXIST;
    }
    acpi_os_irqs[slot] = (acpi_os_irq_t){
        .routine = service_routine,
        .context = context,
        .interrupt_number = interrupt_number,
        .gsi = gsi,
        .route_flags = route_flags,
    };
    idt_set_gate((int)vector, acpi_os_irq_stub_table[slot], 0);
    if (ioapic_redirect(gsi, vector, 0, route_flags) != 0) {
        (void)ioapic_redirect(gsi, vector, 1, route_flags);
        acpi_os_irqs[slot] = (acpi_os_irq_t){0};
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        return AE_ERROR;
    }
    spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
    return AE_OK;
#endif
}

ACPI_STATUS AcpiOsRemoveInterruptHandler(UINT32 interrupt_number,
                                         ACPI_OSD_HANDLER service_routine) {
#if defined(__aarch64__)
    if (!service_routine || expected_sci_interrupt == UINT32_MAX ||
        interrupt_number != expected_sci_interrupt) return AE_BAD_PARAMETER;
    return aarch64_platform_irq_handler_remove(
               interrupt_number, service_routine) == 0
               ? AE_OK : AE_NOT_EXIST;
#else
    uint64_t irq_lock_flags = spin_lock_irqsave(&acpi_os_irq_lock);
    uint32_t slot = ACPI_OSL_INTERRUPT_COUNT;
    for (uint32_t i = 0; i < ACPI_OSL_INTERRUPT_COUNT; ++i) {
        if (acpi_os_irqs[i].routine == service_routine &&
            acpi_os_irqs[i].interrupt_number == interrupt_number) {
            slot = i;
            break;
        }
    }
    if (slot == ACPI_OSL_INTERRUPT_COUNT) {
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        return AE_NOT_EXIST;
    }

    acpi_os_irq_t *irq = &acpi_os_irqs[slot];
    uint32_t vector = ACPI_OSL_VECTOR_BASE + slot;
    if (ioapic_redirect(irq->gsi, vector, 1, irq->route_flags) != 0) {
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        return AE_ERROR;
    }
    irq->retiring = 1;
    irq->routine = 0;
    irq->context = 0;
    spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);

    for (;;) {
        irq_lock_flags = spin_lock_irqsave(&acpi_os_irq_lock);
        uint32_t active = irq->active;
        spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
        if (!active) break;
        __asm__ volatile("pause");
    }
    irq_lock_flags = spin_lock_irqsave(&acpi_os_irq_lock);
    *irq = (acpi_os_irq_t){0};
    spin_unlock_irqrestore(&acpi_os_irq_lock, irq_lock_flags);
    return AE_OK;
#endif
}

ACPI_STATUS AcpiOsReadPciConfiguration(ACPI_PCI_ID *pci_id, UINT32 reg,
                                       UINT64 *value, UINT32 width) {
#if defined(__aarch64__)
    uint32_t result;
    if (!pci_id || !value || pci_id->Bus > UINT8_MAX ||
        pci_id->Device >= 32 || pci_id->Function >= 8 || reg > UINT16_MAX ||
        (width != 8 && width != 16 && width != 32)) return AE_BAD_PARAMETER;
    if (pci_segment_config_read((uint16_t)pci_id->Segment,
                                (uint8_t)pci_id->Bus,
                                (uint8_t)pci_id->Device,
                                (uint8_t)pci_id->Function, (uint16_t)reg,
                                width, &result) != 0) return AE_BAD_ADDRESS;
    *value = result;
    return AE_OK;
#else
    uint32_t result;
    if (!pci_id || !value || pci_id->Bus > UINT8_MAX ||
        pci_id->Device >= 32 || pci_id->Function >= 8 || reg > UINT16_MAX ||
        (width != 8 && width != 16 && width != 32)) return AE_BAD_PARAMETER;
    if (pci_segment_config_read((uint16_t)pci_id->Segment,
                                (uint8_t)pci_id->Bus,
                                (uint8_t)pci_id->Device,
                                (uint8_t)pci_id->Function, (uint16_t)reg,
                                width, &result) != 0) return AE_BAD_ADDRESS;
    *value = result;
    return AE_OK;
#endif
}

ACPI_STATUS AcpiOsWritePciConfiguration(ACPI_PCI_ID *pci_id, UINT32 reg,
                                        UINT64 value, UINT32 width) {
#if defined(__aarch64__)
    (void)pci_id;
    (void)reg;
    (void)value;
    (void)width;
    return AE_SUPPORT;
#else
    if (!pci_id || pci_id->Bus > UINT8_MAX ||
        pci_id->Device >= 32 || pci_id->Function >= 8 || reg > UINT16_MAX ||
        (width != 8 && width != 16 && width != 32) ||
        (width < 64 && (value >> width) != 0)) return AE_BAD_PARAMETER;
    return pci_segment_config_write((uint16_t)pci_id->Segment,
                                    (uint8_t)pci_id->Bus,
                                    (uint8_t)pci_id->Device,
                                    (uint8_t)pci_id->Function,
                                    (uint16_t)reg, width,
                                    (uint32_t)value) == 0
               ? AE_OK : AE_BAD_ADDRESS;
#endif
}

ACPI_STATUS AcpiOsExecute(ACPI_EXECUTE_TYPE type,
                          ACPI_OSD_EXEC_CALLBACK function, void *context) {
    uint64_t sched_flags;
    (void)type;
    if (!function || !execute_worker || type < OSL_GLOBAL_LOCK_HANDLER ||
        type > OSL_EC_BURST_HANDLER) return AE_BAD_PARAMETER;
    sched_flags = sched_lock_irqsave();
    uint64_t flags = spin_lock_irqsave(&execute_lock);
    if (execute_count == ACPI_OS_WORK_LIMIT) {
        spin_unlock_irqrestore(&execute_lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return AE_LIMIT;
    }
    uint32_t tail = (execute_head + execute_count) % ACPI_OS_WORK_LIMIT;
    execute_queue[tail].function = function;
    execute_queue[tail].context = context;
    ++execute_count;
    sched_wake_locked(execute_worker);
    spin_unlock_irqrestore(&execute_lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return AE_OK;
}

void AcpiOsWaitEventsComplete(void) {
    if (sched_current() == execute_worker) return;
    thread_t *current = sched_current();
    acpi_os_sem_waiter_t *waiter = current ? &current->acpica_waiter : 0;
    if (waiter) waiter->thread = current;
    int queued = 0;
    for (;;) {
        if (current) sched_lock();
        uint64_t flags = spin_lock_irqsave(&execute_lock);
        int complete = execute_count == 0 && execute_active == 0;
        if (current && complete && queued) {
            acpi_waiter_remove(&execute_drain_waiters, waiter);
            acpi_waiter_clear(waiter);
            queued = 0;
        }
        if (current && !complete) {
            if (!queued) {
                waiter->next = execute_drain_waiters;
                execute_drain_waiters = waiter;
                waiter->object = &execute_drain_waiters;
                waiter->kind = ACPI_WAIT_DRAIN;
                waiter->queued = 1;
                queued = 1;
            }
            current->state = THREAD_BLOCKED;
        }
        spin_unlock_irqrestore(&execute_lock, flags);
        if (complete) {
            if (current) sched_unlock();
            return;
        }
        if (current) {
            /* Worker completion wakes the waiter after the final callback. */
            schedule_locked();
        } else {
            cpu_halt();
        }
    }
}

void *AcpiOsAllocate(ACPI_SIZE size) {
    if (!size || size > SIZE_MAX) return 0;
    return kmalloc((size_t)size);
}

void *AcpiOsAllocateZeroed(ACPI_SIZE size) {
    void *allocation = AcpiOsAllocate(size);
    if (allocation) {
        UINT8 *bytes = allocation;
        for (ACPI_SIZE i = 0; i < size; ++i) bytes[i] = 0;
    }
    return allocation;
}

void AcpiOsFree(void *memory) {
    kfree(memory);
}

ACPI_STATUS AcpiOsCreateLock(ACPI_SPINLOCK *out_handle) {
    spinlock_t *lock;
    if (!out_handle) return AE_BAD_PARAMETER;
    lock = kmalloc(sizeof(*lock));
    if (!lock) return AE_NO_MEMORY;
    lock->locked = 0;
    *out_handle = (ACPI_SPINLOCK)lock;
    return AE_OK;
}

void AcpiOsDeleteLock(ACPI_SPINLOCK handle) {
    kfree((void *)handle);
}

ACPI_CPU_FLAGS AcpiOsAcquireLock(ACPI_SPINLOCK handle) {
    return (ACPI_CPU_FLAGS)spin_lock_irqsave((spinlock_t *)handle);
}

void AcpiOsReleaseLock(ACPI_SPINLOCK handle, ACPI_CPU_FLAGS flags) {
    spin_unlock_irqrestore((spinlock_t *)handle, (uint64_t)flags);
}

ACPI_STATUS AcpiOsCreateSemaphore(UINT32 max_units, UINT32 initial_units,
                                  ACPI_SEMAPHORE *out_handle) {
    acpi_os_semaphore_t *semaphore;
    if (!out_handle || !max_units || initial_units > max_units)
        return AE_BAD_PARAMETER;
    semaphore = kmalloc(sizeof(*semaphore));
    if (!semaphore) return AE_NO_MEMORY;
    semaphore->lock.locked = 0;
    semaphore->max_units = max_units;
    semaphore->units = initial_units;
    semaphore->waiters = 0;
    *out_handle = (ACPI_SEMAPHORE)semaphore;
    return AE_OK;
}

ACPI_STATUS AcpiOsDeleteSemaphore(ACPI_SEMAPHORE handle) {
    acpi_os_semaphore_t *semaphore = (acpi_os_semaphore_t *)handle;
    uint64_t sched_flags, flags;
    if (!handle) return AE_BAD_PARAMETER;
    sched_flags = sched_lock_irqsave();
    flags = spin_lock_irqsave(&semaphore->lock);
    if (semaphore->waiters) {
        spin_unlock_irqrestore(&semaphore->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return AE_LIMIT;
    }
    spin_unlock_irqrestore(&semaphore->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    kfree(semaphore);
    return AE_OK;
}

ACPI_STATUS AcpiOsWaitSemaphore(ACPI_SEMAPHORE handle, UINT32 units,
                                UINT16 timeout) {
    acpi_os_semaphore_t *semaphore = (acpi_os_semaphore_t *)handle;
    thread_t *current;
    acpi_os_sem_waiter_t *waiter;
    int queued = 0;
    uint64_t start, timeout_ticks;
    if (!semaphore || !units || units > semaphore->max_units)
        return AE_BAD_PARAMETER;
    current = sched_current();
    start = apic_ticks();
    timeout_ticks = ((uint64_t)timeout + 9) / 10;
    waiter = current ? &current->acpica_waiter : 0;
    if (waiter) waiter->thread = current;

    /* Very early boot has no schedulable thread yet. Preserve the bounded
     * halt-and-recheck behavior until the scheduler is running. */
    if (!current) {
        for (;;) {
            uint64_t flags = spin_lock_irqsave(&semaphore->lock);
            if (semaphore->units >= units) {
                semaphore->units -= units;
                spin_unlock_irqrestore(&semaphore->lock, flags);
                return AE_OK;
            }
            spin_unlock_irqrestore(&semaphore->lock, flags);
            if (!timeout || (timeout != ACPI_WAIT_FOREVER &&
                             apic_ticks() - start >= timeout_ticks))
                return AE_TIME;
            cpu_halt();
        }
    }

    for (;;) {
        /* Scheduler-lock then semaphore-lock is the common lock order used
         * by both wait and signal, making enqueue/block atomic to wakeups. */
        sched_lock();
        uint64_t flags = spin_lock_irqsave(&semaphore->lock);
        if (semaphore->units >= units) {
            semaphore->units -= units;
            if (queued) acpi_waiter_remove(&semaphore->waiters, waiter);
            acpi_waiter_clear(waiter);
            queued = 0;
            spin_unlock_irqrestore(&semaphore->lock, flags);
            sched_unlock();
            return AE_OK;
        }
        if (!timeout || (timeout != ACPI_WAIT_FOREVER &&
                         apic_ticks() - start >= timeout_ticks)) {
            if (queued) acpi_waiter_remove(&semaphore->waiters, waiter);
            acpi_waiter_clear(waiter);
            spin_unlock_irqrestore(&semaphore->lock, flags);
            sched_unlock();
            return AE_TIME;
        }
        if (!queued) {
            waiter->next = semaphore->waiters;
            semaphore->waiters = waiter;
            waiter->object = semaphore;
            waiter->kind = ACPI_WAIT_SEM;
            waiter->queued = 1;
            queued = 1;
        }
        current->wake_deadline_tick = timeout == ACPI_WAIT_FOREVER
            ? 0 : start + timeout_ticks;
        current->state = THREAD_BLOCKED;
        spin_unlock_irqrestore(&semaphore->lock, flags);
        /* schedule_locked releases the scheduler lock across the switch. A
         * signal wakes this thread immediately; timeout wakes it by tick. */
        schedule_locked();
    }
}

ACPI_STATUS AcpiOsSignalSemaphore(ACPI_SEMAPHORE handle, UINT32 units) {
    acpi_os_semaphore_t *semaphore = (acpi_os_semaphore_t *)handle;
    uint64_t flags;
    uint64_t sched_flags;
    if (!semaphore || !units) return AE_BAD_PARAMETER;
    sched_flags = sched_lock_irqsave();
    flags = spin_lock_irqsave(&semaphore->lock);
    if (units > semaphore->max_units - semaphore->units) {
        spin_unlock_irqrestore(&semaphore->lock, flags);
        sched_unlock_irqrestore(sched_flags);
        return AE_LIMIT;
    }
    semaphore->units += units;
    for (acpi_os_sem_waiter_t *waiter = semaphore->waiters;
         waiter; waiter = waiter->next)
        sched_wake_locked(waiter->thread);
    spin_unlock_irqrestore(&semaphore->lock, flags);
    sched_unlock_irqrestore(sched_flags);
    return AE_OK;
}

ACPI_THREAD_ID AcpiOsGetThreadId(void) {
    thread_t *thread = sched_current();
    return thread ? (ACPI_THREAD_ID)thread->id : (ACPI_THREAD_ID)1;
}

UINT64 AcpiOsGetTimer(void) {
    /* APIC ticks run at 100 Hz; ACPICA timer units are 100 ns. */
    return apic_ticks() * 100000ULL;
}

void AcpiOsSleep(UINT64 milliseconds) {
    uint64_t ticks = milliseconds / 10 + (milliseconds % 10 != 0);
    uint64_t start;
    if (!ticks) return;
    start = apic_ticks();
    while (apic_ticks() - start < ticks) {
        if (sched_current()) sched_yield();
        else cpu_halt();
    }
}

void AcpiOsStall(UINT32 microseconds) {
    if (!microseconds) return;
#if defined(__x86_64__)
    uint64_t frequency = apic_tsc_hz();
#else
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
#endif
    if (!frequency) return; /* ACPI OSL is only initialized after APIC setup. */
    uint64_t whole = frequency / 1000000ULL;
    uint64_t remainder = frequency % 1000000ULL;
    if (whole && microseconds > UINT64_MAX / whole)
        return; /* A multi-year stall request is outside supported OSL use. */
    uint64_t cycles = whole * microseconds;
    uint64_t fraction = remainder * microseconds;
    uint64_t fraction_cycles = (fraction + 999999ULL) / 1000000ULL;
    if (cycles > UINT64_MAX - fraction_cycles) return;
    cycles += fraction_cycles;
    if (!cycles) cycles = 1;
    uint64_t start = acpi_read_tsc();
    while (acpi_read_tsc() - start < cycles) cpu_pause();
}

ACPI_STATUS AcpiOsTerminate(void) {
    AcpiOsWaitEventsComplete();
    return AE_OK;
}

ACPI_PHYSICAL_ADDRESS AcpiOsGetRootPointer(void) {
    return rsdp_physical_address;
}

void *AcpiOsMapMemory(ACPI_PHYSICAL_ADDRESS where, ACPI_SIZE length) {
    uint64_t end, page_start, page_end;
    if (!hhdm_offset || !length || where > UINT64_MAX - length ||
        where > UINT64_MAX - hhdm_offset ||
        length > UINT64_MAX - (hhdm_offset + where)) return 0;
    end = where + length;
    page_start = where & ~(PAGE_SIZE - 1);
    if (end > UINT64_MAX - (PAGE_SIZE - 1)) return 0;
    page_end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (page_end <= page_start) return 0;
    uint64_t pages = (page_end - page_start) / PAGE_SIZE;
    if (pmm_phys_range_is_acpi_memory(page_start, pages))
        return (void *)(uintptr_t)(hhdm_offset + where);
    if (length > ACPI_OS_MMIO_MAP_MAX_BYTES) return 0;
    uint64_t ged_end = AARCH64_QEMU_GED_REGISTER +
                       AARCH64_QEMU_GED_REGISTER_SIZE;
    int qemu_ged_register = qemu_ged_mmio_enabled &&
        where >= AARCH64_QEMU_GED_REGISTER && end <= ged_end &&
        pmm_phys_range_is_device_mmio(page_start, pages);
    if (!qemu_ged_register &&
        !pmm_phys_range_is_reserved_or_mapped(page_start, pages)) return 0;
    uint64_t mapped = vmm_map_mmio_try(where, length);
    return mapped ? (void *)(uintptr_t)mapped : 0;
}

void AcpiOsUnmapMemory(void *logical_address, ACPI_SIZE length) {
    /* ACPI MMIO mappings are UC and cached/deduplicated by the VMM. Firmware
     * mappings are part of the HHDM; neither mapping is individually freed. */
    (void)logical_address;
    (void)length;
}

ACPI_STATUS AcpiOsGetPhysicalAddress(void *logical_address,
                                     ACPI_PHYSICAL_ADDRESS *physical_address) {
    uint64_t physical;
    if (!logical_address || !physical_address ||
        vmm_kernel_virt_to_phys((uint64_t)(uintptr_t)logical_address,
                                &physical) != 0)
        return AE_BAD_PARAMETER;
    *physical_address = physical;
    return AE_OK;
}

BOOLEAN AcpiOsReadable(void *pointer, ACPI_SIZE length) {
    uintptr_t start = (uintptr_t)pointer;
    return pointer && length && length <= UINTPTR_MAX - start;
}

BOOLEAN AcpiOsWritable(void *pointer, ACPI_SIZE length) {
    return AcpiOsReadable(pointer, length);
}

ACPI_STATUS AcpiOsReadPort(ACPI_IO_ADDRESS address, UINT32 *value,
                           UINT32 width) {
#if defined(__aarch64__)
    (void)address;
    (void)value;
    (void)width;
    return AE_SUPPORT;
#else
    if (!value || address > UINT16_MAX ||
        (width != 8 && width != 16 && width != 32) ||
        (uint64_t)address + width / 8 > 0x10000ULL) return AE_BAD_PARAMETER;
    if (width == 8) *value = inb((uint16_t)address);
    else if (width == 16) *value = inw((uint16_t)address);
    else *value = inl((uint16_t)address);
    return AE_OK;
#endif
}

ACPI_STATUS AcpiOsWritePort(ACPI_IO_ADDRESS address, UINT32 value,
                            UINT32 width) {
#if defined(__aarch64__)
    (void)address;
    (void)value;
    (void)width;
    return AE_SUPPORT;
#else
    if (address > UINT16_MAX ||
        (width != 8 && width != 16 && width != 32) ||
        (uint64_t)address + width / 8 > 0x10000ULL) return AE_BAD_PARAMETER;
    if (width == 8) outb((uint16_t)address, (uint8_t)value);
    else if (width == 16) outw((uint16_t)address, (uint16_t)value);
    else outl((uint16_t)address, value);
    return AE_OK;
#endif
}

ACPI_STATUS AcpiOsReadMemory(ACPI_PHYSICAL_ADDRESS address, UINT64 *value,
                             UINT32 width) {
    UINT32 bytes = width / 8;
    volatile void *mapped;
    if (!value || (width != 8 && width != 16 && width != 32 && width != 64))
        return AE_BAD_PARAMETER;
    mapped = AcpiOsMapMemory(address, bytes);
    if (!mapped) return AE_BAD_ADDRESS;
    if (width == 8) *value = *(volatile UINT8 *)mapped;
    else if (width == 16) *value = *(volatile UINT16 *)mapped;
    else if (width == 32) *value = *(volatile UINT32 *)mapped;
    else *value = *(volatile UINT64 *)mapped;
    return AE_OK;
}

ACPI_STATUS AcpiOsWriteMemory(ACPI_PHYSICAL_ADDRESS address, UINT64 value,
                              UINT32 width) {
    UINT32 bytes = width / 8;
    volatile void *mapped;
    if (width != 8 && width != 16 && width != 32 && width != 64)
        return AE_BAD_PARAMETER;
    mapped = AcpiOsMapMemory(address, bytes);
    if (!mapped) return AE_BAD_ADDRESS;
    if (width == 8) *(volatile UINT8 *)mapped = (UINT8)value;
    else if (width == 16) *(volatile UINT16 *)mapped = (UINT16)value;
    else if (width == 32) *(volatile UINT32 *)mapped = (UINT32)value;
    else *(volatile UINT64 *)mapped = value;
    return AE_OK;
}
