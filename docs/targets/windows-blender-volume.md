# Windows Blender 5.2.6 data volume and OS launchers

Status: **volume staged; GL launcher and Blender minimum-start launcher are
host-validated; no QEMU/OS run yet** (2026-12-29). The pinned Windows Blender
archive is staged inside a dedicated 8 GiB OS_DATA volume. The two static Linux
launchers run the Wine GL probe and the official `blender.exe --version`; both
succeeded on the WSL host with a host-Mesa bind, with the real `/data` paths and
the bundled Wine runtime. This is host-only evidence. It is **not** an OS
result, a GPU-backed Blender window, a Wine W3/W4 pass or a Blender acceptance
claim.

## Volume

- WSL path: `/root/windows-blender-data-gpt.img` (in the
  `os-w6-driver-stage` distro).
- Size: 8,591,000,064 bytes; one 8192 MiB OS_DATA GPT partition at 1 MiB.
- SHA-256 of the final image state after the last host check:
  `d41406261468a58379535dc66e06bd3459e3f7d64442328536dcc5d63cb2b449`.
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
| `/data/wine-runtime/lib` | 17-DSO Wine GUI closure (Wayland/xkb/font/fontconfig/std++ etc.) renamed from `gui-*` |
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

The prepared ESPs are copies of the current Krita-tested
`build/round74-krita-esp`, with only `/linux-smoke.elf` replaced and its
Limine BLAKE2b module digest updated:

- `build/windows-blender-gl-esp` -`wine-gl-launcher.elf`
- `build/windows-blender-exe-esp` -`wine-blender-launcher.elf`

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
qemu-system-x86_64 -machine q35 -cpu Westmere -m 4096 -smp 4 \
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
  -drive format=raw,file=fat:rw:/mnt/c/Users/scree/Desktop/os/build/windows-blender-gl-esp \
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

