# B3: Linux Blender 5.2.6 dependency closure

Status: **official archive pinned, staged into the OS, and Blender 5.2.6's
headless GPU probe passes through the OS render node using glibc Mesa 26.3.1
built from the OS-pinned Mesa source (GLVND vendor).** The Ubuntu host Mesa
25.2.8 bridge, host libglvnd and host libdrm have been replaced by OS-source
Mesa 26.3.1, self-built libglvnd 1.7.0 and self-built libdrm 2.4.133; host
system DSOs/toolchain remain. The stock host virgl path still reports GL 4.2,
but an alternate host virglrenderer build now passes the headless probe at GL
4.3 Core without a guest version override
([evidence](../evidence/linux-blender-headless/20261229-clean-gl43-ubo15.md)).
The Wayland GUI now composites a linux-dmabuf window and completes the GUI
probe (see below). This is not a Windows Blender result.

## Pinned archive

- Release: **Blender 5.2.6 LTS** (`blender-v5.2-release`)
- Build hash: `7ff2de0bb2c1`, built 2026-12-15 01:35:40 UTC
- File: `blender-5.2.6-linux-x64.tar.xz`
- Size: 384,196,244 bytes
- SHA-256:
  `cb46b4a3f2cb033e4a1813d024ca5b184bd8738194e5aca8e6d313cd8a4cde4e`
- Source: https://ftp.blender.org/release/Blender5.2/
- Extracted tree: 1.2 GiB. The executable is 174 MB with
  `RUNPATH=$ORIGIN/lib`.

## Host baseline

The archive was extracted and verified on WSL2 Ubuntu 24.04 (glibc 2.39),
using the host D3D12 OpenGL 4.6 environment. This establishes that the official
package is intact and that its GPU path works on a supported host; it is not a
guest result.

```text
$ blender --version
Blender 5.2.6 LTS
	build date: 2026-12-15
	build time: 01:35:40
	build hash: 7ff2de0bb2c1
	build branch: blender-v5.2-release
	build platform: Linux
```

Headless GPU probe:

```text
$ GALLIUM_DRIVER=d3d12 blender --background --factory-startup \
    --gpu-backend opengl --python blender_gpu_probe.py
BLENDER_GPU_BACKEND OPENGL
BLENDER_GPU_RENDERER D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)
BLENDER_GPU_VENDOR Microsoft Corporation
BLENDER_GPU_VERSION 4.6 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)">]
```

The host initially lacked `libSM.so.6` and `libICE.so.6` (installed from
`libsm6`/`libice6` for the baseline). The archive itself bundles most of its
large libraries.

Evidence:

- `build/blender-5.2.6-linux-x64.ldd.txt`
- `build/blender-host-version.log`
- `build/blender-host-gpu-probe.log`
- `build/blender_gpu_probe.py`
- `build/blender-data-gpt.img` (retained OS data image)

The pinned archive and extracted host tree were removed during a disk-space
cleanup after staging; their SHA-256 and host findings are recorded above. The
host logs and dependency report were retained.

## OS staging progress

The archive and its extracted tree were removed during a disk-space cleanup
after the OS image was staged; the pinned hash and host logs remain, and the
retained 4 GiB image is `build/blender-data-gpt.img`.

- **Data image.** `scripts/stage-linux-blender.py` materializes the official
  tree under `/data/blender`, installs the probe under `/data/tests`, creates
  user directories, and builds a 4096 MiB ext4 image wrapped in GPT. The
  retained baseline image is 4,296,032,768 bytes (SHA-256
  `04e3cd5d4aabba67e0250e9a47beb8f819225e14002c473d09b8d5478c418d39`). The
  glibc Mesa 26.3.1 validation used a WSL-local copy of that image after
  overlaying the OS-source Mesa runtime; the original host-Mesa image was kept
  as `/root/blender-data-gpt-hostmesa.img`. The overlay is reproducible with
  `scripts/stage-linux-blender-image-glibc-mesa.sh` (see
  [glibc-mesa.md](glibc-mesa.md)); the baseline C image still contains the
  original host-Mesa vendor files.
- **Linux launcher.** `tests/linux_blender_launcher.c` and
  `scripts/build-linux-blender-launcher.ps1` build a static glibc
  x86-64 `ET_EXEC` booted as `linux:smoke`. It sets a headless EGL environment,
  forks/execs `/data/blender/blender` with `--background --factory-startup
  --gpu-backend opengl --python /data/tests/blender_gpu_probe.py`, and reports
  the exit status. The probe file is still the pinned host probe.
- **glibc runtime closure.** The pinned glibc 2.39 baseline remains in boot
  modules. `scripts/stage-linux-blender-runtime.sh` builds an external DSO
  closure under `/data/blender/lib`: libstdc++, X11/xcb/system libraries, and
  the initial host Ubuntu 24.04 glibc Mesa EGL stack (libEGL, libEGL_mesa,
  libgallium, libLLVM, libdrm, libgbm, and the `virtio_gpu_dri.so` DRI driver).
  Blender is a glibc binary; the OS's existing Mesa artifacts are mlibc-linked
  and cannot be loaded into it. The host Mesa bridge described here was later
  replaced by the glibc Mesa 26.3.1 build below; the remaining host DSOs
  (libstdc++, X11, libpciaccess/udev, libexpat, libzstd) are still part of the
  bring-up closure, while libglvnd and libdrm are now self-built.
- **OS-source glibc Mesa 26.3.1.** The pinned `third_party/mesa-26.3.1` source
  was built with the Ubuntu 24.04 glibc 2.39 / gcc 13.3 toolchain as a
  glibc-linked, GLVND-enabled headless virgl stack (EGL, GBM, no LLVM, no GLX).
  `libEGL_mesa.so.0`, `libgallium-26.3.1.so`, `libgbm.so.1` and the GBM DRI
  backend now replace the Ubuntu host Mesa 25.2.8 vendor in
  `/data/blender/lib`; the EGL vendor JSON points at the new vendor.  Build and
  overlay recipes are `scripts/build-mesa-glibc.sh` and
  `scripts/stage-linux-blender-image-glibc-mesa.sh`; details are in
  [glibc-mesa.md](glibc-mesa.md).  A non-GLVND direct `libEGL` build was
  rejected: its EGL context reported GL 4.3/virgl via
  `eglGetProcAddress`, but the host GLVND `libGL` returned null for
  `glGetString`, causing Blender's `basic_string: construction from null`.
  With the GLVND vendor and a GLVND `libEGL.so.1` both EGL and libGL paths
  report virgl/GL 4.3.  The host GLVND runtime has since been replaced by the
  self-built libglvnd 1.7.0 described below; glibc toolchain/dev DSOs and other
  system libraries are still host artifacts, so this is not a self-hosted OS
  build.
- **Large executable loading.** The Blender executable is 174,314,752 bytes and
  its PT_LOAD total is about 198 MiB, exceeding the old 16 MiB
  `LINUX_EXEC_IMAGE_BYTES`/`ELF64_MAX_IMAGE_BYTES` limits and the 64 MiB kernel
  heap. The Linux exec path now accepts up to 256 MiB, keeps images larger than
  8 MiB in contiguous pmm frames, and reads large Linux exec images in 256 KiB
  VFS chunks. The 174 MB ELF and its dynamic linker now load in the OS.
- **Memory/mmap limits.** The x86-64 Linux ABI now allows 512 MiB per mapping
  (`LINUX_MMAP_MAX_PAGES = 131072`) and 3 GiB per process, and the x86-64 VMM
  has a matching 512 MiB mapping bound. This covers the 141.6 MiB libusd
  mapping, the 512 MiB-class address reservations and the Blender library
  closure. The frontend range checks and pmm-backed large images are covered
  by Blender startup; the full objective still needs targeted regression tests.
- **lwext4 ABI hazard fixed.** `lwext4.a` is a prebuilt archive containing
  the VFS backend wrapper. A stale backend compiled before the trailing
  `shared_pages` field was added caused `vfs_shared_get_pages` to read past the
  object and jump to garbage. The archive was rebuilt (`lwext4_vfs_backend`
  size 0xb8) and the isolated kernel build now rebuilds lwext4 when its inputs
  are newer than the archive.
- **CPU clock compatibility.** Blender/TBB/libiomp5 use
  `clock_gettime(CLOCK_PROCESS_CPUTIME_ID)` and
  `CLOCK_THREAD_CPUTIME_ID`. The x86-64 ABI previously returned `EINVAL` for
  both, causing a `clock_gettime` spin. It now returns `group_vruntime` and
  `cpu_ticks` at the kernel 100 Hz tick rate, and supports the monotonic-raw,
  realtime-coarse and boottime clock IDs used by the runtime.
- **GPU provider startup.** A headless MesaOnly run reached `GET_CAPS` but
  blocked because the GPU 2D driver process had not been started (its manifest
  was registered, but the kernel only starts the output/render provider when a
  Wayland compositor/demo is present and no provider is actually servicing the
  render endpoint). Staging with the Wayland-only profile starts manifest 12
  (`driver:virtio-gpu-2d-x86_64`) and logs `gpu-output: started provider` and
  `gpu-render: provider count=1`; the 2D driver reports both 3D capsets
  (capset 1: 308 bytes, capset 2: 1384 bytes) and a passing capset-blob selftest.
  The kernel now also starts a registered render-role provider when no Wayland
  session/demo is present. A headless MesaOnly run logs
  `driver-manager: started manifest 12 (virtio-gpu-2d-x86_64)` and
  `gpu-render: started headless provider manifest=12 slot=2` with no
  compositor module, and the 2D driver completes the same capset-blob selftest.
  This headless provider path is used by the second passing Blender run below.
- **Guest CPU.** The official binary is built for x86-64-v2 and exits with
  `Blender requires a CPU with SSE42 support` on QEMU's default qemu64 CPU.
  A WSL/QEMU run needs an SSE4.2-capable model (Westmere was used). `-cpu max`
  exposed too many features for the boot-time compat32 LDT/signal selftest and
  caused a panic; a constrained CPU model is required.
- **Headless GPU probe passes.** Both the Wayland-only profile and the headless
  MesaOnly profile (no compositor module) started a GPU render provider, reached
  `/data/tests/blender_gpu_probe.py`, loaded libEGL and completed the probe with
  exit status 0. The retained logs record:

  ```text
  BLENDER_GPU_BACKEND OPENGL
  BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
  BLENDER_GPU_VENDOR Mesa
  BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 25.2.8-0ubuntu0.24.04.5
  BLENDER_GPU_DEVICES [<GPUDevice index=0 identifier="OPENGL" name="virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))">]
  linux-blender: Blender exit status 0
  linux-blender: blender-headless PASS
  ```

  These earlier runs used `-cpu Westmere`, the diagnostic launcher built with
  `BLENDER_FORCE_GL43` (`MESA_GL_VERSION_OVERRIDE=4.3FC`), and the host Ubuntu
  24.04 glibc Mesa bridge in `/data/blender/lib`. The first run used the
  Wayland-only profile (`gpu-output: started provider`); the second used the
  headless MesaOnly profile and logged
  `gpu-render: started headless provider manifest=12 slot=2` with no Wayland
  compositor module. Both emitted several `EGL_BAD_MATCH` warnings before the
  GPU debug callback and probe completed. The GPU chain is Blender -> host
  glibc Mesa EGL/virgl DRI -> OS `/dev/dri/renderD128` -> virtio-gpu 2D driver
  -> QEMU virglrenderer -> host Mesa D3D12. This is a real headless Blender GPU
  result through the OS GPU driver in both Wayland and headless provider
  configurations, but not a clean GL 4.3 conformance result, not an OS-owned
  Mesa result, and not a GUI result. Evidence:
  `build/round53-blender-headless-wayland-pass.log` and
  `build/round55-blender-headless-provider-pass.log` (plus matching `.err`
  logs). Validation records:
  [Wayland provider pass](../evidence/linux-blender-headless/20261228.md) and
  [headless provider pass](../evidence/linux-blender-headless/20261228-headless-provider.md).
- **OS-source glibc Mesa Blender pass.** After replacing the host Mesa vendor
  with the OS-source glibc Mesa 26.3.1 GLVND stack, the headless MesaOnly
  Blender run completed with:

  ```text
  BLENDER_GPU_RENDERER virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))
  BLENDER_GPU_VENDOR Mesa
  BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1
  linux-blender: Blender exit status 0
  linux-blender: blender-headless PASS
  ```

  The run used `-cpu Westmere`, the diagnostic launcher built with
  `BLENDER_FORCE_GL43`, the headless MesaOnly profile (no compositor) and the
  GLVND EGL path with the OS-source `libEGL_mesa.so.0` vendor.  It still emits
  `EGL_BAD_MATCH` warnings and still requires the GL override.  Evidence:
  `build/round56-blender-glibc-mesa-glvnd-pass.log` and
  `build/round56-glibc-mesa-glvnd-egl-probe-pass.log`.  The earlier host-Mesa
  passes remain in the logs above as history; the host Mesa 25.2.8 vendor is no
  longer selected.
- **Self-built libglvnd 1.7.0.** The host GLVND runtime has been replaced by
  vendored libglvnd 1.7.0 built with the glibc 2.39 toolchain (`x11`, `glx`,
  `egl` enabled).  The resulting `libEGL`, `libGL`, `libGLX`, `libGLdispatch`,
  `libOpenGL` and GLES libraries are patched to RUNPATH `$ORIGIN` and installed
  in `/data/blender/lib`.  Recipes:
  `scripts/build-libglvnd-glibc.sh`,
  `scripts/build-wayland-glibc.sh` and
  `scripts/assemble-linux-blender-glibc-runtime.sh` (now with
  `--wayland-runtime`), then
  `scripts/stage-linux-blender-image-glibc-mesa.sh`.  The image's GLVND and
  Mesa library hashes match the local builds.  With this runtime the EGL/libGL
  probe and the full Blender headless probe pass with the same Mesa 26.3.1
  markers.  Evidence: `build/round58-libglvnd-egl-probe.log` and
  `build/round58-blender-libglvnd-selfbuild-pass.log`; details in
  [glibc-mesa.md](glibc-mesa.md).
- **Self-built libdrm 2.4.133.** The host libdrm runtime was replaced by a
  glibc build of the vendored `third_party/libdrm-2.4.133` source.
  `libdrm.so.2`, `libdrm_amdgpu.so.1`, `libdrm_intel.so.1`,
  `libdrm_nouveau.so.2` and `libdrm_radeon.so.1` are installed with RUNPATH
  `$ORIGIN`; recipe: `scripts/build-libdrm-glibc.sh`.  The image hashes match
  the local build; the EGL/libGL probe and full Blender headless probe pass
  with the new libdrm (`build/round59-blender-libdrm-selfbuild-pass.log`).
  `libdrm_intel.so.1` still needs the host `libpciaccess.so.0`.
- **Wayland GUI bring-up (GUI probe PASS).** Wayland 1.26 and wayland-protocols 1.49
  are now built for glibc (`scripts/build-wayland-glibc.sh`), and glibc Mesa
  26.3.1 is built with `-Dplatforms=wayland` (plus surfaceless/drm).  The GUI
  launcher mode sets `WAYLAND_DISPLAY=/os-wayland-0`, `EGL_PLATFORM=wayland` and
  `XKB_CONFIG_ROOT`, waits for the compositor, and runs Blender without
  `--background` with `tests/blender_gui_probe.py`.  The compositor reaches
  `/os-wayland-0`; Blender connects, creates an xdg_toplevel with app_id
  `"blender"` and title `"(Unsaved) - Blender 5.2.6 LTS"`, and reports
  `Using GPU "Mesa virgl (D3D12 (...)) 4.3 (Core Profile) Mesa 26.3.1"`.
  The compositor imports Blender's PRIME-exported linear dmabuf
  (`Wayland linux-dmabuf surface composed`), and the GUI probe completes:
  `BLENDER_GUI_BACKGROUND False`, one 1280x720 window in the Layout workspace,
  `OPENGL` / `virgl (D3D12 (...))` / Mesa 26.3.1 and
  `BLENDER_GUI_PROBE PASS`, with Blender exit status 0.  This required
  `DRM_IOCTL_PRIME_HANDLE_TO_FD` plus a MemoryObject-backed dmabuf VFS file,
  the self-built Mesa DRI megadriver, an expanded provider resource table
  (1024 resources / 2048 capabilities) and a persistent-server 30-minute xdg
  ping timeout (demo ping-timeout tests stay at 60 seconds).  Evidence:
  `build/round61-blender-wayland-gui-pass.log` and
  [the GUI PASS record](../evidence/linux-blender-headless/20261228-blender-wayland-gui-pass.md).
- **Diagnostic GL level.** The OS-source Mesa/guest-virgl path with the stock
  host still exposes GL 4.2 (13 vertex uniform blocks vs 14 required by GL
  4.3), so the GUI launcher uses the diagnostic
  `MESA_GL_VERSION_OVERRIDE=4.3FC`. A separate headless run built without the
  override now reports `BLENDER_GPU_VERSION 4.3 (Core Profile) Mesa 26.3.1`
  when the host uses the alternate virglrenderer from
  `scripts/build-host-virglrenderer-ubo15.sh`; see
  [the clean GL 4.3 record](../evidence/linux-blender-headless/20261229-clean-gl43-ubo15.md).
  The stock host path and the GUI run remain GL 4.2/diagnostic.

## Closure

- Total extracted size: **1.2 GiB**.
- Bundled `lib/`: **444 MiB**, 53 regular `*.so*` files and 79 symlinks.
- Bundled `5.2/`: **588 MiB**, 5,177 files (Python, datafiles, UI assets).
- `ldd` resolves almost all technical libraries inside `lib/`.

System DSOs resolved outside the archive:

```text
ld-linux-x86-64.so.2
libbsd.so.0
libc.so.6
libdl.so.2
libgcc_s.so.1
libGL.so.1
libGLdispatch.so.0
libGLX.so.0
libICE.so.6
libm.so.6
libmd.so.0
libpthread.so.0
librt.so.1
libSM.so.6
libstdc++.so.6
libutil.so.1
libuuid.so.1
libX11.so.6
libXau.so.6
libxcb.so.1
libXdmcp.so.6
libXext.so.6
libXfixes.so.3
libXi.so.6
libxkbcommon.so.0
libXrender.so.1
```

The executable's `DT_NEEDED` list also includes the bundled `libvulkan.so.1`;
Blender 5.2 has a Vulkan backend alternative. No `libEGL.so.1` or
`libwayland-client.so.0` is in the direct `DT_NEEDED` list, so the OpenGL
window-system/EGL and Wayland selections are runtime-loaded paths and need
separate verification on the OS. The host probe used OpenGL, not Vulkan.

## Remaining gaps

1. **Mesa, libglvnd and libdrm are OS-source but not self-hosted or fully
   OS-owned.** They are built from vendored source, but with the Ubuntu 24.04
   glibc 2.39/gcc 13 toolchain and host libstdc++, X11, libpciaccess/udev,
   libexpat, libzstd and libxkbcommon.  A self-hosted glibc build and OS-built
   system closure are still required.
2. **The probe passes only with diagnostics.** Both the Wayland-only and the
   headless MesaOnly profiles start a GPU 2D provider process; the probe
   reports `virgl (D3D12 ...)` and exits 0, but with `EGL_BAD_MATCH` warnings
   and `MESA_GL_VERSION_OVERRIDE=4.3FC`. A clean pass without a version
   override is still required.  The standalone EGL probe initially triggered a
   failed `MAP_SHARED|MAP_FIXED` mapping of a regular VFS file (`fd=6`, 513
   pages, `EINVAL` in the backing stage); this was Mesa's shader-cache file
   being placed on the root filesystem when the probe had no home/cache
   directory.  With `HOME=/data/users/blender` and
   `XDG_CACHE_HOME=/data/users/blender/cache` on the ext4 data image the
   mapping succeeds and the probe passes without the message; the final
   Blender run likewise had no failure.  Shared writable file mapping on the
   root filesystem remains an OS capability gap.
3. **GL 4.3 conformance.** The virgl guest still exposes 13 vertex uniform
   blocks while GL 4.3 requires 14.  Mesa reserves one constant buffer for
   ordinary uniforms and the host virgl caps path reserves another for its
   helper block; the WSL D3D12 host's 14-block limit therefore yields 13 guest
   blocks.  A clean result needs a host/virglrenderer path exposing an extra
   block.  The current launcher uses the diagnostic
   `MESA_GL_VERSION_OVERRIDE=4.3FC`; the default clean path must expose a
   compliant GL 4.3 implementation before Blender can be called conformant.
4. **GUI presentation now passes the probe, with lifetime limits.** Blender
   connects to the compositor over `/os-wayland-0`, creates a 1280x720
   xdg_toplevel window, presents a PRIME linux-dmabuf and completes the GUI
   probe at 1280x720 in the Layout workspace with the glibc Mesa virgl GPU.
   Provider resources are retired rather than reclaimed to avoid QEMU's
   `RESOURCE_UNREF` stall with a live backing; the 1024-resource/2048-capability
   tables are a raised bound, not full lifetime reclamation.  Long UI sessions
   or multiple GPU apps can still exhaust them.  Viewport drawing and input
   acceptance are not yet separately verified.
5. **Windows Blender remains separate.** It still requires Wine/WoW64 GPU
   support or the larger native Win32 route; none of this Linux work is a
   Windows Blender result.

## Next steps

1. Self-host the glibc Mesa/libglvnd/libdrm builds and replace the remaining
   host libstdc++, X11, libpciaccess/udev and libexpat/zstd runtime pieces
   with OS-owned builds.
2. Keep regression coverage for headless render-provider startup and the
   GLVND/EGL path; remove the `EGL_BAD_MATCH` warnings and implement the
   missing root-filesystem shared-mmap semantics.
3. Keep the stock-host GL 4.2 limitation documented. The alternate host
   virglrenderer now gives a clean GL 4.3 headless pass; repeat it for the
   Wayland GUI run, decide whether the host helper-block reservation change is
   acceptable for general use, and keep it out of stock-host conformance claims.
4. Add a bounded GPU-resource reclamation/unref path (today resources are
   retired), then verify Blender viewport drawing, input and an
   Eevee/Workbench render; remove the debug launcher flags.
5. Keep the pinned official archive as the only target; never substitute a
   custom Blender build for acceptance.
6. Keep the Windows Blender/Wine path separate.

Blender's headless GPU probe and Wayland GUI probe now pass through the OS GPU
driver with the OS-source glibc Mesa 26.3.1 vendor, self-built libglvnd 1.7.0,
self-built libdrm 2.4.133 and the remaining host system runtime. The headless
probe now also passes at GL 4.3 Core with no guest override when the alternate
host virglrenderer is selected. A self-hosted runtime, stock-host clean GL 4.3,
bounded resource reclamation and the Windows path are still not verified.
