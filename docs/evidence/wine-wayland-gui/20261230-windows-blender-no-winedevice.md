# No-winedevice Windows Blender diagnostic: spin bypassed, WGL EGL init failed

Result: **the wineserver async spin is bypassed by
`prewarmed-no-winedevice`**, and the WGL/OpenGL probe now runs to
`choose_pixel_format`. It fails there with `WINE_GL_PROBE FAILED status=2
marker=0` because Wine's WGL EGL driver initialization reports
`egl_init Failed to find required extension
EGL_KHR_client_get_all_proc_addresses`. No `GL43`/`CONTEXT`/`GL_RENDERER`/
`GL_VERSION` marker was produced.

## Run identity

- Run directory: `build/windows-blender-gl-qemu-20261230T130215Z/`
- Command:
  `scripts/run-windows-blender-gl-qemu.sh --esp build/windows-blender-gl-diag-esp-futexfix --image /root/windows-blender-data-gpt.img --timeout 1800 --display gtk --smp 8 --mem 4096`
- Profile: `prewarmed-no-winedevice`
  (`WINEDEBUG=+loaddll,+threadpool,+server,+sync,err+all`,
  `WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d`)
- ESP/kernel/launcher/AHCI unchanged: kernel
  `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`,
  launcher `5a6297bc65bf5e9ebd32ec3b98a669610b3f0053b4911136edf5fd3582303305`,
  AHCI `7ed2a6aae477015e371e3ceb838578999456291c5cd5db8488c84ac64139bc58`.
- Start 08:02:15 local. The runner's 1800 s supervisor was paused at ~29:46
  because the run was still loading modules, then the same QEMU was allowed to
  continue to the GL probe failure at ~08:38. The runner labels the run
  `TIMEOUT` because its supervisor deadline had already passed; this was a
  manual stop after the GL result, not a hang at 30 minutes. QEMU was released
  afterwards.
- Profile restored to `prewarmed-no-menubuilder-trace`; manifest matches.
  Snapshot volume SHA-256 after restore:
  `58ea895f702e437b9cdc45c4af706f24ae7d21c8f91727274909f0bf46b206ba`.
  After the offline analysis, the new diagnostic profile
  `prewarmed-no-winedevice-wgl` (SHA-256
  `cf46f49beb7c3eff20cd81c6708f123207c9d0e0110e2b448febf9d16833f6d0`) was
  staged while keeping active `prewarmed-no-menubuilder-trace`. The follow-up
  +wgl run is in
  [20261230-windows-blender-wgl.md](20261230-windows-blender-wgl.md); it found
  the missing `libzstd.so.1` dependency, which was then staged and followed by
  [the GL pass](20261230-windows-blender-gl-pass.md). Current volume SHA-256
  `5f27bf61a871a314731a4a594eb2421f668d98341fa86c890dbc0caea58593f0`.

## Spin/progress result

- No QMP evidence of the previous wineserver spin. `info registers -a` at
  ~29:31 and after the GL failure showed all CPUs in kernel mode/idle; no
  user-mode `0x40023be0`/`0x40023bef` PC. The earlier 500 samples did not show
  the server spin.
- Two threadpool worker terminations still occurred:
  `0058:... terminating worker thread ...` and
  `0088:... terminating worker thread ...`; they did not reproduce the
  wineserver spin.
- The profile still **created** a `winedevice.exe` process; it failed to load,
  and services logged `MountMgr failed to start: 126`. `winemenubuilder.exe` was
  also still attempted and failed 126. The bypass is at the DLL/override level,
  not process-creation avoidance.
- `new_process` image paths observed: wineboot, winemenubuilder, services,
  winedevice, plugplay, explorer.
- `+loaddll` recorded **89** `loaddll:build_module` events; the last was
  `uxtheme.dll` in PID 0098. (The previous no-menubuilder/futexfix run's 51
  count lacked `+loaddll`; this is the first directly comparable loaddll count.)
- 28 `sample-begin` blocks; v2 sampling worked.
- `winewayland.drv` loaded; explorer and the probe created their normal
  windows. The run reached the probe's "Wine OpenGL test" window.

## GL failure

The relevant lines are:

```text
15402: 0024:err:wgl:egl_init Failed to find required extension EGL_KHR_client_get_all_proc_addresses
15423: wine opengl test FAILED at choose_pixel_format
15454: linux-wine-gl-diag: WINE_GL_PROBE FAILED status=2 marker=0
15455: linux-wine-gl: WINE_GL_PROBE FAILED
```

No `WINE_GL_PROBE PASS`, no `CONTEXT=core43`, no `GL43`, no `GL_RENDERER` or
`GL_VERSION`. No Blender was launched (the diagnostic launcher only runs the
WGL probe).

## Offline choose_pixel_format analysis

- The probe calls `ChoosePixelFormat` (`tests/win32/wine_gl_test.c:171-172`).
  Wine lazily initializes its WGL EGL driver. The failure is inside
  `dlls/win32u/opengl.c` `egl_init()` (lines 869-924), not in the probe's
  pixel-format selection logic.
- `egl_init()` does `dlopen("libEGL.so.1")`, gets
  `eglQueryString`, and requires both `EGL_KHR_client_get_all_proc_addresses`
  and `EGL_EXT_platform_base` from
  `eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS)` (lines 890-906). The first
  check fails. The subsequent `init_egl_platform()` (Wayland display/surface
  and pixel-format work) is not reached.
- Therefore this is **not** DWM/Wayland pixel-format selection and not
  `winewayland.drv`: `winewayland.drv` loaded and windows were created, and the
  failure is in the WGL EGL library initialization before any Wayland surface
  format choice.
- The XKB errors are separate:
  `xkbcommon: ERROR: failed to add default include path /usr/share/X11/xkb` and
  `wayland_keyboard_init Failed to parse default Xkb ruleset`. The OS root has
  no `/usr/share/X11/xkb`; the volume has no XKB data either. This is a
  keyboard/input-data gap, not the WGL failure.
- The OS glibc EGL stack **does** advertise the required extension when the
  intended files are actually loaded. Read-only inspection of
  `/data/wine-runtime/gl` in the volume found:
  - `libEGL.so.1` (libglvnd) SHA-256
    `6ac92fb4744523ea02dc7d482b8f6f799a444266c67c84c2fd6ba44464fdd3fe`
  - `libEGL_mesa.so.0` (Mesa vendor) SHA-256
    `c50ca5d8918d2a344dfa9435358ea15dcf348c8b4680a6acf1ded97bd1b46fc1`
  - vendor JSON points to `/data/wine-runtime/gl/libEGL_mesa.so.0`.
  A host-side query of this exact libglvnd/vendor/JSON stack using the guest
  env (`LD_LIBRARY_PATH`, `__EGL_VENDOR_LIBRARY_FILENAMES`,
  `LIBGL_DRIVERS_PATH`, `GBM_BACKENDS_PATH`, `MESA_LOADER_DRIVER_OVERRIDE`)
  returned a client extension string containing
  `EGL_KHR_client_get_all_proc_addresses` and `EGL_EXT_platform_base`.
- By contrast, the OS boot root also carries a direct (non-GLVND) Mesa
  `mesa-libEGL.so.1` (1,280,832 bytes, NEEDED `libgallium-26.3.1.so`, built
  against the OS mlibc root), while the Wine runtime is a glibc process using
  the volume GLVND stack. The most likely immediate cause is **EGL library
  resolution/ABI**: the Wine process's `dlopen("libEGL.so.1")` is not ending up
  on the volume libglvnd/vendor, so the client extension check fails before
  pixel format. This is an OS-WGL/OpenGL runtime selection issue, not proof that
  the OS Mesa/virgl stack cannot provide the extension.

Open question for the next diagnostic: identify the actual `libEGL.so.1` path
and client extension string observed by the Wine process (vs. the known-good
volume stack). `+wgl` is the lowest-risk way to print the EGL client extension
string without rebuilding the launcher/ESP. `LD_DEBUG=libs` or an
`LD_PRELOAD=/data/wine-runtime/gl/libEGL.so.1` test would identify/force the
library but requires launcher environment support and a new ESP.

## Next-step proposal (no QEMU run yet)

1. **Staged:** `prewarmed-no-winedevice-wgl` appends `+wgl` to the current
   `+loaddll,+threadpool,+server,+sync,err+all`. This keeps the successful
   no-winedevice bypass and prints the actual EGL client extensions. It needs
   only a volume profile switch, not a new ESP. Select it with the existing
   helper (and `--check`); active remains `prewarmed-no-menubuilder-trace`
   until the lead chooses the next run.
2. If the string confirms the wrong library, prepare a launcher that can set
   `LD_PRELOAD=/data/wine-runtime/gl/libEGL.so.1` and, separately,
   `XKB_CONFIG_ROOT` after adding XKB data under `/data/system/X11/xkb`. This
   requires a **new launcher + new ESP** (the existing futexfix ESP is left
   untouched) and a data-volume addition for XKB.
3. A Wine-only alternative is to relax the `egl_init` KHR check in
   `dlls/win32u/opengl.c` after verifying the required entry points; that would
   require rebuilding `win32u.so` and a new overlay/ESP and is less minimal than
   fixing library selection.
4. Rollback for any profile-only change: select
   `prewarmed-no-menubuilder-trace` again; the profile files and existing ESP
   remain. Any new ESP should be a separate directory copied from the futexfix
   ESP, leaving the current one unchanged.

No QEMU was started for this analysis. The active profile is restored to
`prewarmed-no-menubuilder-trace`.
