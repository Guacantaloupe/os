# W5 console noinf v2: copy x86_64 wow64 helpers into prefix (2026-12-25)

- Result: **built/statically verified offline; no QEMU started.**
- Test-only workaround; not baseline, not a Wine/OS fix, and not a W5/WoW64
  pass claim.
- v1 artifacts and the official W5 seed/image/launcher were not modified.

## Exact v1 blocker

From the debug noinf run serial
`build/qemu-x86-wayland-only-w5-noinf-console-debug.log`:

```text
0044:err:module:init_wow64 could not load L"C:\\windows\\system32\\wow64.dll", status c0000135
```

The failed prefix (read back offline) contained `.update-timestamp`, registry
files and `drive_c/windows/{system32,syswow64}` directories, but no fake DLLs.
`wine.inf` installation was skipped by the noinf workaround. The i386 ntdll's
`init_wow64` loads `C:\windows\system32\wow64.dll` via an **absolute** prefix
path. `find_builtin_without_file`/`WINEDLLDIR` fallback applies to relative
lookups, so setting `WINEDLLDIR0` alone cannot satisfy that absolute load.
The x86_64 `wow64` helper path also loads `wow64cpu.dll` and `wow64win.dll` from
the same prefix system32, so v2 copies all three.

## v2 behavior

Source/diff:

- Base: `tests/linux_wine_w5_console_launcher.c`
  (`8f5d9e05...`).
- Variant: `build/x86-wine-w5-console-noinf-v2/linux_wine_w5_console_launcher_noinf_v2.c`
  (`682a8dd0...`).
- Official-base→v2 diff:
  `launcher-source.diff` (`aefb08f2...`).
- v1→v2 diff: `v1-to-v2.diff` (`9dcf526a...`).

Retained v1 noinf behavior:

- `.update-timestamp=disable` seeded after clean-prefix check.
- `WINEBOOTSTRAPMODE=1`.
- `WINEDLLOVERRIDES=mscoree,mshtml,explorer.exe=`.
- Print nonzero `wineboot` status but continue to the i386 probe.

v2 additions:

- Set `WINEDLLDIR0=/data/system/wine/11.0/lib/wine` (relative builtin bootstrap
  fallback; belt-and-suspenders).
- After `wineboot --init`, if its status is 1 it continues (as v1). Then, before
  the probe, create the prefix system32 directory if needed and copy
  `wow64.dll`, `wow64cpu.dll`, `wow64win.dll` from
  `/data/system/wine/11.0/lib/wine/x86_64-windows/` into
  `/data/users/w3/wineprefixes/w5console/drive_c/windows/system32/`.
- If a copy fails, emit `FAILED stage=noinf-v2-helper-copy` and exit 7.
- This is a regular-file copy of full builtin x64 PE files (mode 0666), not a
  real `wine.inf` install or generated fake stubs.

New v2 serial markers:

```text
linux-wine-w5: test-only noinf v2: copied wow64.dll
linux-wine-w5: test-only noinf v2: copied wow64cpu.dll
linux-wine-w5: test-only noinf v2: copied wow64win.dll
linux-wine-w5: test-only noinf v2: x86_64 wow64 helpers copied to prefix system32
```

The W5 success requirements remain the real probe marker
`wine wow64 console test PASS`, `expected-console-marker=... marker=1`,
`i386 console probe exit status 0`, and `W5 console probe PASS marker=1`.

## Artifacts

Directory: `build/x86-wine-w5-console-noinf-v2/`

- Primary launcher: `wine-w5-console-launcher-noinf-v2.elf`, 807,280 bytes,
  SHA-256
  `a8026091ee62f4561858629b6f89b8398361e8c612e52fec603bd2dd770f07ab`.
- Debug launcher: `wine-w5-console-launcher-noinf-v2-debug.elf`, 807,216 bytes,
  SHA-256
  `072ff159a7883d4928d809c166e7e5d8a1d0fec0d65a3fcc31729ce1b3990bba`.
- Both are static x86-64 `ET_EXEC`, no `PT_INTERP`, no dynamic section.

Run image:

`build/w5-console-noinf-v2-run/w5-console-data-gpt-noinf-v2.img`
(806,371,840 bytes), SHA-256
`97eecbdeacd7ab667d426e2b61c8e01c39a0cec1a7d969bf01a1d57c8bbd1853`.
Generated from the verified W5 seed
`1e1cbe08a6f83270fa4bea1370393464f729890ef4a3fa5a2f4f9cd330c4fe26`;
its `/data` partition hash equals the seed. The canonical W5 image and
launcher `e136566a...` / `af97e452...` were not modified.

## Run instructions (only after the lead grants the QEMU slot)

Use the primary v2 launcher with the v2 fresh image, the stable post-W3 kernel,
`-WaylandOnly`, the known-good compositor, the glibc/Wine GUI runtime, and a
distinct label such as `w5-noinf-v2-console`. The complete command-shaped
manifest is in `build/w5-console-noinf-v2-run/RUN-MANIFEST-W5-NOINF-v2.txt`.
Do not use the official W5 launcher for this test. No QEMU was started here.

Residual risks: `wow64win.dll` imports x86_64 `win32u.dll`; if the next debug
error names that missing file, add it to the prefix system32 copy set. If the
loader rejects full builtin files as prefix native modules, the next fallback
is a test-only fake-stub/preinstalled prefix. Neither is claimed fixed.
