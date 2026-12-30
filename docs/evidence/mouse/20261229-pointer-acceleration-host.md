# Pointer acceleration host and build evidence (2026-12-29)

Status: **host tests and both architecture builds pass; no QEMU run yet.**
The feature is opt-in and defaults to OFF, preserving the existing linear
pointer-speed behavior.

## Implemented surface

- Desktop Session ABI: `GET_POINTER_ACCELERATION = 68` and
  `SET_POINTER_ACCELERATION = 69`, with OFF/ON values.
- Settings MOUSE page: `A` toggles acceleration; status shows `ACCEL OFF (A)` /
  `ACCEL ON (A)`.
- Desktop settings records are now format **v13**. Acceleration is stored in
  bit 31 of the existing `shell_preferences` word; v12 and earlier records read
  as OFF. The record layout and checksum path are unchanged.
- Acceleration curve: 1.0x at <=1000 px/s, linear to 2.0x at >=5000 px/s,
  clamped at 2.0x. The factor is shared by both axes and applied before the
  existing pointer-speed percent and remainder. Zero motion, zero elapsed time,
  first motion, and non-monotonic timestamps fall back to 1.0x.
- Existing pointer settings (scroll speed, primary button, double-click time,
  pointer style) now update session state before calling
  `desktop_settings_store`; previously their new values were not included in
  the save. Pointer acceleration uses the same correct order.

## Host and build results

```text
powershell -File scripts/test-desktop-pointer-acceleration-host.ps1
Desktop pointer acceleration tests PASS
```

The test covers OFF bit-for-bit compatibility, ON acceleration, negative axes,
zero and extreme deltas, timestamp rollback/equality, acceleration-speed
remainder composition, saturation, invalid enum values, and v12/v13 preference
bit semantics.

```text
x86_64:
Built x86_64 Wayland framebuffer compositor/client: build/os-wayland-framebuffer-demo.elf
Built x86_64 standalone Wayland welcome client: build/os-wayland-welcome.elf
Built x86_64 system input method service: build/os-wayland-input-method.elf

aarch64:
Built aarch64 Wayland framebuffer compositor/client: build/aarch64/os-wayland-framebuffer-demo.elf
Built aarch64 standalone Wayland welcome client: build/aarch64/os-wayland-welcome.elf
Built aarch64 system input method service: build/aarch64/os-wayland-input-method.elf
```

Both architecture images contain the new markers `Wayland pointer acceleration
changed to` and `Settings keyboard: toggled pointer acceleration`.

## Limits

- QEMU UI/input acceptance has not run: Settings `A` interaction, real
  high/low-speed motion, restart persistence of `ON`, and an old-record runtime
  load still need the QEMU pointer-settings profile.
- The save-order fix for the four existing pointer settings likewise needs a
  QEMU restart/persistence check.
- Device selection, touchpad gestures, physical hardware and hotplug remain
  outside this feature.
