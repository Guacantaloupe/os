# Validation: Fluent 2 task switcher and keyboard hint light mode

- Result: **host style/contrast tests PASS; x86-64 compositor and welcome
  build PASS**
- Scope: the compositor's window/task switcher and keyboard move/resize hint
  now resolve their opaque shell panel, text and accent selection through the
  shared Fluent 2 shell style helper.
- Retained logs:
  - `build/fluent2-shell-host-test.log`
  - `build/fluent2-shell-theme-test.log`
  - `build/fluent2-shell-controls-test.log`
  - `build/fluent2-shell-overlays-build.log`

## Why this gap

The two shell overlays still painted fixed dark slate panels and text in every
appearance mode, and the task switcher's active row used a fixed dark blue
instead of the desktop accent. `docs/fluent2.md` listed their light mode as
open after the desktop/window menu slice. They are user-visible shell surfaces
and can be covered by the existing pure shell style tests without QEMU.

## Implemented

- Extended `kernel/user/fluent2_shell.h` with
  `os_fluent2_shell_overlay_style(dark, accent)`:
  - light mode: Fluent 2 light layer fill, light stroke, light
    primary/secondary/tertiary text roles and the shared light shell shadow;
  - dark mode: the existing dark slate surface/text values are preserved;
  - active/switcher selection uses the compositor accent selection and the
    accent's on-selected text, matching the shell menus and Dock.
- `render_task_switcher()` and `render_keyboard_interaction_hint()` in
  `kernel/user/wayland_framebuffer_demo.c` now use that resolver. Panel
  positions, sizes, row heights, labels and input handling are unchanged.
- The overlay shadow is composited with the existing unpremultiplied blend
  helper so the light shadow is translucent. The dark/non-Fluent shadow stays
  opaque with its previous `0xff080b10` colour and produces the same pixels.
- Non-Fluent window themes keep the previous fixed dark overlay colours,
  including the old fixed `0xff385a78` switcher selection. The Fluent 2
  desktop/window menus are untouched.
- Added one-shot markers for later QEMU acceptance:
  `Fluent 2 task switcher light palette applied` and
  `Fluent 2 keyboard hint light palette applied`.
- Extended `tests/fluent2_shell_test.c` with overlay style, shadow alpha,
  light/dark token selection, theme contrast and all-accent selection checks.
- Updated `docs/fluent2.md`, the materials-plan follow-up note, and the
  previous shell evidence note.

## Verification

```text
> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-fluent2-shell-host.ps1
Fluent 2 shell menu style PASS
Fluent 2 shell overlay style PASS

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

- No QEMU or screenshot run was performed. The new light-mode markers are not
  checked by the current acceptance scripts, and the light-mode task switcher
  and keyboard hint have not been pixel-verified over real desktop content.
- These overlays remain opaque Fluent 2 panels, not Acrylic. Only their colour
  selection was migrated.
- Other shell overlays still use legacy dark colours: the notification banner,
  Dock group selector and window snap picker.
- This does not complete Fluent 2 shell surfaces, built-in app propagation or
  third-party app integration.
