#ifndef KERNEL_USER_CHERRYUSB_RING3_OSAL_H
#define KERNEL_USER_CHERRYUSB_RING3_OSAL_H

#include <stdint.h>

/* Give the next OSAL-created EHCI worker device DMA, input-source and broker
 * authority. Source capabilities must carry CAP_GRANT; this is one-shot so
 * unrelated timer workers do not inherit hardware authority. */
int cherryusb_ring3_osal_grant_input_dma_to_next_thread(
    uint64_t device_cap, uint64_t broker_cap);

/* Translate a parent capability handle to the matching child handle for the
 * currently executing OSAL thread. Returns UINT64_MAX when that child does
 * not hold the requested capability. The initial service thread gets its
 * original handle back. */
uint64_t cherryusb_ring3_osal_cap_for_current_thread(uint64_t parent_cap);

#endif
