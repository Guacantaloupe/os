/* Generic PCI EHCI glue for CherryUSB's multi-controller HCD interface. */
#include <stdint.h>

#include "usb_hc_ehci.h"

/* PCI EHCI needs no SoC clock, PHY, or interrupt-controller setup here; the
 * driver manifest owns BAR mapping and MSI routing. */
void usb_hc_low_level_init(struct usbh_bus *bus) {
    (void)bus;
}

void usb_hc_low_level_deinit(struct usbh_bus *bus) {
    (void)bus;
}

uint8_t usbh_get_port_speed(struct usbh_bus *bus, const uint8_t port) {
    if (!bus || !port || port > g_ehci_hcd[bus->hcd.hcd_id].n_ports)
        return USB_SPEED_FULL;

    uint32_t status = EHCI_HCOR->portsc[port - 1U];
    if ((status & EHCI_PORTSC_LSTATUS_MASK) == EHCI_PORTSC_LSTATUS_KSTATE)
        return USB_SPEED_LOW;
    return (status & EHCI_PORTSC_PE) ? USB_SPEED_HIGH : USB_SPEED_FULL;
}
