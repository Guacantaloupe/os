# Wine 11.0 DIAGNOSTIC-HYBRID wayland-gui artifacts (W4/S2/W5/W6)

> **DIAGNOSTIC-HYBRID ONLY — NOT BASELINE.** No QEMU was run, the OS was not
> executed, and W3/W4/W5/W6/S2 are not claimed to pass. Original baseline, 30m,
> control and console-hybrid artifacts were not modified.

## Purpose

The console HYBRID (baseline console package plus only the timeout-30m rebuilt
`x86_64-unix/ntdll.so`) reached services IAT protect at about 5m19 after QEMU
start, while the full timeout-30m rebuild had not reached it by 36 minutes.
These artifacts provide the equivalent hybrid for the wayland-gui package used
by W4/S2/W5/W6: every file is from the original baseline wayland-gui package
except `system/wine/11.0/lib/wine/x86_64-unix/ntdll.so`, which comes from the
full timeout-30m diagnostic GUI build.

## Artifacts

Directory: `build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/`

- Package:
  `wine-11.0-wow64-wayland-gui-DIAGNOSTIC-HYBRID-baseline-ntdll30m.tar.gz`
  (132,643,794 bytes), SHA-256
  `edb5f0ad34b30d22ddf6c3d75160a9f2816c35530a0a986992b78480a86db56c`
- W4 image: `images/w4-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`,
  SHA-256 `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98`
- W5 image: `images/w5-console-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`,
  SHA-256 `b756c3013a6437bf656103975f0f9a2feeda1939730f292449455ff0b892e59a`
- W6 image: `images/w6-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`,
  SHA-256 `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98`
  (byte-for-byte copy of W4 hybrid)
- S2 image:
  `images/steam-setup-s2-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`,
  SHA-256 `b17a518a890f04f23fab8aa95140efb7ea870657913e0ea1e9c9db262f4d75ad`
- Full details: `README-DIAGNOSTIC-HYBRID.md`, `hybrid-package-manifest.txt`,
  `SHA256SUMS-hybrid-gui.txt`, and the image manifests/summaries under
  `images/`.

Baseline ntdll.so is `de81fc9f...`; the timeout-30m ntdll.so is
`6d0d53b8...`. A full per-file hash comparison showed that only ntdll.so
differs from the baseline wayland-gui package; all other files are
byte-identical. Images use the fresh 768 MiB ext4 seed/GPT procedure; seeds
were generated and removed. No staging errors occurred.

## Interpretation

Compare each hybrid image against the corresponding original baseline image
and the full timeout-30m diagnostic image. W4/S2/W5/W6 hybrid results test the
timeout-30m ntdll change alone; differences from the full 30m diagnostic isolate
the effect of the other rebuilt files. Report the event tick where possible and
do not treat any result as baseline or a pass claim.

## Offline HYBRID run staging (W4/S2/W5/W6)

> **Staged offline; QEMU NOT STARTED for these runs.** The HYBRID W3 console
> QEMU run is separate and was still pending when this section was written. Do
> not start W4/S2/W5/W6 until the actual `wine wow64 console test PASS` is
> observed and the lead explicitly confirms the stable kernel.

The staged run bundles are under
`build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/runs/DIAGNOSTIC-HYBRID-baseline-ntdll30m/`.
They use fresh copies of the hybrid images, HYBRID-labeled copies of the
existing baseline launchers, a HYBRID-labeled known-good compositor copy and
HYBRID-labeled copies of the baseline runtime closure. The original hybrid
images and the previous full-diagnostic run artifacts are untouched.

| Target | Run image copy | SHA-256 | Launcher copy | Prefix |
| --- | --- | --- | --- | --- |
| W4 x86_64 GUI | `w4/w4-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98` | `w4/wine-gui-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` | `w4gui` |
| W5 i386 console | `w5/w5-console-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `b756c3013a6437bf656103975f0f9a2feeda1939730f292449455ff0b892e59a` | `w5/wine-w5-console-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` | `w5console` |
| W6 i386 GUI | `w6/w6-gui-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run.img` | `f04e8c231e931a7e1d53909adc288c78191bf44d2950cc0a0aa415690e95ff98` | `w6/wine-w6-gui-launcher-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` | `w6gui` (created clean by launcher) |
| S2 normal | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run-normal.img` | `b17a518a890f04f23fab8aa95140efb7ea870657913e0ea1e9c9db262f4d75ad` | `s2/wine-steam-setup-normal-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` | `w7steam-normal` |
| S2 silent | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m-run-silent.img` | `b17a518a890f04f23fab8aa95140efb7ea870657913e0ea1e9c9db262f4d75ad` | `s2/wine-steam-setup-silent-DIAGNOSTIC-HYBRID-baseline-ntdll30m.elf` | `w7steam-silent` |

Run-level details and expected markers are in the run README and per-run
`RUN-MANIFEST-*DIAGNOSTIC-HYBRID-baseline-ntdll30m.txt` files under that
directory; `SHA256SUMS-DIAGNOSTIC-HYBRID-baseline-ntdll30m.txt` has SHA-256
`b5ca26f932b1b942140f4ab8a0ca297c2b61309a11cd7af524110b969a3f5605`
and covers 59 entries. All staged file paths contain `HYBRID`.

### Compatibility and verification

- The existing baseline launchers/compositor are compatible; their HYBRID copies
  are byte-identical to baseline. The baseline closure and fonts match the
  hybrid package because only `ntdll.so` differs from baseline. No launcher
  rebuild was required.
- The images keep the wayland-gui layout: `winewayland.so`, no `winex11.so`, 599
  i386 Windows DLLs, no `i386-unix`, and the AMD64 `wow64`/`wow64cpu`/`wow64win`
  helpers. The package has baseline `bin/wine`, `winewayland.so` and
  `win32u.so`, with timeout-30m `ntdll.so` (`6d0d53b8…`); the external NEEDED
  closure is unchanged.
- Debugfs read-back in
  `build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/runs/DIAGNOSTIC-HYBRID-baseline-ntdll30m/VERIFY-DIAGNOSTIC-HYBRID-baseline-ntdll30m.log`
  (SHA-256 `cf7d367493f90032a1f01396d8270ef87145a5848468d5119b0c36dccb169ec5`)
  passed the GUI/console probes, hybrid `ntdll.so`, baseline `bin/wine`/
  `winewayland.so`/`win32u.so`, and empty `w4gui`, `w5console`,
  `w7steam-normal`/`w7steam-silent` prefixes. W6 has no pre-existing `w6gui`.
- **Stock runner incompatibility:** `run-wayland-qemu.ps1` caps `-WaitSeconds`
  at 600 s and does not pass `-accel whpx`; a 30-minute HYBRID diagnostic wait
  would be cut off. Use the manual long-wait WHPX QEMU path (as W3) once the
  stable kernel is confirmed. No kernel/ESP is staged in this run bundle.

No QEMU was started by this staging and no HYBRID run marker/acceptance is
claimed. Details:
[20261225-run-staging.md](../evidence/wine-timeout-hybrid-gui/20261225-run-staging.md).
