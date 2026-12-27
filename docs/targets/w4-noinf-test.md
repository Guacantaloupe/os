# W4 GUI noinf real-wineboot test-only staging

> **TEST-ONLY — NOT BASELINE W4.** No QEMU was started and no W4 window or pass is
> claimed. This harness changes W4 first-run behavior (skips the wine.inf/
> update path and launches the real x86_64 wineboot.exe), so results must not be
> attributed to baseline W4 or used as baseline evidence.

## Basis

The combined MAP_PRIVATE+writecap kernel
`E87011B2BD1325C7C0CFC52A73AD54D98B323622EB627053F5CE38D5AC99E05D` with the W3
noinf real-wineboot harness and explorer enabled produced the real
`wine wow64 console test PASS` and real `wineboot status=1` with no
`Failed to get shared session object` errors. W3 witness serial:
`build/qemu-x86-wayland-only-w3-noinf-explorer-whpx.log`.

This W4 variant applies the same noinf harness to the official W4 launcher while
keeping the W4 Wayland environment, known-good compositor, wayland-gui package
and explorer enabled.

## Launcher

- Base (official W4, untouched): `tests/linux_wine_gui_launcher.c`, SHA-256
  `b639f2a1a115d8deab3fa8d8590e19b2f632680a94b416c6031d0e3006ccb981`.
- Variant: `build/x86-wine-gui-noinf/linux_wine_gui_launcher_noinf.c`, SHA-256
  `e0812942bed7f6eee7b1a4e1aa6f8ed3857456e1b3b82577f60f86430ab4fe2b`.
- Exact diff: `build/x86-wine-gui-noinf/launcher-source.diff`, SHA-256
  `de8ba119689d30fcd90bca99814aab204f49119bf005307b7738ce97779969ac`.
- Launcher: `build/x86-wine-gui-noinf/wine-gui-launcher-noinf.elf`, SHA-256
  `caaacb9ad89c736eaec0bed0ce67a4d4762c93a8ef323fdfbc1133e7b9094a81`,
  803704 bytes, static x86-64 ET_EXEC with no PT_INTERP.

The diff:

1. Writes `/data/users/w3/wineprefixes/w4gui/.update-timestamp` with
   `disable\n` before first-run wineboot.
2. Sets `WINEBOOTSTRAPMODE=1`.
3. Launches the real
   `/data/system/wine/11.0/lib/wine/x86_64-windows/wineboot.exe --init`
   through `/data/system/wine/11.0/bin/wine` instead of `/bin/wineboot`.
4. Keeps explorer enabled (`WINEDLLOVERRIDES=mscoree,mshtml=` unchanged).
5. Keeps the W4 Wayland environment: `WAYLAND_DISPLAY=/os-wayland-0`, `DISPLAY`
   unset, `FONTCONFIG_FILE`, `XDG_RUNTIME_DIR`, Wayland-socket wait, prefix,
   probe and marker file unchanged.
6. Adds test-only serial markers; the official W4 markers remain.

## ESP and data image

- ESP: `build/wayland-only-w4-noinf-combined-esp/` — a copy of the official W4
  ESP `build/wayland-only-w4-gui-wayland2-esp` with only `kernel.elf` and
  `linux-smoke.elf` replaced.
  - Kernel: `E87011B2BD1325C7C0CFC52A73AD54D98B323622EB627053F5CE38D5AC99E05D`.
  - Launcher in ESP: `caaacb9a…` (W4 noinf).
  - Known-good compositor:
    `300d7d1c4544d12d1647772d83ae725bedce0d4ee032be49db802b64f414ea5d`.
  - Official W4 Wayland DSO closure, glibc modules, welcome/input-method modules
    retained.
  - Limine BLAKE2b-512 boot-path digests refreshed for the two replaced files;
    all 58 entries verified
    (`build/x86-wine-gui-noinf/w4-noinf-esp-limine-digest-verification.txt`).
- Fresh image copy: `build/w4-noinf-combined-run/w4-gui-data-gpt-run3-noinf-test.img`,
  SHA-256 `34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`
  (pristine official W4 run3 copy). Verified empty `w4gui` prefix,
  `.update-timestamp` absent, pinned probe and baseline wayland-gui package;
  real image `wineboot.exe` present. Verification log:
  `build/w4-noinf-combined-run/VERIFY-W4-NOINF-IMAGE.log`.

## Run needs

Use the staged ESP and fresh W4 image with manual WHPX QEMU, serial capture, and
the W4 compositor modules already in the ESP. The stock runner's 600 s wait cap
and lack of WHPX make it unsuitable for parity diagnostics. No QEMU was started;
use the lead's slot/confirmation. Expected markers:

- `linux-wine-gui: TEST-ONLY noinf real-wineboot variant`
- `linux-wine-gui: update-timestamp=disable seeded`
- `linux-wine-gui: wineboot --init exit status 1` (record the actual value)
- `linux-wine-gui: W4 GUI probe exit 0`
- `linux-wine-gui: TEST-ONLY noinf real-wineboot W4 GUI probe exit 0`
- `wayland-wine-gui: mapped title="Wine WoW64 GUI test" ...`
- `/data/users/w3/wine-gui-test.marker` = `wine wow64 gui test PASS`

## Can W4 be tested with the combined kernel?

**Yes — the W4 noinf ESP and image are staged with that kernel.** The W3 noinf
explorer witness shows the combined kernel allows explorer/desktop to proceed;
the W4-specific Wayland driver behavior is still untested. No W4 marker or pass
is claimed.

Staging README:
`build/w4-noinf-combined-run/README-W4-NOINF-TEST-ONLY.md`.
