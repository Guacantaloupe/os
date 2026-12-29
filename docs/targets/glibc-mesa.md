# OS-source glibc Mesa 26.3.1, libglvnd 1.7.0, libdrm 2.4.133 and Wayland for Blender

Status: **the pinned Mesa 26.3.1, libglvnd 1.7.0, libdrm 2.4.133 and Wayland
1.26 source trees have been built as a glibc-linked runtime.  The headless
Blender GPU probe passes, and the Wayland GUI now reaches a composited
linux-dmabuf window with a passing GUI probe (`BLENDER_GUI_PROBE PASS`,
1280x720, Layout workspace, `virgl` / D3D12, Mesa 26.3.1).** This replaces the
Ubuntu host Mesa 25.2.8 bridge and host libglvnd/libdrm libraries in the Blender
data image.  It is not a self-hosted OS build yet: the compiler, glibc
development environment, libstdc++, X11/xcb, libpciaccess/udev, libexpat/zstd,
libxkbcommon and other system DSOs are still host Ubuntu 24.04 artifacts.

## Build

The build uses `third_party/mesa-26.3.1` (the same pinned source as the OS
mlibc Mesa build), compiled with the Ubuntu 24.04 WSL gcc 13.3 / glibc 2.39
toolchain and Meson 1.13.1.  The tested configuration is:

```text
-Dbuildtype=release -Dstrip=true
-Dplatforms=wayland
-Dgallium-drivers=virgl -Dvulkan-drivers=
-Dglx=disabled -Degl=enabled -Dgbm=enabled
-Dllvm=disabled -Dglvnd=enabled
-Dbuild-tests=false -Dtools=
-Dgallium-va=disabled -Dvideo-codecs=
```

The resulting runtimes are:

- `libEGL_mesa.so.0` — Mesa's GLVND EGL vendor, with the self-built libglvnd
  `libEGL.so.1`/`libGL.so.1`/`libGLX.so.0`/`libGLdispatch.so.0` around it;
- `libgallium-26.3.1.so` and `libgbm.so.1`;
- `gbm/dri_gbm.so` for the GBM device path;
- an EGL vendor JSON whose `library_path` points at
  `/data/blender/lib/libEGL_mesa.so.0`.

The build recipe is
[scripts/build-mesa-glibc.sh](../../scripts/build-mesa-glibc.sh).  It requires
ninja, libdrm-dev, libzstd-dev, libudev-dev, libexpat1-dev, libglvnd-dev,
patchelf and a Python venv with Meson >=1.5, mako, PyYAML and packaging; the
prerequisites are listed in the script.  `patchelf --set-rpath '$ORIGIN'` makes
both the vendor library and the flat runtime find their neighboring
`libgallium`/`libgbm` instead of Meson's build-tree directory.

The runtime is overlaid into a Blender GPT/ext4 data image with
[scripts/stage-linux-blender-image-glibc-mesa.sh](../../scripts/stage-linux-blender-image-glibc-mesa.sh).
That script requires the image's existing GLVND `libEGL.so.1` and refuses to
overlay onto a non-GLVND `libEGL` (the failure mode described below).

## libglvnd 1.7.0

The next host dependency, libglvnd, was also replaced.  The vendored source is
`third_party/libglvnd-1.7.0` (upstream v1.7.0 tarball SHA-256
`073e7292788d4d3eeb45ea6c7bdcce9bfdb3b3eef8d7dbd47f2f30dce046ef98`).  It is
built with Meson against the Ubuntu 24.04 glibc 2.39 toolchain with:

```text
-Dbuildtype=release -Dstrip=true -Dx11=enabled -Dglx=enabled -Degl=true
```

The resulting `libEGL.so.1`, `libGL.so.1`, `libGLX.so.0`,
`libGLdispatch.so.0`, `libOpenGL.so.0`, `libGLESv1_CM.so.1` and
`libGLESv2.so.2` are patched to RUNPATH `$ORIGIN` and installed in
`/data/blender/lib`, replacing the host Ubuntu libglvnd files.  Build recipe:
[scripts/build-libglvnd-glibc.sh](../../scripts/build-libglvnd-glibc.sh).
[scripts/assemble-linux-blender-glibc-runtime.sh](../../scripts/assemble-linux-blender-glibc-runtime.sh)
merges the Mesa, libglvnd, libdrm and Wayland runtime trees for
`scripts/stage-linux-blender-image-glibc-mesa.sh`.

The image's GLVND and Mesa library hashes were verified against the local
builds (`libEGL`, `libGL`, `libGLX`, `libGLdispatch`, `libEGL_mesa`,
`libgallium`, `libgbm`), so the validated run does not load the host Mesa or
host GLVND libraries even though those files remain in the baseline image as
fallbacks.  After replacing libdrm as well, the EGL/libGL probe and the full
Blender headless probe again passed; the image's `libdrm.so.2`,
`libdrm_amdgpu.so.1` and `libdrm_intel.so.1` hashes matched the local build.
Validation record:
[libdrm self-build](../evidence/linux-blender-headless/20261228-libdrm-selfbuild.md).

## libdrm 2.4.133

The host libdrm runtime was replaced by a glibc x86-64 build of the vendored
`third_party/libdrm-2.4.133` source (the same 2.4.133 tree used by the Mesa
build's libdrm subproject).  Build:

```text
-Dbuildtype=release -Dstrip=true -Dtests=false \
-Dman-pages=disabled -Dvalgrind=disabled
```

Outputs installed under `/data/blender/lib`: `libdrm.so.2`,
`libdrm_amdgpu.so.1`, `libdrm_intel.so.1`, `libdrm_nouveau.so.2` and
`libdrm_radeon.so.1`, with RUNPATH `$ORIGIN`.  Build recipe:
[scripts/build-libdrm-glibc.sh](../../scripts/build-libdrm-glibc.sh).
`libdrm_intel.so.1` still depends on the host `libpciaccess.so.0`; libdrm's
other outputs depend only on libc.

## Wayland GUI bring-up

For the Wayland GUI path, Wayland 1.26.0 (already vendored) and
wayland-protocols 1.49 (vendored as `third_party/wayland-protocols-1.49`) are
built for glibc with:

```text
-Dlibraries=true -Dscanner=true -Dtests=false -Ddocumentation=false -Ddtd_validation=false
```

[scripts/build-wayland-glibc.sh](../../scripts/build-wayland-glibc.sh) installs
the headers/scanner/pkg-config prefix and writes `libwayland-client.so.0`,
`libwayland-egl.so.1` and `libwayland-cursor.so.0`.  Mesa 26.3.1 is then
configured with `-Dplatforms=wayland` plus the existing surfaceless/drm
platforms; `scripts/build-mesa-glibc.sh` now requires a Wayland prefix built by
that script.

The GUI launcher (`-WaylandGui` in `scripts/build-linux-blender-launcher.ps1`)
sets `WAYLAND_DISPLAY=/os-wayland-0`, `EGL_PLATFORM=wayland`,
`XKB_CONFIG_ROOT=/data/blender/share/xkb`, and waits for the compositor socket
before running Blender without `--background`.  The image also contains the
former Wine GUI runtime's glibc `libxkbcommon.so.0` and XKB data from the host
`/usr/share/X11/xkb`.

Observed result: the compositor reached
`Wayland compositor service ready at /os-wayland-0`; Blender connected and
created an xdg_toplevel with app_id `"blender"` and title
`"(Unsaved) - Blender 5.2.6 LTS"`; `Wayland linux-dmabuf surface composed`
appeared; Blender reported
`Using GPU "Mesa virgl (D3D12 (...)) 4.3 (Core Profile) Mesa 26.3.1"` and the
GUI probe completed:

```text
BLENDER_GUI_BACKGROUND False
BLENDER_GUI_WINDOWS 1
BLENDER_GUI_WINDOW_SIZE 1280 720
BLENDER_GUI_WORKSPACE Layout
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
BLENDER_GUI_PROBE PASS
linux-blender: Blender exit status 0
```

This required four OS-side fixes: (1) the render node now implements
`DRM_IOCTL_PRIME_HANDLE_TO_FD`, exporting a MemoryObject-backed dmabuf that the
compositor imports through `zwp_linux_dmabuf_v1`; (2) the glibc Mesa build
installs its own `libgallium-26.3.1.so` as `lib/dri/virtio_gpu_dri.so` instead
of the old host driver; (3) GPU resources and native capabilities were raised
from 64/128 to 1024/2048 after the UI exceeded the old table
(`virtio-gpu: 3D resource table full = 256`); (4) the persistent compositor
uses a 30-minute xdg ping timeout so long TCG UI startup is not treated as an
unresponsive client (demo ping-timeout self-tests retain 60 seconds).
Evidence: `build/round61-blender-wayland-gui-pass.log` and
[the Wayland GUI PASS record](../evidence/linux-blender-headless/20261228-blender-wayland-gui-pass.md).

## GLVND integration finding

Building Mesa with `-Dglvnd=disabled` produced a direct `libEGL.so.1`.  The
lightweight probe could create a GL 4.3 core context through that library, but
Blender failed with `EGL_BAD_MATCH` followed by
`std::logic_error: basic_string: construction from null`:

```text
GLIBC_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_GL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_LIBGL_RENDERER (null)
GLIBC_LIBGL_VERSION (null)
```

The direct EGL vendor and the host GLVND `libGL` did not share a dispatch
context.  Rebuilding Mesa with `-Dglvnd=enabled` and using the host GLVND
`libEGL.so.1` fixed both paths: the same probe now reports non-null
`GLIBC_LIBGL_RENDERER virgl ...` and `GLIBC_LIBGL_VERSION 4.3 (Core Profile)
Mesa 26.3.1`, and Blender's headless probe completes.  That initial fix used
the host GLVND; the host libraries have since been replaced by the self-built
libglvnd 1.7.0 described above.

## Validation

Lightweight glibc EGL/libGL probe (headless MesaOnly profile, no compositor):

```text
GLIBC_EGL_VERSION 1.5
GLIBC_EGL_VENDOR Mesa Project
GLIBC_EGL_CONTEXT 4.3-core
GLIBC_GL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_GL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_LIBGL_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
GLIBC_LIBGL_VERSION 4.3 (Core Profile) Mesa 26.3.1
GLIBC_EGL_PROBE PASS
```

Full Blender 5.2.6 headless probe with this Mesa:

```text
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
BLENDER_GPU_VENDOR Mesa
BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
linux-blender: Blender exit status 0
linux-blender: blender-headless PASS
```

Evidence:

- `build/round56-blender-glibc-mesa-glvnd-pass.log`
- `build/round56-glibc-mesa-glvnd-egl-probe-pass.log`
- `build/round56-glibc-mesa-reproducible-probe.log` (script-built runtime)
- `build/round56-glibc-mesa-final-probe.log` (committed probe build script)
- `build/round57-glibc-mesa-probe-ext4-cache.log` (HOME/XDG cache on ext4)
- `build/round58-libglvnd-egl-probe.log` (self-built GLVND probe)
- `build/round58-blender-libglvnd-selfbuild-pass.log` (self-built GLVND Blender)
- `build/round59-libdrm-egl-probe.log` (self-built libdrm probe)
- `build/round59-blender-libdrm-selfbuild-pass.log` (libdrm Blender pass)
- `build/round60-blender-wayland-gui-attempt.log` (Wayland window attempt,
  partial)
- `build/round61-blender-wayland-gui-pass.log` (Wayland GUI probe PASS)
- `build/round61-drm-prime-smoke.log` (PRIME handle-to-fd export smoke)
- `build/round61-final-abi60-prime-smoke.log` (final ABI 1.60 PRIME recheck)
- `build/round56-glibc-mesa-egl-probe-pass.log` (direct non-GLVND diagnostic)
- `build/round56-blender-glibc-mesa-fail.log` (direct non-GLVND failure)
- `build/round56-glibc-mesa-libgl-mismatch.log` (glvnd libGL null proof)

Validation record:
[libglvnd self-build](../evidence/linux-blender-headless/20261228-libglvnd-selfbuild.md).

The build script was run independently to produce
`build/mesa-glibc-os-runtime`; that rebuild passed the GLVND EGL/libGL probe.
The stage script was then used to re-overlay the data image, and the final
committed probe build passed again.

After replacing host GLVND with the self-built libglvnd 1.7.0 runtime, the same
EGL/libGL probe and full Blender headless probe passed with the same Mesa
26.3.1 markers.  The image hash check confirmed that the selected `libEGL`,
`libGL`, `libGLX`, `libGLdispatch`, `libEGL_mesa`, `libgallium` and `libgbm`
files were the locally built ones, not the host baseline copies.

## GL 4.3 uniform-block limitation

The guest GL version is still 4.2 because the guest exposes 13 vertex uniform
blocks while GL 4.3 requires 14.  This is not a simple missing Mesa feature:

- Mesa's `src/mesa/state_tracker/st_extensions.c` sets
  `MaxUniformBlocks = shader_caps[sh].max_const_buffers - 1`, reserving the
  first constant buffer for ordinary uniforms.
- The host virgl caps path reports the host `GL_MAX_VERTEX_UNIFORM_BLOCKS`
  plus one for that ordinary block and minus one for its own `VirglBlock`
  helper block.  On the WSL D3D12 host, the host limit is 14, so the guest
  capset is 14 and Mesa exposes 13.
- Upstream has the same one-block gap for hosts with exactly 14 vertex uniform
  blocks.  A clean GL 4.3 result needs a host/virglrenderer path that exposes
  an additional block (or a change to the helper-block reservation), not a
  guest-side override.  The current `MESA_GL_VERSION_OVERRIDE=4.3FC` remains
  diagnostic only.
- An alternate host build now reports the ordinary slot without deducting the
  optional helper slot (`caps->v1.max_uniform_blocks = max + 1`), selected with
  `LD_LIBRARY_PATH` via `scripts/build-host-virglrenderer-ubo15.sh`.  With it,
  the official headless Blender 5.2.6 probe reports GL 4.3 Core with no guest
  override; the result and its limits are in
  [the clean GL 4.3 record](../evidence/linux-blender-headless/20261229-clean-gl43-ubo15.md).
  This does not make the stock host GL 4.3 and is not a general conformance
  claim for workloads that also require the `VirglBlock` helper.

## Limits

- libstdc++, X11/xcb, libpciaccess/udev, libexpat, libzstd and the Ubuntu
  glibc toolchain/runtime remain host artifacts.  Mesa, libglvnd and libdrm
  themselves are built from vendored upstream source; this is still a
  bring-up milestone, not a self-hosting claim.
- The guest virgl capset still exposes 13 vertex uniform blocks while GL 4.3
  requires 14.  The launcher still sets the diagnostic
  `MESA_GL_VERSION_OVERRIDE=4.3FC`; a clean GL 4.3 result is not available.
- `EGL_BAD_MATCH` warnings still precede the successful context.
- The lightweight probe originally logged a failed `MAP_SHARED|MAP_FIXED`
  mapping of a regular VFS file (`fd=6`, 513 pages, `EINVAL` at the backing
  stage).  This was Mesa's shader-cache file being placed on the root
  filesystem when the probe had no home/cache directory.  With
  `HOME=/data/users/blender` and `XDG_CACHE_HOME=/data/users/blender/cache`
  on the ext4 data image the mapping succeeds and the probe passes without
  that message; the final Blender run likewise had no failure.  Shared
  writable file mapping on the root filesystem remains an OS capability gap.
- Blender's GPU resources are retired rather than reclaimed to avoid QEMU's
  `RESOURCE_UNREF` stall with a live backing.  The 1024-resource table is a
  raised bound, not lifetime reclamation; long UI sessions and multiple GPU
  applications can still exhaust it.
- The persistent compositor's unresponsive-client ping timeout is 30 minutes;
  demo/server self-tests keep 60 seconds.  A hung persistent client is
  therefore only detected after 30 minutes.
- No Eevee/Workbench viewport render, Cycles GPU backend, Windows Blender,
  Krita/VLC/OBS/Chrome/VS Code result is implied.  The Wayland GUI window,
  dmabuf composition and GUI probe pass, but broader app compatibility and
  clean GL 4.3 remain open.
