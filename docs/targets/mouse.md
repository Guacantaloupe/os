# Complete mouse and pointer support

Status: **partially verified (2026-12-29).** The x86-64 PS/2/IntelliMouse path
and the Wayland pointer stack are already usable. QEMU runtime acceptance now
also covers USB HID mouse delivery on x86-64 and AArch64, the x86-64
VirtIO-input relative pointer, and the AArch64 session pointer-backend path.
The remaining complete-mouse work is AArch64 VirtIO-input runner/runtime
coverage, Settings pointer-device selection, touchpad support, pointer
acceleration, cursor themes, and physical/hotplug validation.

Runtime evidence is retained in
[the 2026-12-29 mouse QEMU record](../evidence/input/20261229-mouse-qemu.md).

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
  AArch64 builds the driver but has no Wayland-runner profile yet.
- **Wayland pointer:** enter/leave, motion, five buttons, wheel axes, pointer
  speed scaling, absolute/relative pointer constraints, pointer lock, cursor
  surface `set_cursor`, drag-and-drop, popup grabs, pointer preferences.
- **Settings:** pointer speed, cursor size, scroll speed, primary button,
  double-click time and Classic/Inverted pointer style; preferences are
  validated and persisted with the desktop settings record.
- **AArch64 serial fallback:** Microsoft serial mouse over PL011 is a controlled
  test/fallback path; it supports motion and three buttons but has no wheel or
  side buttons.

## Missing or unverified

- **AArch64 VirtIO-input runtime:** the driver and manifest build, and x86-64
  uses the same `CAP_INPUT` identity policy, but the AArch64 Wayland runner has
  no `-VirtioInput` profile. This is the main remaining QEMU backend gap.
- **Settings device selection and touchpad:** there is no kernel pointer-device
  identity/registry or selector in Settings. Touchpad gestures, palm rejection,
  tap-to-click and natural scrolling are not implemented.
- **Pointer acceleration:** pointer speed is a fixed 25–300% linear scale with
  fixed-point remainder accumulation; there is no user-selectable acceleration
  curve.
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
2. **VirtIO-input mouse smoke, x86-64:** passed with motion, left click and
   vertical wheel; host tests cover side/extra and horizontal mapping. **AArch64
   runtime:** pending.
3. **AArch64 session pointer capability:** passed; the session logs the desktop
   pointer-backend marker and passes Welcome resize.
4. **Settings device selection and touchpad:** pending after the pointer-device
   identity/registry work.
5. **Physical hardware and reconnect:** pending.

## Local checks

- PS/2 displacement helpers: `scripts/test-ps2-mouse-host.ps1`.
- VirtIO-input mapping/queue: `scripts/test-virtio-input-host.ps1`.
- QEMU evidence and reproduction commands:
  [2026-12-29 mouse QEMU record](../evidence/input/20261229-mouse-qemu.md).
- Static x86-64/AArch64 kernels and compositors must continue to build after
  each input-backend change. QEMU runtime logs are required before a backend is
  presented as supported.
