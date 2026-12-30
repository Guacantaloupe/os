# Modern Settings QEMU acceptance preparation (2026-12-30)

- Repository: `C:\Users\scree\Desktop\os`
- HEAD: `017ec3cc5` (`Implement Android-style modern Settings desktop app`)
- State: working tree dirty; pre-existing uncommitted Windows Blender/Krita
  kernel changes remain in `kernel/src/sched/*` and `kernel/src/smp.*`; this
  round did not edit those files and did not commit anything.
- QEMU was **not started**. The QEMU machine was occupied by the Windows
  Blender kernel test. All results below come from host builds, host tests,
  and the runner's `-StageOnly` path.
- **Follow-up:** the first QMP run with this preparation exposed a first-frame
  navigation-scroll race. The fix, new runtime markers, retry behavior, and
  the replacement staged artifacts are recorded in
  [the scroll-fix evidence](20261230-qemu-scroll-fix.md). The fixed QMP profile now waits for
  `Settings modern first frame: nav_scroll=600 selected=0` and drives the
  wheel against runtime `Settings modern nav scroll=...` markers.

## Builds

- Complete x86-64 kernel, current working tree:
  - `build/settings-modern-stage/kernel/kernel.elf`
  - SHA-256: `BE558C02D326D4590A35FA1C1D11CB5902D8B104F6FBE4E8BA94D30E8983681F`
  - The ELF contains both `--compact-settings-ui` and
    `test:settings-compact-ui` strings (the App Manager marker path).
- x86-64 desktop from current source:
  - `build/settings-modern-stage/desktop/os-wayland-framebuffer-demo.elf`
    (`B323AA7325EE7F51EA261E8E42971A4EB5DB42476DFC78C81D63CE438CB0BA10`)
  - `build/settings-modern-stage/desktop/os-wayland-welcome.elf`
    (`F7DF8DF34F4A20F866622100FFAE3659627F795E5B0BF910AE882AE6959D0A36`)
  - `build/settings-modern-stage/desktop/os-wayland-input-method.elf`
    (`FD6984B911B39384A6ED3B3978290BDAD876CECCB61BAC9302ED17D8615F1A82`)
- AArch64 desktop also compiled cleanly for compatibility:
  `build/settings-modern-stage/desktop-aarch64/`.
- Build logs were captured by the shell; the kernel had only upstream ACPICA
  warnings, and the Wayland targets built without compiler warnings/errors.
- The `host-desktop` validation gate passed all 11 steps after the host test
  additions, with summary
  `build/validation/host-desktop/20261230-043754/summary.json`.

## Modern Settings ESP (StageOnly)

- ESP: `build/wayland-file-manager-settings-modern-20261230-043512-164-esp`
- Limine verification: `verified 27 Limine boot paths` after generating and
  checking the SHA-256 digests for every boot path.
- Compact Settings marker in this ESP: **absent**. The Settings binary supports
  compact mode via the CLI, but the boot image does not contain the
  `test:settings-compact-ui` module.
- Fresh `/data` disk: `build/settings-modern-qemu/20261230-043512-164/data-gpt.img`
  (minimal `system`/`home` directories; no saved desktop icon layout and no
  desktop files, so the first-run Settings shortcut is observable at slot 1).
- StageOnly log including the complete command:
  `build/settings-modern-stage/modern-stage.log`
- Staged kernel hash matches the built kernel; the compositor, Welcome
  (Settings), and input-method ELFs match the current desktop outputs.
- Marker strings were verified in the built ELFs: the compositor contains
  `Desktop shortcut Settings default added slot=`, and the Settings/Welcome
  ELF contains `Settings modern UI ready: window=`, `Settings compact UI ready:
  window=`, and `--compact-settings-ui`.

The StageOnly path printed this exact QEMU command (no QEMU was launched):

```text
C:\Program Files\qemu\qemu-system-x86_64.exe -machine q35 -m 1024 -smp 4 -device intel-iommu -device pcie-root-port,id=rp1,chassis=1,slot=1 -device pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1 -netdev user,id=net0 -device e1000e,netdev=net0,bus=rp1 -device ich9-ahci,id=ahci2,bus=rp2 -drive if=none,id=ahci-disk,format=raw,file=C:\Users\scree\Desktop\os\build\settings-modern-qemu\20261230-043512-164\data-gpt.img -device ide-hd,drive=ahci-disk,bus=ahci2.0 -drive "if=pflash,format=raw,readonly=on,file=C:\Program Files\qemu\share\edk2-x86_64-code.fd" -drive format=raw,file=fat:rw:C:\Users\scree\Desktop\os\build\wayland-file-manager-settings-modern-20261230-043512-164-esp -qmp tcp:127.0.0.1:51205,server=on,wait=off -serial file:C:\Users\scree\Desktop\os\build\qemu-x86-wayland-file-manager-settings-modern-20261230-043512-164.log -serial null -no-reboot -no-shutdown -display none
```

The normal runner allocates a fresh QMP port and writes the actual command
internally. Use the runner or the wrapper below for a real run.

## Modern QMP acceptance profile

Wrapper (recommended):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\test-settings-modern-qemu.ps1 `
  -KernelImage (Resolve-Path 'build\settings-modern-stage\kernel\kernel.elf').Path `
  -DesktopBuild (Resolve-Path 'build\settings-modern-stage\desktop').Path
```

- Omit `-StageOnly` to run QEMU. The wrapper always creates a new fresh
  `/data` disk so the first-run desktop shortcut marker is observed.
- Add `-StageOnly` to build/verify the ESP and print the QEMU command without
  starting QEMU.
- The wrapper invokes
  `scripts/run-wayland-qemu.ps1 -FileManagerOnly -DesktopShellBootTest -SettingsModernTest`.
- Serial log: `build/qemu-x86-wayland-file-manager-<StageLabel>.log`; the
  wrapper prints the exact path.
- QMP actions performed by `Test-QmpSettingsModern`:
  1. Assert the first-run `Desktop shortcut Settings default added slot=...`
     marker and save a full-desktop QMP snapshot.
  2. Inject Meta+I; wait for the shortcut launch, app-manager instance,
     keyboard focus, modern-UI marker, first-frame marker, and System
     Settings bounds.
  3. Assert the modern window is 960x620, two-pane, and that the first frame
     reports `nav_scroll=600 selected=0`. Save a cropped client-window QMP
     snapshot.
  4. Move the pointer over the navigation list, drive the wheel using the
     runtime scroll markers until the scroll is stable at 824, click Theme at
     the locked coordinate, and assert
     `Settings category opened index=4 page=16`. A dropped QMP wheel event is
     retried instead of silently clicking the wrong row.
  5. Click the search field, type `display`, press Enter, and assert
     `Settings category opened index=0 page=9`.
  6. Inject Alt+F4, wait for
     `Wayland app window surface resource reclaimed instance=<id>`, then
     double-click the first-run Settings desktop shortcut and verify a new
     Settings instance, keyboard focus, modern marker, and 960x620 bounds.
- The host suite locks the QMP coordinates: 960x620 layout has
  `nav_scroll=600` for the initial Display selection, scroll 824 (four
  56-pixel steps from 600) brings Theme to y=528..584, and the search box
  center is (179,116). The runtime wheel loop uses scroll markers to reach
  the same 824 state even if QMP drops an input event.

Expected serial markers:

```text
Desktop shortcut Settings default added slot=1
Global shortcut Settings launched
app-manager: launched org.os.system.settings instance <id>
Settings keyboard focus entered
Settings modern UI ready: window=960x620 layout=two-pane
Settings modern first frame: nav_scroll=600 selected=0
Settings modern nav scroll=600 selected=0 source=ensure
Settings modern nav scroll=<n> selected=0 source=wheel ...
Settings category opened index=4 page=16
Settings category opened index=0 page=9
Wayland app window surface resource reclaimed instance=<id>
Desktop shortcut opened entry=3
```

Expected QMP captures (next to the serial log):

```text
<serial>.settings-modern-desktop.ppm
<serial>.settings-modern-launch.ppm
<serial>.settings-modern-launch-window.ppm
<serial>.settings-modern-theme-window.ppm
<serial>.settings-modern-display-window.ppm
<serial>.settings-modern-reopen-window.ppm
```

The `-window.ppm` files are cropped with
`tests/settings_modern_window_snapshot.py` using the bounds parsed from the
serial log. The full-display captures retain the whole QEMU output.

## Compact regression StageOnly evidence

The runner still stages the legacy compact path and its required modules.
These ran without QEMU:

- PointerSpeedOnly (`Mouse` page regression):
  - ESP: `build/wayland-pointer-speed-settings-compact-mouse-esp`
  - 30 Limine paths verified.
  - Compact marker present; `test:wayland-pointer-settings` module present.
- AppLaunchOnly:
  - ESP: `build/wayland-app-launch-settings-compact-applaunch-esp`
  - 30 Limine paths verified.
  - Compact marker present.
- SettingsShortcutTest with `-SettingsCompactUi`:
  - ESP: `build/wayland-file-manager-settings-compact-shortcut-esp`
  - 29 Limine paths verified.
  - Compact marker present.
- StageOnly logs: `build/settings-modern-stage/compact-mouse-stage.log`,
  `build/settings-modern-stage/compact-shortcut-stage.log`, and
  `build/settings-modern-stage/compact-applaunch-stage.log`.

The following commands are the recommended compact acceptance runs. The
automatic compact markers for AppLaunchOnly and PointerSpeedOnly are unchanged;
SettingsShortcutTest requires the new `-SettingsCompactUi` switch to force the
compact marker. Use a fresh data disk for the runs that use `/data`.

```powershell
# Compact AppLaunchOnly (old Settings coordinate/keyboard path)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\run-wayland-qemu.ps1 `
  -AppLaunchOnly -DataDisk <fresh-data-gpt.img> `
  -KernelImage (Resolve-Path 'build\settings-modern-stage\kernel\kernel.elf').Path `
  -CompositorImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-framebuffer-demo.elf').Path `
  -WelcomeImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-welcome.elf').Path `
  -InputMethodImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-input-method.elf').Path `
  -StageLabel settings-compact-applaunch

# Compact PointerSpeedOnly (Mouse/Settings pointer page regression)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\run-wayland-qemu.ps1 `
  -PointerSpeedOnly -DataDisk <fresh-data-gpt.img> `
  -KernelImage (Resolve-Path 'build\settings-modern-stage\kernel\kernel.elf').Path `
  -CompositorImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-framebuffer-demo.elf').Path `
  -WelcomeImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-welcome.elf').Path `
  -InputMethodImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-input-method.elf').Path `
  -StageLabel settings-compact-mouse

# SettingsShortcut launch-only regression, forced to compact
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\run-wayland-qemu.ps1 `
  -FileManagerOnly -DataDisk <fresh-data-gpt.img> -SettingsShortcutTest -SettingsCompactUi `
  -KernelImage (Resolve-Path 'build\settings-modern-stage\kernel\kernel.elf').Path `
  -CompositorImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-framebuffer-demo.elf').Path `
  -WelcomeImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-welcome.elf').Path `
  -InputMethodImage (Resolve-Path 'build\settings-modern-stage\desktop\os-wayland-input-method.elf').Path `
  -StageLabel settings-compact-shortcut
```

Expected compact evidence:

- `test:settings-compact-ui` boot module is present.
- Settings logs `Settings compact UI ready: window=320x180`.
- `Settings modern UI ready` must be absent.
- The old Settings tests still drive the compact coordinates and keyboard paths.
- To additionally verify the Meta+I launch-only path against the modern default,
  run `-FileManagerOnly -DataDisk <fresh-data-gpt.img> -SettingsShortcutTest`
  without `-SettingsCompactUi` and expect
  `Settings modern UI ready: window=960x620 layout=two-pane`.
- The existing window-controls wrapper now forwards the force switch:
  `scripts/test-desktop-window-controls-qemu.ps1 -SettingsShortcut -SettingsCompactUi -BaseEsp esp`.
  It builds its own kernel/desktop and data disk; no QEMU was started for this
  preparation round. Omit `-SettingsCompactUi` there for the modern start-up
  check.

## Unfinished / risks

- No QEMU runtime pass was performed for the modern Settings UI, the QMP
  profile, or the compact regression commands above.
- The full x86-64 kernel was built from the current working tree and therefore
  includes the pre-existing uncommitted Windows Blender kernel changes. It is
  not a clean `017ec3cc5`-only kernel. Those files were not edited.
- The base `esp` directory's existing Win32 smoke modules were preserved
  unchanged. If they do not match the current kernel's Windows result masks,
  the acceptance run needs a compatible base ESP; this was not changed in this
  round.
- AArch64 modern Settings interaction, touch/IME/accessibility focus traversal,
  and physical input remain unverified.
- The new QMP test function and crop helper were syntax/host-checked, but the
  full end-to-end marker sequence can only be confirmed in QEMU.
