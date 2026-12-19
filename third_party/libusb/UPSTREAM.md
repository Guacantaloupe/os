# libusb source pin

- Upstream: <https://github.com/libusb/libusb>
- Release tag: `v1.0.29`
- Pinned commit: `15a7ebb4d426c5ce196684347d2b7cafad862626`
- License: LGPL-2.1-or-later (see `COPYING`)
- Local OS backend: `libusb/os/zinnia_usb.c`

Build the static x86-64 Linux-ABI archive with
`scripts/build-libusb-hidapi-x86_64.ps1`. The backend speaks the
capability-gated ABI in `kernel/include/abi/usb_host.h`; it has no usbfs/sysfs
fallback. Devices and cached configuration descriptors can be enumerated,
unbound interfaces can be claimed, and bounded control-read, bulk, and
interrupt operations are brokered by the CherryUSB Ring 3 service. Control
writes, isochronous transfers, transfer cancellation, interface reset, and
interfaces already owned by OS class drivers are not supported. The backend
requires `libusb_os_set_service_capabilities()` before `libusb_init()`.

The current mlibc tree provides headers but not a runnable Linux-ABI libc or
dynamic linker. The build therefore stages static archives and reports their
unresolved libc/thread imports; it does not claim that applications can yet
run against these archives on the OS.
