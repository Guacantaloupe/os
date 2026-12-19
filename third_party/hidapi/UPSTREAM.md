# HIDAPI source pin

- Upstream: <https://github.com/libusb/hidapi>
- Release tag: `hidapi-0.15.0`
- Pinned commit: `d6b2a974608dec3b76fb1e36c189f22b9cf3650c`
- License: dual licensed; see `LICENSE.txt`, `LICENSE-bsd.txt`,
  `LICENSE-gpl3.txt`, and `LICENSE-orig.txt`
- OS capability hook: `hidapi/hidapi_os.h` and
  `libusb/zinnia_capabilities.c`

The build selects upstream HIDAPI's libusb backend. Call
`hid_os_set_service_capabilities()` before `hid_init()` to provide the
USB-service endpoint and bounded Memory Broker handles. Since this OS's
current CherryUSB HID class owns enumerated HID interfaces for keyboard,
mouse, and touch input, HIDAPI enumeration may identify them, but opening or
claiming those interfaces fails closed. HIDAPI input/output reports become
available only for a future OS USB policy that leaves an HID interface
unbound.
