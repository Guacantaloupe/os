# USB printing status

The Ring 3 CherryUSB host now includes an initial USB Printer Class 1.0
transport driver in `kernel/user/cherryusb_printer_class.c`.

It binds interface class `0x07`, subclass `0x01`, and protocols 1
(unidirectional) or 2 (bidirectional). A usable interface needs one bulk OUT
endpoint; protocol 2 also needs one bulk IN endpoint. The driver exposes
IEEE-1284 device-ID and Printer Class port-status queries, the class soft-reset
request, and bounded bulk read/write operations. Transfers use a 4 KiB aligned
staging buffer and cap each operation's timeout at 30 seconds. A short bulk
write advances by the number of bytes the host controller reports, so callers
can account for partial output.

The host remains an isolated Ring 3 service with device resources supplied by
its driver manifest. This class code does not move printer policy or USB
protocol handling into the kernel.

## Not yet implemented

This is a USB transport layer, not a complete printing system. The OS does not
yet provide a Print Spooler service or public app IPC for printer jobs, a print
queue UI, job cancellation/retry, document or PDF rasterization, PPD/model
selection, IPP network printing, or vendor-specific printer protocols. The raw
bulk interface can carry data already encoded in a printer-supported language;
the OS does not currently produce that language. No physical printer runtime
acceptance has been performed.

## Build evidence

The Ring 3 CherryUSB host archive and driver image build for both targets:

```powershell
.\scripts\build-cherryusb-ring3.ps1 -Architecture x86_64
.\scripts\build-cherryusb-ring3.ps1 -Architecture aarch64
```

Both builds passed after adding the class driver. This is compile/link evidence
only; it does not prove a printer was enumerated or a page was printed.
