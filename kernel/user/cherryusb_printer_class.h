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
 * IEEE 1284 ID string without the two-byte length prefix or a trailing NUL.
 *
 * A caller must hold an acquire reference for the whole time it uses the
 * pointer, and release it only after every transfer call has returned. That
 * reference keeps the class object, its URBs, and its per-instance DMA bounce
 * buffers from being reused by a later connection on the same instance. Bulk
 * IN and OUT use separate URBs so their data toggles stay independent. */
struct usbh_printer *usbh_printer_acquire(uint8_t instance);
void usbh_printer_release(struct usbh_printer *printer);
int usbh_printer_get_device_id(struct usbh_printer *printer,
                               char *buffer, size_t capacity);
int usbh_printer_get_port_status(struct usbh_printer *printer,
                                 uint8_t *status);
int usbh_printer_soft_reset(struct usbh_printer *printer);
/* Returns 0 only when all length bytes were accepted; *transferred reports
 * the accepted prefix on both success and failure. A disconnect is observed
 * between 4 KiB chunks: once the in-flight chunk completes or times out, the
 * call stops instead of submitting more bulk URBs for an unplugged device. */
int usbh_printer_write(struct usbh_printer *printer, const void *data,
                       size_t length, uint32_t timeout_ms,
                       size_t *transferred);
int usbh_printer_read(struct usbh_printer *printer, void *data,
                      size_t capacity, uint32_t timeout_ms,
                      size_t *transferred);

#endif
