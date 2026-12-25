# W5/W6: 32-bit Windows/WoW64 requirements and readiness audit

> Status: **staged, not run** (2026-12-25). The wayland-gui Wine 11.0 package
> contains the i386 Windows PE module set and the new-WoW64 64-bit helpers, and
> the 32-bit console/GUI probes exist. **Both smokes are now staged**: a separate
> W5 console image/launcher and a W6 i386 GUI launcher over a clean copy of the
> W4 image. The i386 console and GUI probes and required modules were verified
> inside the final images. **No W5 or W6 run has been attempted under the OS**;
> W5/W6 remain unpassed; SteamSetup S2 is separate and unpassed.

This audit complements [wine-wow64.md](wine-wow64.md) (the pinned plan and
new-WoW64 host contract), [w3-wine-console.md](w3-wine-console.md) (the current
W3 blocker) and [w4-wine-wayland-gui.md](w4-wine-wayland-gui.md) (the W4 GUI
closure). It records what was verified statically and what still needs a stable
kernel and OS run; staging evidence is in
[20261225-staging.md](../evidence/w5-w6-wow64/20261225-staging.md).

## 1. Package module audit

Audited tree: the wayland-gui Wine 11.0 tree staged for W4/S2
(`/system/wine/11.0` in `build/wine-gui-data/rootfs` and
`build/wine-steam-setup-data/rootfs`), from package SHA-256
`427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431`.

| Directory | Contents |
| --- | --- |
| `lib/wine/i386-windows/` | **599** DLLs; 32-bit Windows PE modules |
| `lib/wine/x86_64-windows/` | **602** DLLs; 64-bit Windows PE modules including the new-WoW64 helpers |
| `lib/wine/x86_64-unix/` | **26** `.so` Unix host modules |
| `lib/wine/i386-unix/` | **absent** (correct for new WoW64; no 32-bit Unix/glibc libraries) |

`bin/wine` is the x86-64 Unix loader. The package has no 32-bit Linux ELF
loader and no `i386-unix` tree. The 32-bit Windows code runs inside the 64-bit
Wine process through the new-WoW64 compat-mode path, not through a 32-bit Linux
personality.

### 1.1 Modules needed by W5 (32-bit console)

The unmodified probe `build/win32-wine-tests/wine-console-i386.exe` (2,560
bytes, SHA-256 `F53B7CD4FE23AC9F0A51393F192A274F9FB6EF0CE784881881802758EDF45622`)
is PE32 i386, console subsystem, and imports only:

```text
KERNEL32.dll: ExitProcess, GetStdHandle, WriteFile
```

The i386 module load chain required for that probe is:

- `i386-windows/kernel32.dll` (557,056 bytes, SHA-256
  `e5777b661c3448acd531c622a36e193b312cf331bd06dee87ee739771450a2d1`),
  imports `kernelbase.dll` and `ntdll.dll`;
- `i386-windows/kernelbase.dll` (1,454,080 bytes, SHA-256
  `30df0b8fe8f278c6509273578b56fdabafea1f30ef1de7be0627a1eb8decc98b`),
  imports `ntdll.dll`;
- `i386-windows/ntdll.dll` (872,448 bytes, SHA-256
  `19088f354ca7c850a37a72803910a405f7c8350c5fc7f87e5efed3d839479b02`).

No CRT probe modules are required for this smoke; the package also contains
`msvcrt.dll` and `ucrtbase.dll` under `i386-windows`.

### 1.2 Modules needed for W6 (32-bit GUI)

`build/win32-wine-tests/wine-gui-i386.exe` (3,072 bytes, SHA-256
`25C926D3917788D480367738A8238CE6A86E998D4A37EBCB200010A0B67E0D6D`) imports
KERNEL32.dll and USER32.dll. The i386 GUI dependency chain is much larger than
the console chain: the i386 modules report imports including
`user32.dll`, `gdi32.dll`, `win32u.dll`, `advapi32.dll`, `combase.dll`,
`imm32.dll`, `sechost.dll`, `ucrtbase.dll`, `kernel32.dll`, `kernelbase.dll`
and `ntdll.dll`. The present i386 hash examples are:

- `user32.dll` 2,080,768 bytes, SHA-256
  `9bff2d150b0cf95c86d93aed3ced3767f9bac6d87f70a5f1d849d45a034c9607`;
- `gdi32.dll` 602,112 bytes, SHA-256
  `eade3c21e598415199e1542eb755622e295df1781fd07d5a7dcbda03fd995425`;
- `win32u.dll` 368,640 bytes, SHA-256
  `1f23bc4c5ccde1fd9f16a535b290e1162cddb74e2baadb2d3651e056cdd38579`.

All 599 i386 DLLs are installed. Selection by imports is a runtime question, not
a packaging gap.

### 1.3 New-WoW64 helpers are AMD64 modules, not i386

The new-WoW64 CPU/win helpers are in the **x86_64-windows** tree, despite being
part of the 32-bit support path:

| Module | Bytes | SHA-256 | PE machine |
| --- | --- | --- | --- |
| `x86_64-windows/wow64.dll` | 167,936 | `2b2868b249b83005a737e157fbe38cc588371f91e4f9b9edd613f9740dcdb533` | AMD64 |
| `x86_64-windows/wow64cpu.dll` | 28,672 | `ced6a953ee6c66a3476cfbc5ce3e1384910bee58c9d66ca04e2cad58d733ae0a` | AMD64 |
| `x86_64-windows/wow64win.dll` | 364,544 | `1a1e873b68f2eff8ddf0b4c1312ec33caba503daeffb557a4bd9ca43e8f567a3` | AMD64 |

`wow64cpu.dll` is linked with image base `0x7a400000` below 4 GiB
(`dlls/wow64cpu/Makefile.in`: `-Wl,--image-base,0x7a400000`) and
`BTCpuProcessInit` refuses to run if the image is above 4 GiB. The OS therefore
must place this **64-bit** helper below 4 GiB, while the i386 PE modules are
also low-mapped. The current package contains these modules; no additional
32-bit Unix library closure is needed.

`dlls/ntdll/unix/loader.c`'s `load_wow64_ntdll()` selects the i386 ntdll from
the `syswow64` directory for a 32-bit main image. The package's i386-windows
tree supplies that module set; the Wine prefix/host must present it through
Wine's normal builtin-module loading.

## 2. W5/W6 staging prepared

Both smoke harnesses are now staged; **neither has been run**. The existing
W3/W4/S2 artifacts were not changed.

### 2.1 W5 console staging

- Image: `build/wine-wow64/w5-console-data-gpt.img` (806,371,840 bytes,
  SHA-256 `e136566aa827da634faeaa8955212b86e09ac6ca6e9173ae6c4f01e9844ab1f8`),
  built by `scripts/stage-wine-w5-console-data.py` from the wayland-gui package
  and DejaVu/fontconfig.
- It contains `/tests/wine-console-i386.exe` (the pinned 2,560-byte probe,
  SHA-256 `f53b7cd4fe23ac9f0a51393f192a274f9fb6ef0ce784881881802758edf45622`),
  its checksum sidecar, and an empty 0700 prefix
  `/data/users/w3/wineprefixes/w5console`.
- Launcher: `build/x86-wine-w5-console/wine-w5-console-launcher.elf`, static
  glibc 2.39 x86-64 ET_EXEC, SHA-256
  `af97e4524d3c27d12551215e363fbd22ade051b548358ef35ca6984e968c1281`.
  It runs `wineboot --init`, then
  `/data/system/wine/11.0/bin/wine /data/tests/wine-console-i386.exe` in the
  clean prefix, captures the probe stdout/stderr to
  `/data/users/w3/w5-console-probe.log`, re-emits it on the serial console, and
  requires both exit status 0 and the exact marker
  `wine wow64 console test PASS` before printing
  `linux-wine-w5: W5 console probe PASS marker=1`. The expected marker and the
  explicit command path are also in the launcher manifest.
- The console test needs no Wayland window; the launcher still waits briefly for
  `/os-wayland-0` and sets the same Wayland/font environment as W4 so the
  wayland-gui package is exercised under the known composition environment.

### 2.2 W6 GUI staging

- Image: `build/wine-wow64/w6-gui-data-gpt.img` — a byte-for-byte copy of the
  pristine W4 run3 image (SHA-256
  `34c4f3b173a27bdb626c29a6eec1250f3fc4f8f856de5714b3c0b0bd0618faa5`). It
  contains `/tests/wine-gui-i386.exe`; the W4 run3 image itself was not changed.
- Launcher: `build/x86-wine-w6-gui/wine-w6-gui-launcher.elf`, static glibc 2.39
  x86-64 ET_EXEC, SHA-256
  `2118093a5856b945ad41dc0ea871b46257a8b73d13d9e8dddea068c3e413b8cf`.
  It creates and checks a clean prefix
  `/data/users/w3/wineprefixes/w6gui`, runs `wineboot --init`, then
  `/data/system/wine/11.0/bin/wine /data/tests/wine-gui-i386.exe` through the
  known-good Wayland closure (`build/wine-gui-runtime`) and font config. It
  requires exit status 0 and the marker file
  `/data/users/w3/wine-gui-test.marker` = `wine wow64 gui test PASS`, then
  prints `linux-wine-w6: W6 GUI probe PASS marker=1`.
- The known-good compositor
  `build/chrome-desktop/os-wayland-framebuffer-demo.elf` (SHA-256
  `300d7d1c4544d12d1647772d83ae725bedce0d4ee032be49db802b64f414ea5d`) is
  used. Its marker title `Wine WoW64 GUI test` is shared by the i386 and x86_64
  probes; the W6 launcher/run label must attribute that marker to the i386 run.
  No compositor change was needed. The W4 launcher remains x86_64-specific and
  was not reused as W6 evidence.

### 2.3 Inside-image verification and host evidence

From the final images, read back with `debugfs` on the extracted data partition:

- W5 `/tests/wine-console-i386.exe`: size 2,560, SHA-256 matches the pin above —
  PASS; `w5console` prefix empty (`.`/`..` only, mode 0700).
- W6 `/tests/wine-gui-i386.exe`: size 3,072, SHA-256
  `25c926d3917788d480367738a8238ce6a86e998d4a37ebcb200010a0b67e0d6d` — PASS;
  the image has only the pre-existing `w4gui` prefix; W6's `w6gui` prefix is
  created by its launcher.
- W5 image module hashes match the audit for i386 `ntdll`, `kernel32`,
  `kernelbase`, `user32`, `gdi32`, `win32u` and AMD64 `wow64`, `wow64cpu`,
  `wow64win`. Log:
  `build/wine-wow64/w5-w6-image-verification.log` (SHA-256
  `cab2e7c92ff05660457dd1eeb0ef834f9dbaf6b7b55be7aa7c5a2c04c07ae900`).

Host evidence remains W0/W0b-only and is not wayland-gui OS evidence: the
console-only WSL2 smoke ran the i386 console probe successfully, while the W4
host smoke only ran the x86_64 GUI probe. No W5/W6 host run of the
wayland-gui package was performed.

## 3. Current kernel compat32 evidence

The current working-tree kernel (used by the latest compat32/mmap probe) prints
these boot-selftest PASS markers in
`build/qemu-x86-wayland-only-mmap-high-probe1.log` (SHA-256
`e1ab02008766e92cac9c1e7c71f3ff739666168b046bc4790839945cae37367f`):

```text
compat32: 32-bit ring3 entry/int0x80/iret PASS
compat32: set_thread_area/get_thread_area FS TLS PASS
compat32: LDT modify_ldt int 0x80 from CS=0x33 PASS
compat32: CS=0x23 exception to 64-bit rt_sigframe/rt_sigreturn PASS
```

The implementation is present in `kernel/src/arch/x86_64/x86_compat.c`,
`x86_ldt.c`, `x86_wow64_compat_selftest.c`, the signal entry paths and
`syscall.c`'s `modify_ldt`/compat dispatch. The ESP for that run carries kernel
`00510FD232ADED0F5A73A3009DB4EBEB6AC5BA2653BCA70E9D582DDB37DB4EF9`; this is
the directory-fd SCM kernel with the still-open high-address mmap issue, not a
W5 kernel. These selftests are **not** W5/W6 acceptance: they exercise synthetic
ring-3 code, TLS, LDT and a signal frame, not Wine's 32-bit PE
loader/`wow64cpu`.

The same log also shows an unrelated boot selftest user fault for
`driver-portio-deny-selftest`; it is not a compat32 result and does not change
the PASS markers above.

## 4. Expected blockers for W5/W6

1. **Shared W3/W4 kernel blocker first.** The latest W3 attempts reach the Wine
   server/prefix but are still blocked by high-address fixed mmap/preloader
   layout (`hint=7ffffe7f0000` above the current `LINUX_MMAP_TOP`), which causes
   `could not load kernel32.dll` on the candidate directory-fd kernel. The
   directory-fd `SCM_RIGHTS` probe itself passes; a single stable kernel that
   combines symlink, directory-fd SCM and the mmap fix is not yet confirmed.
   W5 and W6 need that same Wine startup path before their own 32-bit work can
   be observed.
2. **Real new-WoW64 execution has not been tested.** Ring-3 compat entry/int
   0x80/TLS/LDT/signal selftests pass, but there is no Wine i386 PE run under
   the OS. The likely sensitive areas are the `wow64cpu`/`wow64win` far-transfer
   and thunk paths, compat exception/signal delivery from arbitrary 32-bit code,
   x87/SSE/XSAVE context across transitions, and TEB FS/GS semantics under
   real Wine use. These can still reveal kernel bugs that the synthetic tests
   do not hit.
3. **Low-address placement.** `wow64cpu.dll` is a 64-bit PE module linked at
   `0x7a400000` and rejects execution above 4 GiB; i386 PE modules also map in
   the low 32-bit range. The OS mmap/loader work must preserve that layout.
   W3/W4 logs already show high-address mapping failures; this is a loader
   prerequisite, not just an i386-module packaging issue.
4. **Staging exists, OS evidence does not.** The W5 image/launcher and W6
   launcher are built and verified statically, but no QEMU run has used them.
   The W0 i386 console host smoke used the console-only package; the W4 host
   smoke only ran the x86_64 GUI probe. There is no W5/W6 OS marker yet.
5. **GUI-specific limits remain** for W6/S2: the Wayland driver is x86-64 Unix
   code cooperating with the i386 Win32 DLLs; keyboard input still lacks the
   XKB ruleset data in the OS, and fonts/audio/GL are limited exactly as in
   [w4-wine-wayland-gui.md](w4-wine-wayland-gui.md). W6's first-window check
   should not require keyboard input, but full installer interaction does.
6. **No 32-bit Linux support is intended.** The package intentionally has no
   `i386-unix`; the required work is the x86-64 process's compat-mode interface
   plus low mappings. If a real 32-bit Linux ELF/glibc requirement appears, the
   pinned new-WoW64 route has failed and that must be reported rather than
   assumed away.

## 5. Readiness summary

| Item | Status |
| --- | --- |
| i386 PE module set in wayland-gui package | present (599 DLLs) |
| AMD64 new-WoW64 helper modules | present (`wow64`, `wow64cpu`, `wow64win`) |
| i386 console probe | built, pinned; verified inside the W5 image |
| i386 GUI probe | built, pinned; already in the W4/W6 data image |
| W5 console smoke image/launcher | prepared (`w5-console-data-gpt.img` / `wine-w5-console-launcher.elf`) |
| W6 GUI launcher/image | prepared (`wine-w6-gui-launcher.elf` over a clean W4-image copy) |
| Kernel compat32 synthetic selftests | PASS markers in current probe log |
| Stable kernel combining symlink + dirfd SCM + mmap fix | not yet |
| W5/W6 OS execution | not attempted; no claim |

## 6. Prepared OS commands (not run)

Use the stable kernel that follows W3/W4; do not use the `0A60` kernel. Use a
fresh copy of each data image per attempt (QEMU mounts it read-write). The
known-good compositor avoids the stale-decoration runner failure and supplies
`/os-wayland-0`.

W5 console:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 300 -PostPassSeconds 2 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage <stable-kernel> `
  -CompositorImage build/chrome-desktop/os-wayland-framebuffer-demo.elf `
  -LinuxSmokeImage build/x86-wine-w5-console/wine-w5-console-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -WineGuiRuntimeDirectory build/wine-gui-runtime `
  -DataDisk build/wine-wow64/w5-console-data-gpt.img `
  -MemoryMiB 2048 -StageLabel w5-wow64-console
```

W6 GUI:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 `
  -WaylandOnly -WaitSeconds 300 -PostPassSeconds 2 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage <stable-kernel> `
  -CompositorImage build/chrome-desktop/os-wayland-framebuffer-demo.elf `
  -LinuxSmokeImage build/x86-wine-w6-gui/wine-w6-gui-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -WineGuiRuntimeDirectory build/wine-gui-runtime `
  -DataDisk build/wine-wow64/w6-gui-data-gpt.img `
  -MemoryMiB 2048 -StageLabel w6-wow64-gui
```

W5 requires `wine wow64 console test PASS` and
`linux-wine-w5: W5 console probe PASS marker=1`. W6 requires the marker file
`wine-gui-test.marker`, `linux-wine-w6: W6 GUI probe PASS marker=1`, and the
compositor `wayland-wine-gui: mapped title="Wine WoW64 GUI test"` marker with
the W6 stage label identifying the i386 probe. W4 must be rerun and pass first.

## 7. Next steps

1. Wait for the stable mmap/address-layout kernel, rerun W4 first, and require
   `linux-wine-gui: W4 GUI probe exit 0` plus the compositor mapped marker.
2. Run W5 with the clean `w5-console-data-gpt.img` and
   `wine-w5-console-launcher.elf` after W4's Wine startup path is stable; require
   both the exact `wine wow64 console test PASS` marker and
   `linux-wine-w5: W5 console probe PASS marker=1`.
3. Run W6 with the clean `w6-gui-data-gpt.img` and
   `wine-w6-gui-launcher.elf`; require the launcher's W6 marker, the marker file,
   and the compositor `wayland-wine-gui: mapped` marker, with the run label
   identifying the i386 probe. Then attempt S2.
4. Re-run the same Wayland closure/fonts and keep optional features disabled;
   none of the i386 modules change the external DSO closure.

## 8. Files added for this staging

- `scripts/stage-wine-w5-console-data.py` — W5 console data image staging.
- `scripts/build-linux-wine-w5-launcher.ps1` — W5 launcher build.
- `scripts/build-linux-wine-w6-launcher.ps1` — W6 launcher build.
- `tests/linux_wine_w5_console_launcher.c` — W5 console launcher source.
- `tests/linux_wine_w6_gui_launcher.c` — W6 GUI launcher source.
- `build/wine-wow64/w5-console-data-gpt.img` and its manifest/seed.
- `build/wine-wow64/w6-gui-data-gpt.img` — pristine W4 run3 image copy for W6.
- `build/x86-wine-w5-console/wine-w5-console-launcher.elf` and its manifest.
- `build/x86-wine-w6-gui/wine-w6-gui-launcher.elf` and its manifest.
- `build/wine-wow64/w5-w6-image-verification.log`.
- `docs/evidence/w5-w6-wow64/20261225-audit.md` and
  `docs/evidence/w5-w6-wow64/20261225-staging.md`.
