#ifndef KERNEL_DRIVER_MANAGER_H
#define KERNEL_DRIVER_MANAGER_H

#include <stdint.h>

struct endpoint;
struct thread;
struct os_driver_manager_entry_info;

#define DRIVER_MANIFEST_UART 1ULL
#define DRIVER_MANIFEST_AHCI_BLOCK 2ULL
#define DRIVER_MANIFEST_NVME_TEST 3ULL
#define DRIVER_MANIFEST_VIRTIO_GPU 12ULL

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

/* Launch a registered driver manifest at boot. */
int driver_manager_start_manifest(uint64_t manifest_id);
/* Install a declared private endpoint into a trusted user service after its
 * manifest has started. Rights may only be reduced from the manifest grant. */
int driver_manager_install_manifest_endpoint(
    struct thread *target, uint64_t manifest_id, uint64_t endpoint_slot,
    uint8_t rights);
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
