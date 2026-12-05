#ifndef KERNEL_DRIVER_MANAGER_AARCH64_H
#define KERNEL_DRIVER_MANAGER_AARCH64_H

#include "../arch/aarch64/fdt.h"

struct endpoint;
struct thread;
struct os_driver_manager_entry_info;

/* Validate boot manifests against DTB resources before GIC startup, then
 * launch only those platform drivers after the scheduler is available. */
int driver_manager_prepare_aarch64(const fdt_view_t *dtb,
                                   const fdt_gicv2_regs_t *gic,
                                   const fdt_mmio_region_t *kernel_uart,
                                   uint32_t kernel_uart_irq);
/* Install the persistent user supervisor's manager capability and register
 * the IRQ event endpoint. Returns the manager capability handle. */
int driver_manager_install_aarch64(struct thread *supervisor,
                                   struct endpoint *fault_endpoint,
                                   struct endpoint *echo_endpoint,
                                   struct endpoint *printer_service_endpoint);
/* Install a restricted manager capability in a trusted user service. */
int driver_manager_install_service_cap_aarch64(struct thread *service);
/* Enumerate immutable registered-manifest order and current lifecycle state. */
int driver_manager_query_aarch64(
    struct thread *caller, int manager_handle, uint32_t index,
    struct os_driver_manager_entry_info *entry_out);
/* Launch boot manifests after the user supervisor is running. */
void driver_manager_start_aarch64(void);
/* Start a stopped or not-yet-running manifest using manager capability. */
int driver_manager_start_manifest_aarch64(struct thread *caller,
                                          int manager_handle,
                                          uint64_t manifest_id);
/* Restart a quarantined manifest after the old driver group is quiesced. */
int driver_manager_restart_irq_aarch64(struct thread *caller,
                                       int manager_handle,
                                       uint32_t irq_line);
/* Request an orderly stop using manager capability. */
int driver_manager_request_stop_aarch64(struct thread *caller,
                                        int manager_handle,
                                        uint64_t manifest_id);

#endif
