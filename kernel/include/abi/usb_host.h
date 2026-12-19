#ifndef OS_ABI_USB_HOST_H
#define OS_ABI_USB_HOST_H

#include <stdint.h>
#include "ipc.h"

/* Capability-gated raw USB client protocol.  It is deliberately limited to
 * devices and endpoints CherryUSB has already enumerated; clients never get
 * controller MMIO, IRQ, IOMMU, or DMA authority. */
#define OS_USB_HOST_REQUEST_LABEL 0x4F53555342413031ULL /* OSUSBA01 */
#define OS_USB_HOST_REPLY_LABEL   0x4F53555342413052ULL /* OSUSBAR */
#define OS_USB_HOST_ABI_VERSION 1U

enum {
    OS_USB_HOST_OP_ENUMERATE = 1,
    OS_USB_HOST_OP_GET_CONFIG_DESCRIPTOR = 2,
    OS_USB_HOST_OP_CLAIM_INTERFACE = 3,
    OS_USB_HOST_OP_RELEASE_INTERFACE = 4,
    OS_USB_HOST_OP_CONTROL_READ = 5,
    OS_USB_HOST_OP_TRANSFER = 6,
};

enum {
    OS_USB_HOST_STATUS_OK = 0,
    OS_USB_HOST_STATUS_INVALID = 1,
    OS_USB_HOST_STATUS_NO_DEVICE = 2,
    OS_USB_HOST_STATUS_BUSY = 3,
    OS_USB_HOST_STATUS_NOT_SUPPORTED = 4,
    OS_USB_HOST_STATUS_IO_ERROR = 5,
    OS_USB_HOST_STATUS_TOO_LARGE = 6,
};

#define OS_USB_HOST_MAX_DEVICES 32U
#define OS_USB_HOST_MAX_CONFIG_DESCRIPTOR 4096U
#define OS_USB_HOST_MAX_TRANSFER_BYTES 65535U
#define OS_USB_HOST_MAX_TIMEOUT_MS 30000U
#define OS_USB_HOST_MAX_CLAIMS 32U
#define OS_USB_HOST_MEMORY_QUOTA_PAGES 32U

/* OS_USB_HOST_OP_ENUMERATE: data[1] is caller capacity in entries. The
 * service writes at most min(capacity, 32) records into a CAP_WRITE memobj.
 * data[2] is returned record count. Session IDs change after disconnect. */
typedef struct {
    uint64_t session_id;
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t bcd_device;
    uint16_t config_descriptor_length;
    uint8_t bus_number;
    uint8_t device_address;
    uint8_t speed;
    uint8_t hub_index;
    uint8_t hub_port;
    uint8_t device_class;
    uint8_t device_subclass;
    uint8_t device_protocol;
    uint8_t configuration_count;
    uint8_t reserved[3];
    uint8_t device_descriptor[18];
    uint8_t reserved1[6];
} os_usb_host_device_v1_t;

_Static_assert(sizeof(os_usb_host_device_v1_t) == 56,
               "USB device snapshot ABI changed");

/* GET_CONFIG_DESCRIPTOR: data[1]=session ID, data[2]=capacity bytes; the
 * first cached configuration descriptor is copied to a CAP_WRITE memobj.
 * CLAIM/RELEASE: data[1]=session ID, data[2]=interface number.
 * CONTROL_READ: data[1]=session ID; CAP_READ|CAP_WRITE memobj contains an
 * 8-byte USB setup packet followed by wLength bytes. Only standard IN
 * GET_DESCRIPTOR and GET_STATUS requests are accepted.
 * TRANSFER: data[1]=session ID, data[2] packs interface (bits 0..7), endpoint
 * address (8..15), length (16..31), timeout-ms (32..47), and USB transfer
 * type (bits 48..49: 2=bulk, 3=interrupt). CAP_READ|CAP_WRITE
 * memobj contains the bounded bulk/interrupt transfer buffer. Interface must
 * be claimed and must not be bound to an in-kernel CherryUSB class driver. */
typedef ipc_msg_t os_usb_host_message_v1_t;

#endif
