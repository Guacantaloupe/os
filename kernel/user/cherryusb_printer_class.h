#ifndef OS_CHERRYUSB_PRINTER_CLASS_H
#define OS_CHERRYUSB_PRINTER_CLASS_H

#include <stddef.h>
#include <stdint.h>

#include "usbh_core.h"

#ifndef CONFIG_USBHOST_MAX_PRINTER_CLASS
#define CONFIG_USBHOST_MAX_PRINTER_CLASS 4
#endif

struct usbh_printer;

/* USB Printer Class 1.0 raw transport. The returned device-ID bytes are the
 * IEEE 1284 ID string without the two-byte length prefix or a trailing NUL. */
struct usbh_printer *usbh_printer_acquire(uint8_t instance);
void usbh_printer_release(struct usbh_printer *printer);
int usbh_printer_get_device_id(struct usbh_printer *printer,
                               char *buffer, size_t capacity);
int usbh_printer_get_port_status(struct usbh_printer *printer,
                                 uint8_t *status);
int usbh_printer_soft_reset(struct usbh_printer *printer);
int usbh_printer_write(struct usbh_printer *printer, const void *data,
                       size_t length, uint32_t timeout_ms,
                       size_t *transferred);
int usbh_printer_read(struct usbh_printer *printer, void *data,
                      size_t capacity, uint32_t timeout_ms,
                      size_t *transferred);

#endif
