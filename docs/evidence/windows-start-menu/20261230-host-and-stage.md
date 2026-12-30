# Windows 11-style Start menu: host verification and StageOnly preparation

Date: 2026-12-30

Scope: default compositor Start menu, host-testable layout/keyboard logic,
legacy compatibility marker, x86-64/AArch64 builds, and a staged x86-64 ESP.
**QEMU was not started** for this work; no runtime acceptance is claimed.

## Implementation summary

- The default Start menu is now a centered, rounded, Acrylic-backed panel above
  the Dock on displays that can fit it (at least 320x280 with 300px of usable
  height). It has:
  - a 40px search pill and a search-results page;
  - a Pinned icon grid (6 columns at 640px width, 4 at 420-559px, 2 below);
  - a Recommended list built from the existing bounded recent-app history;
  - an All apps page with a scrollable linear catalog list;
  - a footer with All apps/Back and Lock.
- The Lock button calls the existing real `session_lock_enter()` path. No power
  or sign-out action is shown because the session compositor has no real
  shutdown/sign-out operation to bind.
- Mouse/keyboard behavior retained: Meta/Super+Space and bare Windows-key tap
  open/close, Escape/outside click close, typing filters, Enter launches,
  F2 and right-click pin/unpin, left-click pin glyph pin/unpin, wheel scrolling
  on search/all-apps lists.
- Search, launch, pin and recent-history stores are unchanged and shared with
  the legacy launcher. The new menu is a presentation/input layer over the
  existing App Manager catalog.

## Host-testable logic

New pure header: `kernel/user/desktop_start_menu.h`.

New host test: `tests/desktop_start_menu_test.c` and
`scripts/test-desktop-start-menu-host.ps1`.

Covered:

- panel, search, content and footer geometry at 1024x768 and 640x480;
- Pinned/Recommended visibility and 6-column grid hit tests;
- search and All apps list row hit tests;
- footer All apps and Lock hit regions;
- bounds for clamped Pinned/Recommended rows;
- grid step boundaries;
- Pinned/Recommended keyboard navigation, including section crossings.

The test is now step `windows-start-menu` of the `host-desktop` gate.

Result:

```
[host-desktop] run1 windows-start-menu: ...
  PASS (exit=0, 0.51s)
...
GATE host-desktop: PASS
  summary: build/validation/host-desktop/20261230-180314/summary.json
```

All 13 host-desktop steps passed.

## Build verification

Commands (PowerShell, `-ExecutionPolicy Bypass`):

```
scripts/build-wayland-framebuffer-demo.ps1 -Architecture x86_64 -OutputDirectory build/windows-start-menu-check-x86
scripts/build-wayland-framebuffer-demo.ps1 -Architecture aarch64 -OutputDirectory build/windows-start-menu-check-aarch64
scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory build/windows-start-menu-kernel-x86
scripts/build-aarch64-kernel-isolated.ps1 -OutputDirectory build/windows-start-menu-kernel-aarch64
```

Results:

- x86-64: compositor, Welcome client and input method built;
  `build/windows-start-menu-check-x86/os-wayland-framebuffer-demo.elf`,
  `os-wayland-welcome.elf`, `os-wayland-input-method.elf`;
- AArch64: the same three Wayland targets built under
  `build/windows-start-menu-check-aarch64`;
- x86-64 kernel built: `build/windows-start-menu-kernel-x86/kernel.elf`;
- AArch64 kernel built: `build/windows-start-menu-kernel-aarch64/kernel.elf`;
- both kernels contain the strings `--legacy-start-menu` and
  `test:start-menu-legacy`, verified with an ASCII binary scan.

## Compatibility strategy

Kernel argv injection:

- `kernel/src/main.c` and `kernel/src/main_aarch64.c` append
  `--legacy-start-menu` to the wayland compositor argv only when boot module
  `test:start-menu-legacy` is present.
- The compositor accepts `--legacy-start-menu` and keeps the old left-anchored
  launcher, four-column app grid, section geometry and keyboard mapping.

x86-64 runner (`scripts/run-wayland-qemu.ps1`):

- A boot image gets `test:start-menu-legacy` automatically for:
  `-AppLaunchOnly`, `-LauncherGridTest`, `-LauncherStartMenuTest`,
  `-LauncherStartMenuResumeTest`, `-DockPinsTest`, `-DockPinsResumeTest`,
  `-DockPinsEmptyTest`.
- `-StartMenuLegacy` forces the marker for explicit regression.
- `-WindowsStartMenuTest` and the new wrapper deliberately do not carry the
  marker.
- Keyboard-only flows that do not read old launcher geometry keep the default
  Windows menu and should still be exercised in QEMU: `-LauncherSearchTest`,
  `-WindowsKeyTest`, `-DockGroupTest`, `-InstalledCatalog*`, `-ShortcutEditor*`,
  `-DockAutoHide*`, `-Accent*` and the many `Send-QmpLaunchSearch` flows
  (`DefaultHandlers`, notifications, `AppLaunchOnly`'s Settings launch is
  covered by its legacy marker).

AArch64 runner (`scripts/run-aarch64-wayland-qemu.ps1`):

- `-AppLaunchOnly` and `-KeyboardLayoutOnly` carry
  `test:start-menu-legacy` because they drive the old Down/Right grid mapping.
  The current default `-RequireInput` profile is unaffected.

The embedded compositor touch smoke was adjusted to choose the first visible
Pinned/Recommended/All apps item through the new layout instead of assuming
the old grid position.

## StageOnly ESP (x86-64, no QEMU run)

Modern default image:

```
scripts/test-windows-start-menu-qemu.ps1 -BaseEsp build/desktop-settings-base \
  -KernelImage build/windows-start-menu-kernel-x86/kernel.elf \
  -DesktopBuild build/windows-start-menu-check-x86 -StageOnly
```

Observed:

- ESP: `build/wayland-file-manager-windows-start-menu-20261230-180807-342-esp`
- fresh data disk:
  `build/windows-start-menu-qemu/20261230-180807-342/data-gpt.img`
- Limine validation: 33 boot paths verified;
- `Compact Settings marker: absent`
- `Compact File Manager marker: absent`
- `Legacy Start menu marker: absent`
- QEMU command printed by the runner was not executed.

Legacy compatibility image (marker check only):

```
scripts/run-wayland-qemu.ps1 -FileManagerOnly -LauncherGridTest -StageOnly ...
```

Observed:

- ESP: `build/wayland-file-manager-windows-start-legacy-marker2-esp`
- `Compact File Manager marker: present`
- `Legacy Start menu marker: present`
- `limine.conf` contains
  `module_string: test:start-menu-legacy`.

Both stage logs are under `build/windows-start-menu-stage.log` and
`build/windows-start-menu-legacy-stage.log`.

## QEMU acceptance (PASS)

Wrapper: `scripts/test-windows-start-menu-qemu.ps1`.

Run (fresh `/data` disk, x86-64 compositor and kernel):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-start-menu-qemu.ps1 `
  -KernelImage build/windows-start-menu-kernel-x86/kernel.elf `
  -DesktopBuild build/windows-start-menu-check-x86
```

Result: **PASS** at `build/windows-start-menu-qemu/20261230-181702-904` with serial
log `build/qemu-x86-wayland-file-manager-windows-start-menu-20261230-181702-904.log`.
The run used a fresh data disk, so the Pinned grid was populated from the
default Dock pins and Recommended was initially empty; File Manager, Clock and
Welcome were launched during the run and then appeared in Recommended.

Observed markers:

- `Wayland Windows key tap toggled launcher`
- `Windows Start menu opened page=home x=320 y=144 width=640 height=600`
- `Windows Start menu Acrylic applied`
- `Windows Start menu selection section=pinned app=org.os.system.file-manager`
- `Wayland Dock launched org.os.system.file-manager instance 2`
- `Wayland Dock launched org.os.system.clock instance 3`
- `Windows Start menu page=all-apps`
- `Wayland Dock launched org.os.system.welcome instance 4`
- `Windows Start menu selection section=recommended app=org.os.system.clock`
- `Wayland Dock keyboard dismissal handled`
- `Windows-style Start menu QMP acceptance passed`

Runtime QMP captures (all 1280x800):

![Start menu home](20261230-start-menu-qmp-home.png)
![Start menu search](20261230-start-menu-qmp-search.png)
![Start menu All apps](20261230-start-menu-qmp-all-apps.png)
![Start menu Recommended](20261230-start-menu-qmp-recommended.png)

The `Windows Start menu layout ...` marker reported
`footer_y=696 all_apps_x=328 all_apps_y=696 all_apps_width=140 lock_x=864
lock_width=88 pin_columns=6`; the QMP pointer click at `(398,720)` selected the
All apps button and produced `page=all-apps`.

The old keyboard/search/Dock flows were not separately rerun in this round; the
legacy geometry tests have only been prepared with marker/ESP compatibility and
still need QEMU reruns.

## Design preview

`scripts/render-windows-start-menu-preview.py` renders the layout geometry from
`desktop_start_menu.h` with Pillow for a visual preview only. It is not a
compositor capture and does not replace the QEMU screenshots above:

![Host design preview](20261230-start-menu-design-preview.png)
