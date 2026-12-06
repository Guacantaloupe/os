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
    /* Bulk IN and OUT have independent data toggle state, so they must not
     * share one usbh_urb: the HCD keeps the toggle in the URB. */
    struct usbh_urb bulkin_urb;
    struct usbh_urb bulkout_urb;
    usb_osal_mutex_t mutex;
    /* Serializes bulk URB fill+submit against the disconnect kill. The lock
     * order is printer->mutex first, then urb_mutex; disconnect drains both in
     * that order so no bulk or control transfer can outlive the class. */
    usb_osal_mutex_t urb_mutex;
    char devname[CONFIG_USBHOST_DEV_NAMELEN];
    uint8_t interface_number;
    uint8_t instance;
    uint8_t protocol;
    uint8_t active;
    uint8_t retiring;
    uint8_t cancelled;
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
    usb_osal_mutex_t urb_mutex = printer->urb_mutex;
    if (mutex) usb_osal_mutex_delete(mutex);
    if (urb_mutex) usb_osal_mutex_delete(urb_mutex);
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
        printer->urb_mutex = usb_osal_mutex_create();
        if (!printer->mutex || !printer->urb_mutex) {
            if (printer->mutex) usb_osal_mutex_delete(printer->mutex);
            if (printer->urb_mutex) usb_osal_mutex_delete(printer->urb_mutex);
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
    __atomic_store_n(&printer->active, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&printer->retiring, 1U, __ATOMIC_RELEASE);
    uint32_t finalize = printer->users == 0;
    usbh_printer_registry_lock_release();
    if (finalize) usbh_printer_class_finalize(printer);
}

static int usbh_printer_ready(const struct usbh_printer *printer) {
    return printer &&
        __atomic_load_n(&printer->active, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&printer->retiring, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&printer->cancelled, __ATOMIC_ACQUIRE) &&
        printer->hport;
}

/* A bulk STALL halts the endpoint. CLEAR_FEATURE(ENDPOINT_HALT) is the only
 * USB-level way to make the endpoint usable again; CLEAR_FEATURE also resets
 * the device's data toggle to DATA0. The caller must hold printer->mutex and
 * must not have an URB in flight on this endpoint. */
static int usbh_printer_clear_halt_locked(struct usbh_printer *printer,
                                          struct usb_endpoint_descriptor *ep,
                                          struct usbh_urb *urb) {
    if (!printer || !printer->hport || !ep) return -USB_ERR_INVAL;
    struct usb_setup_packet setup = {
        .bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_STANDARD |
                         USB_REQUEST_RECIPIENT_ENDPOINT,
        .bRequest = USB_REQUEST_CLEAR_FEATURE,
        .wValue = USB_FEATURE_ENDPOINT_HALT,
        .wIndex = ep->bEndpointAddress,
        .wLength = 0,
    };
    int result = usbh_control_transfer(printer->hport, &setup, NULL);
    if (result < 0) return result;
    if (result != 0) return -USB_ERR_IO;
    if (urb) urb->data_toggle = 0;
    return 0;
}

static void usbh_printer_recover_stall_locked(struct usbh_printer *printer,
                                              struct usb_endpoint_descriptor *ep,
                                              struct usbh_urb *urb) {
    if (!printer || !ep || !urb) return;
    if (!usbh_printer_ready(printer) || !printer->urb_mutex) return;
    if (usb_osal_mutex_take(printer->urb_mutex) != 0) return;
    if (usbh_printer_ready(printer)) {
        int result = usbh_printer_clear_halt_locked(printer, ep, urb);
        if (result < 0)
            USB_LOG_WRN(
                "USB printer could not clear endpoint 0x%02x halt: %d\r\n",
                (unsigned int)ep->bEndpointAddress, result);
    }
    (void)usb_osal_mutex_give(printer->urb_mutex);
}

static void usbh_printer_kill_urbs(struct usbh_printer *printer) {
    if (!printer) return;
    if (printer->bulkout_urb.hport)
        (void)usbh_kill_urb(&printer->bulkout_urb);
    if (printer->bulkin_urb.hport)
        (void)usbh_kill_urb(&printer->bulkin_urb);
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
    /* altsetting_num is a count, not the highest bAlternateSetting value; walk
     * all parsed slots and skip the zero-filled holes left by sparse values. */
    for (uint8_t alt = 0; alt < CONFIG_USBHOST_MAX_INTF_ALTSETTINGS; ++alt) {
        struct usbh_interface_altsetting *setting =
            &interface->altsetting[alt];
        const struct usb_interface_descriptor *desc = &setting->intf_desc;
        if (desc->bLength != USB_SIZEOF_INTERFACE_DESC ||
            desc->bDescriptorType != USB_DESCRIPTOR_TYPE_INTERFACE ||
            desc->bInterfaceNumber != intf)
            continue;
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
    __atomic_store_n(&printer->active, 1U, __ATOMIC_RELEASE);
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
    /* Keep the class object, both URBs, and the per-instance DMA bounce
     * buffers alive until disconnect has finished and every in-flight caller
     * has dropped its reference. */
    printer->users++;
    __atomic_store_n(&printer->active, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&printer->retiring, 1U, __ATOMIC_RELEASE);
    __atomic_store_n(&printer->cancelled, 1U, __ATOMIC_RELEASE);
    usbh_printer_registry_lock_release();
    /* CherryUSB calls disconnect before deleting hport->mutex and before the
     * hub-port slot can be reset/reused, so no transfer API may still touch
     * hport after this returns. Every transfer API runs under printer->mutex;
     * bulk paths additionally take urb_mutex inside it. Drain in that order:
     *  - cancelled makes a multi-chunk writer/reader stop at its next chunk
     *    boundary instead of submitting again;
     *  - waiting for printer->mutex waits out a synchronous control transfer
     *    (get_device_id/get_port_status/soft_reset/clear-halt) that already
     *    passed its ready check, and makes a caller that has not acquired the
     *    mutex yet re-check ready before touching hport;
     *  - urb_mutex then quiesces the bulk fill+submit path before kill_urb,
     *    so the HCD cannot free a QH under an active submit.
     * The order matters: a bulk caller holds printer->mutex while taking
     * urb_mutex, so taking urb_mutex first here would deadlock. */
    if (printer->mutex &&
        usb_osal_mutex_take(printer->mutex) == 0) {
        if (printer->urb_mutex &&
            usb_osal_mutex_take(printer->urb_mutex) == 0) {
            usbh_printer_kill_urbs(printer);
            (void)usb_osal_mutex_give(printer->urb_mutex);
        } else {
            /* printer->mutex already proves no fill/submit can be active;
             * keep cancellation best-effort if urb_mutex was lost. */
            usbh_printer_kill_urbs(printer);
        }
        (void)usb_osal_mutex_give(printer->mutex);
    } else {
        /* Both mutexes are created with the instance; keep cancellation
         * best-effort if the API mutex was somehow lost. */
        usbh_printer_kill_urbs(printer);
    }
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
    if (!__atomic_load_n(&printer->active, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&printer->retiring, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&printer->cancelled, __ATOMIC_ACQUIRE)) {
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
    uint32_t finalize =
        __atomic_load_n(&printer->retiring, __ATOMIC_ACQUIRE) &&
        printer->users == 0;
    usbh_printer_registry_lock_release();
    if (finalize) usbh_printer_class_finalize(printer);
}

int usbh_printer_get_device_id(struct usbh_printer *printer,
                               char *buffer, size_t capacity) {
    if (!printer || !buffer || !capacity || !usbh_printer_ready(printer))
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_ready(printer)) {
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
    if (!printer || !status || !usbh_printer_ready(printer))
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_ready(printer)) {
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
    if (!printer || !usbh_printer_ready(printer))
        return -USB_ERR_INVAL;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_ready(printer)) {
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
    if (result == 0) {
        if (!usbh_printer_ready(printer)) {
            result = -USB_ERR_SHUTDOWN;
        } else if (printer->bulk_out) {
            result = usbh_printer_clear_halt_locked(printer,
                                                    printer->bulk_out,
                                                    &printer->bulkout_urb);
            if (result == 0 && printer->bulk_in)
                result = usbh_printer_clear_halt_locked(
                    printer, printer->bulk_in, &printer->bulkin_urb);
        }
    }
    (void)usb_osal_mutex_give(printer->mutex);
    return result == 0 ? 0 : (result < 0 ? result : -USB_ERR_IO);
}

int usbh_printer_write(struct usbh_printer *printer, const void *data,
                       size_t length, uint32_t timeout_ms,
                       size_t *transferred) {
    if (transferred) *transferred = 0;
    if (!printer || (!data && length) || !transferred ||
        !usbh_printer_ready(printer) || !printer->bulk_out)
        return -USB_ERR_INVAL;
    if (length > INT32_MAX) return -USB_ERR_RANGE;
    if (!length) return 0;
    if (!timeout_ms) timeout_ms = USBH_PRINTER_WRITE_DEADLINE_MS;
    if (timeout_ms > USBH_PRINTER_WRITE_DEADLINE_MS)
        return -USB_ERR_RANGE;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_ready(printer) || !printer->bulk_out ||
        !printer->urb_mutex) {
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
        if (!usbh_printer_ready(printer)) {
            result = -USB_ERR_SHUTDOWN;
            break;
        }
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
        if (usb_osal_mutex_take(printer->urb_mutex) != 0) {
            result = -USB_ERR_IO;
            break;
        }
        if (!usbh_printer_ready(printer)) {
            (void)usb_osal_mutex_give(printer->urb_mutex);
            result = -USB_ERR_SHUTDOWN;
            break;
        }
        memcpy(bounce, source + *transferred, chunk);
        usbh_bulk_urb_fill(&printer->bulkout_urb, printer->hport,
                           printer->bulk_out, bounce, chunk,
                           chunk_timeout_ms,
                           NULL, NULL);
        result = usbh_submit_urb(&printer->bulkout_urb);
        uint32_t actual = result == 0
            ? printer->bulkout_urb.actual_length : 0;
        (void)usb_osal_mutex_give(printer->urb_mutex);
        if (result != 0) {
            if (result == -USB_ERR_STALL)
                usbh_printer_recover_stall_locked(printer, printer->bulk_out,
                                                  &printer->bulkout_urb);
            break;
        }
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
        !usbh_printer_ready(printer))
        return -USB_ERR_INVAL;
    if (!printer->bulk_in) return -USB_ERR_NOTSUPP;
    if (capacity > INT32_MAX) return -USB_ERR_RANGE;
    if (!timeout_ms) timeout_ms = USBH_PRINTER_TRANSFER_TIMEOUT_MS;
    if (timeout_ms > USBH_PRINTER_TRANSFER_TIMEOUT_MS)
        return -USB_ERR_RANGE;
    if (usb_osal_mutex_take(printer->mutex) != 0) return -USB_ERR_IO;
    if (!usbh_printer_ready(printer) || !printer->bulk_in ||
        !printer->urb_mutex) {
        (void)usb_osal_mutex_give(printer->mutex);
        return -USB_ERR_IO;
    }

    int result = 0;
    uint8_t *destination = (uint8_t *)data;
    uint8_t *bounce = g_printer_transfer_buffers[printer->instance];
    while (*transferred < capacity) {
        if (!usbh_printer_ready(printer)) {
            result = -USB_ERR_SHUTDOWN;
            break;
        }
        size_t remaining = capacity - *transferred;
        uint32_t chunk = remaining > USBH_PRINTER_TRANSFER_CHUNK
            ? USBH_PRINTER_TRANSFER_CHUNK : (uint32_t)remaining;
        if (usb_osal_mutex_take(printer->urb_mutex) != 0) {
            result = -USB_ERR_IO;
            break;
        }
        if (!usbh_printer_ready(printer)) {
            (void)usb_osal_mutex_give(printer->urb_mutex);
            result = -USB_ERR_SHUTDOWN;
            break;
        }
        usbh_bulk_urb_fill(&printer->bulkin_urb, printer->hport,
                           printer->bulk_in, bounce, chunk, timeout_ms,
                           NULL, NULL);
        result = usbh_submit_urb(&printer->bulkin_urb);
        uint32_t actual = result == 0
            ? printer->bulkin_urb.actual_length : 0;
        (void)usb_osal_mutex_give(printer->urb_mutex);
        if (result != 0) {
            if (result == -USB_ERR_STALL)
                usbh_printer_recover_stall_locked(printer, printer->bulk_in,
                                                  &printer->bulkin_urb);
            break;
        }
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
