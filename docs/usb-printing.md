# USB printing status

The Ring 3 CherryUSB host now includes an initial USB Printer Class 1.0
transport driver in `kernel/user/cherryusb_printer_class.c`.

It binds interface class `0x07`, subclass `0x01`, and protocols 1
(unidirectional) or 2 (bidirectional). A usable interface needs one bulk OUT
endpoint; protocol 2 also needs one bulk IN endpoint. The driver exposes
IEEE-1284 device-ID and Printer Class port-status queries, the class soft-reset
request, and bounded bulk read/write operations. Transfers use a 4 KiB aligned
staging buffer and cap each USB request timeout at 30 seconds. A submitted
write job also has a 10 minute total deadline. A short bulk write advances by
the number of bytes the host controller reports, so callers can account for
partial output.

The host remains an isolated Ring 3 service with device resources supplied by
its driver manifest. This class code does not move printer policy or USB
protocol handling into the kernel.

Linux ELF boot-catalog applications can request the `printer.submit`
permission. After approval, App Manager gives the application a write-only
printer-service endpoint and a 4 MiB Memory Broker quota. The request moves a
read-only MemoryObject into the service; the service validates the size and
copies the bounded job before starting USB I/O. The request uses the Linux OS
IPC extension `OS_LINUX_SYS_ENDPOINT_CALL_WRITE`. The OS-native `.osapp` v1
package format does not expose this permission because its application ABI
does not yet define a native print API.

## Not yet implemented

This transport and submit IPC are not a complete printing system. The OS does
not yet provide a Print Spooler service, print queue UI, job cancellation or
retry, document or PDF rasterization, PPD/model selection, IPP network
printing, or vendor-specific printer protocols. The raw bulk interface can
carry data already encoded in a printer-supported language; the OS does not
currently produce that language. No physical printer runtime acceptance has
been performed.

## Build evidence

The Ring 3 CherryUSB host archive and driver image build for both targets:

```powershell
.\scripts\build-cherryusb-ring3.ps1 -Architecture x86_64
.\scripts\build-cherryusb-ring3.ps1 -Architecture aarch64
```

Both driver images compile and link for x86-64 and AArch64. AArch64 boot
configuration loads the EHCI host service by default; setting
`OS_AARCH64_CHERRYUSB=0` disables it. This is compile/link and boot-manifest
evidence only; it does not prove a printer was enumerated or a page was
printed.

## EHCI keyboard and mouse validation

QEMU tests on x86-64 and AArch64 verified keyboard and five-button
vertical-wheel mouse delivery to Wayland on 2026-12-29. On x86-64 the mouse
test uses an isolated `q35, i8042=off` EHCI run so QMP pointer events cannot be
consumed by the PS/2 handler first, and routes keyboard events to the USB
console. On AArch64 the current CherryUSB driver is required; the older
2026-12-07 base `esp_aarch64` driver fails with
`CherryUSB OSAL child capability transfer failed` and must not be used. The x86
test places the controller behind a PCIe root port so the kernel can verify DMA
isolation. It requires the CherryUSB POSIX smoke module in the boot image,
built with `OS_CHERRYUSB_POSIX_QEMU_TEST=1`.

```powershell
.\scripts\run-wayland-qemu.ps1 -CherryUsbOnly -CherryUsbHid -WaitSeconds 300 `
  -StageLabel usbhidmouse `
  -KernelImage build/isolated-x86_64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-x86_64/os-wayland-framebuffer-demo.elf

.\scripts\run-aarch64-wayland-qemu.ps1 -RequireUsbHid -WaitSeconds 240 `
  -StageLabel usbhidmouse -BaseEsp build/esp-aarch64-usbhid `
  -KernelImage build/isolated-aarch64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-aarch64/os-wayland-framebuffer-demo.elf
```

Evidence and exact markers are in
[the mouse QEMU record](evidence/input/20261229-mouse-qemu.md). The default
QEMU `usb-mouse` has five buttons and a vertical wheel but no AC Pan; horizontal
wheel is not exercised by this USB-mouse run. Physical USB controllers, XHCI,
hotplug and high-throughput USB storage remain unverified.

On x86-64 the service polls the EHCI status registers once per scheduler tick
when MSI is unavailable. PCI interrupt delivery is masked during device
acquisition. This fallback has higher latency and has not been validated with
physical controllers or high-throughput USB storage. AArch64 uses its
FDT-routed interrupt capability.
