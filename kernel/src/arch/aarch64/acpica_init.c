#include "acpi.h"

#include <acpi.h>
#include <stddef.h>
#include <stdint.h>

#include "../../kprintf.h"
#include "../../sched/sched.h"
#include "platform_irq.h"

#define ACPICA_BOOT_TABLE_LIMIT 64U

static ACPI_TABLE_DESC boot_tables[ACPICA_BOOT_TABLE_LIMIT];
static int acpica_tables_loaded;
static int acpica_namespace_initialized;

#define AARCH64_GED_LIMIT 8U
#define AARCH64_GED_ROUTE_LIMIT 8U
typedef struct {
    ACPI_HANDLE device;
    uint32_t gsi;
    uint8_t installed;
} aarch64_ged_route_t;

static aarch64_ged_route_t ged_routes[AARCH64_GED_ROUTE_LIMIT];
static uint32_t ged_route_count;
static thread_t *ged_worker;
static uint32_t ged_pending_mask;

static void ACPI_SYSTEM_XFACE aarch64_ged_run_evt(void *context) {
    aarch64_ged_route_t *ged = (aarch64_ged_route_t *)context;
    ACPI_OBJECT argument;
    ACPI_OBJECT_LIST parameters;
    if (!ged || !ged->installed) return;
    argument.Integer.Type = ACPI_TYPE_INTEGER;
    argument.Integer.Value = ged->gsi;
    parameters.Count = 1;
    parameters.Pointer = &argument;
    ACPI_STATUS status = AcpiEvaluateObject(
        ged->device, "_EVT", &parameters, NULL);
    if (ACPI_FAILURE(status))
        kprintf("aarch64 acpica: GED _EVT failed GSI=%u status=%lx\n",
                (uint64_t)ged->gsi, (uint64_t)status);
    else
        kprintf("aarch64 acpica: GED _EVT completed GSI=%u\n",
                (uint64_t)ged->gsi);
}

static uint32_t aarch64_ged_irq(void *context) {
    aarch64_ged_route_t *ged = (aarch64_ged_route_t *)context;
    if (!ged || !ged->installed) return 0;
    uint32_t index = (uint32_t)(ged - ged_routes);
    if (index >= AARCH64_GED_ROUTE_LIMIT || !ged_worker) return 0;
    uint64_t flags = sched_lock_irqsave();
    ged_pending_mask |= 1U << index;
    sched_wake_locked(ged_worker);
    sched_unlock_irqrestore(flags);
    return 1;
}

/* GED events are coalesced by route while work is pending. The device _EVT
 * method reads and clears GED status registers, so one evaluation observes
 * every event that arrived before the worker sampled the device. Round-robin
 * selection prevents a busy low-numbered route from starving other routes.
 * This avoids dropping edge IRQs when ACPICA's general-purpose work queue is
 * saturated. */
static void aarch64_ged_worker_main(void *unused) {
    (void)unused;
    uint32_t next_route = 0;
    for (;;) {
        sched_lock();
        if (!ged_pending_mask) {
            thread_t *self = sched_current();
            if (!self) kpanic("aarch64 acpica: GED worker has no current thread");
            self->state = THREAD_BLOCKED;
            schedule_locked();
            continue;
        }
        uint32_t index = next_route;
        uint32_t scanned = 0;
        while (scanned < AARCH64_GED_ROUTE_LIMIT &&
               !(ged_pending_mask & (1U << index))) {
            if (++index == AARCH64_GED_ROUTE_LIMIT) index = 0;
            ++scanned;
        }
        if (scanned == AARCH64_GED_ROUTE_LIMIT) {
            sched_unlock();
            kpanic("aarch64 acpica: GED pending mask is corrupt");
        }
        ged_pending_mask &= ~(1U << index);
        next_route = index + 1U;
        if (next_route == AARCH64_GED_ROUTE_LIMIT) next_route = 0;
        sched_unlock();
        if (ged_routes[index].installed)
            aarch64_ged_run_evt(&ged_routes[index]);
    }
}

static int aarch64_ged_worker_start(void) {
    if (ged_worker) return 0;
    ged_worker = thread_create("acpi-ged", aarch64_ged_worker_main, NULL);
    if (!ged_worker) return -1;
    if (thread_start(ged_worker) != 0) {
        (void)sched_stop_kernel_thread(ged_worker->id);
        ged_worker = NULL;
        return -1;
    }
    return 0;
}

typedef struct {
    uint32_t gsis[AARCH64_GED_ROUTE_LIMIT];
    uint8_t edge[AARCH64_GED_ROUTE_LIMIT];
    uint32_t count;
    uint8_t invalid;
} aarch64_ged_resource_t;

static ACPI_STATUS aarch64_ged_add_irq(aarch64_ged_resource_t *result,
                                       uint32_t gsi, uint8_t triggering,
                                       uint8_t polarity, uint8_t shareable) {
    if (triggering != ACPI_EDGE_SENSITIVE &&
        triggering != ACPI_LEVEL_SENSITIVE) {
        result->invalid = 1;
        return AE_OK;
    }
    if (polarity != ACPI_ACTIVE_HIGH || shareable ||
        gsi < 32U || gsi >= 1020U ||
        result->count >= AARCH64_GED_ROUTE_LIMIT) {
        result->invalid = 1;
        return AE_OK;
    }
    for (uint32_t i = 0; i < result->count; ++i) {
        if (result->gsis[i] == gsi) result->invalid = 1;
    }
    if (result->invalid) return AE_OK;
    uint32_t index = result->count++;
    result->gsis[index] = gsi;
    result->edge[index] = triggering == ACPI_EDGE_SENSITIVE;
    return AE_OK;
}

static ACPI_STATUS aarch64_ged_resource(ACPI_RESOURCE *resource,
                                        void *context) {
    aarch64_ged_resource_t *result = (aarch64_ged_resource_t *)context;
    if (!resource || !result) return AE_BAD_PARAMETER;
    if (resource->Type == ACPI_RESOURCE_TYPE_IRQ) {
        ACPI_RESOURCE_IRQ *irq = &resource->Data.Irq;
        if (!irq->InterruptCount) result->invalid = 1;
        for (uint32_t i = 0; i < irq->InterruptCount; ++i)
            (void)aarch64_ged_add_irq(result, irq->Interrupts[i],
                                      irq->Triggering, irq->Polarity,
                                      irq->Shareable);
    } else if (resource->Type == ACPI_RESOURCE_TYPE_EXTENDED_IRQ) {
        ACPI_RESOURCE_EXTENDED_IRQ *irq = &resource->Data.ExtendedIrq;
        if (!irq->InterruptCount) result->invalid = 1;
        for (uint32_t i = 0; i < irq->InterruptCount; ++i)
            (void)aarch64_ged_add_irq(result, irq->Interrupts[i],
                                      irq->Triggering, irq->Polarity,
                                      irq->Shareable);
    }
    return AE_OK;
}

static ACPI_STATUS aarch64_ged_device(ACPI_HANDLE object,
                                      UINT32 nesting_level,
                                      void *context,
                                      void **return_value) {
    (void)nesting_level;
    (void)context;
    (void)return_value;
    ACPI_HANDLE evt = NULL;
    ACPI_STATUS status = AcpiGetHandle(object, "_EVT", &evt);
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: GED lacks _EVT method\n");
        return AE_OK;
    }
    aarch64_ged_resource_t resource = {0};
    status = AcpiWalkResources(object, "_CRS", aarch64_ged_resource,
                               &resource);
    if (ACPI_FAILURE(status) || !resource.count || resource.invalid) {
        kprintf("aarch64 acpica: GED _CRS has no supported exclusive/high SPI set\n");
        return AE_OK;
    }
    if (resource.count > AARCH64_GED_ROUTE_LIMIT - ged_route_count) {
        kprintf("aarch64 acpica: GED route capacity exceeded\n");
        return AE_OK;
    }
    for (uint32_t i = 0; i < resource.count; ++i) {
        int duplicate = 0;
        for (uint32_t j = 0; j < ged_route_count; ++j)
            if (ged_routes[j].gsi == resource.gsis[i]) duplicate = 1;
        for (uint32_t j = 0; j < i; ++j)
            if (resource.gsis[j] == resource.gsis[i]) duplicate = 1;
        if (duplicate) {
            kprintf("aarch64 acpica: duplicate GED GSI=%u rejected\n",
                    (uint64_t)resource.gsis[i]);
            return AE_OK;
        }
    }
    for (uint32_t i = 0; i < resource.count; ++i) {
        aarch64_ged_route_t *route = &ged_routes[ged_route_count];
        route->device = object;
        route->gsi = resource.gsis[i];
        /* Publish context before unmasking: a pending IRQ may arrive as soon
         * as its GIC route is enabled. */
        route->installed = 1;
        status = aarch64_platform_irq_handler_install_ex(
            route->gsi, aarch64_ged_irq, route, resource.edge[i]);
        if (status != 0) {
            route->installed = 0;
            kprintf("aarch64 acpica: GED GSI=%u route install failed\n",
                    (uint64_t)route->gsi);
            continue;
        }
        ++ged_route_count;
        kprintf("aarch64 acpica: GED _EVT routed on %s SPI %u\n",
                resource.edge[i] ? "edge" : "level",
                (uint64_t)route->gsi);
    }
    return AE_OK;
}

/* Load firmware tables and initialize ACPI fixed/GPE events and supported
 * address spaces. Device _INI methods remain disabled until the platform
 * enumerator and device power policy can safely consume them. */
uint32_t acpica_init_aarch64(void) {
    ACPI_STATUS status = AcpiInitializeSubsystem();
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: subsystem initialization failed: %lx\n",
                (uint64_t)status);
        return status;
    }
    status = AcpiInitializeTables(boot_tables, ACPICA_BOOT_TABLE_LIMIT, FALSE);
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: table discovery failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }
    status = AcpiLoadTables();
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: AML namespace load failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }
    ACPI_TABLE_HEADER *fadt_header = 0;
    status = AcpiGetTable(ACPI_SIG_FADT, 1, &fadt_header);
    if (ACPI_FAILURE(status) || !fadt_header ||
        fadt_header->Length < offsetof(ACPI_TABLE_FADT, Flags) +
                             sizeof(((ACPI_TABLE_FADT *)0)->Flags)) {
        kprintf("aarch64 acpica: FADT lacks required event-routing fields: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return ACPI_FAILURE(status) ? status : AE_BAD_DATA;
    }
    ACPI_TABLE_FADT *fadt = (ACPI_TABLE_FADT *)fadt_header;
    int hardware_reduced = (fadt->Flags & ACPI_FADT_HW_REDUCED) != 0;
    uint16_t sci_interrupt = fadt->SciInterrupt;
    /* HW-reduced platforms route events through devices such as GED rather
     * than the legacy FADT SCI interrupt. Do not expose SciInterrupt as a
     * kernel IRQ route when ACPICA will correctly skip SCI installation. */
    acpica_osl_set_sci_interrupt(
        hardware_reduced ? UINT32_MAX : (uint32_t)sci_interrupt);
    AcpiPutTable(fadt_header);

    /* ARM systems are already in ACPI mode; do not issue the x86 ACPI-enable
     * command. Hardware-reduced systems use GED events, not the legacy FADT
     * SCI route. */
    status = AcpiEnableSubsystem(ACPI_NO_ACPI_ENABLE);
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: software subsystem initialization failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }
    /* Register address-space handlers so firmware _REG methods can run, but
     * defer device _INI until drivers and power policy are enumerated. */
    status = AcpiInitializeObjects(ACPI_NO_DEVICE_INIT);
    if (ACPI_FAILURE(status)) {
        kprintf("aarch64 acpica: namespace object initialization failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }

    if (hardware_reduced) {
        if (aarch64_ged_worker_start() != 0) {
            kprintf("aarch64 acpica: GED worker startup failed; GED routes not installed\n");
        } else {
            status = AcpiGetDevices("ACPI0013", aarch64_ged_device,
                                    NULL, NULL);
            if (ACPI_FAILURE(status)) {
                kprintf("aarch64 acpica: GED enumeration failed: %lx\n",
                        (uint64_t)status);
            }
        }
    }

    acpica_tables_loaded = 1;
    acpica_namespace_initialized = 1;
    kprintf("aarch64 acpica: FACS and OpRegion _REG initialized; HW-reduced=%u, FADT SCI=%u; GED routes=%u, device _INI deferred\n",
            (uint64_t)hardware_reduced,
            (uint64_t)(hardware_reduced ? UINT16_MAX : sci_interrupt),
            (uint64_t)ged_route_count);
    return AE_OK;
}

int acpica_is_loaded_aarch64(void) {
    return acpica_tables_loaded;
}

int acpica_is_namespace_initialized_aarch64(void) {
    return acpica_namespace_initialized;
}
