# Windows Blender 5.2.6 data volume and OS launchers

Status: **volume staged; the OS WGL/GL 4.3 probe passed on 2026-12-30; both
real OS `blender.exe --version` and background attempts stalled after 104
modules in the same Wine raw-input `enumerate_devices` client PC.** XKB data,
background/GUI probes and background/isolation profiles are installed; the
active profile is `prewarmed-no-winedevice-wgl-blender-background`, with the
base profile and WGL probe ESP selectable for rollback. The pinned Windows
Blender archive is staged inside a dedicated 8 GiB OS_DATA volume. The WGL
probe and `blender.exe --version` both succeeded on the WSL host; the OS WGL
probe passes at GL 4.3 core on virgl after the libzstd fix. This is **not** a
successful OS Windows Blender run, a GPU-backed Blender window, a Wine W3/W4
pass or a Blender acceptance claim.

## Volume

- WSL path: `/root/windows-blender-data-gpt.img` (in the
  `os-w6-driver-stage` distro).
- Size: 8,591,000,064 bytes; one 8192 MiB OS_DATA GPT partition at 1 MiB.
- SHA-256 after the two 2026-12-29 OS runs, the 2026-12-30 host-GL/
  diagnostic/fixed-kernel runs, v2 override staging and the current
  `prewarmed-no-menubuilder-trace`/`+loaddll` profile staging, after the
  no-winedevice and +wgl runs, the `prewarmed-no-winedevice-wgl` profile
  addition, the `libzstd.so.1` runtime fix, the GL 4.3 pass, the version and
  background Blender attempts, background/isolation profile staging,
  XKB/probe installation and the profile-switch/rollback verification:
  `f03caacb68a202843a27f67564cc100d4f7f34253f4e876b6ee4c8e4024745ba`.
- Filesystem: ext4, 1024-byte blocks, feature set
  `has_journal dir_index filetype extent sparse_super large_file` (the same
  minimal feature set as the existing 4 GiB OS data images).
- Host-side usage: the file is sparse; at staging time `du` was about 2.4 GiB
  with 2.2 GiB used in the filesystem and about 5.3 GiB free. The host C: drive
  had only about 2.0 GiB free after staging, so do not copy the sparse image to
  NTFS or keep large host-side duplicates.
- **The shared `/root/blender-data-gpt.img` used by Krita was not modified.**
  This volume is a separate file and must not be used for Krita runs.

Layout inside the ext4 (the OS mounts it at `/data`):

| Path | Content |
| --- | --- |
| `/data/system/wine/11.0` | pinned `wayland-gui` Wine 11.0 package with the three GL overlay modules |
| `/data/wine-runtime/gl` | OS-source glibc Mesa 26.3.1 (libEGL, libEGL_mesa, libgallium, DRI virtio_gpu, GBM, Wayland/EGL DSOs) |
| `/data/wine-runtime/lib` | 18-DSO Wine GUI closure (Wayland/xkb/font/fontconfig/std++/libzstd etc.) renamed from `gui-*`; `libzstd.so.1` added by the +wgl fix |
| `/data/wine-runtime/egl_vendor.json` | EGL vendor JSON pointing at `/data/wine-runtime/gl/libEGL_mesa.so.0` |
| `/data/blender-win` | official Windows Blender 5.2.6 tree (906 MiB; `blender.exe` 113,106,392 bytes) |
| `/data/archives` | retained `blender-5.2.6-windows-x64.zip` (405,737,032 bytes) |
| `/data/tests` | `wine-gl-x86_64.exe`, `wine-gl-i386.exe`, `wine-gui-x86_64.exe`, both static launchers |
| `/data/users/w3/wineprefixes/wblender` | Wine prefix, host-prewarmed with `wineboot --init` (394 MiB), so the launchers skip wineboot |
| `/data/share/fonts/dejavu`, `/data/system/fontconfig/fonts.conf` | minimal Wine font config |
| `/data/MANIFEST-WINDOWS-BLENDER.txt` | hashes, sizes, archive URL/SHA and host-validation notes |

Pinned inputs:

- Windows Blender URL:
  `https://ftp.blender.org/release/Blender5.2/blender-5.2.6-windows-x64.zip`
- Windows Blender archive size: 405,737,032 bytes; SHA-256
  `005457c5228eb777adadc3587a8d8eef864cac730b92001f6cffd1918c1f033e`.
- Wine `wayland-gui` package SHA-256:
  `427805ada3d6086678567dadb2d5f0d7a158e773a7c7c7952986a7361cd1a431`.
- GL overlay (see [wine-graphics.md](wine-graphics.md)):
  `win32u.so cbb85e65...`, `winewayland.so 5e658172...`,
  `opengl32.so 7163a078...`.

## Launchers

Both are static glibc 2.39 x86-64 `ET_EXEC` payloads and expect the volume to be
mounted at `/data`. They are built by
[build-linux-wine-gl-launcher.ps1](<../../scripts/build-linux-wine-gl-launcher.ps1>)
and installed at `/data/tests`:

| Launcher | SHA-256 | Behavior |
| --- | --- | --- |
| `wine-gl-launcher.elf` | `b599573c39d797c6e99622eefdf239432f33597d6f7520d659f7a7fc27517b78` | waits for `/os-wayland-0`; sets the runtime environment; runs wineboot only if the prefix lacks `system.reg`; runs `wine-gl-x86_64.exe`; prints the marker; exits 0 on `wine opengl test PASS` and prints `GL43=1` only for `CONTEXT=core43` |
| `wine-blender-launcher.elf` | `5d1b440c82e8067983c7a3a5c8ceadaa06ada08038d8808e38da1e71d06ffa44` | same setup; runs `/data/blender-win/blender.exe --version`; prints `WINE_BLENDER_MIN PASS` on exit 0 |

The launchers export:

```text
WAYLAND_DISPLAY=/os-wayland-0                (DISPLAY unset)
LD_LIBRARY_PATH=/data/wine-runtime/gl:/data/wine-runtime/lib
LIBGL_DRIVERS_PATH=/data/wine-runtime/gl/dri
GBM_BACKENDS_PATH=/data/wine-runtime/gl/gbm
MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu       (unless already set)
EGL_PLATFORM=wayland
__EGL_VENDOR_LIBRARY_FILENAMES=/data/wine-runtime/egl_vendor.json
EGL_VENDOR_LIBRARY_FILENAMES=/data/wine-runtime/egl_vendor.json
WINEPREFIX=/data/users/w3/wineprefixes/wblender
WINESERVER=/data/system/wine/11.0/bin/wineserver
WINEDLLPATH=/data/system/wine/11.0/lib/wine
FONTCONFIG_FILE=/data/system/fontconfig/fonts.conf
```

`WINE_HOST_TEST_NO_MESA_OVERRIDE=1` suppresses only the default
`MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu`; it is used by the host validator when
binding the host Mesa. It is not set in the OS image.

## Host validation (no QEMU)

- [host-validate-windows-blender-volume.sh](<../../scripts/host-validate-windows-blender-volume.sh>)
  mounts the image with a loop device, starts Weston 13 headless with the real
  `/os-wayland-0` socket, and runs the launchers in a private mount namespace
  with the volume bind-mounted at `/data`.
- For host GL, `/usr/lib/x86_64-linux-gnu` is bind-mounted over
  `/data/wine-runtime/gl` so the WSL host Mesa (llvmpipe) is used instead of
  the OS-only virgl Mesa. The on-disk volume is unchanged.
- The first GL-launcher run (log
  `build/windows-blender-volume-host-gl.log`) ran `wineboot --init` with status
  0 in the volume's prefix. A later validation run
  (`build/windows-blender-volume-host-gl3.log`) skipped wineboot and reported
  `linux-wine-gl: WINE_GL_PROBE PASS`, `GL43=1`, `CONTEXT=core43`,
  `GL_RENDERER=llvmpipe (LLVM 20.1.2, 256 bits)`.
- The Blender launcher
  (`build/windows-blender-volume-host-blender.log`) reported
  `Blender 5.2.6 LTS`, `build hash 7ff2de0bb2c1`, build platform Windows, exit
  status 0 and `linux-wine-blender: WINE_BLENDER_MIN PASS`.
- No Windows Blender window, viewport render or GPU context was exercised. The
  host GL result is llvmpipe, not virgl.
- A further host attempt with
  `blender.exe --background --factory-startup --python /data/tests/blender_bg_probe.py`
  (log `build/windows-blender-volume-host-blender-bg.log`) timed out after 300
  seconds with only the TBBmalloc warning in the log. The probe file remains in
  the volume, but **background/full Blender startup is not validated**; only
  `--version` is.

## QEMU next step

Use the lead-maintained `scripts/run-windows-blender-gl-qemu.sh` as the
reproducible runner; it exports `GALLIUM_DRIVER=d3d12` and captures the QEMU
host virgl maps again after GPU initialization. The command below is the
equivalent manual form for reference.

In this WSL host, `--display egl-headless` fails immediately with
`egl: no drm render node available`, and `--display none` fails with
`virtio-gpu-gl-pci: opengl is not available`. Use `--display gtk` with
`GALLIUM_DRIVER=d3d12`. The `GtkGLArea console lacks DMABUF support` /
`eglMakeCurrent failed` warnings are **not** evidence of guest virgl failure:
the known-passing Linux Blender GL 4.3 run has the same warnings and still
reports GL 4.3. Check the guest's `virtio-gpu: 3D virgl submit ready = 1` line,
the late host maps for the alternate `/root/virgl-ubo` `libvirglrenderer`, and
the guest serial markers instead.

The prepared ESPs are copies of the current Krita-tested
`build/round74-krita-esp`, with only `/linux-smoke.elf` replaced and its
Limine BLAKE2b module digest updated:

- `build/windows-blender-gl-esp` - `wine-gl-launcher.elf`
- `build/windows-blender-exe-esp` - `wine-blender-launcher.elf`
- `build/windows-blender-gl-esp-lba48` - the GL ESP with the fixed AHCI
  LBA48 driver; use this one for the 8 GiB volume (see the OS run below).
- `build/windows-blender-gl-diag-esp` - the fixed-AHCI ESP with the **v2**
  diagnostic launcher (counter/usleep syscall-500 sampling and configurable
  `WINEDLLOVERRIDES`); see
  [windows-blender-wine-diagnostics.md](windows-blender-wine-diagnostics.md).
  The v1 diagnostic ESP used in the 2026-12-30 run is preserved as
  `build/windows-blender-gl-diag-esp-v1`.
- `build/windows-blender-gl-diag-esp-futexfix` - the v2 diagnostic ESP with
  the candidate fixed kernel (`build/isolated-x86_64-kernel/kernel.elf`,
  SHA-256 `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`,
  Limine BLAKE2b-512 `78b9bb935f994b92abfad9346673b8c0ee150a6976be0204199720cc9e0487c9246ff4dcecca072bf74fc876c38d1dbe3dfca6582ca035e44aa8e7a518509585`),
  preserving the fixed AHCI LBA48 driver and the v2 launcher. The 2026-12-30
  retest (`build/windows-blender-gl-qemu-20261230T040752Z/`) still stopped at
  the same wineserver PC; see
  [the fixed-kernel retest](../evidence/wine-wayland-gui/20261229-windows-blender-futexfix-retest.md).

Use the existing current kernel/compositor in those ESPs. The volume is
self-contained for the Wine GUI/GL DSOs (the launcher sets `LD_LIBRARY_PATH`),
so no `-WineGuiRuntimeDirectory` is needed. The OS still needs the baseline
glibc modules already present in the ESP.

Prepare fresh OVMF variables (do not reuse the Krita QEMU vars):

```bash
cp /usr/share/OVMF/OVMF_VARS_4M.fd /root/os-ovmf-wblender-vars.fd
rm -f /tmp/os-wblender-qmp.sock \
  /mnt/c/Users/scree/Desktop/os/build/windows-blender-gl-serial.log
```

Run this only when the Krita QEMU is stopped; the WSL host has about 7 GiB of
memory and both VMs request 4 GiB.

```bash
qemu-system-x86_64 -machine q35 -cpu Westmere -m 4096 -smp 8 \
  -accel tcg,thread=multi,tb-size=1024 \
  -device intel-iommu \
  -device pcie-root-port,id=rp1,chassis=1,slot=1 \
  -device pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1 \
  -netdev user,id=net0 -device e1000e,netdev=net0,bus=rp1 \
  -device ich9-ahci,id=ahci2,bus=rp2 \
  -drive if=none,id=ahci-disk,format=raw,file=/root/windows-blender-data-gpt.img \
  -device ide-hd,drive=ahci-disk,bus=ahci2.0 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=/root/os-ovmf-wblender-vars.fd \
  -drive format=raw,file=fat:rw:/mnt/c/Users/scree/Desktop/os/build/windows-blender-gl-esp-lba48 \
  -serial file:/mnt/c/Users/scree/Desktop/os/build/windows-blender-gl-serial.log -serial null \
  -qmp unix:/tmp/os-wblender-qmp.sock,server=on,wait=off \
  -d guest_errors,cpu_reset -D /root/qemu-wblender-debug.log \
  -no-reboot -no-shutdown -display gtk,gl=on \
  -device pcie-root-port,id=rp3,chassis=3,slot=3 \
  -device virtio-gpu-gl-pci,bus=rp3,iommu_platform=on,vectors=0
```

For the Blender minimum start, replace both `gl` tokens in the ESP and serial
paths with `exe` (`windows-blender-exe-esp`, `windows-blender-exe-serial.log`).

Success markers to look for in the serial log:

- GL: `linux-wine-gl: WINE_GL_PROBE PASS`, the marker text and
  `GL_RENDERER=virgl (...)`, `GL_VERSION=4.2` or higher. `GL43=0` with only a
  legacy 4.2 context is not Blender acceptance.
- Blender: `Blender 5.2.6 LTS` and
  `linux-wine-blender: WINE_BLENDER_MIN PASS`.

In the OS both launchers use the volume's OS-source Mesa, not the host
host-Mesa bind used for host validation. The OS virgl default is still GL 4.2 (see
[blender-gpu-support.md](../blender-gpu-support.md)); a clean GL 4.3 host
remains a separate blocker. `blender.exe --version` does not create a window,
so this is not a Windows Blender GUI/GPU acceptance.

## OS execution attempts (2026-12-29)

Run logs are under `build/windows-blender-gl-qemu-20261229T213907Z/` and
`build/windows-blender-gl-qemu-20261229T214306Z/`.

**Attempt 1: 8 GiB volume, old ESP.** The OS mounted the RAM/ext4 boot volumes
but logged:

```text
storage: AHCI GPT is malformed or unsupported; refusing whole-disk fallback
linux-wine-gl: prefix setup failed: No such file or directory
linux-wine-gl: WINE_GL_PROBE FAILED stage=setup
```

The 8 GiB volume's GPT is valid (primary/backup CRCs, type GUID and geometry
were checked independently). The cause is the AHCI user driver
`kernel/user/ahci_dma_test.c` `issue_ata_poll()`: its LBA48 FIS put LBA[31:24]
in the wrong HOB register (`fis[8]` held bits 32-39). GPT parsing reads the
backup GPT at LBA 16,779,296, just above 2^24 sectors (8 GiB), so the backup
read failed and the parser rejected the disk. The fix sets the device register
to LBA[27:24], `fis[8]` to LBA[31:24], `fis[9]` to LBA[39:32] and `fis[10]` to
LBA[47:40]. The AHCI driver ELF was rebuilt with the same clang/lld flags and
placed in `build/windows-blender-gl-esp-lba48` with an updated Limine digest;
the kernel ELF was not rebuilt.

**Attempt 2: 8 GiB volume, fixed ESP.** The OS then logged:

```text
storage: dedicated OS data partition mounted writable at /data
linux-wine-gl: prefix system.reg exists; skipping wineboot --init
linux-wine-gl: running x86_64 WGL/OpenGL probe
```

No `WINE_GL_PROBE PASS`, `GL43` or failure marker appeared before the 30-minute
supervisor timeout. The serial log's last write was at 16:55:02 local, about 11
minutes after the probe started; QEMU stayed at about 117% CPU with the guest
paging footprint roughly stable until the timeout at 17:13. `WINEDEBUG=-all`
was set by the launcher, so the serial log contains no Wine loader output, and
the current launcher has no periodic guest thread-state output. The host QEMU
run also logged:

```text
libEGL warning: failed to get driver name for fd -1
MESA: error: ZINK: failed to choose pdev
libEGL warning: egl: failed to create dri2 screen
Gdk-WARNING: eglMakeCurrent failed
```

At the time this was read as a host GL problem. The 2026-12-30 runs below
correct that: the same GtkGLArea/`eglMakeCurrent` warnings occur in a
known-passing Linux Blender GL 4.3 run, so they are not evidence of guest virgl
failure. In WSL, `egl-headless` fails with no DRM render node and `-display
none` cannot provide OpenGL for `virtio-gpu-gl-pci`; GTK remains the only
usable display mode. The host virgl maps were captured after GPU
initialization in the later runs and do show the alternate
`/root/virgl-ubo/.../libvirglrenderer.so.1.8.8`.

This is a timeout, not an OS GL pass. The follow-up diagnostic run is recorded
below and in
[windows-blender-wine-diagnostics.md](windows-blender-wine-diagnostics.md).

## Host-GL retry and diagnostic run (2026-12-30 UTC)

Logs are under `build/windows-blender-gl-qemu-20261230T010833Z/` (egl-headless
probe), `...010858Z/` (display none probe), `...010909Z/` (normal GTK retry)
and `...012420Z/` (WINEDEBUG diagnostic). Details are also in
[20261229-windows-blender-gl-diagnostic.md](../evidence/wine-wayland-gui/20261229-windows-blender-gl-diagnostic.md).

### Display-mode probes

- `--display egl-headless`: QEMU exited before boot with
  `egl: no drm render node available` / `render node init failed`; no serial.
- `--display none`: QEMU exited before boot with
  `-device virtio-gpu-gl-pci,...: opengl is not available`; no serial.
- Both no-window modes are unusable in this WSL host. GTK is the only mode
  that provided OpenGL for the virtio-gpu-gl device.

### Normal GL retry (GTK, GALLIUM_DRIVER=d3d12)

The normal `build/windows-blender-gl-esp-lba48` run booted (`virtio-gpu: 3D
virgl submit ready = 1`), mounted `/data`, skipped the prewarmed wineboot and
started `linux-wine-gl: running x86_64 WGL/OpenGL probe`. No `WINE_GL_PROBE`
marker appeared; the supervisor stopped it at 900 s with result `TIMEOUT`.
The late host maps showed
`/root/virgl-ubo/lib/x86_64-linux-gnu/libvirglrenderer.so.1.8.8`. The host
`GtkGLArea console lacks DMABUF support` / `eglMakeCurrent failed` warnings were
present but are not evidence of guest virgl failure (the known-passing Linux
Blender GL 4.3 run has them). The normal run had `WINEDEBUG=-all`, so it does
not show loader progress.

### Diagnostic WINEDEBUG run (v1 launcher)

The diagnostic ESP used `WINEDEBUG=+loaddll,err+all`, prewarmed prefix and
SAMPLE_SECONDS=30. It logged 51 `loaddll:build_module` loads; the last was
`imm32.dll`, after processes `wineboot.exe`, `winemenubuilder.exe`,
`winedevice.exe` and `ntoskrnl.exe`. Serial then stopped at 20:35:02 local.
No new serial or DLL appeared for more than 10 minutes while QEMU stayed at
about 120% CPU. The 900 s supervisor was paused at 20:37 per the lead's
extension instruction, and the QEMU was stopped manually at 20:45:16 after the
10-minute no-output rule; the resumed supervisor then reported `TIMEOUT`.

QMP `info registers -a` samples during the quiet period showed one vCPU in
**user mode** at RIP `0x40023be0`/`0x40023bef` (migrating across CPUs) while
the others were idle. That offset matches the `wineserver` ELF's
`cancel_terminating_thread_asyncs` loop (`build/wine-wow64/rootfs/system/wine/11.0/bin/wineserver`
file offset 0x23be0, base 0x400000). This is strong
evidence of a **wineserver async-list spin**; the GL probe is never reached.
The syscall-500 per-CPU sampling markers are absent in this run (v1 launcher
bug; see the diagnostics document). A v2 launcher using a sleep counter and
`usleep` is built and staged, and the canonical
`build/windows-blender-gl-diag-esp` now contains it; the v1 ESP used here is
preserved as `build/windows-blender-gl-diag-esp-v1`. The v2 run is still to be
done. Final host maps at 20:44 confirm the alternate libvirglrenderer.

The follow-up host-only root-cause analysis is in
[20261229-wineserver-async-analysis.md](../evidence/wine-wayland-gui/20261229-wineserver-async-analysis.md).
It maps `0x23be0` to the source loop, documents the Wine threadpool-worker
retirement trigger (bug 60245), and records the OS signal/thread-exit
incompatibilities. Host controls on a separate volume copy reached the native
probe with the same prefix and with
`WINEDLLOVERRIDES=winemenubuilder.exe=d`; the LD_PRELOAD simulation of the OS's
parent/child-only signal policy denied 22 signals but did not by itself spin.
The v2 diagnostic launcher now supports `WINEDLLOVERRIDES`; profiles
`prewarmed-threadpool`, `prewarmed-no-menubuilder`,
`prewarmed-no-menubuilder-trace`, `prewarmed-no-winedevice` and
`prewarmed-no-wineboot` are staged.

## Real Windows Blender diagnostic launch (StageOnly)

Prepared 2026-12-30 without starting QEMU or mounting/altering the data disk.
See [the preparation evidence](../evidence/wine-wayland-gui/20261230-windows-blender-exe-prep.md).

- Inputs: `/data/blender-win/blender.exe` (113,106,392 bytes, official Windows
  Blender 5.2.6; host `--version` reports `build platform: Windows`),
  prefix `/data/users/w3/wineprefixes/wblender` (prewarmed).
- Launcher: `tests/linux_wine_blender_diag.c`, built as
  `build/x86-wine-blender-diag-launcher/wine-blender-launcher-diag.elf`
  (SHA-256 `c45595a1c132da5320289bf646e5f4bd3c9b91224489f668a214270e1c0de045`).
  `BLENDER_MODE=version|background|gui` (default version), plus
  `XKB_CONFIG_ROOT`; same diagnostic env and syscall-500 sampling.
- New ESP: `build/windows-blender-exe-diag-esp` (copy of the futexfix WGL ESP,
  same fixed kernel/AHCI; only `linux-smoke.elf` replaced).
- New runner: `scripts/run-windows-blender-exe-qemu.sh`, which stops on
  `linux-wine-blender: WINE_BLENDER_MIN/BG/GUI PASS|FAILED` and writes
  `build/windows-blender-exe-qemu-<UTC>/`; the original GL runner/ESP are
  untouched as the rollback path.
- Mode profiles in `config/` (now staged in the volume):
  `prewarmed-no-winedevice-wgl-blender-version`,
  `-background`, `-gui`.
- XKB/probes installed: `/data/system/X11/xkb` and
  `/data/tests/blender_bg_probe.py`/`blender_gui_probe.py` (the BG probe has a
  `.stageonly-bak` backup; the XKB tree and GUI probe are new). Installer:
  `scripts/stage-windows-blender-xkb.sh` (`--apply`, `--rollback`, `--check`);
  payloads under `build/windows-blender-xkb-stage` and
  `build/windows-blender-tests-stage`.

The active profile is now
`prewarmed-no-winedevice-wgl-blender-background`; the base
`prewarmed-no-menubuilder-trace` remains available for rollback. The first
version attempt used the existing `prewarmed-no-winedevice-wgl` profile and
the new ESP. Background/GUI use the new mode profiles; XKB/probes are installed.
The background preparation details are in
[the background-profile staging](../evidence/wine-wayland-gui/20261230-windows-blender-background-prep.md).

The 2026-12-30 version attempt
(`build/windows-blender-exe-qemu-20261230T171550Z/`) loaded 104 modules, last
`usd_ms.dll`, then mapped `OpenAL32.dll` without a loaddll completion and
stalled in client `win32u.so` at `0x1000effa7`; the background attempt
(`build/windows-blender-exe-qemu-20261230T181801Z/`) reached the same 104-module
point, OpenAL32 mapping, and PC. Both lacked an explorer process, produced no
Blender banner, no server spin and no WGL init; the PC was re-identified as
Wine raw-input `enumerate_devices()`, not DComposition. New noopenal,
rawinput-trace, explorer-pre-start and wineboot-pre-start profiles plus a
prestart ESP are staged for isolation. See
[the version-stall evidence](../evidence/wine-wayland-gui/20261230-windows-blender-exe-version-stall.md)
and [the background/isolation analysis](../evidence/wine-wayland-gui/20261230-windows-blender-background-isolation.md).
The 2026-12-30 pre-run StageOnly artifacts remain the rollback/reference set.

```bash
scripts/run-windows-blender-exe-qemu.sh \
  --esp build/windows-blender-exe-diag-esp \
  --image /root/windows-blender-data-gpt.img \
  --timeout 3600 --display gtk --smp 8 --mem 4096
```

Expected `--version` markers: `Blender 5.2.6 LTS`, `build platform: Windows`,
`linux-wine-blender: WINE_BLENDER_MIN PASS`; failure:
`linux-wine-blender: WINE_BLENDER_MIN FAILED`. Background and GUI use
`WINE_BLENDER_BG`/`WINE_BLENDER_GUI` markers.

## Files

- [stage-windows-blender-volume.sh](<../../scripts/stage-windows-blender-volume.sh>)
  - creates the volume, stages the package/overlay/runtime/archive and writes
  the manifest. It refuses to overwrite an existing image.
- [make-os-data-gpt-blank-image.py](<../../scripts/make-os-data-gpt-blank-image.py>)
  - sparse OS_DATA GPT creator used by the volume stager.
- [host-validate-windows-blender-volume.sh](<../../scripts/host-validate-windows-blender-volume.sh>)
  - host-only validation and launcher installer.
- [linux_wine_gl_launcher.c](<../../tests/linux_wine_gl_launcher.c>) and
  [linux_wine_blender_launcher.c](<../../tests/linux_wine_blender_launcher.c>) - launcher sources.
- [build-linux-wine-gl-launcher.ps1](<../../scripts/build-linux-wine-gl-launcher.ps1>)
  - static launcher builder.

This is not a Windows Blender, Wine W3/W4/W5/W6 or SteamSetup acceptance
result.

