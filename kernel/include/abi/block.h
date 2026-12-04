#ifndef KERNEL_ABI_BLOCK_H
#define KERNEL_ABI_BLOCK_H

#include <stdint.h>

/* Synchronous endpoint protocol for capability-isolated block drivers.
 * READ/WRITE transfer a MemoryObject capability in the request; the receiver
 * must stop DMA and unmap the object before replying. FLUSH has no object. */
#define BLOCK_DRIVER_REQUEST_LABEL 0x424C4B5245515354ULL /* BLKREQST */
#define BLOCK_DRIVER_REPLY_LABEL   0x424C4B52504C5921ULL /* BLKRPLY! */

enum {
    BLOCK_DRIVER_READ = 1,
    BLOCK_DRIVER_WRITE = 2,
    BLOCK_DRIVER_FLUSH = 3,
};

/* ipc_msg_t request fields:
 *   data[0] = operation, data[1] = first sector, data[2] = sector count
 *   READ/WRITE: cap_handle/right/flags carry a read+write MemoryObject grant
 *   FLUSH: no capability, first sector and sector count are zero
 * reply fields: reply label above, data[0] = 0 on success, nonzero on error.
 */

#endif
