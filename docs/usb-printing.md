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
