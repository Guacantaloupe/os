#include "acpi.h"

#include <acpi.h>

#include "../../kprintf.h"

#define ACPICA_BOOT_TABLE_LIMIT 64U

static ACPI_TABLE_DESC boot_tables[ACPICA_BOOT_TABLE_LIMIT];
static int acpica_tables_loaded;

/* Load firmware tables, enable the kernel-owned SCI path, then initialize
 * ACPI namespace objects after the scheduler and APIC are ready. */
uint32_t acpica_init(void) {
    ACPI_STATUS status = AcpiInitializeSubsystem();
    if (ACPI_FAILURE(status)) {
        kprintf("acpica: subsystem initialization failed: %lx\n",
                (uint64_t)status);
        return status;
    }

    status = AcpiInitializeTables(boot_tables, ACPICA_BOOT_TABLE_LIMIT, FALSE);
    if (ACPI_FAILURE(status)) {
        kprintf("acpica: table discovery failed: %lx\n", (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }

    status = AcpiLoadTables();
    if (ACPI_FAILURE(status)) {
        kprintf("acpica: table/namespace load failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }

    ACPI_TABLE_HEADER *table = 0;
    status = AcpiGetTable(ACPI_SIG_FADT, 1, &table);
    /* SciInterrupt occupies bytes 46-47 of the FADT; older valid revisions
     * need not be as large as ACPICA's current in-memory structure. */
    if (ACPI_FAILURE(status) || !table || table->Length < 48) {
        kprintf("acpica: cannot read FADT SCI route: %lx\n", (uint64_t)status);
        (void)AcpiTerminate();
        return ACPI_FAILURE(status) ? status : AE_BAD_DATA;
    }
    acpica_osl_set_sci_interrupt(((ACPI_TABLE_FADT *)table)->SciInterrupt);
    AcpiPutTable(table);

    status = AcpiEnableSubsystem(ACPI_FULL_INITIALIZATION);
    if (ACPI_FAILURE(status)) {
        kprintf("acpica: subsystem enable failed: %lx\n", (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }
    status = AcpiInitializeObjects(ACPI_FULL_INITIALIZATION);
    if (ACPI_FAILURE(status)) {
        kprintf("acpica: namespace object initialization failed: %lx\n",
                (uint64_t)status);
        (void)AcpiTerminate();
        return status;
    }

    acpica_tables_loaded = 1;
    kprintf("acpica: tables, SCI event routing, and namespace objects initialized\n");
    return AE_OK;
}

int acpica_is_loaded(void) {
    return acpica_tables_loaded;
}

/* Ask ACPICA for the firmware's _Sx sleep type values.  The power service
 * writes PM1 control itself so it can flush storage and stop other CPUs first;
 * AcpiEnterSleepState's AcpiOsEnterSleep hook is intentionally unsupported. */
int acpi_get_sleep_type(uint8_t state, uint32_t *type_a, uint32_t *type_b) {
    UINT8 a = 0, b = 0;
    if (!type_a || !type_b || !acpica_tables_loaded) return -1;
    ACPI_STATUS status = AcpiGetSleepTypeData((UINT8)state, &a, &b);
    if (ACPI_FAILURE(status)) return -1;
    *type_a = a;
    *type_b = b;
    return 0;
}

int acpi_reset_system(void) {
    if (!acpica_tables_loaded) return -1;
    return ACPI_FAILURE(AcpiReset()) ? -1 : 0;
}
