#ifndef KERNEL_MMIO_H
#define KERNEL_MMIO_H

#include <stdint.h>

/* Keep kernel-owned device registers out of user driver MMIO capabilities. */
int mmio_protect_phys_range(uint64_t phys, uint64_t pages);

struct cap;
struct thread;

/* Install a range as a child of a Device capability so device revocation also
 * revokes the MMIO mapping authority. Trusted driver-manager use only. */
int mmio_cap_install_for_device(struct thread *t, int device_handle,
                                uint64_t phys, uint64_t pages,
                                uint8_t rights);
int mmio_cap_install_for_platform_device(struct thread *t, int device_handle,
                                         uint64_t phys, uint64_t pages,
                                         uint8_t rights);
void mmio_cap_acquire(uint8_t type, void *object);
void mmio_cap_release(uint8_t type, void *object);
/* MMIO register authority remains inside its Device owner's thread group. */
int mmio_cap_transfer_allowed(void *object, uint64_t source_group,
                              uint64_t destination_group);
void mmio_cap_revoke(struct cap *authority, uint8_t rights);
void mmio_cap_move(struct cap *authority);
void mmio_release_thread_mappings(struct thread *t);
int mmio_map_into(struct thread *t, void *object, struct cap *authority,
                  uint64_t virt, uint64_t offset_pages, uint64_t pages,
                  int writable);
int mmio_unmap_from(struct thread *t, void *object, struct cap *authority,
                    uint64_t virt);

#endif
