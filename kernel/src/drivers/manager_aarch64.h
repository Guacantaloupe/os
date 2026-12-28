#ifndef KERNEL_DRIVER_MANAGER_AARCH64_H
#define KERNEL_DRIVER_MANAGER_AARCH64_H

#include "../arch/aarch64/fdt.h"

struct endpoint;
struct thread;
struct os_driver_manager_entry_info;

#ifndef DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX
#define DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX 4U
#endif
#ifndef DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX
#define DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX 1U
#endif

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
/* Find the unique registered manifest endpoint advertising a kernel-known
 * GPU or audio service role. Returns -1 when absent or ambiguous. */
int driver_manager_find_service_endpoint_aarch64(
    uint64_t service_flag, uint64_t *manifest_id_out,
    uint64_t *endpoint_slot_out);
/* Enumerate GPU output providers in registered-manifest order, then resource
 * order. Requires the registry to be prepared and manager installed. Count
 * returns -1 when unavailable/invalid and -2 on provider overflow. Index
 * returns -1 when unavailable/invalid and -2 for an invalid index/overflow. */
int driver_manager_gpu_output_provider_count_aarch64(uint32_t *count_out);
int driver_manager_gpu_output_provider_at_aarch64(
    uint32_t index, uint64_t *manifest_id_out, uint64_t *endpoint_slot_out);
int driver_manager_gpu_render_provider_count_aarch64(uint32_t *count_out);
/* Install a live, role-matched GPU/audio service endpoint into a user thread. */
int driver_manager_install_service_endpoint_aarch64(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint64_t service_flag, uint8_t rights);
/* Restart a quarantined manifest after the old driver group is quiesced. */
int driver_manager_restart_irq_aarch64(struct thread *caller,
                                       int manager_handle,
                                       uint32_t irq_line);
/* Request an orderly stop using manager capability. */
int driver_manager_request_stop_aarch64(struct thread *caller,
                                        int manager_handle,
                                        uint64_t manifest_id);

#endif
