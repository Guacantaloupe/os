# Wine 11.0 DIAGNOSTIC timeout-30m: offline run staging evidence

- Result: **staged and statically verified; no QEMU started.**
- This is supporting evidence for the DIAGNOSTIC timeout-policy experiment,
  not baseline Wine 11.0, and not a W3/W4/W5/W6/S2 pass or support claim.
- No probes, Wine, or `SteamSetup.exe` were executed on the host. The installer
  was not unpacked or installed.
- Target: [wine-timeout-diagnostic.md](../../targets/wine-timeout-diagnostic.md).
- Original diagnostic build record:
  `build/wine-wow64-diagnostic/README-DIAGNOSTIC.md`.
- Date: 2026-12-25 (UTC).

## Run bundles

Root:
`build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/`.

- Run README:
  `build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/README-DIAGNOSTIC-timeout30m.md`.
- Checksums:
  `build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/SHA256SUMS-DIAGNOSTIC-timeout30m.txt`,
  SHA-256 `a17db0dfcdb05e0489925eb3f5ea9dd577120209d2c29c3c9b3c93f86235a573`,
  59 entries.
- Run copies (each has a `RUN-MANIFEST-*DIAGNOSTIC-timeout30m.txt` with
  expected markers and compatibility notes):

| Target | Run image | SHA-256 | Launcher |
| --- | --- | --- | --- |
| W4 x86_64 GUI | `w4/w4-gui-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` | `w4/wine-gui-launcher-DIAGNOSTIC-timeout30m.elf` (`df6da63e…`) |
| W5 i386 console | `w5/w5-console-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `8b348b87b093c2776f31ec84ca4ca5ec888678c111f4645ea814589c42fbe07f` | `w5/wine-w5-console-launcher-DIAGNOSTIC-timeout30m.elf` (`af97e452…`) |
| W6 i386 GUI | `w6/w6-gui-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` | `w6/wine-w6-gui-launcher-DIAGNOSTIC-timeout30m.elf` (`2118093a…`) |
| S2 normal | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-timeout30m-run-normal.img` | `4e3e6a46baea9a8b2f068fa30ab866167c87499dabb10a259ee739c8fc8e62c6` | `s2/wine-steam-setup-normal-DIAGNOSTIC-timeout30m.elf` (`519a1369…`) |
| S2 silent | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-timeout30m-run-silent.img` | `4e3e6a46baea9a8b2f068fa30ab866167c87499dabb10a259ee739c8fc8e62c6` | `s2/wine-steam-setup-silent-DIAGNOSTIC-timeout30m.elf` (`6a33e8d3…`) |

Shared diagnostic-labeled components:

- `common/os-wayland-framebuffer-demo-DIAGNOSTIC-timeout30m.elf` — SHA-256
  `300d7d1c4544d12d1647772d83ae725bedce0d4ee032be49db802b64f414ea5d`.
- `common/glibc-runtime-DIAGNOSTIC-timeout30m/` — byte-identical copy of
  `build/wine-wow64/os-glibc-runtime` (9 files).
- `common/wine-gui-runtime-DIAGNOSTIC-timeout30m/` — byte-identical copy of
  `build/wine-gui-runtime` (27 files including fonts; 17 DSOs and manifest).

The launcher copies are byte-identical to the baseline W4/W5/W6/S2 launchers.
Their manifest files were regenerated with a DIAGNOSTIC header while preserving
the baseline manifest content. No baseline launcher/compositor/runtime file was
modified.

## Original images untouched

Verified after copying; hashes match the diagnostic build record:

- Original W4 image: `c4d39d74…`.
- Original W5 image: `8b348b87…`.
- Original W6 image: `c4d39d74…` (W4 copy).
- Original S2 image: `4e3e6a46…`.

The W3 diagnostic image, its active `-run1` copy and the running W3 QEMU were not
touched.

## Static compatibility evidence

- Diagnostic configure args preserve the Wayland GUI profile: `--without-x`,
  `--with-wayland`, `--with-fontconfig`, `--with-freetype`, no OpenGL/Vulkan/SDL,
  no audio backends. The image contains `winewayland.so`; no `winex11.so`; 599
  i386 Windows DLLs; no `i386-unix`; AMD64 `wow64.dll`/`wow64cpu.dll`/
  `wow64win.dll` present.
- Diagnostic `bin/wine` (`713fa997…`), `win32u.so` (`af700f3e…`) and
  `winewayland.so` (`2ce25d01…`) are byte-identical to baseline, so the existing
  static launchers and closure remain valid. The intended timeout patch changes
  `ntdll.so` (`6d0d53b8…`).
- `winewayland.so` NEEDED libraries are unchanged: `ntdll.so`, `win32u.so`,
  `libwayland-client.so.0`, `libxkbcommon.so.0`, `libxkbregistry.so.0`,
  `libm.so.6`, `libc.so.6`, `libgcc_s.so.1`. The diagnostic and baseline
  `elf-needed.txt` unique NEEDED sets match.
- Launcher compatibility: same `/data/system/wine/11.0` paths, same probes,
  same clean prefixes, no internal boot timeout. The launchers wait for the
  diagnostic Wine but do not impose a timeout. The known-good compositor is
  independent.

**Incompatibility to use in QEMU runs:** the stock
`scripts/run-wayland-qemu.ps1` has `[ValidateRange(1, 600)]$WaitSeconds` and no
`-accel whpx`. A 30-minute diagnostic boot would be cut off before the extended
boot-event wait finishes. As with the active W3 diagnostic run, W4/S2/W5/W6
must use a manual long-wait QEMU (`-accel whpx`, serial log, no 600-second
watchdog) once the stable kernel is confirmed. No kernel/ESP is staged in this
offline run bundle.

## Inside-image verification

Log:
`build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/VERIFY-DIAGNOSTIC-timeout30m.log`,
SHA-256 `e7f15291272a9b8d407419508fdbd835dd960a1f703635ae55ca3da995810058`.

Read back with `debugfs` from the run image copies:

- W4 image (also W6, identical hash): `/tests/wine-gui-x86_64.exe` =
  `d8ba70e0…`, `/tests/wine-gui-i386.exe` = `25c926d3…`, diagnostic
  `ntdll.so` = `6d0d53b8…`, `winewayland.so` = `2ce25d01…`, `win32u.so` =
  `af700f3e…`, `bin/wine` = `713fa997…`; `w4gui` prefix has only `.`/`..`.
- W5 image: `/tests/wine-console-i386.exe` = `f53b7cd4…`, diagnostic
  `ntdll.so`/`winewayland.so` PASS; `w5console` prefix has only `.`/`..`.
- S2 image: `/tests/SteamSetup.exe` = `7d365453…`, diagnostic `ntdll.so`/
  `winewayland.so` PASS; both `w7steam-normal` and `w7steam-silent` prefixes have
  only `.`/`..`.
- W6 has no pre-existing `w6gui` prefix; its launcher creates and checks it.
  Separate S2 normal and silent run copies are staged.

## State

No QEMU has been started for W4/S2/W5/W6. No diagnostic run markers, W4 window,
W5/W6 marker, S2 first-window/installer effect, or baseline pass exists. Do not
start these runs until the W3 diagnostic run produces the actual
`wine wow64 console test PASS` and the lead explicitly confirms the kernel;
coordinate the QEMU slot with `w3-socket-node`.
