# First OS Windows Blender start: `--version` stalls after 104 DLLs

Result: the first real OS Windows Blender run did **not** produce
`Blender 5.2.6 LTS`, `build platform: Windows`, exit 0, or
`WINE_BLENDER_MIN PASS`. The Blender process loaded 104 modules and then
stalled in a client-side `win32u.so` loop at `0x1000effa7`; no wineserver spin
and no WGL/EGL initialization were observed.

## Run identity

- Run directory: `build/windows-blender-exe-qemu-20261230T171550Z/`
- Command:
  `scripts/run-windows-blender-exe-qemu.sh --esp build/windows-blender-exe-diag-esp --image /root/windows-blender-data-gpt.img --timeout 3600 --display gtk --smp 8 --mem 4096`
- Profile: `prewarmed-no-winedevice-wgl` (selected and `--check`ed before the
  run; active restored to `prewarmed-no-menubuilder-trace` afterwards)
- New ESP: `build/windows-blender-exe-diag-esp`; mode default `version`
- Start 12:15:50; last serial write 12:55:59. The QEMU was stopped manually
  after about 40 minutes (the last new module/OpenAL32 mapping was ~15 minutes
  earlier, and only sample markers continued); runner result `QEMU_EXITED`.
- No QEMU is running; no data disk was modified after the run.

## Result

- `linux-wine-blender: launcher start`; config `mode=version`; `blender.exe
  bytes=113106392`; `running Windows Blender --version`.
- **104** `loaddll:build_module` events; last loaded module:
  `Z:\data\blender-win\blender.shared\usd_ms.dll` (native).
- After `usd_ms.dll`, the process created/mapped
  `Z:\data\blender-win\blender.shared\OpenAL32.dll` but **never logged its
  `loaddll:build_module`**; this is the last module attempt.
- 53 `sample-begin` blocks; one threadpool worker retirement; no wineserver
  spin.
- The active sample repeatedly caught the client (`linux-fork`) at
  **`0x1000effa7`** in `win32u.so`. **Correction (later offline analysis):**
  this is the static `enumerate_devices()` raw-input helper in
  `dlls/win32u/rawinput.c`, not a DComposition stub. See
  [the background/isolation analysis](20261230-windows-blender-background-isolation.md).
- QMP `info registers -a` snapshots at ~34 min and before stopping were all
  kernel/HLT; no user-mode `0x40023be0` wineserver PC.
- No `wgl:egl_init` trace and no `WINE_GL_PROBE` line were produced; Blender
  did not reach WGL/EGL initialization, so this run does not re-test the GL
  success path.
- Errors seen: the common
  `err:environ:run_wineboot boot event wait timed out` (at ~270 s),
  `getaddrinfo`, wineboot `winemenubuilder` 126, and MountMgr 126. No missing
  PE import error was logged.
- No `Blender 5.2.6 LTS`, `build platform: Windows`,
  `WINE_BLENDER_MIN PASS`, or `WINE_BLENDER_MIN FAILED` marker.
- The XKB data was still not installed; XKB warnings remain a separate gap.

## Interpretation

The WGL/EGL blocker and the wineserver async spin did not recur: no server
spin PC and no WGL failure appeared. The new stall is **client-side Blender
startup after module loading**, coinciding with the OpenAL32 mapping and the
client `win32u.so` raw-input `enumerate_devices()` activity. It is not possible
to tell from this run alone whether the trigger is OpenAL32 startup,
Blender/input initialization, or a Wine raw-input call loop. The Blender host
`--version` success remains valid, and the OS `--version` run needs a new
diagnostic around those points.

## Next steps (prepared but not run)

1. Stage the new `prewarmed-no-winedevice-wgl-blender-background` profile (and
   the GUI profile) and try `BLENDER_MODE=background` with
   `--background --factory-startup --python /data/tests/blender_bg_probe.py`;
   background mode may avoid a GUI/input path. The background probe already
   exists in the volume. (A later background run reached the same raw-input
   stall; see [the background analysis](20261230-windows-blender-background-isolation.md).)
2. Consider starting `explorer.exe`/the desktop before Blender, or testing a
   Wine boot event/wineboot path; the WGL run had explorer and passed while this
   Blender run did not create an explorer process.
3. Test `WINEDLLOVERRIDES` bypassing `openal32.dll` (or a no-audio startup) to
   see whether the last OpenAL32 mapping is the stall trigger.
4. Apply the host-staged XKB payload and GUI probe with
   `scripts/stage-windows-blender-xkb.sh --apply` before GUI/keyboard testing.
5. The WGL probe result remains the rollback reference; no regression is
   implied by this Blender startup stall.

The existing WGL stress path and its ESP are unchanged. The current volume
SHA-256 after the run and active-profile restore is
`4372a5b0e782397e2d742f74e34d22df248dfd25fed4d9a68616100210bbd856`;
`libzstd.so.1` remains in place.
