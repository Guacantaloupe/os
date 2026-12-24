# Support matrix

> Generated from [`config/support-matrix.json`](../config/support-matrix.json) by `scripts/check-support-matrix.py --render docs/support-matrix.md`. Do not edit by hand.

Updated: 2026-12-24

This matrix is the canonical index of demonstrated support claims. See [evidence-policy.md](evidence-policy.md) for the status definitions and [roadmap.md](roadmap.md) for the staged gates.

## Counts

| Kind | Entries |
| --- | ---: |
| Features | 3 |
| Applications | 2 |
| Compatibility | 4 |
| Drivers | 0 |
| Hardware | 0 |

| Status | Entries |
| --- | ---: |
| `implemented` | 6 |
| `qemu-verified` | 3 |

## Entries

### Features

#### `desktop-wayland-shell` — Wayland compositor and desktop shell

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `aarch64`
- Scope: AArch64 QEMU virt, 1024x768, PL011 keyboard and compositor-dispatched synthetic touch
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate desktop-aarch64`
- Evidence:
  - `docs/evidence/desktop-aarch64/20261224-203511.md`
  - `build/aarch64-wayland-touchfix-serial-pass1.log`
  - `build/aarch64-wayland-touchfix-serial-pass2.log`
  - `build/aarch64-wayland-touchfix-pass1.log`
  - `build/aarch64-wayland-touchfix-pass2.log`
- Limitations:
  - AArch64 -AppLaunchOnly still fails at cross-client clipboard (ClipboardCrossClient=False); this entry covers the -RequireInput profile only.
  - The gate rebuilds current desktop ELFs but uses a prebuilt AArch64 base/kernel and locally staged mlibc/Wayland inputs; the full source/toolchain gate is still pending.
  - The x86-64 current-source full Wayland gate has not yet been rerun in this G0 baseline.
- Doc: [window-manager-compositor-design.md](window-manager-compositor-design.md)

#### `desktop-wayland-shell-x86_64` — Wayland compositor and desktop shell (x86-64 QEMU)

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU Wayland-only profile over build/desktop-settings-base with current-source kernel and Linux smoke
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/verify-gates.ps1 -Gate desktop-x86_64`
- Evidence:
  - `docs/evidence/desktop-x86_64/20261224-210917.md`
- Limitations:
  - The gate builds current kernel, Linux smoke and Wayland ELFs but uses the untracked build/desktop-settings-base for remaining modules; full base reproducibility is pending.
  - This is a Wayland/Linux-smoke baseline, not the full app-launch, Win32, or core/QEMU gate.
  - The gate passes explicit current LinuxSmokeImage and requires current Linux markers because the older checked-in esp/linux-smoke.elf image is stale.
- Doc: [window-manager-compositor-design.md](window-manager-compositor-design.md)

#### `software-framebuffer` — Firmware framebuffer and software compositing

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - No native GPU acceleration; VirtIO-GPU and vendor GPU paths are separate limited or preflight paths.
  - This entry is not a physical display-hardware claim.
- Doc: [graphics.md](graphics.md)

### Applications

#### `file-manager` — File Manager

- Status: **`qemu-verified`**
- Version: `current-source`
- Architectures: `x86_64`
- Scope: x86-64 QEMU File Manager window-controls profile, including native window controls and shortcut markers
- Test commands:
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 -FileManagerOnly -NativeWindowControlsTest`
- Evidence:
  - `build/qemu-x86-wayland-file-manager-controls-20261224-083302-577.log`
- Limitations:
  - Evidence is a single x86-64 QEMU run of the File Manager window-controls profile; there is no two-run current-source gate and no AArch64 File Manager runtime gate.
  - It does not establish every File Manager operation or arbitrary filesystem contents.
- Doc: [native-file-manager.md](native-file-manager.md)

#### `system-settings` — System Settings

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Only selected controls are backed by real services; most of the 49 category pages are partial or marked unimplemented.
  - No overall Settings runtime gate.
- Doc: [system-settings.md](system-settings.md)

### Compatibility

#### `linux-ko-runtime` — Linux .ko isolated DBT runtime (single-module profiles)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Multi-module groups remain disabled; there is no general .ko support claim.
  - Only specifically profiled modules and fixtures are covered; current AArch64 fixtures are reduced and build staging is local.
- Doc: [linux-ko-module-groups.md](linux-ko-module-groups.md)

#### `linux-userland` — Linux ELF userland ABI (subset)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Not a Linux application support list; there is no pinned glibc runtime or XWayland/D-Bus Tier 1 baseline yet.
  - Only the syscalls and behaviors recorded in current status and feature tests are covered; many POSIX paths remain incomplete.
- Doc: [third-party-integration.md](third-party-integration.md)

#### `windows-exe-dll` — Windows PE/Win32/UCRT compatibility (restricted)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64`
- Limitations:
  - Only a restricted PE/Win32/UCRT subset is implemented; there is no Wine/Proton integration and no general .exe/DLL support claim.
  - AArch64 Windows userland is not implemented.
- Doc: [windows-compatibility-stack.md](windows-compatibility-stack.md)

#### `windows-sys-isolated` — Windows .sys isolated DBT runtime (restricted)

- Status: **`implemented`**
- Version: `current-source`
- Architectures: `x86_64, aarch64`
- Limitations:
  - Only selected drivers and profiles are covered (Null, volume, StorAHCI and partial StorNVMe); there is no arbitrary .sys support claim.
  - General PnP/power, IRP/MDL/direct and asynchronous/cancel I/O, generic device control, network/WDF/NDIS drivers and namespace behavior remain unsupported.
  - AArch64 driver I/O is not at x86-64 feature parity.
- Doc: [windows-driver-reimpl-integration.md](windows-driver-reimpl-integration.md)
