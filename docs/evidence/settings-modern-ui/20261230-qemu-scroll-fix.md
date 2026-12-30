# Modern Settings first-frame/nav-scroll fix (2026-12-30)

## Failed first QMP run

- Serial log: `build/qemu-x86-wayland-file-manager-settings-modern-20261230-044628-045.log`
- Cropped launch capture:
  `build/qemu-x86-wayland-file-manager-settings-modern-20261230-044628-045.log.settings-modern-launch-window.ppm`
  (the lead also converted it to `.png` for visual review).
- The first-run capture showed the left navigation at the top (Network and
  internet) with Display selected but not scrolled into view, while the right
  pane already showed the Display category.
- The subsequent four fire-and-forget wheel-down events and the click at
  `(128,556)` produced only
  `Settings category opened index=1 page=255` (Multiple displays), not the
  expected `index=4 page=16` (Theme), and the test timed out.

## Cause and change

1. **Pre-startup frame was published.** The xdg configure path could paint and
   commit a first frame during `welcome_initialize`, before the Settings
   startup refresh and `welcome_settings_modern_start` had selected the
   initial category and run `welcome_settings_modern_ensure_visible`. That
   frame had `nav_scroll=0`, stale status/page data, and was what the QMP
   launch capture showed. The post-start repaint could be deferred behind a
   busy SHM buffer, so the test's focus/wait sequence could race it.
   - Added `settings_modern_start_pending`: modern Settings now refuses to
     publish/commit frames until startup refresh and
     `welcome_settings_modern_start` complete.
   - The first actual paint now occurs after the initial category refresh and
     `ensure_visible`, and is the first frame presented to the compositor.
2. **The QMP wheel test could not observe the internal scroll.** The old test
   sent four wheel buttons without checking whether the app had received or
   applied them, then clicked the fixed Theme coordinate. A missed wheel event
   therefore clicked a different row.
   - Added runtime markers:
     - `Settings modern first frame: nav_scroll=<n> selected=<cat>`
     - `Settings modern nav scroll=<n> selected=<cat> source=ensure`
     - `Settings modern nav scroll=<n> selected=<cat> source=wheel direction=<d> pointer=<x>,<y>`
   - The QMP test now waits for the first-frame marker and asserts
     `nav_scroll=600 selected=0` before taking the launch capture.
   - The wheel stage reads the runtime scroll marker, sends wheel-down/up
     events (retrying if no new marker appears), and only clicks Theme at the
     locked `(128,556)` coordinate once the scroll is stable at 824. The
     960x620/two-pane layout and the existing host-tested coordinates are
     unchanged.

The old click landing on index 1 is consistent with the effective nav scroll
not reaching 824 (for example scroll≈712 if startup had reached 600 and only
two 56-pixel steps were applied). The new markers make the exact values
observable on the rerun.

## Fixed build and StageOnly artifacts

- x86-64 kernel (unchanged by this fix):
  `build/settings-modern-stage/kernel/kernel.elf`, SHA-256
  `BE558C02D326D4590A35FA1C1D11CB5902D8B104F6FBE4E8BA94D30E8983681F`.
- Rebuilt x86-64 desktop:
  - `build/settings-modern-stage/desktop/os-wayland-framebuffer-demo.elf`
    (`B323AA7325EE7F51EA261E8E42971A4EB5DB42476DFC78C81D63CE438CB0BA10`,
    unchanged)
  - `build/settings-modern-stage/desktop/os-wayland-welcome.elf`
    (`E1D9EF6C2B37A7D06E5B28CBBCAB47B6145E46FB8B281C9BF46AA9DE0BECFD58`,
    contains the first-frame and nav-scroll markers)
  - `build/settings-modern-stage/desktop/os-wayland-input-method.elf`
    (`FD6984B911B39384A6ED3B3978290BDAD876CECCB61BAC9302ED17D8615F1A82`)
- AArch64 desktop also rebuilt successfully under
  `build/settings-modern-stage/desktop-aarch64/` (no warnings/errors).
- Fixed modern ESP:
  `build/wayland-file-manager-settings-modern-20261230-045908-989-esp`
  - `verified 27 Limine boot paths` via `node scripts/verify-limine-config.js`.
  - `test:settings-compact-ui` marker absent.
  - Contains the rebuilt Settings ELF with
    `Settings modern first frame: nav_scroll=` and
    `Settings modern nav scroll=`.
- Fresh `/data` disk for this run:
  `build/settings-modern-qemu/20261230-045908-989/data-gpt.img`.
- StageOnly log including the exact QEMU command:
  `build/settings-modern-stage/modern-fix-stage.log`.
- Host validation gate after the changes:
  `build/validation/host-desktop/20261230-045937/summary.json` (all 11 steps
  pass).
- The compositor default-Settings-shortcut marker and the compact Settings
  compatibility path were preserved.
- Host render previews (`docs/evidence/settings-modern-ui/20261229-modern-*.png`)
  were regenerated after applying `os_settings_nav_scroll_for_selection()` so
  they show the selected category scrolled into view rather than the stale
  top-of-list state.

## Rerun command

The QEMU machine is released, but this preparation round did not start QEMU.
Run the wrapper when ready; it creates a fresh `/data` disk, stages the fixed
ESP, and drives the new QMP sequence:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test-settings-modern-qemu.ps1 `
  -KernelImage (Resolve-Path 'build\settings-modern-stage\kernel\kernel.elf').Path `
  -DesktopBuild (Resolve-Path 'build\settings-modern-stage\desktop').Path
```

Add `-StageOnly` to stage/verify and print the QEMU command without launching
QEMU.

Expected startup serial evidence:

```text
Desktop shortcut Settings default added slot=1
Global shortcut Settings launched
app-manager: launched org.os.system.settings instance <id>
Settings category opened index=0 page=9
Settings modern nav scroll=600 selected=0 source=ensure
Settings modern UI ready: window=960x620 layout=two-pane
Settings modern first frame: nav_scroll=600 selected=0
Settings keyboard focus entered
```

Expected wheel/search evidence:

```text
Settings modern nav scroll=656 selected=0 source=wheel direction=1 pointer=200,300
Settings modern nav scroll=712 selected=0 source=wheel direction=1 pointer=200,300
Settings modern nav scroll=768 selected=0 source=wheel direction=1 pointer=200,300
Settings modern nav scroll=824 selected=0 source=wheel direction=1 pointer=200,300
Settings category opened index=4 page=16
Settings category opened index=0 page=9
```

The exact wheel marker count may differ if a QMP event is retried or a
correction wheel-up is needed; the required end state is a stable
`nav_scroll=824` before the Theme click. After the expected close/reopen flow,
`Settings modern first frame: nav_scroll=600 selected=0` must appear again for
the new Settings instance.

## Retest result

The fixed QMP sequence was subsequently run and passed: the
`Settings category opened index=4 page=16` and search-Display path completed,
the window was closed and reopened as a new instance, and the wrapper reported
`Modern Settings QMP acceptance PASS (instance 2 -> 3)`. See
[20261230-qemu-pass.md](20261230-qemu-pass.md) for the command, serial markers
and screenshots.

Still unverified: compact-UI runtime regression, AArch64 modern runtime,
touch/IME/accessibility focus traversal, and physical input.
