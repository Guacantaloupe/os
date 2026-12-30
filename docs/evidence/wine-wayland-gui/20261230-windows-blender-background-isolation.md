# Background/version comparison and next isolation matrix

Status: **offline analysis and host/data-volume preparation only; no QEMU
started.** Start menu, Krita, VLC, language/input-method files were not
touched; no git commit.

## 1. Background run and version run are the same stall point

Background run: `build/windows-blender-exe-qemu-20261230T181801Z/`
Version run: `build/windows-blender-exe-qemu-20261230T171550Z/`

| Evidence | background | version |
|---|---|---|
| `loaddll:build_module` count | 104 | 104 |
| last completed module | `usd_ms.dll` | `usd_ms.dll` |
| OpenAL32 | create_file + get_handle_fd + create_mapping; **no** loaddll | same |
| Blender banner/version | none | none |
| `WINE_BLENDER_BG/MIN` marker | none | none |
| samples | 43 | 53 |
| threadpool retirements | 1 | 1 |
| user PC in samples | `linux-fork` at `0x1000effa7` | same |
| explorer process | absent | absent |

The background serial **does** contain the OpenAL32 create_mapping sequence;
it has no OpenAL32 loaddll completion. The lead's "no mapping" observation is
therefore not quite right, but the important point is the same: both runs stop
before an OpenAL32 loaddll completion.

The background QMP snapshot has only CPU0 kernel registers; the 500 samples
nonetheless show the client at `0x1000effa7` repeatedly. The QMP moment was
idle/kernel, so it did not capture the user PC; this does not distinguish the
runs.

## 2. Correction: the PC is raw input, not DComposition

The earlier interpretation that `0x1000effa7` was a DComposition stub was
incorrect. Using the exact overlay library
`build/wine-wayland-gl-overlay/x86_64-unix/win32u.so`:

- `0x1000effa7` with the known `0x100000000` base is offset `0xeffa7`.
- The function at `0xeffa0` is the static Wine `enumerate_devices()` helper
  from `dlls/win32u/rawinput.c` (Wine 11.0 source).
- The code copies `0x84` bytes from `.rodata` at `0x17cd80`, which is the
  UTF-16 registry path
  `\Registry\Machine\System\CurrentControlSet\Control\DeviceClasses\`.
- `enumerate_devices()` scans the mouse/keyboard/HID `DeviceClasses` keys and
  is called by `rawinput_update_device_list()`, reached from the
  `NtUserGetRawInputDeviceList`/raw-input APIs.
- The `NtDComposition*` strings are in the syscall-name table at `.rodata`
  offset `0x16dfd6` (e.g. `NtDCompositionReferenceSharedResourceOnDwmChannel`);
  no sample PC and no trace in either run points to that table/path.

So the stall is in **Wine raw-input device enumeration**, not DComposition.
The DComposition hypothesis is withdrawn. The samples only give the function
entry PC; they do not show which Blender/Windows API call is invoking raw input
or whether it is a separate thread from the OpenAL32 loader. The `+rawinput`
profile will answer the former.

This also explains why the PC is a function prologue: the helper is being
entered repeatedly/being observed at entry; whether it is slow registry
enumeration, a caller loop, or a loader interaction is still open.

## 3. What is ruled in/out

- No wineserver async spin: QMP snapshots are kernel/HLT and no
  `0x23be0` server PC was observed.
- No WGL/EGL trace: Blender never reaches `wgl:egl_init`; the prior WGL probe
  pass is not invalidated, but Blender's GL path has not been reached.
- Both runs lacked an `explorer.exe` process. The passing WGL run had
  `explorer.exe /desktop` as a child, so the desktop/explorer difference is a
  real variable to test.
- Both runs mapped OpenAL32 but did not complete its load. The background run
  is not an OpenAL32-free control.
- XKB is now installed and both background/GUI probes are installed; XKB is no
  longer a confound for the next runs.

## 4. Prepared isolation profiles and prestart ESP

Existing background/version/gui profiles, XKB and probes remain installed.
New profiles staged in the volume (active remains
`prewarmed-no-winedevice-wgl-blender-background`):

| profile | mode | variable | ESP |
|---|---|---|---|
| `prewarmed-no-winedevice-wgl-blender-background-noopenal` | background | `openal32.dll=d` | current `windows-blender-exe-diag-esp` |
| `prewarmed-no-winedevice-wgl-blender-version-noopenal` | version | `openal32.dll=d` | current |
| `prewarmed-no-winedevice-wgl-blender-background-rawinput` | background | `WINEDEBUG=+rawinput` | current |
| `prewarmed-no-winedevice-wgl-blender-background-explorer` | background | `PRESTART=explorer` | new `windows-blender-prestart-diag-esp` |
| `prewarmed-no-winedevice-wgl-blender-background-wineboot` | background | `PRESTART=wineboot` | new prestart ESP |
| `prewarmed-no-winedevice-wgl-blender-version-explorer` | version | `PRESTART=explorer` | new prestart ESP |

New prestart launcher/ESP:

- Source: `tests/linux_wine_blender_prestart_diag.c`
- Builder: `scripts/build-linux-wine-blender-prestart-diag-launcher.ps1`
- ELF: `build/x86-wine-blender-prestart-diag-launcher/wine-blender-prestart-launcher.elf`
  - SHA-256 `6595bd74d196da2f34552fb2726f879d54e8b1a1a363dac573ff72bec0c2be8a`
- ESP: `build/windows-blender-prestart-diag-esp`
  - `linux-smoke.elf` SHA-256 `6595bd74...c2be8a`
  - Limine BLAKE2b-512
    `07a1a7400cccd537aad2d445e9eb01093a0f76d5b3c4bcaa28ae37d4a2cfaaab2e7f55de16701de810f0e172be6c4ebc1fbb0af07f6348868e1868934fd3a6ab`
  - Limine config SHA-256 `5ccee578603e12e5d77e67dd8cc41e6888b879f544713e992e2644d58972f25c`
  - kernel/AHCI unchanged: `a11c8245...f24ba` / `7ed2a6aa...9bc58`
  - manifest: `build/windows-blender-prestart-diag-esp.manifest.txt`
- New launcher config key: `PRESTART=none|explorer|wineboot` (default none).
  `explorer` starts `wine explorer.exe /desktop` and waits 8 s before Blender;
  `wineboot` runs `wineboot --init` before Blender. All final markers remain the
  same `WINE_BLENDER_MIN/BG/GUI PASS|FAILED`.

`build/windows-blender-exe-diag-esp` remains the no-prestart ESP and is kept
for A/B rollback. WGL probe ESP/runner and data-volume XKB/probes are untouched;
the base profile `prewarmed-no-menubuilder-trace` is selectable.

## 5. Recommended order (no QEMU started here)

1. **Raw-input trace first** (no behavior change):
   `prewarmed-no-winedevice-wgl-blender-background-rawinput` + current ESP.
   Expected to show `rawinput` traces and, if the stall remains, the same
   `enumerate_devices` PC with no `WINE_BLENDER_BG`.
2. **OpenAL32 elimination**:
   `...-background-noopenal` + current ESP. If the stall remains, OpenAL32 is
   not the gate; if it passes, OpenAL32/loader interaction is the cause.
3. **Explorer/desktop**:
   `...-background-explorer` + new prestart ESP. Look for
   `prestart explorer pid=`/`explorer.exe` in the serial and a marker; if it
   passes, the missing explorer/desktop was the blocker.
4. **Wineboot** if explorer alone is insufficient:
   `...-background-wineboot` + new prestart ESP.
5. **Version/explorer control**:
   `...-version-explorer` + new prestart ESP.
6. The existing WGL probe run remains the OpenGL/`+wgl` reference; no WGL
   failure has reappeared, and no new GL probe ESP is prepared.

Expected final markers for every functional test remain
`WINE_BLENDER_BG PASS/FAILED` (or `MIN`/`GUI` for the control). A stall should
again be classified by the last `loaddll`, the PC (`0x1000effa7`), and any
`rawinput` trace; do not call it DComposition without a new PC evidence.

## 6. Commands for the next release window

```bash
# Example: raw-input trace
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile prewarmed-no-winedevice-wgl-blender-background-rawinput
scripts/run-windows-blender-exe-qemu.sh \
  --esp build/windows-blender-exe-diag-esp \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096

# Example: explorer prestart (new ESP)
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile prewarmed-no-winedevice-wgl-blender-background-explorer
scripts/run-windows-blender-exe-qemu.sh \
  --esp build/windows-blender-prestart-diag-esp \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

Rollback: select `prewarmed-no-menubuilder-trace`; XKB/probe rollback remains
`scripts/stage-windows-blender-xkb.sh --rollback`. Current volume SHA-256:
`f03caacb68a202843a27f67564cc100d4f7f34253f4e876b6ee4c8e4024745ba`.
No QEMU is running. The new profiles are staged but none is active; active is
still `prewarmed-no-winedevice-wgl-blender-background` for comparison.
