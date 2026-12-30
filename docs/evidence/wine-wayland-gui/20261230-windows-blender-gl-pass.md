# First OS Wine WGL/OpenGL PASS: GL 4.3 core on virgl

Result: after adding the missing `libzstd.so.1` to the Wine runtime, the
`prewarmed-no-winedevice-wgl` run **passed the WGL/OpenGL probe**:

```text
wine opengl test PASS
CONTEXT=core43
GL_RENDERER=virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GL_VERSION=4.3 (Core Profile) Mesa 26.3.1
linux-wine-gl: WINE_GL_PROBE PASS
linux-wine-gl: GL43=1
```

This is the first OS-level Wine WGL/OpenGL pass and the first OS-level `GL43=1`.
It does not yet prove a Windows Blender window; the diagnostic launcher runs
only the GL probe.

## Run identity

- Run directory: `build/windows-blender-gl-qemu-20261230T143707Z/`
- Command:
  `scripts/run-windows-blender-gl-qemu.sh --esp build/windows-blender-gl-diag-esp-futexfix --image /root/windows-blender-data-gpt.img --timeout 3600 --display gtk --smp 8 --mem 4096`
- Profile: `prewarmed-no-winedevice-wgl`
  (`WINEDEBUG=+wgl,+loaddll,+threadpool,+server,+sync,err+all`,
  `WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d`)
- ESP/kernel/launcher/AHCI unchanged from the futexfix ESP.
- Start 09:37:07; last serial write 10:16:34. The runner detected the PASS and
  stopped QEMU; runner result **`PASS`**. QEMU was released.
- Profile restored to `prewarmed-no-menubuilder-trace`; manifest matches.
- `libzstd.so.1` remains staged in `/data/wine-runtime/lib` (SHA-256
  `05321a36c964ac042689b635bb13a90d4cc550c4d4cef8d099f8f3a413333114`).
- Current volume SHA-256:
  `5f27bf61a871a314731a4a594eb2421f668d98341fa86c890dbc0caea58593f0`.

## EGL client extension proof

After the libzstd addition, the +wgl trace is no longer empty:

```text
0024:trace:wgl:egl_init EGL client extensions:
0024:trace:wgl:dump_extensions EGL_EXT_device_base EGL_EXT_device_enumeration EGL_EXT_device_query EGL_EXT_platform_base EGL_KHR_client_get_all_proc_addresses
0024:trace:wgl:dump_extensions EGL_EXT_client_extensions EGL_KHR_debug EGL_EXT_platform_device EGL_EXT_explicit_device EGL_EXT_platform_wayland
0024:trace:wgl:dump_extensions EGL_KHR_platform_wayland EGL_MESA_platform_gbm EGL_KHR_platform_gbm EGL_MESA_platform_surfaceless
0024:trace:wgl:display_funcs_init Initialized EGL library
```

Thus the required `EGL_KHR_client_get_all_proc_addresses` and
`EGL_EXT_platform_base` are present, the EGL vendor loaded, and the earlier
empty-string failure was specifically the missing `libzstd.so.1` dependency of
`libgallium`.

The WGL path then selected 40 EGL pixel formats, created the legacy context,
created the requested **4.3 core** context via `wglCreateContextAttribsARB`
(`egldrv_context_create` attribs 0x2091/4, 0x2092/3, 0x9126/1), made it current,
and the probe wrote its pass marker.

## Other observations

- **88** `loaddll:build_module` events; last `winewayland.drv`.
- 39 `sample-begin` blocks.
- Two threadpool worker retirements (PID 0058 and 0088); **no wineserver
  spin**; the run reached the probe. No QMP register snapshot was needed.
- XKB errors remain but did not block GL:
  `xkbcommon: ERROR: failed to add default include path /usr/share/X11/xkb` and
  `wayland_keyboard_init Failed to parse default Xkb ruleset`.
  XKB data is still absent and is a separate keyboard/input gap.
- Host virgl map still shows host `/usr/lib/.../libgbm`, with guest GL reported
  as `virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))`.
- No Windows Blender process/window was started by this diagnostic launcher.

## Next step

The WGL/EGL blocker is no longer present for the probe. The next diagnostic
should launch the Windows Blender binary (or a minimal Blender `--version` /
background probe) using the same no-winedevice profile and libzstd fix, and
separately add XKB data for keyboard input.
