# +wgl diagnostic: empty EGL client extensions, missing libzstd vendor dependency

Result: with `prewarmed-no-winedevice-wgl`, Wine printed an **empty**
`EGL client extensions` string and the same
`EGL_KHR_client_get_all_proc_addresses` failure at `choose_pixel_format`. The
spin remained bypassed. Root cause: libglvnd loaded **no EGL vendor** because
the Mesa vendor chain could not load `libzstd.so.1`, which the volume's Wine
runtime did not contain.

## Run identity

- Run directory: `build/windows-blender-gl-qemu-20261230T140110Z/`
- Command:
  `scripts/run-windows-blender-gl-qemu.sh --esp build/windows-blender-gl-diag-esp-futexfix --image /root/windows-blender-data-gpt.img --timeout 3600 --display gtk --smp 8 --mem 4096`
- Profile: `prewarmed-no-winedevice-wgl`
  (`WINEDEBUG=+wgl,+loaddll,+threadpool,+server,+sync,err+all`,
  `WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d;winedevice.exe=d`)
- ESP/kernel/launcher/AHCI unchanged from the futexfix ESP.
- Start 09:01:10; last serial write 09:32:43. The runner detected the probe
  failure, stopped QEMU and reported `FAILED` (not timeout). QEMU was released.
- Profile restored to `prewarmed-no-menubuilder-trace`; manifest matches.

## +wgl evidence

The exact trace at the failure:

```text
15112: 0024:trace:wgl:egl_init EGL client extensions:
15113: 0024:trace:wgl:dump_extensions 
15114: 0024:err:wgl:egl_init Failed to find required extension EGL_KHR_client_get_all_proc_addresses
...
15505: wine opengl test FAILED at choose_pixel_format
15599: linux-wine-gl-diag: WINE_GL_PROBE FAILED status=2 marker=0
```

`dump_extensions` printed no extension names. Wine's `eglQueryString(EGL_NO_DISPLAY,
EGL_EXTENSIONS)` therefore returned the empty string, not a list missing only
one extension.

Other run facts:

- 86 `loaddll:build_module` events; last `ole32.dll` in PID 0024.
- 23 `sample-begin` blocks.
- Two threadpool worker retirements (PID 0058 and PID 0088); no wineserver
  spin observed and the run reached the WGL probe. No QMP register snapshot was
  captured by the runner because it stopped on the probe failure.
- XKB warnings still present: `xkbcommon: ERROR: failed to add default include
  path /usr/share/X11/xkb`; keyboard data is still a separate gap.
- No `WINE_GL_PROBE PASS`, `CONTEXT=core43` or `GL43`. No Blender run.

## Root cause

- The volume `libEGL.so.1` is self-built libglvnd 1.7.0. In
  `third_party/libglvnd-1.7.0/src/EGL/libegl.c`, `eglQueryString(EGL_NO_DISPLAY,
  EGL_EXTENSIONS)` returns the literal empty string when
  `__eglLoadVendors()` found no vendor. That matches the observed trace exactly.
- The EGL vendor JSON (`/data/wine-runtime/egl_vendor.json`) points to
  `/data/wine-runtime/gl/libEGL_mesa.so.0`; the JSON and the vendor library are
  present. The Mesa vendor needs `libgallium-26.3.1.so`, which lists
  `libzstd.so.1` in its `DT_NEEDED`.
- Read-only inspection of the volume found **no `libzstd.so.1` anywhere** in
  `/data/wine-runtime/gl` or `/data/wine-runtime/lib` (nor in the ESP). The
  vendor `dlopen` therefore failed, libglvnd had zero vendors, and its client
  extension string was empty. The host-side query of the same glvnd/vendor/JSON
  stack succeeded only because the host supplied its own libzstd.
- The boot root also has an mlibc Mesa direct `mesa-libEGL.so.1`, but the empty
  string identifies the loaded library as glvnd with no vendors; the boot
  direct Mesa's Mesa client extension string is not empty.

## Fix staged (no new ESP/data disk)

The exact missing dependency was staged into the existing volume:

- Source: host `/usr/lib/x86_64-linux-gnu/libzstd.so.1.5.5`,
  SHA-256 `05321a36c964ac042689b635bb13a90d4cc550c4d4cef8d099f8f3a413333114`
- Destination: `/data/wine-runtime/lib/libzstd.so.1`, mode 0755
- Same SHA-256 in the volume.

No new ESP was built. `libzstd` is the only missing NEEDED entry found in the
vendor closure (`libEGL_mesa` → `libgallium` → `libdrm`, `libexpat`, `libz`,
`libzstd`, `libstdc++`, `libm`, `libgcc_s`, `libc`; all others were present).
Current volume SHA-256 after the libzstd addition and the active-profile
restore (and after the subsequent post-fix GL pass run): 
`5f27bf61a871a314731a4a594eb2421f668d98341fa86c890dbc0caea58593f0`.

The XKB data path is still absent; adding `/data/system/X11/xkb` and
`XKB_CONFIG_ROOT` support would require a launcher/ESP change and is separate
from the EGL fix.

## Next run

Select the no-winedevice +wgl profile again (or no-winedevice without +wgl)
after the libzstd addition; the +wgl profile should now print a non-empty EGL
client extension string containing `EGL_KHR_client_get_all_proc_addresses` and
`EGL_EXT_platform_base`. If the vendor chain now loads, `choose_pixel_format`
should proceed and the next useful evidence is a WGL/GL 4.3 marker. If not,
`LD_DEBUG=libs` is the next way to identify the remaining vendor dependency;
that requires a launcher environment addition and a new ESP.
