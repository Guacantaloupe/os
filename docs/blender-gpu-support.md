# Blender GPU target: Windows and Linux

Status: **not complete; Linux Blender's headless GPU probe passes with an
OS-source glibc Mesa 26.3.1 GLVND vendor, self-built libglvnd 1.7.0,
self-built libdrm 2.4.133, and a Wayland GUI probe PASS.** The official
Blender 5.2.6 Linux archive is pinned and host-verified on WSL; it is staged
into a 4 GiB `/data` image, and Blender 5.2.6 starts inside the OS through a
static glibc launcher. In both the Wayland-only and headless MesaOnly profiles
the GPU provider starts and the headless probe reports `virgl (D3D12 ...)`,
`Mesa 26.3.1`, and exits 0. The stock host virgl path still reports GL 4.2, but
a guest-clean GL 4.3 headless pass now succeeds with an alternate host
virglrenderer build and no `MESA_GL_VERSION_OVERRIDE`
([evidence](evidence/linux-blender-headless/20261229-clean-gl43-ubo15.md)).
A self-hosted glibc Mesa/libglvnd build and Windows Blender remain incomplete.
The Wayland GUI path now connects to `/os-wayland-0`, creates a
1280x720 xdg_toplevel window, presents a PRIME linux-dmabuf that the OS
compositor composes, and completes `BLENDER_GUI_PROBE PASS` with the glibc Mesa
virgl GPU. The dependency closure and current OS
staging details are recorded in
[linux-blender-closure.md](targets/linux-blender-closure.md); the Mesa and
libglvnd builds are in [glibc-mesa.md](targets/glibc-mesa.md).
The first general-3D ABI descriptors (context, resource, attach, resource
info, execbuffer and fence/session labels) are defined and host-tested. The
driver has private 260 KiB command/4 KiB response staging and passes a 2,080-byte
NOP submit. Its manifest now carries a validated GPU render endpoint role at
driver handle 4, and the kernel logs a single registered render provider. The
in-tree boot render client now receives that endpoint plus a private memory
broker and passes INFO, CAPSET_INFO, CAPSET_BLOB, per-owner context
create/destroy/session close, resource create/attach/info/destroy, a
resource-backed execbuffer, its synchronous fence and explicit
TRANSFER_TO_HOST/FROM_HOST operations matching Mesa's DRM ioctl payloads. On
coherent x86-64 the driver uses opt-in `DMA_DEVICE_SHARED` backing mappings, so
clients can keep and remap CPU mappings while the GPU owns the resource.
Resource destroy is deferred because QEMU's virgl RESOURCE_UNREF can stall
with a live backing. The native capability table is now 2048 entries,
allowing the GPU driver to retain backing capabilities for the 1024-resource
GPU ABI bound; the boot client verifies 40 simultaneous backings and a transfer
on the first capacity resource. A `/dev/dri/renderD128` node now handles VERSION,
GETPARAM, GET_CAPS, CONTEXT_INIT, RESOURCE_CREATE/INFO, MAP+mmap, EXECBUFFER,
WAIT, TRANSFER_TO_HOST/FROM_HOST and GEM_CLOSE, verified by the Linux smoke.
The node is visible through VFS stat/readdir while a render provider is
registered, and a minimal synthetic `/sys` supplies the DRM/PCI metadata that
libdrm's `drmGetDevices2` enumerates. The Mesa EGL surfaceless demo now runs
through this node with `renderer=virgl`, reads back `20,71,184,255`, and emits
`Mesa EGL 1.5 virgl rendered and presented 1280 x 800`. Later sections record
PRIME, GBM/Wayland EGL and the GUI probe. The stock Windows QEMU ANGLE host
exposes GL 2.1 to the guest; a Linux/WSL QEMU with Mesa D3D12 exposes host GL
4.6 but the guest virgl path reports GL 4.2 because it exposes 13 vertex
uniform blocks (host 14, GL 4.3 needs 14). An alternate host virglrenderer
build that removes the helper-block reservation now reaches GL 4.3 Core in the
headless Blender probe without a guest GL-version override; the stock host path
remains GL 4.2. The kernel also now falls back to 39-bit VT-d second-level
paging when the host VT-d does not advertise 48-bit, allowing QEMU 8.2/WSL GPU
runs.

This is a target plan, not a support claim. Blender is a large Win32/Linux GUI
application; it cannot be made GPU-capable by installing a Blender archive or a
graphics library. The OS must first gain a general userspace 3D path, and the
Windows target additionally depends on Wine/WoW64 or a much larger native Win32
stack.

## Target application

- Primary target: **Blender 5.2.6 LTS, x86-64** (latest 5.2 patch).
  - Linux: official `blender-5.2.6-linux-x64.tar.xz`, pinned by SHA-256
    `cb46b4a3f2cb033e4a1813d024ca5b184bd8738194e5aca8e6d313cd8a4cde4e`.
  - Windows: official `blender-5.2.6-windows-x64.zip`, pinned by SHA-256
    `005457c5228eb777adadc3587a8d8eef864cac730b92001f6cffd1918c1f033e`.
- GPU requirement from Blender's official system requirements: OpenGL 4.3 or
  newer, including `GL_ARB_shader_draw_parameters` and
  `GL_ARB_clip_control`; Vulkan 1.3 is the alternative graphics backend.
- CPU fallback is not the goal. A CPU-only Blender launch would not satisfy
  "GPU-capable Blender".

Reference:
- https://www.blender.org/download/requirements/
- https://ftp.blender.org/release/Blender5.2/

## What must not be claimed

- The existing VirtIO-GPU self-tests are **not** a userspace 3D API.
- The query-only `gpu_3d.h` endpoint is **not** enough to run a renderer.
- Mesa `softpipe` is not GPU acceleration.
- A Blender window rendered through the OS's 2D compositor is not GPU-backed
  Blender if it internally uses Mesa softpipe.
- A Wine process that imports Wine DLLs but cannot initialize Wine's server,
  Wayland driver and OpenGL context is not a Windows Blender result.
- QEMU VirGL can be evidence for the VirtIO-GPU path, but it is not a real
  hardware GPU driver claim.
- Cycles GPU rendering is a separate back-end problem from OpenGL viewport
  acceleration. The current OS has no CUDA, OptiX, HIP, oneAPI or Metal path.
  Breaching Cycles GPU requires separately verified compute/backend work; it is
  not implied by an OpenGL VirGL bring-up.

## Current blockers

1. **Headless Blender passes only with diagnostics.** The driver exposes a
   render endpoint with per-owner contexts, resources, execbuffers, fences,
   and transfers; the trusted client verifies them. The DRM node now creates
   resources, creates a capset context, submits execbuffers, transfers backing
   data and waits. An offscreen Mesa EGL surfaceless demo runs through the node
   with a verified virgl clear/readback. Blender 5.2.6 now loads from the
   staged data image and its headless probe reports
   `virgl (D3D12 ...)`, `4.3 (Core Profile) Mesa 26.3.1`, and exits 0 when the
   GPU 2D provider is started. The glibc Mesa 26.3.1 EGL vendor is built from
   the OS-pinned Mesa source, and the GLVND libEGL/libGL/libGLX/libGLdispatch
   runtime is now self-built from vendored libglvnd 1.7.0, and libdrm is
   self-built from vendored libdrm 2.4.133.  libstdc++, X11,
   libpciaccess/udev and libexpat/zstd remain host artifacts.
   The runs use `MESA_GL_VERSION_OVERRIDE=4.3FC`, emit `EGL_BAD_MATCH`
   warnings, and are not a clean GL 4.3 result. A Wayland-only run and a
   headless MesaOnly run both pass; the kernel starts a render provider for
   no-compositor profiles (`gpu-render: started headless provider manifest=12`),
   so a Wayland compositor is no longer required for the headless probe. The
   non-GLVND direct-`libEGL` experiment is recorded in
   [glibc-mesa.md](targets/glibc-mesa.md).
2. **The DRM/VirtGPU node is still narrow.** `/dev/dri/renderD128` handles Linux
   open, `fstat` (char 226:128), `VERSION`, `GETPARAM`, `GET_CAPS`,
   `CONTEXT_INIT`, `RESOURCE_CREATE`, `RESOURCE_INFO`, `MAP`+mmap,
   `EXECBUFFER`, `WAIT`, `TRANSFER_*` and `GEM_CLOSE`. A Linux smoke verifies
   the 1408-byte capset-2 blob, mapped resource readback, transfer, execbuffer
   and wait. Discovery uses a gated synthetic `/sys` view; blob resources,
   GEM_OPEN/FLINK, dynamic sysfs and per-device metadata remain missing.
   PRIME handle-to-fd export is now implemented for MemoryObject-backed render
   resources; the Linux DRM smoke verifies the exported dmabuf shares pages
   with the mapped resource.
3. **Wayland EGL window path now passes; resource lifetime reuse remains
   open.** The opt-in `-EnableVirgl` profile builds gallium `virgl`,
   EGL/GLES/GBM, libdrm and an EGL demo.  The offscreen EGL surfaceless path
   reports `renderer=virgl` and verifies a clear-color readback.  glibc Mesa
   26.3.1 is built with `-Dplatforms=wayland`, the glibc Wayland 1.26 runtime
   and the self-built Mesa DRI megadriver are staged, and the render node now
   exports PRIME dmabufs.  Blender connects to `/os-wayland-0`, creates an
   xdg_toplevel, presents a 1280x720 linear dmabuf that the compositor
   composes, and completes `BLENDER_GUI_PROBE PASS` with `virgl`/D3D12/Mesa
   26.3.1.  The old EGL_BAD_ALLOC/GL_OUT_OF_MEMORY failures were fixed by
   PRIME export, the self-built DRI driver and expanded resource/capability
   tables.  Provider resources are still retired rather than reclaimed, so the
   1024-resource table is a bound rather than full lifetime reclamation.
4. **Host GL level / guest virgl caps.** The Windows QEMU ANGLE host exposes
   GL 2.1. A Linux/WSL QEMU with Mesa D3D12 exposes host GL 4.6, but the stock
   guest virgl path reports GL 4.2 because it exposes 13 vertex uniform blocks
   while the host has 14 and GL 4.3 requires 14. The alternate host
   virglrenderer (`scripts/build-host-virglrenderer-ubo15.sh`) now passes the
   headless Blender probe at GL 4.3 Core with no guest version override; this
   is a host-side experiment that removes the helper-block reservation, not a
   stock-host conformance result.
5. **No Blender graphics closure.** Blender needs a full GL 4.3 implementation
   with depth/stencil, MRT, instancing, buffer textures, shader storage, image
   units, sync/fences and performance sufficient for its UI.
6. **Linux runtime closure is only partly OS-owned.** The exact Blender
   archive is staged under `/data/blender`; the pinned glibc baseline plus host
   X11, libstdc++, libpciaccess/udev, libexpat, libzstd and libxkbcommon are
   loaded from the data image.  Mesa 26.3.1, libglvnd 1.7.0, libdrm 2.4.133 and
   Wayland 1.26.0 are now built from vendored OS source, but the
   compiler/glibc toolchain and those surrounding host DSOs still need
   OS-owned/self-hosted replacements.
7. **Windows runtime is blocked.** The native Win32 path is a limited AMD64 PE
   subset without Win32 GUI/OpenGL. Wine 11.0's official W3/W4 launchers have
   not produced a baseline console or GUI pass; only test-only noinf/clipboard
   variants have produced the W5 i386 console and W6 i386 GUI markers, and no
   Wine window or console marker exists for the unmodified baseline
   `wayland-gui` package under the OS. That package was also built with
   `--without-opengl`, so it has no EGL support in `win32u.so`/`winewayland.so`.
   A targeted `--with-opengl` rebuild of those modules now creates a Win32
   core-4.3 WGL context (x86-64 and i386) under host WSL2/Weston with Mesa
   llvmpipe, and the official Windows Blender 5.2.6 archive is staged in a
   dedicated 8 GiB volume whose launchers also print `Blender 5.2.6 LTS` on the
   host. A QEMU run with the fixed AHCI LBA48 driver mounted `/data` and
   started the x86_64 Wine probe. Later WSL display tests showed `egl-headless`
   fails with no DRM render node and `-display none` cannot provide OpenGL for
   `virtio-gpu-gl-pci`; a GTK retry booted with `3D virgl submit ready = 1` and
   the alternate `/root/virgl-ubo` `libvirglrenderer` mapped, but still had no
   GL marker at 900 s. The same host GtkGLArea/`eglMakeCurrent` warnings occur
   in the known-passing Linux Blender GL 4.3 run, so they are not evidence of
   guest virgl failure. A WINEDEBUG diagnostic run loaded 51 modules (last
   `imm32.dll`) before serial went quiet; QMP CPU samples then found a
   user-mode spin at `0x40023be0`/`0x40023bef`, matching the `wineserver`
   executable's `cancel_terminating_thread_asyncs` loop. A v2 retest using the
   candidate clock/futex/SYS_EXIT-fixed kernel and the no-menubuilder profile
   still hit the **same wineserver PC**; the v2 syscall-500 sampling worked,
   and a winedevice threadpool worker retirement preceded the spin. A
   subsequent `prewarmed-no-winedevice` run **bypassed the spin** and reached
   the WGL probe, which now fails in Wine's WGL EGL initialization
   (`egl_init Failed to find required extension
   EGL_KHR_client_get_all_proc_addresses`, `wine opengl test FAILED at
   choose_pixel_format`, `WINE_GL_PROBE FAILED status=2`, no GL43). The
   follow-up `+wgl` run showed an **empty** `EGL client extensions` string:
   libglvnd loaded no EGL vendor because the Mesa vendor chain needs
   `libzstd.so.1`, which was missing from the Wine runtime. The library was
   staged into `/data/wine-runtime/lib` (no new ESP). The post-fix +wgl retest
   then **passed the WGL probe**:
   `wine opengl test PASS`, `CONTEXT=core43`,
   `GL_RENDERER=virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))`,
   `GL_VERSION=4.3 (Core Profile) Mesa 26.3.1`, `WINE_GL_PROBE PASS`,
   `GL43=1`. See
   [the retest evidence](evidence/wine-wayland-gui/20261229-windows-blender-futexfix-retest.md),
   [the no-winedevice run](evidence/wine-wayland-gui/20261230-windows-blender-no-winedevice.md),
   [the +wgl run](evidence/wine-wayland-gui/20261230-windows-blender-wgl.md) and
   [the GL pass](evidence/wine-wayland-gui/20261230-windows-blender-gl-pass.md).
   **No Windows Blender window/GPU run exists yet** (the diagnostic launcher
   runs only the GL probe; see [wine-graphics.md](targets/wine-graphics.md) and
   [windows-blender-volume.md](targets/windows-blender-volume.md)).
   SteamSetup is not a support claim either.
8. **No real vendor GPU drivers.** The VirtIO-GPU path is a virtualized target.
   Physical Intel/AMD/NVIDIA GPU support and Cycles compute stacks are separate
   large projects.

## Host GL and IOMMU findings

- Windows QEMU 11.1 with ANGLE: Mesa reports `renderer=virgl (ANGLE ...)`,
  GL 2.1, GLSL 1.20, and still passes the clear-color readback.
- WSL2 Ubuntu 24.04 with QEMU 8.2 and Mesa D3D12: the host exposes OpenGL 4.6
  core, but the guest reports `renderer=virgl (D3D12 ...)`, GL 4.2 and GLSL
  4.20. The capset has `glsl_level=460` and `host_feature_check_version=19`;
  the blocking value is `GL_MAX_VERTEX_UNIFORM_BLOCKS=13` against the host's
  14. GL 4.3's version gate requires 14.
- A diagnostic `MESA_GL_VERSION_OVERRIDE=4.3FC` run created a GL 4.3 Core
  context, reported GLSL 4.60 and passed the clear-color readback. This is a
  test workaround, not a clean conformance result; the default path remains
  GL 4.2.
- QEMU 8.2 advertises only 39-bit VT-d second-level paging. The OS VT-d backend
  now prefers 48-bit when advertised and falls back to 39-bit/3-level tables
  otherwise. QEMU 11.1 continues to use the 48-bit path (observed in the
  Windows Mesa regression).

## Implementation order

### B0 - General VirtIO-GPU 3D ABI (Linux first)

- Generalize the driver's fixed 3D tests into an app-independent render
  endpoint and ABI: context create/destroy, resource create/info/destroy,
  backing MemoryObject mapping, bounded execbuffer, synchronous completion,
  and explicit errors.
- Add the render-endpoint role to the manifest/kernel grant and a trusted
  in-tree client. Keep the existing 2D/3D self-test markers.
- Acceptance: the in-tree client creates its own context/resource, submits a
  triangle, reads it back, sends malformed requests and cleans up; the existing
  `-VirtioGpu` and `-VirtioGpu3D` profiles still pass.

### B1 - DRM/VirtGPU render node

- Add the minimal `/dev/dri/renderD128` node and VirtGPU ioctl subset:
  GETPARAM, GET_CAPS, CONTEXT_INIT, RESOURCE_CREATE/INFO, MAP + mmap,
  EXECBUFFER, WAIT and GEM_CLOSE.
- Acceptance: a non-Mesa Linux test opens the node, maps a resource, submits
  the known triangle, checks pixels and exits cleanly.

### B2 - Mesa virgl + EGL/GL

- Build Mesa with `virgl` and a linkable libdrm, package EGL/GLES/GL, and add a
  GL 4.3 feature query.
- Gate on the extensions Blender requires, plus depth/stencil, MRT, fences and
  texture/resource sharing.
- Acceptance: a Linux EGL test reports a `virgl` renderer and renders to a
  GPU-backed surface; no CPU/softpipe fallback is accepted for the GPU test.
- Progress: `run-wayland-qemu.ps1 -MesaOnly -VirtioGpu -VirtioGpu3D
  -MesaVirglSmoke` now reports `renderer=virgl`, verifies the clear-color
  readback `20,71,184,255`, and emits
  `Mesa EGL 1.5 virgl rendered and presented 1280 x 800`. This is the EGL
  surfaceless/pbuffer path; clean GL 4.3 and the GBM window path remain open.
  The Wayland EGL platform is now built into the glibc Mesa runtime and reaches
  xdg_toplevel/GPU-platform selection in Blender, but UI rendering is still
  failing as described for B3.

### B3 - Linux Blender (headless then GUI)

- Stage the pinned official Linux archive in the Blender image and produce a
  dependency closure report.
- First launch headless: `blender --background --factory-startup` with a small
  Python probe that reports the GPU renderer/backend. Require `virgl`, not
  `llvmpipe`/`softpipe`.
- Then create a Wayland Blender window, verify input, viewport drawing and a
  simple Eevee/Workbench render.
- Acceptance markers must identify the exact archive hash, renderer string,
  window presentation and clean exit.
- Progress: the official 5.2.6 Linux archive is pinned (SHA-256 verified),
  host-verified on WSL (`Blender 5.2.6 LTS`; host probe `OPENGL`,
  `D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU)`, GL 4.6), and staged into a
  4 GiB ext4/GPT data image. A static glibc launcher boots Blender under
  `linux:smoke` and Blender now loads through the OS glibc runtime and libEGL
  into its embedded Python and GPU probe. Enabling this required 256 MiB
  large-ELF support (the 174 MB main binary, ~198 MiB load segments), pmm-backed
  large exec images, 512 MiB mapping and 3 GiB per-process bounds, a 256 KiB
  exec-read chunk, rebuilding a stale lwext4 VFS backend archive, and x86-64
  `clock_gettime` CPU/thread clocks (Blender/TBB spin on `process_cputime`).
  The glibc Mesa 26.3.1 EGL vendor is built from the OS-pinned Mesa source
  (GLVND-enabled), libglvnd 1.7.0 is self-built from vendored source, and
  libdrm 2.4.133 is self-built from vendored source; libstdc++, X11,
  libpciaccess/udev and libexpat/zstd pieces remain host artifacts. Both the
  Wayland-only and headless MesaOnly profiles start the GPU 2D provider and the
  headless probe reports `OPENGL`, `virgl (D3D12 (NVIDIA GeForce RTX 4060
  Laptop GPU))`, `4.3 (Core Profile) Mesa 26.3.1`, exits 0 and logs
  `blender-headless PASS`. The runs use `-cpu Westmere` and diagnostic
  `MESA_GL_VERSION_OVERRIDE=4.3FC`, and emit `EGL_BAD_MATCH` warnings.
  Wayland 1.26.0 and wayland-protocols 1.49 are now built for glibc and Mesa
  26.3.1 is built with `-Dplatforms=wayland`.  In a Wayland-only profile,
  Blender connects to `/os-wayland-0`, creates a 1280x720 xdg_toplevel titled
  `(Unsaved) - Blender 5.2.6 LTS` with app_id `blender`, presents a linear
  dmabuf that the compositor composes (`Wayland linux-dmabuf surface
  composed`), and reports
  `Using GPU "Mesa virgl (D3D12 (...)) 4.3 (Core Profile) Mesa 26.3.1"`.
  The GUI probe completes with one 1280x720 Layout window,
  `BLENDER_GPU_BACKEND OPENGL`, `BLENDER_GUI_PROBE PASS` and Blender exit
  status 0.  This required PRIME handle-to-fd export, the self-built Mesa DRI
  megadriver, a 1024-resource/2048-capability table and a 30-minute
  persistent-server ping timeout.  Clean GL 4.3, bounded resource reclamation,
  viewport/input acceptance and Windows results remain open. See the closure
  report, the [glibc graphics report](targets/glibc-mesa.md),
  `build/round61-blender-wayland-gui-pass.log`,
  `build/round61-drm-prime-smoke.log`,
  `build/round59-blender-libdrm-selfbuild-pass.log`,
  `build/round58-blender-libglvnd-selfbuild-pass.log`,
  `build/round56-blender-glibc-mesa-glvnd-pass.log`, and the earlier
  `build/round60-blender-wayland-gui-attempt.log`,
  `build/round53-blender-headless-wayland-pass.log` and
  `build/round55-blender-headless-provider-pass.log` for retained evidence.

### B4 - Windows Blender

- Preferred route: complete Wine 11.0 W3/W4 for an x86-64 Windows prefix with
  GPU-backed OpenGL/Vulkan, then run the pinned official Windows Blender.
- Alternative native Win32 route requires dropping the current narrow PE
  subset and implementing Win32 GUI, GDI/OpenGL/Vulkan, COM and the Blender
  process/runtime closure; this is much larger and is not the recommended path.
- Acceptance: the exact `blender.exe` hash runs under Wine (or the documented
  native path), creates a GPU-backed window, reports a GPU renderer, and
  completes a viewport render without falling back to software rendering.
- Progress: the Wine `wayland-gui-gl` profile and a targeted three-module
  overlay now provide the Win32 WGL/EGL path that Windows Blender needs. The
  probe `wine-gl-x86_64.exe` (and its i386 companion) creates a core-profile
  4.3 context and reports Mesa llvmpipe 4.5 in host WSL2/Weston; this is
  host-only. The official Windows Blender 5.2.6 archive is now staged in the
  separate `/root/windows-blender-data-gpt.img` volume (inside the
  `os-w6-driver-stage` WSL distro) with the pinned Wine package, the GL
  overlay, the OS-source glibc Mesa runtime and both static Linux launchers.
  Host-only runs of those launchers report `WINE_GL_PROBE PASS` (`GL43=1`) and
  `Blender 5.2.6 LTS` / `WINE_BLENDER_MIN PASS`; the archive URL, size and
  SHA-256 are pinned in the volume manifest. The first OS QEMU run exposed an
  AHCI LBA48 HOB-register bug that prevented the 8 GiB volume from mounting;
  the fix in `kernel/user/ahci_dma_test.c` let the second run mount `/data` and
  start the Wine probe, but the probe stalled and timed out with no marker.
  The host-GL-fixed GTK retry booted in the OS with guest virgl ready and the
  alternate host `libvirglrenderer` mapped, but still produced no GL marker in
  900 s. The subsequent WINEDEBUG diagnostic loaded 51 modules (last
  `imm32.dll`) and then went silent; QMP samples showed a user-mode spin at
  `0x40023be0`/`0x40023bef`, matching `wineserver`'s
  `cancel_terminating_thread_asyncs` loop. A v2 retest with the candidate
  clock/futex/SYS_EXIT-fixed kernel still hit the same wineserver PC
  (QMP-confirmed) after a winedevice worker retirement. The
  `prewarmed-no-winedevice` profile **bypassed that spin** and got the WGL
  probe to run; it failed in Wine's EGL init with `Failed to find required
  extension EGL_KHR_client_get_all_proc_addresses`, `wine opengl test FAILED
  at choose_pixel_format`, `WINE_GL_PROBE FAILED status=2`, after 89
  `loaddll:build_module` events and no GL43. The +wgl diagnostic then showed an
  empty EGL client extension string, confirming libglvnd had loaded no vendor;
  the vendor chain needed `libzstd.so.1`, absent from the runtime. That library
  has been staged into `/data/wine-runtime/lib/libzstd.so.1`. The post-fix +wgl
  retest then **passed**: `CONTEXT=core43`,
  `GL_RENDERER=virgl (D3D12 (NVIDIA GeForce RTX 4060 Laptop GPU))`,
  `GL_VERSION=4.3 (Core Profile) Mesa 26.3.1`, `WINE_GL_PROBE PASS`, `GL43=1`.
  The WGL/OpenGL blocker is cleared for the probe. A separate real-Blender
  diagnostic launcher/ESP (`build/windows-blender-exe-diag-esp`) and
  marker-aware runner are staged for `blender.exe --version`, background and
  GUI modes; XKB data and background/GUI probes are installed and the active
  profile is `prewarmed-no-winedevice-wgl-blender-background`. Both the OS
  `--version` and background attempts loaded 104 modules (last `usd_ms.dll`),
  mapped `OpenAL32.dll` without completing its load, and stalled in the client
  at `win32u.so` `0x1000effa7`; there was no banner, no server spin and no WGL
  init. Exact disassembly shows that PC is Wine raw-input `enumerate_devices()`,
  not DComposition. Noopenal/rawinput-trace/explorer/wineboot isolation profiles
  and a prestart ESP are staged. See
  [the version-stall evidence](evidence/wine-wayland-gui/20261230-windows-blender-exe-version-stall.md)
  and [the background/isolation analysis](evidence/wine-wayland-gui/20261230-windows-blender-background-isolation.md).
  The OS still needs a successful Windows Blender start and a clean full-profile
  package. See
  [the Blender real-launch preparation](evidence/wine-wayland-gui/20261230-windows-blender-exe-prep.md),

  [wine-graphics.md](targets/wine-graphics.md),
  [windows-blender-volume.md](targets/windows-blender-volume.md),
  [windows-blender-wine-diagnostics.md](targets/windows-blender-wine-diagnostics.md)
  and [the async-spin analysis](evidence/wine-wayland-gui/20261229-wineserver-async-analysis.md).

### B5 - Cycles GPU and real hardware

- Cycles GPU requires a vendor compute backend and a real GPU driver or a
  separately implemented compute stack. It is not an OpenGL/VirGL deliverable.
- Physical GPU support, IOMMU/DMA isolation, firmware, reset/fault recovery and
  AArch64 parity remain separate milestones.

## Immediate next step

The fixed-VIRGL/EGL and host-GL slices (B0-B2) now reach a real Mesa virgl
context. The next slice is **B3**: build a Blender image with the pinned
archive on a real filesystem, stage the glibc/libstdc++/X11/libGL closure, and
add a Linux launcher that execs the official Blender binary. The first gate is
a headless renderer probe reporting `virgl`; GUI Wayland presentation follows.

The official Linux archive is host-verified but not yet runnable on this OS.
