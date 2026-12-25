# Wine 11.0 DIAGNOSTIC-HYBRID timeout-30m: offline run staging evidence

- Result: **staged and statically verified; no QEMU started.**
- This is supporting evidence for the DIAGNOSTIC-HYBRID wayland-gui experiment
  (baseline wayland-gui package plus only timeout-30m `ntdll.so`), not baseline
  Wine 11.0, and not a W3/W4/W5/W6/S2 pass or support claim.
- No Wine, probe, or `SteamSetup.exe` was executed on the host. The installer
  was not unpacked or installed.
- Target: [wine-timeout-hybrid-gui.md](../../targets/wine-timeout-hybrid-gui.md).
- Original hybrid build record:
  `build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/README-DIAGNOSTIC-HYBRID.md`.
- Date: 2026-12-25 (UTC).

## Run bundles

Root:
`build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/runs/DIAGNOSTIC-HYBRID-baseline-ntdll30m/`.

- Run README:
  `.../README-DIAGNOSTIC-HYBRID-baseline-ntdll30m.md`.
- Checksums:
  `.../SHA256SUMS-DIAGNOSTIC-HYBRID-baseline-ntdll30m.txt`, SHA-256
  `b5ca26f932b1b942140f4ab8a0ca297c2b61309a11cd7af524110b969a3f5605`,
  59 entries.
- All 60 staged files are under the HYBRID-labeled root and every staged file
  path contains `HYBRID`.
- Five fresh run-image copies, one per run attempt/mode (W4, W5, W6, S2 normal,
  S2 silent); originals under the hybrid `images/` directory are untouched.
  Each run has its own `RUN-MANIFEST-*DIAGNOSTIC-HYBRID-baseline-ntdll30m.txt`.

| Target | Run image copy | SHA-256 | Launcher copy |
| --- | --- | --- | --- |
| W4 x86_64 GUI | `w4/w4-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98` | `w4/wine-gui-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` (`df6da63e…`) |
| W5 i386 console | `w5/w5-console-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `b756c3013a6437bf656103975f0f9a2feeda1939730f292449455ff0b892e59a` | `w5/wine-w5-console-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` (`af97e452…`) |
| W6 i386 GUI | `w6/w6-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98` | `w6/wine-w6-gui-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` (`2118093a…`) |
| S2 normal | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run-normal.img` | `b17a518a890f04f23fab8aa95140efb7ea870657913e0ea1e9c9db262f4d75ad` | `s2/wine-steam-setup-normal-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` (`519a1369…`) |
| S2 silent | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run-silent.img` | `b17a518a890f04f23fab8aa95140efb7ea870657913e0ea1e9c9db262f4d75ad` | `s2/wine-steam-setup-silent-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` (`6a33e8d3…`) |

Shared HYBRID-labeled components:

- `common/os-wayland-framebuffer-demo-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf`
  — SHA-256 `300d7d1c…`.
- `common/glibc-runtime-DIAGNOSTIC-HYBRID-baseline-ntdll30m/` — byte-identical
  copy of `build/wine-wow64/os-glibc-runtime` (9 files).
- `common/wine-gui-runtime-DIAGNOSTIC-HYBRID-baseline-ntdll30m/` —
  byte-identical copy of `build/wine-gui-runtime` (27 files including fonts).

The launcher copies are byte-identical to the baseline W4/W5/W6/S2 launchers
(`df6da63e…`, `af97e452…`, `2118093a…`, `519a1369…`, `6a33e8d3…`). Their
manifests were regenerated with a DIAGNOSTIC-HYBRID header preserving the
baseline content. No baseline launcher/compositor/runtime file was modified.

## Original images and previous artifacts untouched

Hybrid originals rechecked after copying:

- W4 hybrid image `f04e8c23…`.
- W5 hybrid image `b756c301…`.
- W6 hybrid image `f04e8c23…` (W4 copy).
- S2 hybrid image `b17a518a…`.

The original hybrid package (`edb5f0ad…`) is baseline wayland-gui
(`427805ad…`) with only timeout-30m `ntdll.so` (`6d0d53b8…`) swapped in.
`bin/wine`, `winewayland.so` and `win32u.so` are baseline hashes.

Previous artifacts preserved:

- `build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/` remains; its
  `SHA256SUMS-DIAGNOSTIC-timeout30m.txt` still hashes to `a17db0df…`.
- W3 HYBRID console image/run and its active QEMU were not touched.

## Static compatibility evidence

- The hybrid package uses the baseline wayland-gui configure profile: no
  `winex11.so`, `winewayland.so` present, 599 i386 Windows DLLs, no
  `i386-unix`, AMD64 `wow64.dll`/`wow64cpu.dll`/`wow64win.dll` present.
- `winewayland.so` NEEDED libraries remain `ntdll.so`, `win32u.so`,
  `libwayland-client`, `libxkbcommon`, `libxkbregistry`, `libm`, `libc`,
  `libgcc_s`; the external Wayland/font DSO closure is unchanged.
- Existing baseline static launchers and compositor are compatible: same
  `/data/system/wine/11.0` paths, same probes, same clean prefixes, no internal
  boot timeout. No launcher rebuild was needed.

**Incompatibility for QEMU runs:** `scripts/run-wayland-qemu.ps1` caps
`-WaitSeconds` at 600 seconds and has no `-accel whpx`. A 30-minute HYBRID
diagnostic wait would be cut off. Use the manual long-wait WHPX QEMU path (as the
active W3 HYBRID run) once the stable kernel is confirmed. No kernel/ESP is
staged in this offline run bundle.

## Inside-image verification

Log:
`.../VERIFY-DIAGNOSTIC-HYBRID-baseline-ntdll30m.log`, SHA-256
`cf7d367493f90032a1f01396d8270ef87145a5848468d5119b0c36dccb169ec5`.

Debugfs read-back from the run copies:

- W4/W6 image: `/tests/wine-gui-x86_64.exe` `d8ba70e0…`,
  `/tests/wine-gui-i386.exe` `25c926d3…`, hybrid `ntdll.so` `6d0d53b8…`,
  baseline `winewayland.so` `2ce25d01…`, `win32u.so` `af700f3e…`, `bin/wine`
  `713fa997…`; `w4gui` empty, and no pre-existing `w6gui`.
- W5 image: `/tests/wine-console-i386.exe` `f53b7cd4…`, hybrid `ntdll.so`
  PASS, `winewayland.so` PASS; `w5console` empty.
- S2 image: `/tests/SteamSetup.exe` `7d365453…`, hybrid `ntdll.so` PASS,
  `winewayland.so` PASS; both `w7steam-normal` and `w7steam-silent` prefixes
  empty.

## State

No QEMU was started for W4/S2/W5/W6. No W4 window, W5/W6 marker, S2
first-window/installer effect, baseline pass, or hybrid acceptance exists. Do not
boot until the HYBRID W3 run produces the actual `wine wow64 console test PASS`
and the lead explicitly confirms the stable kernel; coordinate the QEMU slot
with `w3-socket-node`.
