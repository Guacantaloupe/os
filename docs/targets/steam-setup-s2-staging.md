# SteamSetup S2 staging (separate from W4)

> Status: **staged, not executed** (2026-12-25). A separate S2 data image, two
> clean per-mode prefixes and normal/silent launchers are ready. The original
> `SteamSetup.exe` SHA-256 was verified by reading the file back out of the
> final data image. **No QEMU/OS execution of SteamSetup has been performed**,
> no host execution or unpacking was used, and S2 is not passed. The W4 GUI
> path is still blocked by the current kernel/Wine protocol issues.

This staging is for the exact target in [steam-setup.md](steam-setup.md) and
uses the Wine 11.0 GUI closure from
[w4-wine-wayland-gui.md](w4-wine-wayland-gui.md). Supporting evidence is in
[20261225-staging.md](../evidence/steam-setup-s2/20261225-staging.md).

## 1. Input

- Source: `C:\Users\scree\Downloads\SteamSetup.exe`.
- Bytes: **2,380,800**.
- SHA-256: `7d3654531c32d941b8cae81c4137fc542172bfa9635f169cb392f245a0a12bcb`
  (matches the `7D365453…` target in [steam-setup.md](steam-setup.md)).
- The staging script refuses to proceed if either the size or SHA-256 differs.
- The file is copied byte-for-byte. It is not unpacked, rewritten, patched or
  executed by this staging.

## 2. Separate S2 data image

Image: `build/wine-wow64/steam-setup-s2-data-gpt.img`
(806,371,840 bytes, SHA-256
`5c6b9a2033b305cbd87c3dccfab3378cc592df872a47555c01586ea5d350a4dd`), built by
`scripts/stage-wine-steam-setup-data.py` from the same wayland-gui Wine package
and DejaVu/fontconfig closure as W4.

It contains:

- `/system/wine/11.0` — the wayland-gui Wine 11.0 tree (package SHA-256
  `427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431`).
- `/system/fontconfig/fonts.conf` and `/share/fonts/dejavu` — DejaVu fonts.
- `/tests/SteamSetup.exe` — the exact original installer.
- `/tests/SteamSetup.exe.sha256` — a sidecar checksum file.
- **Empty** 0700 prefix directories:
  - `/data/users/w3/wineprefixes/w7steam-normal`
  - `/data/users/w3/wineprefixes/w7steam-silent`

The manifest is `build/wine-wow64/steam-setup-s2-data-manifest.txt` (3,686
entries). The image is separate from and does not overwrite the W4 images
`w4-gui-data-gpt.img`, `w4-gui-data-gpt-run2.img` or `w4-gui-data-gpt-run3.img`.

### Windows-visible path

Wine's `Z:` drive maps to `/`, so the Windows path used by the launcher is:

```text
Z:\data\tests\SteamSetup.exe
```

`Z:` is created by `wineboot --init` in the clean prefix. The Linux path
`/data/tests/SteamSetup.exe` is the same byte-exact file. The launcher checks
that the file is 2,380,800 bytes and starts with `MZ` before starting Wine.

## 3. Launchers

Both are static glibc 2.39 x86-64 ET_EXEC images (no `PT_INTERP`) built from
`tests/linux_wine_steam_setup_launcher.c` by
`scripts/build-linux-wine-steam-launcher.ps1`:

| Mode | Boot module image | SHA-256 | Prefix |
| --- | --- | --- | --- |
| normal (no installer arguments) | `build/x86-wine-steam-setup/wine-steam-setup-normal.elf` | `519a13693968e4dc95d41a4165ff52488c0167732594e454e429b10d7aedc985` | `/data/users/w3/wineprefixes/w7steam-normal` |
| `/S` silent | `build/x86-wine-steam-setup/wine-steam-setup-silent.elf` | `6a33e8d3dfa3d3643ec7005e3b5b5dab60d463c4d34be064802b09f471277ba3` | `/data/users/w3/wineprefixes/w7steam-silent` |

Both launchers:

- wait briefly for `/os-wayland-0`;
- refuse to continue unless their prefix directory is empty
  (`prefix-clean=?`, FAILED `stage=prefix-not-clean`);
- set `WINEARCH=wow64`, `WINEPREFIX`, `WINESERVER`, `WINEDLLPATH`,
  `WINEDLLOVERRIDES=mscoree,mshtml=`, `TMPDIR/TMP/TEMP`, `XDG_RUNTIME_DIR`,
  `WAYLAND_DISPLAY=/os-wayland-0`, `FONTCONFIG_FILE`, and unset `DISPLAY`;
- run `wineboot --init` and require exit status 0;
- launch Wine with `Z:\data\tests\SteamSetup.exe` (normal) or
  `Z:\data\tests\SteamSetup.exe /S` (silent);
- print stable `linux-wine-steam:` markers to the OS serial console.

They do not add `/QUICK`, `/D=` or `/LANGUAGE=`. They do not use host-side
NSIS extraction or copy payload files into place.

The existing W4 launcher (`build/x86-wine-gui-probe/wine-gui-launcher.elf`,
SHA-256 `df6da63e…`) and its manifest were not modified.

## 4. Inside-image hash verification

The final GPT data partition (1 MiB offset, 768 MiB length) was read with
`debugfs` in an isolated glibc-2.39 Linux verifier; `debugfs -R "dump
/tests/SteamSetup.exe"` extracted the file from the actual image and:

- inode `/tests/SteamSetup.exe`: regular file, size 2,380,800;
- extracted SHA-256:
  `7d3654531c32d941b8cae81c4137fc542172bfa9635f169cb392f245a0a12bcb`
  — **PASS**;
- both `/users/w3/wineprefixes/w7steam-*` directories are empty (`.`/`..`
  only), mode 0700.

The verification log is
`build/wine-wow64/steam-setup-s2-image-verification.log` (SHA-256
`b0f771b5d219386609f4679ebcee4463afc5b8a77906a0168ca43f0424f56b21`).

## 5. Commands used

Build launchers (Windows host):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-linux-wine-steam-launcher.ps1 `
  -OutputDirectory build/x86-wine-steam-setup
```

Stage the separate image (Windows host, no execution/unpacking):

```powershell
python scripts/stage-wine-steam-setup-data.py `
  --package build/wine-wow64/wine-11.0-wow64-wayland-gui.tar.gz `
  --fonts-directory build/wine-gui-runtime/fonts `
  --fontconfig config/wine-gui-fonts.conf `
  --steam-setup C:\Users\scree\Downloads\SteamSetup.exe `
  --staging-directory build/wine-steam-setup-data `
  --manifest build/wine-wow64/steam-setup-s2-data-manifest.txt `
  --seed build/wine-wow64/steam-setup-s2-data-seed.img `
  --output build/wine-wow64/steam-setup-s2-data-gpt.img `
  --size-mib 768 --keep-seed
```

The inside-image read-back was performed with `debugfs` on a copy of the data
partition (1 MiB skip, 768 MiB count); the exact log and commands are in the
evidence record.

## 6. OS acceptance plan — not executed

Before any S2 attempt, the W4 x86-64 GUI window must be observed with the
compositor marker and marker file. S2 is a 32-bit NSIS installer, so it also
depends on the OS 32-bit WoW64 path (W5/W6) and the current compat32 work; the
module/readiness audit is in [w5-w6-wow64-requirements.md](w5-w6-wow64-requirements.md).

### 6.1 Normal-mode first-window attempt

Use a fresh copy of the pristine S2 data image, the normal launcher,
`-WaylandOnly` with the known-good compositor
`build/chrome-desktop/os-wayland-framebuffer-demo.elf`
(`300d7d1c…`), the kernel that has passed W4, `wine-gui-runtime` and the
glibc runtime. Wait for the serial markers:

```text
linux-wine-steam: launcher start mode=normal prefix=...
linux-wine-steam: prefix-clean=1
linux-wine-steam: exe /data/tests/SteamSetup.exe bytes=2380800 expected_bytes=2380800 windows_path=Z:\data\tests\SteamSetup.exe
linux-wine-steam: running wineboot --init: ...
linux-wine-steam: wineboot --init exit status 0
linux-wine-steam: running SteamSetup normal (first-window mode): ...
```

The normal installer intentionally stays open; the launcher waits for it. The
first-window claim requires a **QMP screendump** while it is open and visual
verification that the Welcome page (`Welcome to Steam Setup`) is present, not
merely an outer frame, an NSIS error MessageBox, or a process. The current
`run-wayland-qemu.ps1` consumes QMP for its own polling and has no
SteamSetup-specific screendump step; a focused QMP capture (or a small runner
addition) is still needed before this claim. Control-text extraction (e.g., a
32-bit Win32 window/control enumerator reading the `#32770` owner and its
nsDialogs child via `GetWindowTextW`, or an OCR check of the screendump) is also
not implemented in this slice. Do not count process existence or a non-empty
frame as first-window success.

### 6.2 Silent `/S` attempt

Use a fresh copy of the pristine S2 image, the silent launcher, the known-good
compositor and a wait long enough for `wineboot --init` plus the installer. The
launcher prints the installer exit status, the per-candidate install-directory
markers, and a final silent-attempt marker. Required acceptance checks beyond
the launcher's file-presence marker:

- installer process exits 0 (launcher marker) and the NSIS install section runs;
- installed files: `Steam.exe`, `uninstall.exe`, `bin/SteamService.exe`, and 30
  `public/steambootstrapper_*.txt` files under `C:\Program Files\Steam` or
  `C:\Program Files (x86)\Steam` (the launcher checks both candidate paths and
  reports `public_texts=<n>`);
- `bin\steamservice.exe /Install` child invocation and its result (the
  installer does not check that result; it must be recorded separately);
- registry side effects under `HKLM\Software\Valve\Steam` and
  `HKCU\Software\Valve\Steam` (including WOW64 view semantics);
- Desktop/Start Menu shortcut and support `.url` creation;
- uninstaller behavior in a separate run.

The launcher's file-side-effect marker is necessary but **not sufficient** for
S2. Registry, shortcut, service and uninstaller evidence are not yet
implemented as checks.

## 7. Current blockers

- **No stable mmap-fix kernel yet.** W3/W4 currently stop at directory-fd
  `SCM_RIGHTS` forwarding on the last stable symlink kernel; the candidate
  directory-fd kernel (`00510FD2…`) has a high-address mmap/address-layout
  regression. `compat32-kernel` is fixing that. No S2 attempt can be run until
  W4 succeeds.
- **32-bit WoW64 dependency.** SteamSetup is i386; the OS W5/W6 32-bit path
  (compat32 entry, LDT, compat signal frames, WoW64 CPU) is not yet verified.
  The 32-bit installer may expose additional blockers after W4.
- **First-window acceptance tooling.** QMP screendump/control-text steps for
  this run are not integrated; no visual S2 evidence exists.
- **Silent-install acceptance tooling.** Registry/shortcut/service/uninstaller
  checks are documented but not implemented in the launcher; `WINE`'s xkb
  keyboard data and optional audio/GL remain unstaged/disabled as in W4.
- No SteamSetup code has been executed under the OS or on the host. S2 remains
  unpassed and no support-matrix entry is justified.

## 8. Files

- `scripts/stage-wine-steam-setup-data.py` — separate S2 image staging.
- `scripts/build-linux-wine-steam-launcher.ps1` —
  normal/silent launcher builds.
- `tests/linux_wine_steam_setup_launcher.c` — launcher source.
- `docs/evidence/steam-setup-s2/20261225-staging.md` — staging evidence.
- `build/wine-wow64/steam-setup-s2-data-gpt.img`,
  `steam-setup-s2-data-manifest.txt`, `steam-setup-s2-data-seed.img`,
  `steam-setup-s2-image-verification.log`.
- `build/x86-wine-steam-setup/` — both launchers and their manifest.
