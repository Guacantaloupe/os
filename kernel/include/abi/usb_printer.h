#ifndef OS_ABI_USB_PRINTER_H
#define OS_ABI_USB_PRINTER_H

#include <stdint.h>
#include "ipc.h"

/* Capability-gated OS print service carried over the app's write-only
 * printer-service endpoint. Bulk data moves in a read-only MemoryObject.
 *
 * This is a raw, bounded Printer Class bulk submit path, not a spooler:
 * there is no multi-job queue, cancellation/retry IPC, document/PDF
 * conversion, or Windows print-stack compatibility at this interface. */
#define OS_PRINTER_REQUEST_LABEL 0x4F5350524E513031ULL /* OSPRNQ01 */
#define OS_PRINTER_REPLY_LABEL   0x4F5350524E523031ULL /* OSPRN R01 */

enum {
    OS_PRINTER_OP_SUBMIT_JOB = 1,
};

enum {
    OS_PRINTER_STATUS_OK = 0,
    OS_PRINTER_STATUS_INVALID = 1,
    OS_PRINTER_STATUS_NO_DEVICE = 2,
    OS_PRINTER_STATUS_BUSY = 3,
    OS_PRINTER_STATUS_TOO_LARGE = 4,
    OS_PRINTER_STATUS_IO_ERROR = 5,
};

#define OS_PRINTER_MAX_JOB_BYTES (4U * 1024U * 1024U)
#define OS_PRINTER_MEMORY_QUOTA_PAGES 1024U

/* Submit with OS_LINUX_SYS_ENDPOINT_CALL_WRITE: data[0]=SUBMIT_JOB,
 * data[1]=printer instance, data[2]=byte count; transfer a MemoryObject
 * capability with READ rights and IPC_CAP_PRESENT|IPC_CAP_MOVE. Delivery
 * moves it to the service and normalizes received cap_flags to
 * IPC_CAP_PRESENT. Reply:
 * data[0]=OS_PRINTER_STATUS_*, data[1]=bytes written, data[2]=printer ID. */
typedef ipc_msg_t os_printer_message_v1_t;

#endif
