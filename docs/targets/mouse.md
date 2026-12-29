# Complete mouse and pointer support

Status: **in progress (2026-12-29).** The x86-64 PS/2/IntelliMouse path and the
Wayland pointer stack are already usable and host/QEMU tested. The remaining
gaps for a complete mouse implementation are USB HID runtime acceptance on both
architectures, a VirtIO-input pointer backend, AArch64 normal-desktop pointer
wiring, and the Settings gaps for device selection and touchpad support.

## Existing capabilities

- **x86-64 PS/2/IntelliMouse:** i8042 streaming mouse, wheel probe and Explorer
  five-button mode; left/right/middle/side/extra buttons, vertical wheel and
  horizontal wheel; motion-before-button ordering and packet synchronization;
  bounded queue and state reset.
- **Wayland pointer:** enter/leave, motion, five buttons, wheel axes, pointer
  speed scaling, absolute/relative pointer constraints, pointer lock, cursor
  surface `set_cursor`, drag-and-drop, popup grabs, pointer preferences.
- **Settings:** pointer speed, cursor size, scroll speed, primary button,
  double-click time and Classic/Inverted pointer style; preferences are
  validated and persisted with the desktop settings record.
- **AArch64 serial fallback:** Microsoft serial mouse over PL011 is a controlled
  test/fallback path; it supports motion and three buttons but has no wheel or
  side buttons.
- **USB HID parser:** CherryUSB HID Boot/Report Protocol support includes five
  mouse buttons, relative X/Y, vertical wheel, AC Pan and touch collections, but
  the runtime mouse path still needs acceptance evidence.

## Missing or unverified

- **USB HID mouse runtime:** x86-64 and AArch64 QEMU acceptance must prove
  report-protocol delivery to Wayland for five buttons and the wheel, not just
  that the parser compiled. The QEMU/PS2 handler selection issue is documented
  in `docs/third-party-integration.md`; the test runner now isolates the i8042
  and routes QMP input to the USB device.
- **AArch64 normal desktop pointer:** the normal session must publish
  `WL_SEAT_CAPABILITY_POINTER` when a USB/virtio pointer is present, not only in
  a dedicated test smoke.
- **VirtIO-input pointer:** implementation in `kernel/user/virtio_input.c` and
  `kernel/user/virtio_input_mouse.h`; runtime acceptance with QEMU
  `virtio-mouse-pci` is pending. See `docs/virtio-input-pointer.md`.
- **Settings device selection and touchpad:** there is no kernel pointer-device
  identity/registry or selector in Settings. Touchpad gestures, palm rejection,
  tap-to-click and natural scrolling are not implemented.
- **Pointer acceleration:** pointer speed is a fixed 25–300% linear scale with
  fixed-point remainder accumulation; there is no user-selectable acceleration
  curve.
- **Physical devices/hotplug:** physical USB controllers/mice, reconnect after
  disconnect and power management are unverified.
- **Cursor themes:** built-in cursor shapes and a Classic/Inverted style exist;
  arbitrary cursor themes, animation and per-theme loading do not.

## Acceptance targets

1. USB HID mouse smoke on x86-64 and AArch64: device interface ready, motion,
   five buttons with press/release and wheel up/down reach `wl_pointer`.
2. VirtIO-input mouse smoke: motion, buttons and wheel reach the compositor;
   malformed/failed queue paths reset the device and retain no DMA authority.
3. AArch64 normal desktop with a USB pointer publishes pointer capability;
   existing serial-mouse tests remain a separate fallback.
4. Settings device selection and touchpad behavior after the pointer-device
   identity/registry work is added.
5. Physical hardware and reconnect acceptance after QEMU evidence passes.

## Local checks

- PS/2 displacement helpers: `scripts/test-ps2-mouse-host.ps1`.
- VirtIO-input mapping/queue: `scripts/test-virtio-input-host.ps1`.
- Static x86-64/AArch64 kernels and compositors must continue to build after
  each input-backend change. QEMU runtime logs are required before a backend is
  presented as supported.
