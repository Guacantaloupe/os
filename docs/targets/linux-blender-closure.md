# B3: Linux Blender 5.2.6 dependency closure

Status: **official archive pinned, staged into the OS, and Blender 5.2.6's
headless GPU probe passes through the OS render node under a diagnostic host
glibc Mesa bridge and GL-version override.** This is not yet a clean, OS-owned
GL 4.3 stack and not a GUI or Windows Blender result.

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
  retained image is 4,296,032,768 bytes (SHA-256
  `04e3cd5d4aabba67e0250e9a47beb8f819225e14002c473d09b8d5478c418d39`).
- **Linux launcher.** `tests/linux_blender_launcher.c` and
  `scripts/build-linux-blender-launcher.ps1` build a static glibc
  x86-64 `ET_EXEC` booted as `linux:smoke`. It sets a headless EGL environment,
  forks/execs `/data/blender/blender` with `--background --factory-startup
  --gpu-backend opengl --python /data/tests/blender_gpu_probe.py`, and reports
  the exit status. The probe file is still the pinned host probe.
- **glibc runtime closure.** The pinned glibc 2.39 baseline remains in boot
  modules. `scripts/stage-linux-blender-runtime.sh` builds an external DSO
  closure under `/data/blender/lib`: libstdc++, X11/xcb/system libraries, and
  the host Ubuntu 24.04 glibc Mesa EGL stack (libEGL, libEGL_mesa, libgallium,
  libLLVM, libdrm, libgbm, and the `virtio_gpu_dri.so` DRI driver). Blender is
  a glibc binary; the OS's existing Mesa artifacts are mlibc-linked and cannot
  be loaded into it. This host-Mesa bridge is a bring-up path, not a complete
  OS userspace 3D stack.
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

  Both runs used `-cpu Westmere`, the diagnostic launcher built with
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
- **Diagnostic GL level.** The host Mesa/guest-virgl path still exposes GL 4.2
  (13 vertex uniform blocks vs 14 required by GL 4.3), so the current launcher
  is built with the diagnostic `MESA_GL_VERSION_OVERRIDE=4.3FC`. This must not
  be presented as clean GL 4.3 conformance.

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

1. **glibc-linked OS Mesa is still missing.** Blender runs with a host Ubuntu
   24.04 glibc Mesa bridge staged into `/data/blender/lib`. The OS's Mesa
   build is mlibc-linked and its GLX/libGL path is disabled. A glibc-linked
   OS Mesa with EGL, GBM, virgl and (for Blender's direct NEEDED) libGL must
   replace the host bridge before this is an OS userspace 3D result.
2. **The probe passes only with diagnostics.** Both the Wayland-only and the
   headless MesaOnly profiles start a GPU 2D provider process; the probe
   reports `virgl (D3D12 ...)` and exits 0, but with the host Mesa bridge,
   `EGL_BAD_MATCH` warnings and `MESA_GL_VERSION_OVERRIDE=4.3FC`. A clean
   pass with OS-owned glibc Mesa and without a version override is still
   required.
3. **GL 4.3 conformance.** The virgl guest still exposes 13 vertex uniform
   blocks while GL 4.3 requires 14. The current launcher uses the diagnostic
   `MESA_GL_VERSION_OVERRIDE=4.3FC`; the default clean path must expose a
   compliant GL 4.3 implementation before Blender can be called conformant.
4. **GUI presentation is unverified.** The custom Wayland compositor and
   Mesa Wayland/EGL/GBM path are still incomplete for a Blender window. The
   first B3 target is the background/headless GPU probe.
5. **Windows Blender remains separate.** It still requires Wine/WoW64 GPU
   support or the larger native Win32 route; none of this Linux work is a
   Windows Blender result.

## Next steps

1. Preserve the passing diagnostic headless result, then turn it into a clean
   acceptance: glibc-linked OS Mesa/EGL/libdrm, no host Mesa bridge and no
   `MESA_GL_VERSION_OVERRIDE`, with a `virgl` renderer and non-zero readback.
2. Keep regression coverage for headless render-provider startup (both Wayland
   and no-compositor profiles), and remove the `EGL_BAD_MATCH` warnings.
3. Fix the capset/vertex-uniform exposure or host stack so clean GL 4.3 is
   available without `MESA_GL_VERSION_OVERRIDE`.
4. Remove the compiler/debug launcher flags and add a Blender Wayland window
   and Eevee/Workbench render after the headless gate.
5. Keep the pinned official archive as the only target; never substitute a
   custom Blender build for acceptance.

Blender's headless GPU probe now passes through the OS GPU driver under a
diagnostic host-Mesa/GL-override configuration. A clean OS-owned GL 4.3 pass
and the GPU window path are still not verified.
