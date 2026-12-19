#include "hidapi_os.h"
#include "zinnia_usb.h"

int hid_os_set_service_capabilities(uint32_t endpoint_capability,
                                    uint32_t memory_broker_capability) {
    return libusb_os_set_service_capabilities(endpoint_capability,
                                              memory_broker_capability);
}
