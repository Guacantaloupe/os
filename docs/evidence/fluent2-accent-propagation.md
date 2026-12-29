# Validation: Fluent 2 desktop accent ramp and app propagation

- Result: **host token/controls tests PASS; x86-64 Fluent 2 app build PASS**
- Scope: accent ramp, app palette selection, central brand/selected paint
  remap, Settings colour swatches.
- Retained logs:
  - `build/round62-fluent2-theme-test.log`
  - `build/round62-fluent2-controls-test.log`
  - `build/round62-fluent2-build.log`

## Implemented

- `kernel/user/desktop_accent.h` now defines `os_fluent2_accent_ramp_t`,
  `os_fluent2_accent_ramp()` and `os_fluent2_palette_accent()`.
  Blue/teal/violet/amber ramps supply brand, hover, pressed and selected roles;
  out-of-range IDs fall back to blue.  `os_desktop_accent_colors()` (the
  compositor chrome table) is unchanged.
- `welcome_ui_palette()` derives the app palette from the known desktop accent
  (blue when the app has no accent yet).
- The central background remap used by the shared paint loop now maps
  hard-coded brand/selected brand-family tokens to the desktop accent ramp;
  light/dark background and contrast handling continues through the existing
  remap path.
- Settings theme, colour, directory and dock buttons use the accent-aware app
  palette directly; the colour-page swatches use the accent ramp instead of
  the compositor chrome table.
- `tests/fluent2_theme_test.c` now checks all ramp values, palette role
  mapping, out-of-range fallback and WCAG contrast for on-brand/on-selected
  text and brand-vs-canvas fills in both modes.

## Verification

```text
Fluent 2 design tokens and window theme PASS
Fluent 2 controls PASS
Built x86_64 Wayland framebuffer compositor/client: build/os-wayland-framebuffer-demo.elf
Built x86_64 standalone Wayland welcome client: build/os-wayland-welcome.elf
Built x86_64 system input method service: build/os-wayland-input-method.elf
```

No QEMU visual colour test was run for this change; the host contrast tests
cover the token contract and the compiler covers all built-in app modes.  A
QEMU Settings colour/accent interaction check remains recommended.

## Limits

- This is accent propagation, not full Fluent 2 completion.  The many remaining
  hard-coded dark paint colours still rely on the existing runtime light/dark
  remap for non-brand roles; moving all of them to semantic palette roles is
  still open.
- The app-side remap covers brand/selected brand-family tokens.  Theme/control
  chrome, wallpapers, progress rings and other non-brand colours retain their
  existing semantics and may still need explicit surface migration.
- Krita, VLC, OBS, Chrome, VS Code, Windows Blender, Fluent 2 shell surfaces
  outside the built-in app and full OS completion remain open.
