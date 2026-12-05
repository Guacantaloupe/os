/* USB Printer Class 1.0 transport for the isolated Ring 3 USB host service. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cherryusb_printer_class.h"
#include "../include/abi/syscall.h"
#include "usb_errno.h"
#include "usb_osal.h"
#include "usb_util.h"
#include "usb_log.h"

#define USBH_PRINTER_SUBCLASS 0x01U
#define USBH_PRINTER_PROTOCOL_UNIDIRECTIONAL 0x01U
#define USBH_PRINTER_PROTOCOL_BIDIRECTIONAL 0x02U
#define USBH_PRINTER_REQUEST_GET_DEVICE_ID 0x00U
#define USBH_PRINTER_REQUEST_GET_PORT_STATUS 0x01U
#define USBH_PRINTER_REQUEST_SOFT_RESET 0x02U
#define USBH_PRINTER_DEVICE_ID_MAX 512U
#define USBH_PRINTER_TRANSFER_CHUNK 4096U
#define USBH_PRINTER_TRANSFER_TIMEOUT_MS 30000U
#define USBH_PRINTER_WRITE_DEADLINE_MS 600000U

#if CONFIG_USBHOST_MAX_PRINTER_CLASS < 1 || \
    CONFIG_USBHOST_MAX_PRINTER_CLASS > 32
#error "CONFIG_USBHOST_MAX_PRINTER_CLASS must be in the range 1..32"
#endif

struct usbh_printer {
    struct usbh_hubport *hport;
    struct usb_endpoint_descriptor *bulk_in;
    struct usb_endpoint_descriptor *bulk_out;
    struct usbh_urb bulkout_urb;
    usb_osal_mutex_t mutex;
    char devname[CONFIG_USBHOST_DEV_NAMELEN];
    uint8_t interface_number;
    uint8_t instance;
    uint8_t protocol;
    uint8_t active;
    uint8_t retiring;
    uint32_t users;
};

static struct usbh_printer g_printer_classes[
    CONFIG_USBHOST_MAX_PRINTER_CLASS];
static uint32_t g_printer_inuse;
static uint8_t g_printer_registry_lock;

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX
static uint8_t g_printer_transfer_buffers[
    CONFIG_USBHOST_MAX_PRINTER_CLASS][USBH_PRINTER_TRANSFER_CHUNK];
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX
static uint8_t g_printer_control_buffers[
    CONFIG_USBHOST_MAX_PRINTER_CLASS][USBH_PRINTER_DEVICE_ID_MAX];

static void usbh_printer_registry_lock_acquire(void) {
    while (__atomic_test_and_set(&g_printer_registry_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("" ::: "memory");
}

static void usbh_printer_registry_lock_release(void) {
    __atomic_clear(&g_printer_registry_lock, __ATOMIC_RELEASE);
}

static void usbh_printer_class_finalize(struct usbh_printer *printer) {
    if (!printer) return;
    uint8_t instance = printer->instance;
    usb_osal_mutex_t mutex = printer->mutex;
    if (mutex) usb_osal_mutex_delete(mutex);
    memset(printer, 0, sizeof(*printer));
    usbh_printer_registry_lock_acquire();
    if (instance < CONFIG_USBHOST_MAX_PRINTER_CLASS)
        g_printer_inuse &= ~(1U << instance);
    usbh_printer_registry_lock_release();
}

static struct usbh_printer *usbh_printer_class_alloc(void) {
    for (uint8_t instance = 0;
         instance < CONFIG_USBHOST_MAX_PRINTER_CLASS; ++instance) {
        uint32_t bit = 1U << instance;
        usbh_printer_registry_lock_acquire();
        if (g_printer_inuse & bit) {
            usbh_printer_registry_lock_release();
            continue;
        }
        g_printer_inuse |= bit;
        usbh_printer_registry_lock_release();
        struct usbh_printer *printer = &g_printer_classes[instance];
        memset(printer, 0, sizeof(*printer));
        printer->instance = instance;
        printer->mutex = usb_osal_mutex_create();
        if (!printer->mutex) {
            memset(printer, 0, sizeof(*printer));
            usbh_printer_registry_lock_acquire();
            g_printer_inuse &= ~bit;
            usbh_printer_registry_lock_release();
            return NULL;
        }
        return printer;
    }
    return NULL;
}

static void usbh_printer_class_free(struct usbh_printer *printer) {
    if (!printer) return;
    usbh_printer_registry_lock_acquire();
    printer->active = 0;
    printer->retiring = 1;
    uint32_t finalize = printer->users == 0;
    usbh_printer_registry_lock_release();
    if (finalize) usbh_printer_class_finalize(printer);
}

static int usbh_printer_active_locked(const struct usbh_printer *printer) {
    return printer && printer->active && !printer->retiring &&
        printer->hport;
}

static int usbh_printer_connect(struct usbh_hubport *hport, uint8_t intf) {
    if (!hport || intf >= CONFIG_USBHOST_MAX_INTERFACES)
        return -USB_ERR_INVAL;
    struct usbh_interface *interface = &hport->config.intf[intf];
    if (!interface->altsetting_num ||
        interface->altsetting_num > CONFIG_USBHOST_MAX_INTF_ALTSETTINGS)
        return -USB_ERR_INVAL;

    struct usbh_printer *printer = usbh_printer_class_alloc();
    if (!printer) return -USB_ERR_NOMEM;

    struct usb_endpoint_descriptor *bulk_in = NULL;
    struct usb_endpoint_descriptor *bulk_out = NULL;
    uint8_t selected_altsetting = 0;
    uint8_t protocol = 0;
    bool found = false;
    for (uint8_t alt = 0; alt < interface->altsetting_num; ++alt) {
        struct usbh_interface_altsetting *setting =
            &interface->altsetting[alt];
        const struct usb_interface_descriptor *desc = &setting->intf_desc;
        if (desc->bInterfaceClass != USB_DEVICE_CLASS_PRINTER ||
            desc->bInterfaceSubClass != USBH_PRINTER_SUBCLASS ||
            (desc->bInterfaceProtocol !=
                 USBH_PRINTER_PROTOCOL_UNIDIRECTIONAL &&
             desc->bInterfaceProtocol !=
                 USBH_PRINTER_PROTOCOL_BIDIRECTIONAL) ||
            desc->bNumEndpoints > CONFIG_USBHOST_MAX_ENDPOINTS)
            continue;

        struct usb_endpoint_descriptor *candidate_in = NULL;
        struct usb_endpoint_descriptor *candidate_out = NULL;
        bool ambiguous_endpoint = false;
        for (uint8_t ep_index = 0; ep_index < desc->bNumEndpoints;
             ++ep_index) {
            struct usb_endpoint_descriptor *ep =
                &setting->ep[ep_index].ep_desc;
            if (USB_GET_ENDPOINT_TYPE(ep->bmAttributes) !=
                USB_ENDPOINT_TYPE_BULK)
                continue;
            if (USB_GET_MAXPACKETSIZE(ep->wMaxPacketSize) == 0 ||
                (ep->bEndpointAddress & 0x0fU) == 0)
                continue;
            if (ep->bEndpointAddress & USB_ENDPOINT_DIRECTION_MASK) {
                if (candidate_in) {
                    ambiguous_endpoint = true;
                    break;
                }
                candidate_in = ep;
            } else {
                if (candidate_out) {
                    ambiguous_endpoint = true;
                    break;
                }
                candidate_out = ep;
            }
        }
        if (ambiguous_endpoint || !candidate_out ||
            (desc->bInterfaceProtocol ==
                 USBH_PRINTER_PROTOCOL_BIDIRECTIONAL && !candidate_in))
            continue;
        bulk_in = candidate_in;
        bulk_out = candidate_out;
        selected_altsetting = desc->bAlternateSetting;
        protocol = desc->bInterfaceProtocol;
        found = true;
        break;
    }
    if (!found) {
        usbh_printer_class_free(printer);
        return -USB_ERR_NOTSUPP;
    }

    if (selected_altsetting != 0U &&
        usbh_set_interface(hport, intf, selected_altsetting) != 0) {
        usbh_printer_class_free(printer);
        return -USB_ERR_IO;
    }

    printer->hport = hport;
    printer->bulk_in = bulk_in;
    printer->bulk_out = bulk_out;
    printer->interface_number = intf;
    printer->protocol = protocol;
    (void)snprintf(printer->devname, sizeof(printer->devname),
                   "usbprinter%u", (unsigned int)printer->instance);
    usbh_printer_registry_lock_acquire();
    printer->active = 1;
    usbh_printer_registry_lock_release();
    usbh_set_intf_data(hport, intf, printer);
    USB_LOG_INFO("USB printer class ready: %s, protocol=%u, bulk-out=0x%02x\r\n",
                 printer->devname, (unsigned int)protocol,
                 (unsigned int)bulk_out->bEndpointAddress);
    return 0;
}

static int usbh_printer_disconnect(struct usbh_hubport *hport, uint8_t intf) {
    if (!hport || intf >= CONFIG_USBHOST_MAX_INTERFACES)
        return -USB_ERR_INVAL;
    struct usbh_printer *printer =
        (struct usbh_printer *)usbh_get_intf_data(hport, intf);
    if (!printer) return 0;

    char devname[CONFIG_USBHOST_DEV_NAMELEN];
    memcpy(devname, printer->devname, sizeof(devname));
    usbh_set_intf_data(hport, intf, NULL);
    usbh_printer_registry_lock_acquire();
    /* Keep the class object and URB alive until disconnect has finished all
     * accesses below; a print worker may release its reference concurrently. */
    printer->users++;
    printer->active = 0;
    printer->retiring = 1;
    usbh_printer_registry_lock_release();
    if (printer->bulkout_urb.hport)
        (void)usbh_kill_urb(&printer->bulkout_urb);
    usb_osal_thread_schedule_other();
    USB_LOG_INFO("USB printer class removed: %s\r\n", devname);
    usbh_printer_release(printer);
    return 0;
}

static const struct usbh_class_driver g_printer_class_driver = {
    .driver_name = "printer",
    .driver_desc = "USB Printer Class 1.0 raw PDL transport",
    .connect = usbh_printer_connect,
    .disconnect = usbh_printer_disconnect,
};

CLASS_INFO_DEFINE const struct usbh_class_info g_printer_class_info = {
    .match_flags = USB_CLASS_MATCH_INTF_CLASS,
    .bInterfaceClass = USB_DEVICE_CLASS_PRINTER,
    .bInterfaceSubClass = 0,
    .bInterfaceProtocol = 0,
    .id_table = NULL,
    .class_driver = &g_printer_class_driver,
};

struct usbh_printer *usbh_printer_acquire(uint8_t instance) {
    if (instance >= CONFIG_USBHOST_MAX_PRINTER_CLASS) return NULL;
    usbh_printer_registry_lock_acquire();
    struct usbh_printer *printer = &g_printer_classes[instance];
    if (!printer->active || printer->retiring) {
        usbh_printer_registry_lock_release();
        return NULL;
    }
    printer->users++;
    usbh_printer_registry_lock_release();
    return printer;
}

void usbh_printer_release(struct usbh_printer *printer) {
    if (!printer) return;
    usbh_printer_registry_lock_acquire();
    if (printer->users) printer->users--;
    uint32_t finalize = printer->retiring && printer->users == 0;
    usbh_printer_registry_lock_release();
    if (finalize) usbh_printer_class_finalize(printer);
}

int usbh_printer_get_device_id(struct usbh_printer *printer,
                               char *buffer, size_t capacity) {
    if (!printer || !buffer || !capacity || !printer->active ||
        !printer->hport)
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_active_locked(printer)) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }

    struct usb_setup_packet setup = {
        .bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS |
                         USB_REQUEST_RECIPIENT_INTERFACE,
        .bRequest = USBH_PRINTER_REQUEST_GET_DEVICE_ID,
        .wValue = 0,
        .wIndex = printer->interface_number,
        .wLength = USBH_PRINTER_DEVICE_ID_MAX,
    };
    uint8_t *reply = g_printer_control_buffers[printer->instance];
    memset(reply, 0, USBH_PRINTER_DEVICE_ID_MAX);
    int result = usbh_control_transfer(printer->hport, &setup, reply);
    if (result < 2) {
        (void)usb_osal_mutex_give(printer->mutex);
        return result < 0 ? result : -USB_ERR_IO;
    }
    size_t total_length = ((size_t)reply[0] << 8) | reply[1];
    if (total_length < 2U || total_length > (size_t)result ||
        total_length > USBH_PRINTER_DEVICE_ID_MAX) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_INVAL;
    }
    size_t id_length = total_length - 2U;
    if (id_length > capacity) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_NOMEM;
    }
    memcpy(buffer, reply + 2, id_length);
    (void)usb_osal_mutex_give(printer->mutex);
    return (int)id_length;
}

int usbh_printer_get_port_status(struct usbh_printer *printer,
                                 uint8_t *status) {
    if (!printer || !status || !printer->active || !printer->hport)
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_active_locked(printer)) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }
    struct usb_setup_packet setup = {
        .bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS |
                         USB_REQUEST_RECIPIENT_INTERFACE,
        .bRequest = USBH_PRINTER_REQUEST_GET_PORT_STATUS,
        .wValue = 0,
        .wIndex = printer->interface_number,
        .wLength = 1,
    };
    uint8_t *reply = g_printer_control_buffers[printer->instance];
    int result = usbh_control_transfer(printer->hport, &setup, reply);
    if (result == 1) *status = reply[0];
    (void)usb_osal_mutex_give(printer->mutex);
    return result == 1 ? 0 : (result < 0 ? result : -USB_ERR_IO);
}

int usbh_printer_soft_reset(struct usbh_printer *printer) {
    if (!printer || !printer->active || !printer->hport)
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_active_locked(printer)) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }
    struct usb_setup_packet setup = {
        .bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS |
                         USB_REQUEST_RECIPIENT_INTERFACE,
        .bRequest = USBH_PRINTER_REQUEST_SOFT_RESET,
        .wValue = 0,
        .wIndex = printer->interface_number,
        .wLength = 0,
    };
    int result = usbh_control_transfer(printer->hport, &setup, NULL);
    (void)usb_osal_mutex_give(printer->mutex);
    return result == 0 ? 0 : (result < 0 ? result : -USB_ERR_IO);
}

int usbh_printer_write(struct usbh_printer *printer, const void *data,
                       size_t length, uint32_t timeout_ms,
                       size_t *transferred) {
    if (transferred) *transferred = 0;
    if (!printer || (!data && length) || !transferred ||
        !printer->active || !printer->hport || !printer->bulk_out)
        return -USB_ERR_INVAL;
    if (length > INT32_MAX) return -USB_ERR_RANGE;
    if (!length) return 0;
    if (!timeout_ms) timeout_ms = USBH_PRINTER_WRITE_DEADLINE_MS;
    if (timeout_ms > USBH_PRINTER_WRITE_DEADLINE_MS)
        return -USB_ERR_RANGE;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_active_locked(printer) || !printer->bulk_out) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }

    int result = 0;
    const uint8_t *source = (const uint8_t *)data;
    uint8_t *bounce = g_printer_transfer_buffers[printer->instance];
    uint64_t start_ticks = syscall0(SYS_CLOCK_TICKS);
    uint64_t timeout_ticks =
        ((uint64_t)timeout_ms * KERNEL_CLOCK_TICK_HZ + 999ULL) / 1000ULL;
    uint64_t deadline_ticks = start_ticks > UINT64_MAX - timeout_ticks
        ? UINT64_MAX : start_ticks + timeout_ticks;
    while (*transferred < length) {
        uint64_t now_ticks = syscall0(SYS_CLOCK_TICKS);
        if (now_ticks >= deadline_ticks) {
            result = -USB_ERR_TIMEOUT;
            break;
        }
        uint64_t remaining_ticks = deadline_ticks - now_ticks;
        uint64_t remaining_ms =
            (remaining_ticks * 1000ULL + KERNEL_CLOCK_TICK_HZ - 1U) /
            KERNEL_CLOCK_TICK_HZ;
        uint32_t chunk_timeout_ms = remaining_ms <
                USBH_PRINTER_TRANSFER_TIMEOUT_MS
            ? (uint32_t)remaining_ms : USBH_PRINTER_TRANSFER_TIMEOUT_MS;
        if (!chunk_timeout_ms) chunk_timeout_ms = 1U;
        size_t remaining = length - *transferred;
        uint32_t chunk = remaining > USBH_PRINTER_TRANSFER_CHUNK
            ? USBH_PRINTER_TRANSFER_CHUNK : (uint32_t)remaining;
        memcpy(bounce, source + *transferred, chunk);
        usbh_bulk_urb_fill(&printer->bulkout_urb, printer->hport,
                           printer->bulk_out, bounce, chunk,
                           chunk_timeout_ms,
                           NULL, NULL);
        result = usbh_submit_urb(&printer->bulkout_urb);
        if (result != 0) break;
        uint32_t actual = printer->bulkout_urb.actual_length;
        if (!actual || actual > chunk) {
            result = -USB_ERR_IO;
            break;
        }
        *transferred += actual;
    }
    (void)usb_osal_mutex_give(printer->mutex);
    return result;
}

int usbh_printer_read(struct usbh_printer *printer, void *data,
                      size_t capacity, uint32_t timeout_ms,
                      size_t *transferred) {
    if (transferred) *transferred = 0;
    if (!printer || !data || !capacity || !transferred ||
        !printer->active || !printer->hport)
        return -USB_ERR_INVAL;
    if (!printer->bulk_in) return -USB_ERR_NOTSUPP;
    if (capacity > INT32_MAX) return -USB_ERR_RANGE;
    if (!timeout_ms) timeout_ms = USBH_PRINTER_TRANSFER_TIMEOUT_MS;
    if (timeout_ms > USBH_PRINTER_TRANSFER_TIMEOUT_MS)
        return -USB_ERR_RANGE;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_active_locked(printer) || !printer->bulk_in) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }

    int result = 0;
    uint8_t *destination = (uint8_t *)data;
    uint8_t *bounce = g_printer_transfer_buffers[printer->instance];
    while (*transferred < capacity) {
        size_t remaining = capacity - *transferred;
        uint32_t chunk = remaining > USBH_PRINTER_TRANSFER_CHUNK
            ? USBH_PRINTER_TRANSFER_CHUNK : (uint32_t)remaining;
        usbh_bulk_urb_fill(&printer->bulkout_urb, printer->hport,
                           printer->bulk_in, bounce, chunk, timeout_ms,
                           NULL, NULL);
        result = usbh_submit_urb(&printer->bulkout_urb);
        if (result != 0) break;
        uint32_t actual = printer->bulkout_urb.actual_length;
        if (actual > chunk) {
            result = -USB_ERR_IO;
            break;
        }
        if (actual) {
            memcpy(destination + *transferred, bounce, actual);
            *transferred += actual;
        }
        if (actual < chunk) break;
    }
    (void)usb_osal_mutex_give(printer->mutex);
    return result;
}
