#ifndef LIBUSB_OS_ZINNIA_USB_H
#define LIBUSB_OS_ZINNIA_USB_H

#include <stdint.h>

#if defined(__GNUC__)
#define LIBUSB_OS_ZINNIA_API __attribute__((visibility("default")))
#else
#define LIBUSB_OS_ZINNIA_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* OS extension: install the capability handles supplied by the OS App
 * Manager before calling libusb_init(). The endpoint authorizes raw USB
 * operations; the broker is only used for bounded transfer buffers. */
LIBUSB_OS_ZINNIA_API int
libusb_os_set_service_capabilities(uint32_t endpoint_capability,
                                   uint32_t memory_broker_capability);

#ifdef __cplusplus
}
#endif

#endif
