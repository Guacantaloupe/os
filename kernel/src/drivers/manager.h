#ifndef KERNEL_DRIVER_MANAGER_H
#define KERNEL_DRIVER_MANAGER_H

#include <stdint.h>

struct endpoint;
struct thread;
struct os_driver_manager_entry_info;

#ifndef DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX
#define DRIVER_MANAGER_GPU_OUTPUT_PROVIDER_MAX 4U
#endif
#ifndef DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX
#define DRIVER_MANAGER_GPU_RENDER_PROVIDER_MAX 1U
#endif

#define DRIVER_MANIFEST_UART 1ULL
#define DRIVER_MANIFEST_AHCI_BLOCK 2ULL
#define DRIVER_MANIFEST_NVME_TEST 3ULL

/* Install the restricted manager capability and register validated manifests. */
int driver_manager_install(struct thread *supervisor,
                           struct endpoint *echo_endpoint,
                           struct endpoint *printer_service_endpoint);
/* Install a restricted manager capability in a trusted user service. */
int driver_manager_install_service_cap(struct thread *service);
/* Enumerate immutable registered-manifest order and current lifecycle state. */
int driver_manager_query(struct thread *caller, int manager_handle,
                         uint32_t index,
                         struct os_driver_manager_entry_info *entry_out);

/* Launch validated external boot manifests after supervisor/services are ready. */
void driver_manager_start_external_manifests(void);
/* Return 1 when an accepted boot manifest reserves any function in this PCI
 * slot, 0 when no accepted manifest claims it, or -1 before registration. */
int driver_manager_pci_slot_reserved(uint8_t bus, uint8_t device);
/* Return 1 when an accepted boot manifest reserves this exact PCI function,
 * 0 when no accepted manifest claims it, or -1 before manifest registration. */
int driver_manager_pci_bdf_reserved(uint8_t bus, uint8_t device,
                                    uint8_t function);

/* Launch a registered driver manifest at boot. */
int driver_manager_start_manifest(uint64_t manifest_id);
/* Install a declared private endpoint into a trusted user service after its
 * manifest has started. Rights may only be reduced from the manifest grant. */
int driver_manager_install_manifest_endpoint(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint8_t rights);
/* Caller holds scheduler lock. Authorize the exact manifest-private service
 * endpoint only when the running group declared NETDEV_CONTROL. */
int driver_manager_authorize_netdev_control_endpoint_locked(
    uint64_t group_id, struct endpoint *endpoint);
/* Find the unique registered manifest endpoint advertising a kernel-known
 * GPU or audio service role. Returns -1 when absent or ambiguous. */
int driver_manager_find_service_endpoint(uint64_t service_flag,
                                         uint64_t *manifest_id_out,
                                         uint64_t *endpoint_slot_out);
/* Enumerate GPU output providers in registered-manifest order, then resource
 * order. Count returns -1 when unavailable/invalid and -2 when more than the
 * bounded maximum are registered. Index returns -1 when unavailable/invalid
 * and -2 for an out-of-range index or provider overflow. */
int driver_manager_gpu_output_provider_count(uint32_t *count_out);
int driver_manager_gpu_output_provider_at(uint32_t index,
                                          uint64_t *manifest_id_out,
                                          uint64_t *endpoint_slot_out);
/* Count registered render-role private endpoints. There must be at most one;
 * render endpoints are not exposed through the display provider grant. */
int driver_manager_gpu_render_provider_count(uint32_t *count_out);
/* Enumerate the unique render provider in registered-manifest order. This is
 * used to start a render-only provider for headless GPU profiles that have no
 * Wayland output consumer. */
int driver_manager_gpu_render_provider_at(uint32_t index,
                                          uint64_t *manifest_id_out,
                                          uint64_t *endpoint_slot_out);
/* Retain the unique render-role endpoint for a kernel GPU service. The
 * provider manifest must be running and not restarting. */
struct endpoint *driver_manager_gpu_render_endpoint_acquire(void);
/* Install a GPU/audio endpoint only when its manifest still owns the selected
 * role and is running and not stopping. */
int driver_manager_install_service_endpoint(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint64_t service_flag, uint8_t rights);
/* Start a stopped or not-yet-running manifest through the manager capability.
 * A stopped driver must be fully quiesced before its endpoint is reopened. */
int driver_manager_start_authorized(struct thread *caller, int manager_handle,
                                    uint64_t manifest_id);

/* Supervisor request. The manifest must be registered and its IRQ quarantined. */
int driver_manager_restart(struct thread *caller, int manager_handle,
                           uint64_t manifest_id);
/* Restart the unique registered manifest for a quarantined IRQ line. */
int driver_manager_restart_irq(struct thread *caller, int manager_handle,
                               uint32_t irq_line);

/* Queue an orderly stop for a driver manifest with the reserved private
 * service endpoint. The request is asynchronous; restart/start can proceed
 * after the old user thread group has fully quiesced. */
int driver_manager_request_stop(struct thread *caller, int manager_handle,
                                uint64_t manifest_id);

/* Notify opted-in managed runners that an application group has fully exited.
 * Caller holds the scheduler lock; notifications are trusted kernel messages. */
int driver_manager_notify_user_group_exit_locked(uint64_t group_id);

#endif
