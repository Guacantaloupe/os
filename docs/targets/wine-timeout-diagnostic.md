# Wine 11.0 boot-event timeout diagnostic (30 minutes)

> **DIAGNOSTIC ONLY — NOT BASELINE WINE 11.0.** This is a timeout-policy
> experiment to investigate the reported 5-minute `wineboot` boot-event wait
> limit. No QEMU was run, no OS was booted, and SteamSetup was never executed.
> W3/W4/W5/W6/S2 remain unverified. Nothing here is a support claim or a
> substitute for the original Wine baseline evidence.

## Change

The only source edit is in `dlls/ntdll/unix/env.c` (`run_wineboot`):

```diff
-    timeout.QuadPart = (ULONGLONG)5 * 60 * 1000 * -10000;
+    /* DIAGNOSTIC ONLY (not baseline Wine 11.0): extend the boot-event wait
+     * from five minutes to thirty minutes for slow OS bring-up experiments. */
+    timeout.QuadPart = (ULONGLONG)30 * 60 * 1000 * -10000;
```

Artifacts under `build/wine-wow64-diagnostic/`:

- Patch: `patches/wine-11.0-env-boot-event-timeout-30m.patch`
  (SHA-256 `0e6026e839b853ea25650090137e846e13c425ea591eeb18a8f692143effb8b2`)
- Base upstream archive unchanged:
  `build/wine-wow64-cache/wine-11.0.tar.xz` (`c07a6857933c1fc60dff5448d79f39c92481c1e9db5aa628db9d0358446e0701`)
- Diagnostic source archive: `source/wine-11.0-diagnostic-timeout30m.tar.xz`
  (`2cd089f2d64fc010d2a9524996a95e059379c92b11bb608d7c831ac3a7974f0a`)
- Full diagnostic README, build environment and verification details:
  `build/wine-wow64-diagnostic/README-DIAGNOSTIC.md`
- Checksums for 31 diagnostic files:
  `build/wine-wow64-diagnostic/SHA256SUMS-diagnostic.txt`

The original source tree, source archive, packages and baseline images were not
modified.

## Packages

Both profiles were rebuilt with the existing `scripts/build-wine-wow64.sh`
workflow in an isolated WSL2 builder (`os-wine-diag`, Ubuntu Base 24.04.5,
glibc 2.39, `libc6`/`libc6-dev` 2.39-0ubuntu8.14, clang/lld 20.1.2).

| Profile | Package | SHA-256 |
| --- | --- | --- |
| console-only | `build/wine-wow64-diagnostic/console/wine-11.0-wow64-console-only-DIAGNOSTIC-timeout30m.tar.gz` | `7407fffa384ec93648e744356658b0beaed69c7fe10d1d796f86b0c9320913dc` |
| wayland-gui | `build/wine-wow64-diagnostic/wayland-gui/wine-11.0-wow64-wayland-gui-DIAGNOSTIC-timeout30m.tar.gz` | `5fbfa74e021036575f9283fd0f63d3cbece07ef090f88f647c356ed66541b08b` |

Raw build manifests and logs are in the corresponding profile directories.
The tar member counts match the baseline (console 3599; GUI 3659), but this is
a full rebuild, so many PE hashes differ from the baseline because of build
metadata/path/timestamps. It must not be treated as a byte-identical copy of the
baseline package.

## Diagnostic data images

Created fresh with separate staging paths; original `w3-data-gpt-clean14.img`,
`w4-gui-data-gpt-run3.img`, `w5-console-data-gpt.img`, `w6-gui-data-gpt.img` and
`steam-setup-s2-data-gpt.img` were not changed.

| Target | Image | SHA-256 |
| --- | --- | --- |
| W3 x86_64 console | `build/wine-wow64-diagnostic/images/w3-data-gpt-DIAGNOSTIC-timeout30m.img` | `e67d935b21e8bed8f02a31b63eefed85438af3c986453b40d1f1a3c128d8a6f2` |
| W4 x86_64 GUI | `build/wine-wow64-diagnostic/images/w4-gui-data-gpt-DIAGNOSTIC-timeout30m.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` |
| W5 i386 console | `build/wine-wow64-diagnostic/images/w5-console-data-gpt-DIAGNOSTIC-timeout30m.img` | `8b348b87b093c2776f31ec84ca4ca5ec888678c111f4645ea814589c42fbe07f` |
| W6 i386 GUI | `build/wine-wow64-diagnostic/images/w6-gui-data-gpt-DIAGNOSTIC-timeout30m.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` (byte-for-byte copy of W4 diagnostic) |
| SteamSetup S2 | `build/wine-wow64-diagnostic/images/steam-setup-s2-data-gpt-DIAGNOSTIC-timeout30m.img` | `4e3e6a46baea9a8b2f068fa30ab866167c87499dabb10a259ee739c8fc8e62c6` |

Seeds and image manifests are alongside the images in
`build/wine-wow64-diagnostic/images/`. The W3 diagnostic image uses the
console-only diagnostic package; W4/W5/W6/S2 use the wayland-gui diagnostic
package. W6 is a copy of the W4 diagnostic image, matching the existing W6
staging convention. The S2 image contains the original unmodified
`SteamSetup.exe`; it was not run, unpacked or installed on the host.

## Staging scripts

Added diagnostic copies (originals remain unchanged):

- `scripts/stage-wine-w3-console-data-diagnostic.py`
- `scripts/stage-wine-gui-data-diagnostic.py`
- `scripts/stage-wine-w5-console-data-diagnostic.py`
- `scripts/stage-wine-steam-setup-data-diagnostic.py`

## Offline diagnostic run staging (W4/S2/W5/W6)

> **Staged offline; QEMU NOT STARTED for these runs.** The W3 diagnostic QEMU
> run is separate and was still pending when this section was written. Do not
> start W4/S2/W5/W6 until the actual `wine wow64 console test PASS` is observed
> and the lead explicitly confirms the stable kernel.

The staged run bundles are under
`build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/`. They use copies of
the diagnostic images (originals under `images/` untouched), diagnostic-labeled
copies of the existing launchers, a diagnostic-labeled copy of the known-good
compositor and diagnostic-labeled copies of the baseline runtime closure.

| Target | Run image copy | SHA-256 | Launcher copy | Prefix |
| --- | --- | --- | --- | --- |
| W4 x86_64 GUI | `w4/w4-gui-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` | `w4/wine-gui-launcher-DIAGNOSTIC-timeout30m.elf` | `w4gui` |
| W5 i386 console | `w5/w5-console-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `8b348b87b093c2776f31ec84ca4ca5ec888678c111f4645ea814589c42fbe07f` | `w5/wine-w5-console-launcher-DIAGNOSTIC-timeout30m.elf` | `w5console` |
| W6 i386 GUI | `w6/w6-gui-data-gpt-DIAGNOSTIC-timeout30m-run.img` | `c4d39d745431da3735d20c0a5e4e7c319a5469124345dc9d1cf258069ecfed34` | `w6/wine-w6-gui-launcher-DIAGNOSTIC-timeout30m.elf` | `w6gui` (created clean by launcher) |
| S2 normal | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-timeout30m-run-normal.img` | `4e3e6a46baea9a8b2f068fa30ab866167c87499dabb10a259ee739c8fc8e62c6` | `s2/wine-steam-setup-normal-DIAGNOSTIC-timeout30m.elf` | `w7steam-normal` |
| S2 silent | `s2/steam-setup-s2-data-gpt-DIAGNOSTIC-timeout30m-run-silent.img` | `4e3e6a46baea9a8b2f068fa30ab866167c87499dabb10a259ee739c8fc8e62c6` | `s2/wine-steam-setup-silent-DIAGNOSTIC-timeout30m.elf` | `w7steam-silent` |

Run-level details, expected markers and full path/hash lists are in
`build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/README-DIAGNOSTIC-timeout30m.md`
and the per-run `RUN-MANIFEST-*DIAGNOSTIC-timeout30m.txt` files;
`SHA256SUMS-DIAGNOSTIC-timeout30m.txt` covers the staged files.

### Launcher/compositor compatibility

- The existing launchers are compatible and were copied under diagnostic names:
  they invoke the same `/data/system/wine/11.0/bin/wine` and `wineboot`,
  same probes and same clean prefixes; they impose no boot timeout. Their
  SHA-256 hashes are byte-identical to the baseline launchers.
- The diagnostic Wine images were built with the same `wayland-gui` configure
  profile. `bin/wine`, `win32u.so` and `winewayland.so` are byte-identical to
  baseline; the intended 30-minute boot-event wait is in `ntdll.so`
  (`6d0d53b870a4f6764b2247373f91a0a9714a6ac63be5cd7769d43fec33cad2c5`). Its
  NEEDED set and the external Wayland/font DSO closure are unchanged, so the
  existing closure remains valid. No `winex11.so` and no `i386-unix` are present;
  the i386 Windows module set and AMD64 `wow64`/`wow64cpu`/`wow64win` helpers
  are present.
- The known-good compositor with the W4 title marker hook is independent of the
  Wine image and compatible. W6 uses the same probe title, so attribution must
  use the W6 launcher/stage label.
- **Stock runner incompatibility:** `run-wayland-qemu.ps1` caps `-WaitSeconds`
  at 600 seconds and does not pass `-accel whpx`. A 30-minute diagnostic boot
  would be cut off by the stock runner. The W3 diagnostic run used a manual
  long-wait QEMU (`-accel whpx`); W4/S2/W5/W6 will need the same manual
  long-wait path once the stable kernel is confirmed. No kernel/ESP is staged in
  this offline run bundle.

### Inside-image verification

`build/wine-wow64-diagnostic/runs/DIAGNOSTIC-timeout30m/VERIFY-DIAGNOSTIC-timeout30m.log`
(SHA-256 `e7f15291272a9b8d407419508fdbd835dd960a1f703635ae55ca3da995810058`)
records debugfs read-back from the run copies:

- W4/W6 image: x86_64 GUI probe `d8ba70e0…`, i386 GUI probe `25c926d3…`, and
  diagnostic `ntdll.so` PASS; `w4gui` prefix empty.
- W5 image: i386 console probe `f53b7cd4…` and diagnostic `ntdll.so` PASS;
  `w5console` prefix empty.
- S2 image: `SteamSetup.exe` `7d365453…` and diagnostic `ntdll.so` PASS; both
  S2 prefixes empty.
- W6 image has no pre-existing `w6gui` prefix; its launcher creates and checks it.

No QEMU was started by this staging and no diagnostic run marker/acceptance is
claimed. Verification details:
[20261225-run-staging.md](../evidence/wine-timeout-diagnostic/20261225-run-staging.md).
