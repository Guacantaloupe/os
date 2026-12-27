# W5/W6 32-bit WoW64 offline readiness recheck (2026-12-25)

- Result: **staged/statically verified; no QEMU, Wine, probe or installer was
  run by this recheck. W5 and W6 remain unpassed.**
- Scope: verify the baseline wine-wow64 data package, i386 runtime, official
  W5/W6 stage launchers/seeds/images, and the official W3/W4 gate inputs.
- Target/reference:
  [w5-w6-wow64-requirements.md](../../targets/w5-w6-wow64-requirements.md),
  [20261225-staging.md](20261225-staging.md),
  [20261225-audit.md](20261225-audit.md) (earlier audit).
- Recheck log: `build/wine-wow64/w5-w6-image-verification-recheck.log`
  (new `build/wine-wow64/w5-w6-recheck.sh`); the earlier retained log is
  `build/wine-wow64/w5-w6-image-verification.log`.
- No QEMU or W3 test was started, stopped or modified. The live W3 noexplorer
  run and its QEMU were only read as evidence that the W3 gate is still open.

## 1. Gate status at this recheck

- **W3 is still unpassed.** The official W3 inputs remain
  `build/x86-wine-console-statediag/wine-console-launcher.elf`
  (`c4e83b987f656d303aa1c7c58713d9358bdea44b7adb6831719f764921948d93`) and
  `build/wine-wow64/w3-data-seed.img`
  (`983e081d63bba38dac866ac950dc88c41cf8195702025a60806d50771ed0f147`).
  The latest read-only serial observation of the separate noexplorer W3 trial
  still shows `wineboot --init exit status 53` / `wineboot status=53` at
  ~18:04 local, ends `linux-wine: W3 console probe FAILED` at ~18:09 local,
  and contains no `wine wow64 console test PASS` marker. W3 remains blocked
  by the Wine boot/desktop path; **do not treat W5/W6 staging as execution
  evidence**.
- **W4 is still unpassed.** There is no
  `wayland-wine-gui: mapped` marker and no W4 GUI marker file. W4's official
  baseline inputs are intact: launcher
  `build/x86-wine-gui-probe/wine-gui-launcher.elf`
  (`df6da63e101fb20ad5e7109baeb352b6cbe7434d8f8305f03de5347ea92d1a7b`),
  run3 image `build/wine-wow64/w4-gui-data-gpt-run3.img`
  (`34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`) and
  run3 seed `build/wine-wow64/w4-gui-data-seed-run3.img`
  (`bcaada61364810550ad1123309fc6773a4b070ceff911bc49cd85636d279fc08`).
  W4 must pass before W6.
- W5/W6 remain **staged, not run**. The existing `w5-console-data` and
  `w6-gui-data` images and official launchers were verified statically below.

## 2. Baseline wine-wow64 data package and i386 runtime

Package audited: `build/wine-wow64/wine-11.0-wow64-wayland-gui.tar.gz`,
SHA-256 `427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431`
(the package used by W4/S2/W5/W6; the console-only package is the separate W3
package).

Verified from the staged W5 rootfs and inside the W5 image:

| Item | Result |
| --- | --- |
| i386 Windows PE modules (`lib/wine/i386-windows/*.dll`) | 599 |
| x86_64 Windows PE modules (`lib/wine/x86_64-windows/*.dll`) | 602 |
| x86_64 Unix modules (`lib/wine/x86_64-unix/*.so`) | 26 |
| `lib/wine/i386-unix/` | intentionally absent |
| `bin/wine`, `bin/wineboot`, `bin/wineserver` | present; `bin/wineboot` is the materialized copy of `bin/wine` (`713fa997...`) |

Key module hashes rechecked (match the earlier audit):

```text
i386-windows/ntdll.dll      19088F354CA7C850A37A72803910A405F7C8350C5FC7F87E5EFED3D839479B02
i386-windows/kernel32.dll   E5777B661C3448ACD531C622A36E193B312CF331BD06DEE87EE739771450A2D1
i386-windows/kernelbase.dll 30DF0B8FE8F278C6509273578B56FDABAFEA1F30EF1DE7BE0627A1EB8DECC98B
i386-windows/user32.dll     9BFF2D150B0CF95C86D93AED3CED3767F9BAC6D87F70A5F1D849D45A034C9607
i386-windows/gdi32.dll      EADE3C21E598415199E1542EB755622E295DF1781FD07D5A7DCBDA03FD995425
i386-windows/win32u.dll     1F23BC4C5CCDE1FD9F16A535B290E1162CDDB74E2BAADB2D3651E056CDD38579
x86_64-windows/wow64.dll    2B2868B249B83005A737E157FBE38CC588371F91E4F9B9EDD613F9740DCDB533
x86_64-windows/wow64cpu.dll CED6A953EE6C66A3476CFBC5CE3E1384910BEE58C9D66CA04E2CAD58D733AE0A
x86_64-windows/wow64win.dll 1A1E873B68F2EFF8DDF0B4C1312EC33CABA503DAEFFB557A4BD9CA43E8F567A3
```

PE architecture checks:

- `wine-console-i386.exe`: PE32 `IMAGE_FILE_MACHINE_I386`, console (CUI),
  imports `KERNEL32.dll`.
- `wine-gui-i386.exe`: PE32 `IMAGE_FILE_MACHINE_I386`, GUI, imports
  `KERNEL32.dll` and `USER32.dll`.
- `wow64.dll`, `wow64cpu.dll`, `wow64win.dll`: AMD64; `wow64cpu.dll` has image
  base `0x7A400000` (below 4 GiB). `wow64.dll`/`wow64win.dll` are linked at
  `0x180000000`; only the `wow64cpu.dll` low-placement requirement is relevant.

The absence of `i386-unix` is expected for new-WoW64: the 32-bit Windows code
runs inside the 64-bit Unix process; there is no i386 Linux/glibc loader. A
real requirement for an i386 Linux ELF would invalidate this route and must be
reported rather than assumed away.

## 3. Official stage artifacts verified

The official baseline launchers and seeds are unchanged; diagnostic/hybrid run
bundles contain copies under their own labels and did not replace these files.

| Stage | Launcher | Seed / image |
| --- | --- | --- |
| W5 console | `build/x86-wine-w5-console/wine-w5-console-launcher.elf` — `af97e4524d3c27d12551215e363fbd22ade051b548358ef35ca6984e968c1281` | seed `build/wine-wow64/w5-console-data-seed.img` — `1e1cbe08a6f83270fa4bea1370393464f729890ef4a3fa5a2f4f9cd330c4fe26`; image `build/wine-wow64/w5-console-data-gpt.img` — `e136566aa827da634faeaa8955212b86e09ac6ca6e9173ae6c4f01e9844ab1f8` |
| W6 GUI | `build/x86-wine-w6-gui/wine-w6-gui-launcher.elf` — `2118093a5856b945ad41dc0ea871b46257a8b73d13d9e8dddea068c3e413b8cf` | image `build/wine-wow64/w6-gui-data-gpt.img` — `34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`; W6 is a byte-for-byte copy of W4 run3. There is **no independent W6 seed**; the retained seed is W4 run3 `build/wine-wow64/w4-gui-data-seed-run3.img` — `bcaada61364810550ad1123309fc6773a4b070ceff911bc49cd85636d279fc08`. |
| W4 GUI (W6 prerequisite) | `build/x86-wine-gui-probe/wine-gui-launcher.elf` — `df6da63e101fb20ad5e7109baeb352b6cbe7434d8f8305f03de5347ea92d1a7b` | image `build/wine-wow64/w4-gui-data-gpt-run3.img` — `34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`; seed as above |
| W3 console (gate) | `build/x86-wine-console-statediag/wine-console-launcher.elf` — `c4e83b987f656d303aa1c7c58713d9358bdea44b7adb6831719f764921948d93` | seed `build/wine-wow64/w3-data-seed.img` — `983e081d63bba38dac866ac950dc88c41cf8195702025a60806d50771ed0f147` |

Both W5 and W6 launchers are static x86-64 ELF64 `ET_EXEC` files with no
`PT_INTERP` and no dynamic section; the launcher manifests match:
W5 manifest `efd3056036ac2eeb5ca1c909aa16ac1740ae3709c0fe84a1d74195561bd8052a`,
W6 manifest `80352506411af767a34105153594dcf59292a442f03328797642f423018b16b9`.

### W5 image contents

- `/tests/wine-console-i386.exe` — 2,560 bytes, SHA-256
  `f53b7cd4fe23ac9f0a51393f192a274f9fb6ef0ce784881881802758edf45622`; verified
  in both seed and final image.
- `/users/w3/wineprefixes/w5console` — empty (only `.`/`..`), mode 0700.
- Required i386 and AMD64 modules hashes match the package audit above.
- `/system/wine/11.0/lib/wine/i386-unix` is absent as expected.

### W6 image contents

- `/tests/wine-gui-i386.exe` — 3,072 bytes, SHA-256
  `25c926d3917788d480367738a8238ce6a86e998d4a37ebcb200010a0b67e0d6d`; verified
  in both W4 run3 seed and W6 image.
- `/users/w3/wineprefixes` contains only the empty `w4gui` prefix; `w6gui` is
  absent and is created by the W6 launcher.
- No stale `/users/w3/wine-gui-test.marker` is present before the W6 launcher
  runs (important because the W6 probe writes that file).

## 4. Known blockers and missing components

1. **Shared Wine startup gate.** W3 and the W5/W6 launchers all call
   `wineboot --init`; both W5 and W6 launchers require exit status 0 and print
   `FAILED stage=wineboot` otherwise. W3 currently exits the boot path with
   status 53 and no W3 marker. W5/W6 cannot pass until the shared Wine boot
   issue is resolved, even though their own staging is complete.
2. **Real new-WoW64 execution is still untested.** Only synthetic compat32
   ring-3/TLS/LDT/signal selftests exist. Real `wow64cpu`/`wow64win`
   far-transfer/thunk paths, compat exceptions, x87/SSE/XSAVE and TEB FS/GS
   behavior under Wine remain unexercised. `wow64cpu.dll` must map below 4 GiB.
3. **Explorer/desktop path difference.** The current experimental W3 noexplorer
   launcher adds `explorer.exe=` to `WINEDLLOVERRIDES` and still ends
   `wineboot --init exit status 53`. The official W5/W6 launchers (and the
   official W4 launcher) only override `mscoree,mshtml=`. If the W3 unblock
   requires a launcher-level explorer override, the official W5/W6 launchers
   must be updated or the fix must land below Wine; otherwise they will fail at
   the same `wineboot` stage.
4. **No independent W6 seed.** W6 is defined as a byte copy of W4 run3; its
   retained seed is the W4 run3 seed. That is usable for this staging but is a
   provenance limitation if a self-contained W6 seed is later required.
5. **GUI/environment limits for W6/S2.** XKB ruleset data
   (`/usr/share/X11/xkb`) is not staged, so keyboard input may fail; the W6
   first-window probe does not require keyboard, but interactive installer use
   does. Audio and OpenGL/Vulkan are disabled in the profile, no XWayland/X11
   closure is staged, fonts are DejaVu-limited and optional integrations are
   disabled. These are not blockers for the minimal W5/W6 smoke but remain
   follow-ups before S2 interaction.
6. **Do not use the 0A60 kernel.** Use the stable kernel confirmed after W3/W4,
   with a fresh W5/W6 data-image copy per run; coordinate the QEMU slot with
   `w3-socket-node`.

## 5. Minimal next test: W5 console

After the lead confirms W3 is unblocked on a stable kernel, the smallest
new-WoW64 smoke is **W5 console**: it exercises the i386 kernel32/kernelbase/
ntdll load chain without a Wine window or compositor marker. It still needs the
same stable `wineboot --init` path. The documented gate order is W3 → W4 → W5 →
W6; W4 is strictly required before W6, while W5 itself has no window check.

Run with a **fresh copy** of `build/wine-wow64/w5-console-data-gpt.img` (the
canonical image is not modified by tests), the official W5 launcher,
`WaylandOnly`, a compositor for `/os-wayland-0`, the glibc runtime and the
Wine GUI runtime. Example shape (not run here; substitute the confirmed stable
kernel):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 300 -PostPassSeconds 2 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage <stable-kernel> `
  -CompositorImage build/chrome-desktop/os-wayland-framebuffer-demo.elf `
  -LinuxSmokeImage build/x86-wine-w5-console/wine-w5-console-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -WineGuiRuntimeDirectory build/wine-gui-runtime `
  -DataDisk <fresh-copy-of-w5-console-data-gpt.img> `
  -MemoryMiB 2048 -StageLabel w5-wow64-console
```

The launchers have no internal boot timeout; if startup is slow, use the
manual long-wait WHPX QEMU path rather than relying on the runner's 600-second
`WaitSeconds` cap.

### W5 success markers, in order

1. `linux-wine-w5: launcher start mode=console prefix=/data/users/w3/wineprefixes/w5console`
2. `linux-wine-w5: prefix-clean=1`
3. `linux-wine-w5: probe /data/tests/wine-console-i386.exe bytes=2560 expected_bytes=2560`
4. `linux-wine-w5: probe mz=1`
5. `linux-wine-w5: wineboot --init exit status 0` — **hard gate**; if missing
   or `FAILED stage=wineboot`, stop and report the shared Wine boot blocker.
6. `linux-wine-w5: running i386 console probe: /data/system/wine/11.0/bin/wine`
7. `linux-wine-w5: console-probe-output-begin`, then the exact probe marker
   `wine wow64 console test PASS`, then
   `linux-wine-w5: console-probe-output-end`
8. `linux-wine-w5: expected-console-marker="wine wow64 console test PASS" marker=1`
9. `linux-wine-w5: i386 console probe exit status 0`
10. `linux-wine-w5: W5 console probe PASS marker=1`

The probe log is `/data/users/w3/w5-console-probe.log`; the launcher exit
status must be 0. Any `FAILED stage=...` or `W5 console probe FAILED` line is
not a pass.

## 6. W6 prerequisites and expected markers

W6 cannot be attempted until:

- W3's Wine startup gate is unblocked (the same `wineboot --init` path).
- **W4 passes** on the stable kernel: `linux-wine-gui: W4 GUI probe exit 0` and
  the compositor marker `wayland-wine-gui: mapped title="Wine WoW64 GUI test"`
  with a W4-attributed run label.
- W5 console has passed or the lead explicitly chooses to skip it as a
  WoW64 smoke; W5 success is recommended first because it exercises the same
  i386 module-load path without GUI variables.
- Low-address mappings and the new-WoW64 compat path hold under the real Wine
  loader; `wow64cpu.dll` must remain below 4 GiB.
- The known W4 Wayland/font closure is present (it is staged: compositor
  `300d7d1c...`, glibc runtime 9 files, Wine GUI runtime 27 files); keyboard/XKB
  data and audio/GL remain follow-ups, not first-window prerequisites.

Run W6 with a fresh copy of `build/wine-wow64/w6-gui-data-gpt.img` and the
official W6 launcher, using the same stable kernel, compositor and runtimes.
W6 expected markers:

1. `linux-wine-w6: launcher start mode=i386-gui prefix=/data/users/w3/wineprefixes/w6gui`
2. `linux-wine-w6: prefix-clean=1`
3. `linux-wine-w6: probe /data/tests/wine-gui-i386.exe bytes=3072 expected_bytes=3072`
4. `linux-wine-w6: probe mz=1`
5. `linux-wine-w6: wineboot --init exit status 0`
6. `linux-wine-w6: i386 GUI probe exit status 0`
7. The probe-written marker file
   `/data/users/w3/wine-gui-test.marker` containing `wine wow64 gui test PASS`
   (the launcher prints `linux-wine-w6: marker ... text="wine wow64 gui test PASS"`).
8. `linux-wine-w6: W6 GUI probe PASS marker=1`
9. Compositor marker `wayland-wine-gui: mapped title="Wine WoW64 GUI test"` with
   the W6 run/stage label explicitly identifying the **i386** probe. The title is
   shared with W4, so the W4 and W6 markers must not be conflated.

W6 does not require keyboard input for this first-window probe; full interactive
installer use still needs the XKB ruleset data and is a separate S2 concern.

## 7. Staged test plan

1. **Gate:** wait for the stable W3/W4 kernel and the W3 marker; do not start
   W5/W6 from this audit. Coordinate the QEMU slot with `w3-socket-node`.
2. **W3:** obtain `wine wow64 console test PASS`, `wineboot --init exit 0`, and
   no boot-event timeout. The current noexplorer W3 observation still fails
   `wineboot` with status 53.
3. **W4:** rerun the official W4 launcher/image; require
   `linux-wine-gui: W4 GUI probe exit 0` plus the compositor mapped marker.
4. **W5 (minimal WoW64 smoke):** fresh W5 image copy + official launcher; require
   the ten markers above, especially `wineboot --init exit status 0`,
   `wine wow64 console test PASS`, marker=1 and launcher exit 0.
5. **W6:** fresh W6 image copy + official W6 launcher; require the W6 marker,
   marker file and compositor mapped marker with i386/W6 attribution.
6. Only after W6, consider S2/SteamSetup; it remains separate and unsupported.

Verification artifacts added by this recheck:
`build/wine-wow64/w5-w6-recheck.sh` and
`build/wine-wow64/w5-w6-image-verification-recheck.log`.
