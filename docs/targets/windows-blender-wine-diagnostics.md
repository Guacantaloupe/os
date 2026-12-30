# Windows Blender / Wine diagnostic launcher and guest sampling

Status: **prepared and then exercised on 2026-12-30** (QEMU logs in
`build/windows-blender-gl-qemu-20261230T012420Z/`). The normal GL retry with
`GALLIUM_DRIVER=d3d12` still produced no marker in 900 s; the v1 diagnostic
launcher then loaded 51 modules (last `imm32.dll`) before serial went quiet.
QMP CPU samples found a user-mode spin at `0x40023be0`/`0x40023bef`, matching
`wineserver`'s `cancel_terminating_thread_asyncs` loop. The v1 launcher's
syscall-500 markers did not appear; the v2 build below replaces its
time()-based wait with a sleep counter plus `usleep` and was used in the retest.
A v2 retest with the candidate fixed kernel (`build/isolated-x86_64-kernel/kernel.elf`,
`build/windows-blender-gl-diag-esp-futexfix`) still stopped at the **same
wineserver PC** after a winedevice threadpool worker retirement; the v2
sampling did fire this time. A subsequent `prewarmed-no-winedevice` run
**bypassed that spin** and reached the WGL probe, but `ChoosePixelFormat` now
fails in Wine's WGL EGL init with
`egl_init Failed to find required extension
EGL_KHR_client_get_all_proc_addresses` (`WINE_GL_PROBE FAILED status=2
marker=0`); see
[the no-winedevice run](../evidence/wine-wayland-gui/20261230-windows-blender-no-winedevice.md).
The follow-up `+wgl` run printed an **empty** `EGL client extensions` string.
That is libglvnd's behavior when no EGL vendor loaded; the Mesa vendor chain
needs `libzstd.so.1`, which was missing from the Wine runtime volume. The
missing library was staged into `/data/wine-runtime/lib/libzstd.so.1`; no new
ESP was needed. The post-fix retest then **passed**:
`wine opengl test PASS`, `CONTEXT=core43`, `GL_RENDERER=virgl (D3D12 ...)`,
`GL_VERSION=4.3 (Core Profile) Mesa 26.3.1`, `WINE_GL_PROBE PASS`, `GL43=1`.
See
[the +wgl run](../evidence/wine-wayland-gui/20261230-windows-blender-wgl.md)
and [the GL pass](../evidence/wine-wayland-gui/20261230-windows-blender-gl-pass.md).
A separate real-Blender diagnostic launcher/ESP/runner was prepared. The OS
`--version` and background attempts both loaded 104 modules, last `usd_ms.dll`,
mapped `OpenAL32.dll` without completing its load, and stopped with the client
at `0x1000effa7`; no Blender banner, no server spin and no WGL init. Exact
disassembly re-identifies that PC as Wine raw-input `enumerate_devices()` (not
DComposition). Mode profiles, XKB data and background/GUI probes are installed;
noopenal, rawinput-trace, explorer-pre-start and wineboot-pre-start isolation
profiles plus a prestart ESP are staged; the active profile remains the
background one. See
[the Windows Blender real-launch preparation](../evidence/wine-wayland-gui/20261230-windows-blender-exe-prep.md),
[the version-stall evidence](../evidence/wine-wayland-gui/20261230-windows-blender-exe-version-stall.md),
[the background-profile staging](../evidence/wine-wayland-gui/20261230-windows-blender-background-prep.md)
and [the background/isolation analysis](../evidence/wine-wayland-gui/20261230-windows-blender-background-isolation.md).
See
[the fixed-kernel retest](../evidence/wine-wayland-gui/20261229-windows-blender-futexfix-retest.md),
[windows-blender-volume.md](windows-blender-volume.md) and
[the 2026-12-30 evidence](../evidence/wine-wayland-gui/20261229-windows-blender-gl-diagnostic.md).

## Artifacts

- Diagnostic launcher source:
  [linux_wine_gl_launcher_diag.c](<../../tests/linux_wine_gl_launcher_diag.c>);
  builder:
  [build-linux-wine-gl-diag-launcher.ps1](<../../scripts/build-linux-wine-gl-diag-launcher.ps1>).
- Diagnostic launcher ELF (v1, used in the 2026-12-30 run):
  `build/x86-wine-gl-diag-launcher/wine-gl-launcher-diag.elf`
  SHA-256 `cddf0af3d7da7e8cf41e8c4a0f2498c180eaa4ca86b6ee35c78eccaa8eef3958`.
  Its syscall-500 sampling did not fire.
- Diagnostic launcher ELF (v2, counter/usleep sampling and configurable
  `WINEDLLOVERRIDES`):
  `build/x86-wine-gl-diag-launcher-v2/wine-gl-launcher-diag.elf`
  SHA-256 `5a6297bc65bf5e9ebd32ec3b98a669610b3f0053b4911136edf5fd3582303305`.
- Diagnostic ESP: `build/windows-blender-gl-diag-esp` (canonical, now **v2**)
  - based on `build/windows-blender-gl-esp-lba48` (the fixed AHCI driver is
    included);
  - `linux-smoke.elf` is the v2 diagnostic launcher;
  - Limine BLAKE2b digest updated;
  - it keeps the `build/round74-krita-esp` kernel. If the lead's newer
    Krita-tested kernel/ESP is preferred, drop the same launcher ELF into that
    ESP and update the Limine digest; the 500 sampler only needs the existing
    `smp_debug_dump()` support, while 501's newer Krita-only all-thread filter
    is not used.
  - The v1 ESP used in the 2026-12-30 run is preserved as
    `build/windows-blender-gl-diag-esp-v1`.
  - `build/windows-blender-gl-diag-esp-futexfix` is the copy with the candidate
    fixed kernel `build/isolated-x86_64-kernel/kernel.elf` (SHA-256
    `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`,
    Limine BLAKE2b-512
    `78b9bb935f994b92abfad9346673b8c0ee150a6976be0204199720cc9e0487c9246ff4dcecca072bf74fc876c38d1dbe3dfca6582ca035e44aa8e7a518509585`);
    fixed AHCI LBA48 and v2 launcher preserved; pending QEMU retest.
- Real-Windows-Blender diagnostic launcher (StageOnly, not yet run):
  `tests/linux_wine_blender_diag.c`,
  `scripts/build-linux-wine-blender-diag-launcher.ps1`,
  `build/x86-wine-blender-diag-launcher/wine-blender-launcher-diag.elf`
  (SHA-256 `c45595a1c132da5320289bf646e5f4bd3c9b91224489f668a214270e1c0de045`).
  New ESP: `build/windows-blender-exe-diag-esp` (same fixed kernel/AHCI;
  only `linux-smoke.elf` replaced). New runner:
  `scripts/run-windows-blender-exe-qemu.sh`. See
  [the real-launch preparation](../evidence/wine-wayland-gui/20261230-windows-blender-exe-prep.md).
- Prestart diagnostic launcher/ESP (not run):
  `tests/linux_wine_blender_prestart_diag.c`,
  `scripts/build-linux-wine-blender-prestart-diag-launcher.ps1`,
  `build/windows-blender-prestart-diag-esp` (adds
  `PRESTART=explorer|wineboot`; same final markers). See
  [the background/isolation analysis](../evidence/wine-wayland-gui/20261230-windows-blender-background-isolation.md).
- Volume copies (now v2): `/data/tests/wine-gl-launcher-diag.elf`,
  `/data/tests/wine-gl-diag.conf` (active),
  `/data/tests/wine-gl-diag-*.conf` (profiles), and the empty
  `/data/users/w3/wineprefixes/wblender-clean` directory.
- `build/windows-blender-gl-esp-lba48` remains the normal GL ESP with the
  original `wine-gl-launcher.elf`; it is still the first retry artifact.

The diagnostic launcher keeps the normal final markers
`linux-wine-gl: WINE_GL_PROBE PASS` / `FAILED` and `GL43=...` so the existing
supervisor (`scripts/run-windows-blender-gl-qemu.sh`, owned by the lead) can
stop at the result. It does not replace or modify that runner.

## Configurable WINEDEBUG and prefix

The launcher reads `/data/tests/wine-gl-diag.conf` at each boot. Supported
lines (one per line, `#` comments allowed):

```text
LABEL=prewarmed-loader
PREFIX=/data/users/w3/wineprefixes/wblender
WINEDEBUG=+loaddll,err+all
WINEDLLOVERRIDES=mscoree,mshtml=
SAMPLE_SECONDS=30
SAMPLE_WINEBOOT=1
```

`PREFIX` selects the Wine prefix. The volume contains two:

- `/data/users/w3/wineprefixes/wblender` — host-prewarmed, used by the two
  previous OS runs; `system.reg` exists so the launcher skips wineboot.
- `/data/users/w3/wineprefixes/wblender-clean` — empty, mode 0700. The
  diagnostic launcher runs `wineboot --init` there (and samples wineboot when
  `SAMPLE_WINEBOOT=1`).

Staged profiles (`config/wine-gl-diag-*.conf`, copied into
`/data/tests/wine-gl-diag-*.conf`):

| Profile | Prefix | WINEDEBUG / overrides |
| --- | --- | --- |
| `prewarmed-loader` | prewarmed | `+loaddll,err+all` |
| `prewarmed-module` | prewarmed | `+module,+loaddll,err+all` |
| `prewarmed-wayland` | prewarmed | `+wayland,+driver,err+all` |
| `prewarmed-server` | prewarmed | `+server,+sync,+process,err+all` |
| `prewarmed-sampler` | prewarmed | `-all` (500 samples only) |
| `prewarmed-threadpool` | prewarmed | `+loaddll,+threadpool,+server,+sync,err+all`; disable `winemenubuilder.exe` |
| `prewarmed-no-menubuilder` | prewarmed | `+loaddll,err+all`; disable `winemenubuilder.exe` |
| `prewarmed-no-menubuilder-trace` | prewarmed | `+loaddll,+threadpool,+server,+sync,err+all`; disable `winemenubuilder.exe` |
| `prewarmed-no-winedevice` | prewarmed | `+loaddll,+threadpool,+server,+sync,err+all`; disable `winemenubuilder.exe` + `winedevice.exe` |
| `prewarmed-no-winedevice-wgl` | prewarmed | `+wgl,+loaddll,+threadpool,+server,+sync,err+all`; disable `winemenubuilder.exe` + `winedevice.exe`; default Blender mode is version for the new launcher |
| `prewarmed-no-winedevice-wgl-blender-version` | prewarmed | same; `BLENDER_MODE=version`, `XKB_CONFIG_ROOT=/data/system/X11/xkb`; staged in volume |
| `prewarmed-no-winedevice-wgl-blender-background` | prewarmed | same; `BLENDER_MODE=background`; **active** (staged in volume) |
| `prewarmed-no-winedevice-wgl-blender-gui` | prewarmed | same; `BLENDER_MODE=gui`; staged in volume |
| `prewarmed-no-winedevice-wgl-blender-background-noopenal` | prewarmed | same; `openal32.dll=d`; staged |
| `prewarmed-no-winedevice-wgl-blender-version-noopenal` | prewarmed | version + `openal32.dll=d`; staged |
| `prewarmed-no-winedevice-wgl-blender-background-rawinput` | prewarmed | background + `+rawinput`; staged |
| `prewarmed-no-winedevice-wgl-blender-background-explorer` | prewarmed | background + `PRESTART=explorer`; needs prestart ESP |
| `prewarmed-no-winedevice-wgl-blender-background-wineboot` | prewarmed | background + `PRESTART=wineboot`; needs prestart ESP |
| `prewarmed-no-winedevice-wgl-blender-version-explorer` | prewarmed | version + `PRESTART=explorer`; needs prestart ESP |
| `prewarmed-no-wineboot` | prewarmed | `+loaddll,+threadpool,+server,+sync,err+all`; disable `winemenubuilder.exe` + `wineboot.exe` |
| `clean-loader` | clean | `+loaddll,err+all` |
| `clean-module` | clean | `+module,+loaddll,err+all` |
| `clean-wayland` | clean | `+wayland,+driver,err+all` |
| `clean-server` | clean | `+server,+sync,+process,err+all` |
| `clean-sampler` | clean | `-all` (500 samples only) |

The active config is currently
`prewarmed-no-winedevice-wgl-blender-background`; the base
`prewarmed-no-menubuilder-trace` remains selectable for rollback. A selection
now also updates the informational `diag-config-active` line in the volume
manifest (the earlier stale `prewarmed-loader` record was repaired by the
2026-12-30 staging). Select another profile without rebuilding, using the
host-side helper (it mounts the separate Windows-Blender volume only; it
refuses if that image is attached or used by a QEMU):

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --profile prewarmed-no-menubuilder-trace
```

`--list` prints all profiles. `--list` and `--check` mount the volume
read-only; for example:

```bash
scripts/select-windows-blender-diag-profile.sh \
  --image /root/windows-blender-data-gpt.img \
  --check --profile prewarmed-no-menubuilder-trace
```

`--check` reports the active label/SHA, the manifest's `diag-config-active`,
the profile comparison and the manifest match, and exits nonzero on a mismatch.
Rollback is deterministic: select the previous profile (for example
`prewarmed-no-menubuilder-trace`); all profile files remain in the volume.
Booleans/seconds: `SAMPLE_SECONDS=0` disables sampling; values above 600 are
clamped to 600 in the launcher.

## Sampling used by the diagnostic launcher

While waiting for the `wineboot` child (if the prefix is clean) and the
`wine_gl` probe child, the launcher polls with `waitpid(WNOHANG)` and every
`SAMPLE_SECONDS` prints a marker and invokes debug syscall **500**
(`smp_debug_dump()`). The serial log therefore contains:

```text
linux-wine-gl-diag: sample-begin label=x86_64 WGL/OpenGL probe pid=... elapsed=... sample=1
 cpu0[cur=... rip=... state=... ... sys=N sysage=...]
 ...
linux-wine-gl-diag: sample-end ...
```

This sees the task currently running on each CPU, its user RIP and any in-flight
Linux syscall number/age. It is useful for the observed CPU-active stall. It
does **not** see a Wine thread that is asleep/blocked and therefore not the
current task on any CPU.

The v1 launcher (used in the 2026-12-30 run) based the sample interval on
`time(NULL)` and `sleep(1)`; no `sample-begin` marker appeared even after 15
minutes of probe time. Its serial log is preserved. The v2 launcher instead
counts one-second `usleep(1000000U)` iterations and samples after a fixed
counter reaches `SAMPLE_SECONDS`; it is built and staged but has not yet been
run under QEMU.

### Debug syscall 501 evaluation

Syscall 501 (`sched_debug_threads()`) is **not directly reusable for Wine**:
its filter is hard-coded in `sched_debug_path_contains()` to
`"/data/krita/"` against the Linux process exec path. Wine processes/threads
would be filtered out. The 501 path is also currently being used by the Krita
gdb run, so this slice deliberately leaves it untouched.

If the 500 samples show that the Wine process is blocked (no Wine thread is
current on a CPU), the next kernel-side step should be a Wine-specific
all-thread dump: either a new debug syscall (for example 502) that calls a
`/data/system/wine/` filter (or a thread-name filter), or make the filter an
argument to a new entry point while keeping 501's Krita behavior unchanged.
That requires a kernel rebuild and a new ESP; it was not done here.

## Run results (2026-12-30)

- `--display egl-headless` failed before boot with no DRM render node;
  `--display none` failed with `virtio-gpu-gl-pci: opengl is not available`.
  Neither no-window mode can run the virtio-gpu-gl device in this WSL host.
- The normal GTK retry with `GALLIUM_DRIVER=d3d12` booted (`3D virgl submit
  ready = 1`), started the Wine probe, and had no marker at 900 s; the late
  host maps showed the alternate `/root/virgl-ubo` libvirglrenderer. Host
  GtkGLArea/`eglMakeCurrent` warnings are not evidence (the known-passing
  Linux Blender GL 4.3 run has them).
- The v1 diagnostic run loaded 51 modules (last `imm32.dll`; processes included
  `wineboot.exe`, `winemenubuilder.exe`, `winedevice.exe`, `ntoskrnl.exe`) and
  then produced no new serial for more than 10 minutes while QEMU stayed near
  120% CPU. QMP `info registers -a` samples showed one vCPU in user mode at
  `0x40023be0`/`0x40023bef` and the others mostly idle. That offset matches
  `wineserver`'s `cancel_terminating_thread_asyncs` loop, i.e. a probable
  **wineserver async-list spin**; the GL probe is never reached. The run was
  stopped at 20:45 after the lead's 10-minute no-output rule (the supervisor
  had been paused at 20:37 to extend the original 900 s timeout); it reported
  `TIMEOUT`.
- No syscall-500 markers appeared in the v1 run. The v2 launcher and canonical
  `build/windows-blender-gl-diag-esp` were staged.
- The v2/futexfix retest
  (`build/windows-blender-gl-qemu-20261230T040752Z/`, ESP
  `build/windows-blender-gl-diag-esp-futexfix`, fixed kernel
  `build/isolated-x86_64-kernel/kernel.elf`, profile
  `prewarmed-no-menubuilder-trace`) still produced no GL marker. Four processes
  started (`wineboot.exe`, `winemenubuilder.exe`, `services.exe`,
  `winedevice.exe`); the winemenubuilder attempt failed with 126, one
  winedevice threadpool worker retired, and QMP caught the server at the same
  `0x40023be0`/`0x40023bef` PC. The v2 syscall-500 sampling worked (20
  sample-begin blocks). The run was stopped after the same-PC QMP confirmation;
  details are in
  [the fixed-kernel retest](../evidence/wine-wayland-gui/20261229-windows-blender-futexfix-retest.md).
- The `prewarmed-no-winedevice` run
  (`build/windows-blender-gl-qemu-20261230T130215Z/`) **bypassed the
  wineserver spin**: no QMP `0x40023be0` and the WGL probe ran. It recorded 89
  `loaddll:build_module` events (last `uxtheme.dll`), two non-fatal threadpool
  worker retirements, and `winewayland.drv`/explorer window creation. The WGL
  probe then failed: `wgl:egl_init Failed to find required extension
  EGL_KHR_client_get_all_proc_addresses`, `wine opengl test FAILED at
  choose_pixel_format`, `WINE_GL_PROBE FAILED status=2 marker=0`, no GL43. The
  run was extended past 30 minutes because it was still progressing and stopped
  after the GL result; details in
  [the no-winedevice run](../evidence/wine-wayland-gui/20261230-windows-blender-no-winedevice.md).
- The `prewarmed-no-winedevice-wgl` run
  (`build/windows-blender-gl-qemu-20261230T140110Z/`) recorded 86
  `loaddll:build_module` events (last `ole32.dll`) and 23 sample blocks. Its
  `+wgl` trace showed `EGL client extensions:` followed by no names, then the
  same failed extension check. libglvnd returns an empty client extension
  string with zero vendors; the vendor chain needed `libzstd.so.1`, absent from
  the Wine runtime. `libzstd.so.1` was then staged into
  `/data/wine-runtime/lib` (no new ESP). Details in
  [the +wgl run](../evidence/wine-wayland-gui/20261230-windows-blender-wgl.md).
- The post-libzstd +wgl retest
  (`build/windows-blender-gl-qemu-20261230T143707Z/`) **passed**: 88
  `loaddll:build_module` events (last `winewayland.drv`), 39 sample blocks, two
  threadpool retirements, no wineserver spin, and the probe marker
  `wine opengl test PASS` / `CONTEXT=core43` /
  `GL_RENDERER=virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))` /
  `GL_VERSION=4.3 (Core Profile) Mesa 26.3.1`; launcher markers
  `WINE_GL_PROBE PASS` and `GL43=1`. The runner reported `PASS` and stopped
  QEMU. Details in
  [the GL pass](../evidence/wine-wayland-gui/20261230-windows-blender-gl-pass.md).
- The first real Windows Blender run
  (`build/windows-blender-exe-qemu-20261230T171550Z/`, new
  `windows-blender-exe-diag-esp` and `run-windows-blender-exe-qemu.sh`,
  profile `prewarmed-no-winedevice-wgl`, mode `version`) did not print a
  version. It loaded 104 `loaddll:build_module` events (last `usd_ms.dll`),
  mapped `OpenAL32.dll` without completing its load, and then stalled in the
  client at `win32u.so` `0x1000effa7`; no `Blender 5.2.6 LTS`, no
  `WINE_BLENDER_MIN PASS`, no server spin and no WGL init. The run was stopped
  after about 40 minutes (last new module ~15 minutes earlier); runner result
  `QEMU_EXITED`. Details in
  [the version-stall evidence](../evidence/wine-wayland-gui/20261230-windows-blender-exe-version-stall.md).
- The active `prewarmed-no-menubuilder-trace` and the bypass profiles now add
  `+loaddll` while retaining `+threadpool,+server,+sync,err+all` and disabling
  `winemenubuilder.exe`; `prewarmed-no-winedevice` is the spin-bypass profile.
  A new `prewarmed-no-winedevice-wgl` profile adds `+wgl` to print the actual
  EGL client extension string without a new ESP. The volume manifest's
  `diag-config-active` line is synchronized again.

Logs and QMP samples are in
`build/windows-blender-gl-qemu-20261230T012420Z/`; the full run summary is in
[the diagnostic evidence](../evidence/wine-wayland-gui/20261229-windows-blender-gl-diagnostic.md).
The follow-up source/OS root-cause analysis and host controls are in
[the async-spin analysis](../evidence/wine-wayland-gui/20261229-wineserver-async-analysis.md).
Its main findings: the loop restarts from the process async-list head after each
cancel and is finite only for a well-formed list; the likely trigger is Wine's
threadpool-worker retirement path (bug 60245) under slow TCG; the OS's
parent/child-only cross-process signal permission, lack of asynchronous signal
delivery/EINTR, and per-thread `SYS_EXIT` process-exit marking are confirmed
Wine incompatibilities. A host LD_PRELOAD simulation of the signal restriction
denied 22 signals but did not by itself spin, so it is a contributor rather
than a proven sole cause. The host control with
`WINEDLLOVERRIDES=winemenubuilder.exe=d` still loads the native probe; the v2
launcher now supports that override and the `prewarmed-no-menubuilder-trace`
profile.

## Recommended QEMU order after the 2026-12-30 runs

QEMU is free again; Krita is on standby. Steps 1 and 2 below were already
executed on 2026-12-30 and are kept as history. The next run should use the v2
diagnostic ESP and a monitored supervisor; do not retry `egl-headless` or
`none`.

1. **Normal GL retry with host GL fixed (done, TIMEOUT).** Use the existing
   normal ESP and the lead's repaired runner:

   ```bash
   scripts/run-windows-blender-gl-qemu.sh \
     --esp build/windows-blender-gl-esp-lba48 \
     --image /root/windows-blender-data-gpt.img \
     --timeout 1800 --display gtk --smp 8 --mem 4096
   ```

   The runner now exports `GALLIUM_DRIVER=d3d12` by default and captures the
   QEMU process maps again after GPU initialization; verify
   `virgl-host-maps-after-gpu.txt` contains
   `/root/virgl-ubo/.../libvirglrenderer.so.1.8.8`. If the probe reports
   `WINE_GL_PROBE PASS`/`GL43=1`, stop; only then consider the Blender
   `--version` minimum start.

2. **Diagnostic GL run (v1 done; use v2).** The v1 diagnostic run produced no
   500 markers and is preserved. Run the canonical `build/windows-blender-gl-diag-esp`
   (now v2) with the same runner:

   ```bash
   scripts/run-windows-blender-gl-qemu.sh \
     --esp build/windows-blender-gl-diag-esp \
     --image /root/windows-blender-data-gpt.img \
     --timeout 3600 --display gtk --smp 8 --mem 4096
   ```

   The active config is `prewarmed-no-menubuilder-trace`. Read the last
   `linux-wine-gl-diag: sample-begin`/`sample-end` block and the last WINEDEBUG
   lines before the stall. The lead's rule for loader progress applies: if new
   `Loaded L"` or other serial lines keep appearing, let it run (up to 60 min);
   stop only after about 10 minutes with no new output/DLL, or at a host
   failure. The runner's fixed timeout is a maximum; monitor it rather than
   treating a fixed 900 s cutoff as a stall.

3. **Narrow/verbose loader.** If `+loaddll` names the last loaded DLL but not
   the blocking point, switch to `prewarmed-module` (more serial volume) and
   rerun. If the loader completes and the last lines are Wayland or server
   protocol, switch to `prewarmed-wayland` or `prewarmed-server`. Keep
   `SAMPLE_SECONDS` at 30 unless the serial log is too large.

4. **Prefix control.** After a prewarmed diagnostic, switch to the matching
   `clean-*` profile. The launcher will populate `wblender-clean` with
   `wineboot --init`; `SAMPLE_WINEBOOT=1` samples that phase too. This isolates
   host-prewarmed prefix state from the OS Wine startup path. A clean run is
   slower and may itself expose the known slow wineboot path; it is a control,
   not a replacement baseline.

## Serial volume

The `+module` profile is very verbose; `+server`/`+process` can also produce
large serial output. The active profile uses only `+loaddll,err+all` and a 30
second sample interval. The QEMU supervisor should keep the serial file and
QMP/QEMU logs; if a profile grows too quickly, reduce the channel set rather
than disabling the final marker. The diagnostic launcher has no log-rate cap.

The 2026-12-30 normal and v1 diagnostic runs produced no `WINE_GL_PROBE` marker,
no GL version and no Windows Blender run. The v2 diagnostic run is still
pending.
