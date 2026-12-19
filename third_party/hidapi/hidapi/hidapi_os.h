#ifndef HIDAPI_OS_H__
#define HIDAPI_OS_H__

#include <stdint.h>

#if defined(__GNUC__)
#define HIDAPI_OS_CAPABILITY_API __attribute__((visibility("default")))
#else
#define HIDAPI_OS_CAPABILITY_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Call before hid_init() with the USB endpoint and Memory Broker handles
 * granted by OS App Manager. */
HIDAPI_OS_CAPABILITY_API int
hid_os_set_service_capabilities(uint32_t endpoint_capability,
                                uint32_t memory_broker_capability);

#ifdef __cplusplus
}
#endif

#endif
