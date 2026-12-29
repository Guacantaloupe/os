# Validation: Fluent 2 shell menu flyouts follow light mode

- Result: **host style/contrast tests PASS; x86-64 compositor and welcome
  build PASS**
- Scope: the desktop context menu and window actions menu now resolve their
  Fluent 2 Acrylic surface, shadow, border, text and accent-coloured hover
  rows through one host-tested style helper.
- Retained logs:
  - `build/fluent2-shell-host-test.log`
  - `build/fluent2-shell-theme-test.log`
  - `build/fluent2-shell-controls-test.log`
  - `build/fluent2-shell-build.log`

> Follow-up: the shared host test now also covers the opaque shell overlays
> (task switcher and keyboard interaction hint); see
> [fluent2-shell-overlays-light.md](fluent2-shell-overlays-light.md). The menu
> behavior described here is unchanged.

## Why this gap

The design docs listed light mode for the compositor's desktop context menu
and window actions menu as still open. Both menus always painted the legacy
dark Acrylic tint (`0xcc202020`), dark stroke, light label text and kept the
dark label roles in light mode. They also bypassed the shared Fluent 2
token/material code. This is a user-visible shell surface and was small
enough to verify without starting QEMU.

## Implemented

- Added `kernel/user/fluent2_shell.h`, a pure Fluent 2 shell menu resolver:
  - light mode: light Acrylic tint (`0xccf3f3f3`), lighter shadow
    (`0x55000000`), light stroke, primary/danger/disabled text roles from the
    light palette;
  - dark mode: the existing dark tint (`0xcc202020`), shadow, stroke and shell
    text roles are preserved;
  - hover rows use the compositor's accent selection in both modes, matching
    the Dock/launcher selection, with the accent's on-selected text colour.
- `render_desktop_context()` and `render_window_menu()` in
  `kernel/user/wayland_framebuffer_demo.c` now take their Fluent 2 shadow,
  border, tint, text roles and hover row from that resolver. Non-Fluent themes
  keep their previous fills and text colours.
- Added one-shot markers for later QEMU acceptance:
  `Fluent 2 desktop menu light palette applied` and
  `Fluent 2 window menu light palette applied`.
- Added `tests/fluent2_shell_test.c` and
  `scripts/test-fluent2-shell-host.ps1`. The test covers light/dark token
  selection, alpha values, contrast of primary text over dark/mid/bright
  blurred backdrops, danger and disabled text on the mode canvas, and hover
  row contrast for all four accents plus the out-of-range fallback.
- Updated `docs/fluent2.md` and the follow-up note in
  `docs/fluent2-materials-plan.md`.

## Verification

```text
> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-fluent2-shell-host.ps1
Fluent 2 shell menu style PASS

> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-fluent2-theme-host.ps1
Fluent 2 design tokens and window theme PASS

> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-fluent2-controls-host.ps1
Fluent 2 controls PASS

> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64
Built x86_64 Wayland framebuffer compositor/client: build/os-wayland-framebuffer-demo.elf
Built x86_64 standalone Wayland welcome client: build/os-wayland-welcome.elf
Built x86_64 system input method service: build/os-wayland-input-method.elf
```

## Limits

- No QEMU or screenshot run was performed for this slice. The new light-mode
  markers are not checked by the current acceptance scripts, and light-mode
  menu pixels (tint, text legibility over a real blurred scene, hover rows)
  have not been visually accepted.
- The dark window actions menu hover row now follows the shell accent
  selection and on-selected text, matching the desktop context menu; this is
  an intentional unification, not a new material path.
- At the time of this slice, other shell overlays still used the dark shell
  palette: the window switcher (`render_task_switcher`) and keyboard
  move/resize hint (`render_keyboard_interaction_hint`). They were migrated
  later, in
  [fluent2-shell-overlays-light.md](fluent2-shell-overlays-light.md).
- This does not complete Fluent 2 shell surfaces, app propagation or
  third-party app integration.
