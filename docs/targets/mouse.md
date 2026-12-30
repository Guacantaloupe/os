# Complete mouse and pointer support

Status: **partially verified (2026-12-29).** The x86-64 PS/2/IntelliMouse path
and the Wayland pointer stack are already usable. QEMU runtime acceptance now
also covers USB HID mouse delivery on x86-64 and AArch64, the x86-64 and
AArch64 VirtIO-input relative pointers (motion, left click, vertical wheel),
and the AArch64 session pointer-backend path.
The remaining complete-mouse work is Settings pointer-device selection,
touchpad support, pointer acceleration QEMU acceptance (the bounded
implementation and host tests are in place and default off), cursor themes, and
physical/hotplug validation. A clean full AArch64 image rebuild from current
kernel sources is still desirable; the VirtIO-input run used the current
isolated kernel with the `esp-aarch64-usbhid` base.

Runtime evidence is retained in
[the 2026-12-29 mouse QEMU record](../evidence/input/20261229-mouse-qemu.md).
Host/build evidence for opt-in pointer acceleration is in
[the pointer acceleration record](../evidence/mouse/20261229-pointer-acceleration-host.md).

## Verified capabilities

- **x86-64 PS/2/IntelliMouse:** i8042 streaming mouse, wheel probe and Explorer
  five-button mode; left/right/middle/side/extra buttons, vertical wheel and
  horizontal wheel; motion-before-button ordering and packet synchronization;
  bounded queue and state reset.
- **USB HID mouse:** CherryUSB Boot/Report Protocol mouse delivery to the
  Wayland pointer, five buttons, relative X/Y and vertical wheel. Both x86-64
  and AArch64 QEMU runs reached `wl_pointer` with the five buttons and wheel
  up/down. x86-64 used an isolated `q35, i8042=off` EHCI run; AArch64 used the
  current CherryUSB driver and passed the full USB HID smoke. QEMU's
  `usb-mouse` has no AC Pan usage, so horizontal wheel remains an i8042 and
  HID-parser path, not a QEMU USB-mouse acceptance.
- **AArch64 session pointer:** the normal session-profile run prints
  `Wayland compositor service: desktop pointer backend enabled` and passes the
  Welcome resize acceptance; the separate USB HID smoke verifies actual USB
  pointer events.
- **VirtIO-input pointer:** `kernel/user/virtio_input.c` and
  `kernel/user/virtio_input_mouse.h` drive QEMU's modern
  `virtio-mouse-pci`. The x86-64 QEMU run passed with pointer ready, motion,
  button and wheel delivery plus the Wayland wheel/value120/frame assertion.
  The AArch64 `-VirtioInput` runner profile now also passes: pointer ready
  (64), motion, left click, vertical wheel up/down, cursor role and the
  Wayland serial-mouse/click assertion. The QEMU `virtio-mouse-pci` device
  still does not expose horizontal wheel, so that remains host/PS2 evidence.
- **Wayland pointer:** enter/leave, motion, five buttons, wheel axes, pointer
  speed scaling, absolute/relative pointer constraints, pointer lock, cursor
  surface `set_cursor`, drag-and-drop, popup grabs, pointer preferences.
- **Settings:** pointer speed, bounded pointer acceleration (A, default off),
  cursor size, scroll speed, primary button, double-click time and
  Classic/Inverted pointer style; preferences are validated and persisted with
  the desktop settings record (format v13 for acceleration).
- **Pointer preference save order:** the existing scroll-speed, primary-button,
  double-click-time and pointer-style apply paths now update the session state
  before calling `desktop_settings_store`, so the newly requested value is
  included in the saved record. Pointer acceleration follows the same order.
  This fixes a pre-existing save-order bug; QEMU restart/persistence verification
  is still pending.
- **AArch64 serial fallback:** Microsoft serial mouse over PL011 is a controlled
  test/fallback path; it supports motion and three buttons but has no wheel or
  side buttons.

## Missing or unverified

- **AArch64 VirtIO-input clean-image rebuild:** the runner profile and QEMU
  runtime now pass on the current isolated AArch64 kernel with the
  `build/esp-aarch64-usbhid` base. That base's mlibc/root/supervisor predate
  the latest tree; a clean full AArch64 image rebuild is still the final
  reproducibility step, and QEMU's `virtio-mouse-pci` has no horizontal wheel.
- **Settings device selection and touchpad:** there is no kernel pointer-device
  identity/registry or selector in Settings. Touchpad gestures, palm rejection,
  tap-to-click and natural scrolling are not implemented.
- **Pointer acceleration runtime acceptance:** Settings toggles an opt-in,
  bounded curve: 1.0x at or below 1000 px/s, rising linearly to 2.0x at or
  above 5000 px/s, applied to raw motion before the existing 25–300% linear
  speed scale and its fractional remainder. Acceleration is stored in bit 31
  of the desktop settings shell preferences; format v13 is the first record
  that interprets it, so v12 and older records restore it off. Host tests
  cover the curve, negative/zero/extreme deltas, timestamp rollback,
  remainder composition, saturation and invalid settings. No QEMU run has
  enabled acceleration yet, so the end-to-end feel and persistence remain
  unverified.
- **Pointer speed remains linear when acceleration is off:** the default OFF
  path is bit-for-bit the existing 25–300% fixed-point scale and remainder
  accumulation.
- **Physical devices/hotplug:** physical USB controllers/mice, reconnect after
  disconnect and power management are unverified. QEMU's USB input runs are
  virtual-device evidence only.
- **USB report coverage beyond QEMU:** QEMU's `usb-mouse` exposes five buttons
  and vertical wheel but no AC Pan; side/extra and horizontal wheel were
  host-tested for VirtIO-input and were previously QEMU-tested on the PS/2
  Explorer path, not on the default USB HID mouse.
- **Cursor themes:** built-in cursor shapes and a Classic/Inverted style exist;
  arbitrary cursor themes, animation and per-theme loading do not.
- **Other input controllers:** CherryUSB mouse and keyboard runtime evidence is
  for the virtual EHCI paths; physical USB controllers, XHCI, hotplug and
  power management are unverified.

## Acceptance status

1. **USB HID mouse smoke, x86-64 and AArch64:** passed on 2026-12-29; five
   buttons with press/release and vertical wheel up/down reached `wl_pointer`.
   See the QEMU evidence record for commands, logs and the required current
   AArch64 driver staging.
2. **VirtIO-input mouse smoke, x86-64 and AArch64:** passed with pointer ready,
   motion, left click and vertical wheel; host tests cover side/extra and
   horizontal mapping. The AArch64 run used the fixed runner serial-client
   attach path and log `build/qemu-aarch64-wayland-virtioinput-retry.log`.
   QEMU's `virtio-mouse-pci` has no horizontal wheel.
3. **AArch64 session pointer capability:** passed; the session logs the desktop
   pointer-backend marker and passes Welcome resize.
4. **Settings device selection and touchpad:** pending after the pointer-device
   identity/registry work.
5. **Pointer acceleration:** ABI, persistence format v13, Settings toggle and
   host tests are implemented; x86-64 and AArch64 compositor/Settings builds
   pass. **QEMU runtime and persistence acceptance:** pending.
6. **Physical hardware and reconnect:** pending.

## Local checks

- PS/2 displacement helpers: `scripts/test-ps2-mouse-host.ps1`.
- VirtIO-input mapping/queue: `scripts/test-virtio-input-host.ps1`.
- Pointer acceleration curve, remainder composition and settings validation:
  `scripts/test-desktop-pointer-acceleration-host.ps1`.
- QEMU evidence and reproduction commands:
  [2026-12-29 mouse QEMU record](../evidence/input/20261229-mouse-qemu.md).
- Static x86-64/AArch64 kernels and compositors must continue to build after
  each input-backend change. QEMU runtime logs are required before a backend is
  presented as supported.
