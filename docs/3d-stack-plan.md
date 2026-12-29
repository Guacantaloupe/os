# 3D stack plan: from VirtIO-GPU self-tests to a user-facing 3D API

Audit basis: `main` at `49a72f14`, read-only inspection on 2026-12-27. This file is
the only change made by the audit. The uncommitted Fluent 2 work in the tree
(`kernel/user/wayland_framebuffer_demo.c`, `scripts/run-wayland-qemu.ps1`, and
related files) is unrelated and must not be reverted or overwritten while landing
any stage below.

> Follow-up: `kernel/include/abi/gpu_3d.h` now defines the query-only first
> slice (INFO/CAPSET_INFO/CAPSET_BLOB), the driver retains both validated
> capset blobs, and the existing private endpoint answers INFO/CAPSET_INFO plus
> CAPSET_BLOB with a startup self-test. The generic context/resource/attach/
> execbuffer/fence/session-close ABI is now defined in `gpu_3d.h` with
> fixed-size descriptors and host validation tests. The driver now also has a
> page-rounded 270,336-byte 3D command staging region (covering Mesa's
> VIRGL_MAX_CMDBUF_DWORDS) and a 4 KiB response region; an internal
> 2,080-byte NOP submit passes in QEMU alongside the existing 3D markers. The manifest now reserves a GPU render private endpoint role
> (`DRIVER_ENDPOINT_PRIVATE_GPU_RENDER`, slot 2, driver handle 4); the kernel
> validates and counts it (`gpu-render: provider count=1`) and the previous GPU
> output handles remain unchanged. The in-tree boot client (manifest id 65070)
> now receives the render endpoint through a typed manifest grant, owns a
> private memory broker, and passes INFO, CAPSET_INFO, CAPSET_BLOB, a
> malformed-request round trip and per-owner context create/destroy/session
> close over that endpoint. It now also creates resources from a client
> descriptor, DMA-maps a client MemoryObject as backing, reports resource
> info, and retires resources through RESOURCE_DESTROY. QEMU's virgl
> RESOURCE_UNREF can stall with a live backing, so v1 destroy is deferred: the
> client reference is released but the host id and backing mapping remain
> until the device/context lifetime ends. The client now submits execbuffer
> command streams after validating its resource handles, waits on the
> synchronous fence sequence, and detaches context resources before destroying
> a context. The backing MemoryObject capability must stay alive while the
> resource is in use because the device DMA mapping is authority-derived from
> it. The GPU driver maps client backing with `DMA_DEVICE_SHARED`: on coherent
> x86-64 the client may keep a writable CPU mapping before, during and after
> the GPU attach and may remap it while the shared DMA lease is live. Query,
> context, resource, execbuffer, fence and transfer labels are accepted only
> on the render endpoint; display labels remain on the display endpoint.
> TRANSFER_TO_HOST/FROM_HOST use the Mesa DRM transfer shape and do not need a
> context reference. The ABI now advertises all feature bits through TRANSFER.
> The DRM/VirtGPU node now handles VERSION, GETPARAM, GET_CAPS, CONTEXT_INIT,
> RESOURCE_CREATE/INFO, MAP+mmap, EXECBUFFER, WAIT, TRANSFER_* and GEM_CLOSE;
> the Linux smoke verifies context creation, resource mapping, host transfers,
> an execbuffer and WAIT. The node is now discoverable through VFS stat/readdir
> when a render provider is registered, and a minimal `/sys` DRM/PCI metadata
> view lets libdrm's `drmGetDevices2` enumerate it. The Mesa virgl EGL demo now
> initializes through the real node, reports `renderer=virgl`, reads back the
> expected clear pixel and emits `Mesa EGL 1.5 virgl rendered and presented`.
> The opt-in runner profile is
> `-MesaOnly -VirtioGpu -VirtioGpu3D -MesaVirglSmoke`. The Windows QEMU ANGLE
> host leaves the guest at GL 2.1; a Linux/WSL QEMU with Mesa D3D12 exposes
> host GL 4.6, but the guest virgl path reports GL 4.2 because it has only 13
> vertex uniform blocks while the host has 14 and GL 4.3 requires 14. A
> diagnostic GL version override reached GL 4.3 Core with correct readback but
> is not a clean conformance path. The kernel VT-d backend now also falls back
> to 39-bit/3-level second-level paging when the host does not advertise
> 48-bit (QEMU 8.2/WSL), while preferring 48-bit when available. Clean GL 4.3
> remains open. Blender 5.2.6 is staged in a GLIBC data image; its headless
> probe reports `virgl`/Mesa 26.3.1 and exits 0 using a glibc Mesa vendor built
> from the OS-pinned Mesa source and self-built libglvnd 1.7.0/libdrm 2.4.133.
> Wayland 1.26.0 and wayland-protocols 1.49 are built for glibc, Mesa is built
> with the Wayland EGL platform, and the render node exports PRIME dmabufs.
> Blender connects to `/os-wayland-0`, creates a 1280x720 xdg_toplevel, has a
> linear dmabuf composed, and completes `BLENDER_GUI_PROBE PASS` with
> `virgl`/D3D12/Mesa 26.3.1.  Provider resources are still retired rather than
> reclaimed; the 1024-resource/2048-capability tables are a raised bound.  The
> GL override, self-hosted build, host X11/libstdc++/libpciaccess/udev/expat/
> zstd/xkbcommon DSOs, GL 4.3 conformance, bounded resource reclamation,
> multi-app GPU compatibility and Windows Blender remain open.

## 0. Short version

The current 3D code is a **driver-internal test suite**, not an API. The driver
itself chooses every context, resource, shader, state and command, verifies its
own readbacks, and logs serial markers. The only ABI the driver serves is the
display-oriented `gpu_output.h` v1/v2 contract. A general application cannot
create a 3D context, allocate or map a resource, submit a command stream, or
obtain a fence.

Priorities, in order:

1. **P0** - make the driver's 3D core parameterized and able to carry arbitrary
   command streams (internal only; no wire change).
2. **P1** - define a small versioned 3D ABI (`gpu_3d.h` v1) on a separate render
   endpoint and prove it with an in-tree capability client.
3. **P2** - expose a minimal DRM/VirtGPU render node (ioctl subset + mmap) that
   translates to the P1 ABI, so standard Linux Mesa binaries can run.
4. **P3** - bring up Mesa `virgl` (OpenGL/EGL) on that node.
5. **P4** - verify depth/stencil, MRT, and generic shader/state/resource use
   through the generic path; advertise only what passes on the host.
6. **P5** - Venus (Vulkan), fuzzing, client-death cleanup, AArch64 parity.

Existing 2D, GPU Output v1/v2, the driver's 3D self-tests and their serial
markers are regression gates for every stage.

## 1. What exists on `main`

### 1.1 Driver and tests

`kernel/user/virtio_gpu_2d.c` is a single Ring 3 service. It owns the PCI
function, BAR4, one Memory Broker DMA pool, the control queue and one compositor
endpoint. Relevant functions:

| Area | Current code |
| --- | --- |
| Control-queue submission | `virtio_command()` (line 898); 2 KiB command/response halves in one 4 KiB page; rejects command or response over 2048 bytes. |
| Capset discovery | `virtio_query_capsets()` (1359), `virtio_query_capset_blob()` (1407), `virtio_query_capset2_blob()` (1452). Validates VIRGL (id 1, v1, 308 bytes) and VIRGL2 (id 2, v2, 1408 bytes) length and FNV-1a checksum, then keeps only metadata and checksum. |
| Context | `virtio_create_3d_context()` (1557) hard-codes context id 1, `context_init = 0`, and VIRGL capset behavior. VIRGL2 is queried but not used for a context. |
| Resources | Fixed ids `GPU_3D_RESOURCE_ID`.. `GPU_3D_DEPTH_RESOURCE_ID` (100..107), fixed 64x64/128x128 sizes, driver-owned pool regions reserved by `virtio_reserve_3d_test_buffers()` (1500). |
| Command streams | Fixed-size inline structs such as `gpu_submit_3d_draw_t` (`payload[256]`), `gpu_submit_3d_shader_t` (`payload[96]`); shader submit rejects text over 320 bytes and uses `GPU_VIRGL_SHADER_NUM_TOKENS` 256 (`virtio_submit_test_3d_shader`, 1971). |
| Tests | `virtio_test_3d_clear/upload/blit/shaders/draw/negative` (1647-2736), cleanup helpers (2738-2833). Fixed TGSI strings `gpu_3d_vertex_shader` / `gpu_3d_fragment_shader` (1944-1969), fixed handles and fixed state. |
| Scheduling | The tests run in the driver process after the first present (`pending_3d_cleanup` / `pending_3d_context_cleanup`, 3379-3381 and 3551-3569), not on a client request. |
| Endpoint | `_start` (3427) serves only labels from `gpu_output.h` on one endpoint. No 3D labels exist. |

The QEMU evidence in `docs/graphics.md` is real but deliberately narrow: clear,
upload/readback, blit, two shaders, two textures/mips, samplers, uniform buffer,
indexed draw, scissor/viewport/blend/alpha-test/cull and capset validation. The
same document records that depth/stencil was removed after it could not be
verified reliably, and that MRT, a general pipeline, userspace API, Mesa virgl,
fault recovery and fuzzing do not exist.

### 1.2 Display ABI

`kernel/include/abi/gpu_output.h` defines only display operations. v1 labels are
`0x4F534750554F0100`/`01` and `0x...0200`/`01`; v2 uses the disjoint
`0x4F534750554F11xx`-`15xx` family. Messages are fixed 48-byte `ipc_msg_t`
values, with bulk frame data moved by a read-only MemoryObject capability on
`PRESENT`. v1/v2 must remain byte-for-byte compatible; 3D belongs in a new
header and a new label family, not in this one.

### 1.3 Endpoint and capability model

- The manifest grants the driver only a PCI match, four BAR4 pages, a Memory
  Broker quota and one private endpoint (`config/driver-virtio-gpu-x86_64.json`).
  Kernel installs a capability to the private endpoint in the compositor via
  `driver_manager_install_service_endpoint()` (`kernel/src/drivers/manager.c`,
  ~1465), after discovery by `driver_manager_gpu_output_provider_at()` (~1403).
- Endpoint role flags are validated in three places that must stay in sync:
  `kernel/src/drivers/manifest.h`, `kernel/src/drivers/manager.c` (~373-412,
  `manager_aarch64.c` has the same role checks), and
  `scripts/make-driver-manifest.js` (~175-203).
- The compositor gets one frame broker and one endpoint; the kernel grants both
  (`kernel/src/main.c`, ~3340-3400). A second render endpoint role exists and is
  granted through a typed manifest resource to the in-tree boot client (manifest
  id 65070), which also receives a private MemoryObject broker. The client can
  create and destroy contexts, create, back, query and retire resources, submit
  execbuffer streams and wait on the synchronous fence. The generic stack still
  lacks the DRM/VirtGPU node and Mesa driving path.
- Endpoint replies can carry capability transfers (`kernel/src/obj/endpoint.c`
  `deliver_message_caps`/`cap_transfer`). MemoryObjects created from a broker quota
  carry `CAP_READ|CAP_WRITE|CAP_GRANT` (`SYS_MEMOBJ_CREATE`, `syscall.c`), so a
  client can pass a backing MemoryObject to the driver and keep its own mapping.
  The driver can map it device-side with `SYS_DMA_MAP_AUTO(device, memobj, ...)`.

### 1.4 Mesa and Linux ABI state

- `scripts/build-mesa.ps1` builds only `softpipe` in the baseline,
  `softpipe,iris,nouveau,radeonsi` with `-EnableHardwareDrivers`, and
  `softpipe,virgl` with the opt-in `-EnableVirgl` profile. The virgl profile
  enables EGL/GLES/GBM, builds the vendored libdrm, produces
  `libvirgl.a`, `libvirgldrm.a` and a virgl-enabled `libgallium`/`libEGL`, and
  `scripts/build-mesa-demo.ps1 -EnableVirgl` links the EGL demo against it.
  `-Dvulkan-drivers=` remains empty; Venus is not built, and the virgl demo is
  not runtime-usable until the DRM render node exists.
- The Mesa source already contains both: `third_party/mesa-26.3.1/src/gallium/
  drivers/virgl`, `src/gallium/winsys/virgl`, and `src/virtio/vulkan` (Venus).
  `third_party/mesa-26.3.1/subprojects/libdrm-2.4.133` supplies
  `include/drm/virtgpu_drm.h`; `scripts/build-mesa.ps1` can use that fallback
  while EGL/hardware drivers are enabled.
- Mesa's Linux path expects a DRM render node: virgl uses `drmIoctl(...,
  DRM_IOCTL_VIRTGPU_GETPARAM/GET_CAPS/CONTEXT_INIT/RESOURCE_CREATE/EXECBUFFER/
  WAIT/TRANSFER_*)` and maps resources with `os_mmap(..., fd, mmap_arg.offset)`
  on the DRM fd (`third_party/mesa-26.3.1/src/gallium/winsys/virgl/drm/
  virgl_drm_winsys.c` ~698-714).
- The OS Linux personality mounts `/dev/dri/renderD128` at boot. The node
  becomes stat/readdir discoverable when a GPU render provider is registered,
  `fstat` reports character device 226:128, and a minimal synthetic `/sys` view
  provides the DRM/PCI metadata for libdrm enumeration. The generic VFS backend
  ioctl path reaches VERSION, GETPARAM, GET_CAPS, CONTEXT_INIT, RESOURCE_CREATE/
  INFO, MAP, EXECBUFFER, WAIT, TRANSFER_* and GEM_CLOSE, and `mmap` maps the
  resource backing. `/dev/udmabuf` remains the GPU-adjacent node used by the
  Wayland DMA-BUF import path (`kernel/user/linux_dmabuf_server.c`).

### 1.5 What the self-tests do not provide

| Concern | Self-test | Missing user-facing path |
| --- | --- | --- |
| Query | Driver asks the host, logs numbers | Client query of ABI version, features, limits and capset blobs; capset blobs are currently discarded after checksum. |
| Context | One hard-coded context | Create/destroy with a chosen capset/version; context-init for VIRGL2/Venus; stale-reference rejection. |
| Resource | Fixed ids and fixed dimensions; driver pool | Client-chosen target/format/bind/dimensions/levels/samples; client-backed memory; map/attach/destroy lifecycle. |
| Execbuffer | Fixed shaders, handles, state and small inline payload | Arbitrary bounded command stream + resource list; no fixed handle/state assumptions. |
| Memory | Driver DMA pool only | Capability-only MemoryObject backing, device mapping, coherence/sync, quota accounting. |
| Completion | Synchronous host fence hidden in `virtio_command` | Client-visible completion semantics (v1 may stay synchronous; later fences). |
| Features | Clear/upload/blit/TGSI subset | Depth/stencil, MRT, arbitrary shaders/state, multiple formats/targets. |
| Integration | Driver only | Render node, Mesa, EGL/GLES (virgl) or Vulkan (Venus). |

## 2. Constraints that shape the design

1. **Display authority stays separate.** The compositor endpoint and its frame
   broker must not become a 3D channel. A second private endpoint with a new role
   is the clean boundary.
2. **No new hardware authority for clients.** PCI, BAR, MMIO, DMA setup, device
   reset and Bus Master remain in the driver's manifest. Clients get only an
   endpoint and a MemoryObject broker quota. Bulk data crosses only as
   capabilities; no user pointer or raw IOVA is ever accepted by the driver.
3. **The driver is synchronous and single-threaded.** It has one control queue,
   one in-flight command, and one main loop. A 3D operation must not be able to
   starve the 2D present path; polling both endpoints round-robin with a strict
   per-request bound is the first implementation, with a dedicated worker thread
   only if 2D latency actually regresses.
4. **Command size is a hard current limit.** `virtio_command()` caps commands and
   responses at 2048 bytes because it splits one 4 KiB DMA page. `SUBMIT_3D` is
   inline in the control command, so a general stream needs larger bounded
   staging before it needs anything else.
5. **DMA memory is finite.** `gpu.max_frame_bytes` is reduced by the fixed 3D
   test reservations (1544-1553), and the 2D frame path must keep its headroom.
   User resources backed by client MemoryObjects avoid the driver pool, but
   command staging, capset blobs and host resources still need a bounded budget.
6. **Faults are fail-closed.** A malformed completion or timeout sets
   `gpu.queue_faulted`/`gpu.provider_failed`; `gpu_shutdown()` resets the device,
   confirms Bus Master off, then revokes DMA/MMIO. Client validation errors must
   not take this path. A host hang triggered by a bad stream still can, which is
   why command bounds, negative tests and fuzzing are mandatory.
7. **Resource lifetime is host-sensitive.** `docs/graphics.md` records that
   explicit resource unrefs are avoided because the host virgl path can hang
   while resources are referenced; context teardown releases them. The ABI must
   define deferred destruction for resources attached to a live context.
8. **Existing tests and wire formats are contracts.** Do not renumber existing
   manifest resources (the driver hard-codes handles 0..3), do not change v1/v2
   labels or marker strings, and do not remove the driver self-tests.

## 3. Proposed GPU 3D ABI v1 (smallest useful boundary)

New file: `kernel/include/abi/gpu_3d.h`. New label family, for example
`0x4F534750554F2100`-`0x4F534750554F28xx` (request ends `00`, reply ends `01`),
disjoint from v1 and v2 output labels. Messages remain fixed 48-byte `ipc_msg_t`
with versioned status replies `(OS_GPU_3D_ABI_VERSION << 32) | status`, like the
output ABI. All packing is done by inline accessors plus `_Static_assert`s so the
header is usable from freestanding drivers and from Mesa-facing shims.

Operations:

| Operation | Request | Capability | Reply / purpose |
| --- | --- | --- | --- |
| `INFO` | version + `sizeof(ipc_msg_t)` | none | Version, feature bits, capsets count, packed limits (max command bytes, contexts, resources, attachments, ...). |
| `CAPSET_INFO` | capset ordinal | none | `capset_id`, max version, max size. Mirrors `GET_CAPSET_INFO` without exposing host ids. |
| `CAPSET_BLOB` | capset id/version, offset, length | one writable MemoryObject | Copies a bounded slice of the driver's already-validated blob. Needed because Mesa's `GET_CAPS` consumers parse the blob themselves; checksum-only metadata is insufficient. |
| `CONTEXT_CREATE` | capset id/version, flags | none | Opaque `context_ref` = `(handle << 32) | generation`; `context_init` derived from host requirements. |
| `CONTEXT_DESTROY` | `context_ref` | none | Destroys host context and defers attached-resource destruction. |
| `RESOURCE_CREATE` | packed target/format/bind/width/height/depth/array_size/last_level/nr_samples/flags | one readable+writable MemoryObject | Opaque `resource_ref`; driver validates fields and object size, then creates the host 3D resource and attaches the capability as backing. |
| `RESOURCE_DESTROY` | `resource_ref` | none | Unrefs safely, or marks deferred while attached to a live context. |
| `EXECBUFFER` | `context_ref`, command length, resource count, flags | one readable MemoryObject holding `[u32 resource handles..., align8, command bytes...]` | Driver validates every handle, attaches resources to the context on first use, copies the command to bounded DMA staging, submits `SUBMIT_3D`, waits for the host fence, and returns status. v1 has no async fence. |
| `TRANSFER_TO_HOST` / `FROM_HOST` | `resource_ref`, descriptor | one readable MemoryObject containing the 48-byte `os_gpu_3d_transfer_t` | Mirrors Mesa's `VIRTGPU_TRANSFER_*` ioctl payloads, uses context 0, validates resource ownership/backing and executes the host 3D transfer. |

Deliberate non-goals for v1:

- No shader, blend, rasterizer, depth or sampler opcodes. Shaders and state are
  bytes inside the opaque command stream, exactly as Mesa's virgl/virtio backends
  and DRM's `DRM_IOCTL_VIRTGPU_EXECBUFFER` treat them. This keeps virgl and Venus
  behind one boundary and avoids encoding every GL/Vulkan feature in the ABI.
- The initial slice kept transfers inside the stream. Mesa's virgl DRM winsys
  separately issues `VIRTGPU_TRANSFER_TO_HOST`/`FROM_HOST` ioctls, so the ABI
  now includes explicit context-free transfer operations that mirror those
  ioctl payloads; v1 execbuffer remains synchronous.
- No PRIME/dma-buf, syncobj, timeline fence, cursor, modeset or multi-display.
- No device selection: the endpoint is bound to one matched VirtIO-GPU device.

Identity and limits:

- Handles are driver-allocated 32-bit tokens; generations increment on reuse.
  Stale or foreign references return `STALE`/`NOT_FOUND`, never act on a recycled
  object. Handles are scoped to the endpoint client (and should be keyed by
  `ipc_msg_t.sender_group_id` even though v1 has one trusted render client).
- Formats/binds/limits are host- and capset-dependent. `INFO` exposes bounds and
  a feature bitmask; clients still read `CAPSET_BLOB` for exact host caps.
  Depth/stencil, MRT and Venus feature bits start clear and are set only after
  the corresponding tests pass.
- Suggested initial bounds: 4 contexts, 64 resources, 64 KiB command buffer,
  4 color attachments, 64 MiB broker quota per render client; all are
  configuration values, validated before any host command. Reject over-limit
  requests with a dedicated status and keep the queue healthy.

Memory ownership:

- A resource backing is a client MemoryObject. The driver requests exact rights,
  checks size with `SYS_MEMOBJ_GET_PAGES`, maps device-side with
  `SYS_DMA_MAP_AUTO()` and `DMA_DEVICE_SHARED`, and keeps the capability until
  the resource is destroyed. On coherent x86-64 the client keeps its own
  writable mapping concurrently; the shared lease is opt-in per mapping and
  existing non-shared DMA mappings keep the stricter group-only rule. The
  client may remap while the shared lease is live. `IPC_CAP_PRESENT` (not `MOVE`)
  is required for backing; transient command/capset capabilities are revoked after
  the request.
- The driver syncs the resource ranges it will use before submission and after
  completion for host/CPU coherence, and bounds every sync to the object size.
  Command bytes are copied into driver DMA staging before parsing so a client
  cannot change them mid-request.

Why this is the smallest useful boundary: it is essentially the `virtgpu` DRM
contract reduced to query, context, resource and execbuffer, with MemoryObject
capabilities replacing user pointers. It is enough for Mesa virgl (plus the
render-node translation), and Venus can reuse the same execbuffer shape later.

## 4. Exposing it: render endpoint, manifest and kernel grants

1. Add `DRIVER_ENDPOINT_PRIVATE_GPU_RENDER` (bit 5, value 32) in
   `kernel/src/drivers/manifest.h`. Keep roles mutually exclusive and require
   read/write rights, matching the existing GPU_OUTPUT rule. Endpoint slot 1 is
   reserved for managed lifecycle services (`DRIVER_MANIFEST_DRIVER_SERVICE_
   ENDPOINT_ID`), so the render endpoint uses a different slot (start with 2).
2. Mirror validation in `kernel/src/drivers/manager.c`,
   `kernel/src/drivers/manager_aarch64.c` and
   `scripts/make-driver-manifest.js` (role bit, rights, slot rules). Add
   discovery/install helpers next to `driver_manager_gpu_output_provider_*`;
   `driver_manager_install_service_endpoint()` already checks the role and swaps
   in an installed capability but restricts its accepted service flags, so extend
   that allowlist and add a render variant.
3. Append a second `endpoint_private` resource to
   `config/driver-virtio-gpu-x86_64.json` and `-aarch64.json` **after** the
   existing four resources. This preserves capability handles 0..3 the driver
   relies on (`GPU_DEVICE_CAP`, `GPU_CONTROL_MMIO_CAP`, `GPU_BROKER_CAP`,
   `GPU_ENDPOINT_CAP`); the render endpoint becomes handle 4
   (`GPU_RENDER_ENDPOINT_CAP`).
4. Install the render endpoint only in the kernel, only to a trusted render
   service (a new service beside the compositor, or a test client behind an
   explicit QEMU switch), together with a render MemoryObject broker quota. Never
   install it in the compositor's existing endpoint slots or expose it to
   ordinary apps directly in v1. `kernel/src/main.c` (and `main_aarch64.c` when
   enabled) owns this handoff; it must be optional and fail closed to the current
   2D behavior.
5. In the driver, poll both endpoints in `_start()`, preferring the display
   endpoint so a queued `PRESENT` is not delayed behind 3D work. A render request
   error returns an error reply; only transport/queue failures set
   `queue_faulted`/`provider_failed` and trigger shutdown.

## 5. DRM/VirtGPU render node: shim, not a fork (recommended P2)

A userspace-only shim cannot satisfy Mesa: Mesa calls `drmIoctl()` on the render
fd and `mmap()` directly on that fd with a driver-provided offset. The OS Linux
personality now has a `/dev/dri/renderD128` node implementing the VirtGPU ioctl
subset and mmap, with discovery through VFS and synthetic `/sys` metadata.
The recommended architecture remains a **small kernel render-node device**
that forwards/translates to the P1 render endpoint/service; it is not a
general DRM/KMS implementation.

Files and shape:

- New service/module, for example `kernel/src/drm/virtgpu_node.c`, owning
  `/dev/dri/renderD128` node state and per-open client state. Add its source
  directory to `scripts/build-x86_64.ps1` and to the explicit list in
  `scripts/build-aarch64-kernel-isolated.ps1` (and `build-aarch64.ps1`) when
  enabled.
- `kernel/src/syscall/syscall.c`: open special-case for `/dev/dri/renderD128`;
  dispatch `DRM_IOCTL_VIRTGPU_*` and generic DRM `GEM_*` requests from
  `linux_device_ioctl()`; implement the fd's mmap in the Linux mmap path. Reuse
  existing fd, memfd/dma-buf and mmap mechanisms where possible.
- The node translates at least, in this order: `GETPARAM` (3D features,
  capset query fix, context-init, blob, host-visible, supported capsets),
  `GET_CAPS` (via `CAPSET_INFO` + `CAPSET_BLOB`), `CONTEXT_INIT`
  (`CONTEXT_CREATE`), `RESOURCE_CREATE`/`RESOURCE_INFO` (`RESOURCE_CREATE`),
  `MAP` + mmap of the backing MemoryObject, `EXECBUFFER` (build the ABI command
  object, `EXECBUFFER`), `WAIT` (local no-op while v1 execbuffer is synchronous),
  `GEM_CLOSE`/resource destroy. Add `PRIME_HANDLE_TO_FD`/`FD_TO_HANDLE`,
  `GEM_FLINK/OPEN` and syncobj/fence-fd only when the first Mesa workload needs
  sharing or async completion.
- Per-open state maps GEM handles to ABI resource refs and owns the backing
  MemoryObjects. This is what provides per-client isolation; the driver must not
  trust raw GEM handles across opens.

Alternative considered: patch Mesa's virgl winsys and libdrm to speak the OS
endpoint directly and use a custom mmap path. That avoids a kernel DRM node but
forks Mesa/libdrm, breaks standard Linux binaries and Wayland/GBM interop, and
still needs a kernel-visible file that supports offset mmap. It is a prototype
route, not the target.

## 6. Mesa: virgl first, Venus later

| | virgl (Gallium, OpenGL/GLES) | Venus (Vulkan, `vulkan-drivers=virtio`) |
| --- | --- | --- |
| Host today | QEMU run enumerates VIRGL and VIRGL2; driver already creates a virgl context and has verified draws. | Requires capset 3 (VENUS) plus virglrenderer Venus support; current run only probes capsets 1 and 2. |
| Driver gaps | Context selection is fixed to VIRGL/context_init 0; capset blobs are not exposed; generic command size/limits. | Also needs `VIRTIO_GPU_F_RESOURCE_BLOB` and `VIRTIO_GPU_F_CONTEXT_INIT` negotiation, blob/host-visible resources, capset-3 query/cache. Neither feature is selected today. |
| Mesa build | Add `virgl` to `-Dgallium-drivers`, keep EGL/GLES on, build linkable libdrm from the vendored subproject. Existing `scripts/build-mesa.ps1` EGL/hardware paths already permit libdrm fallback. | Add `virtio` to `-Dvulkan-drivers`, venus-protocol subproject, Vulkan loader/ICD packaging; OS has no Vulkan runtime ICD today. |
| Test path | Existing EGL demo pattern (`kernel/user/linux_mesa_egl_demo.c`, `scripts/build-mesa-demo.ps1`): enumerate/select a DRM device renderer, clear/triangle, readback and present; assert the renderer is virgl rather than softpipe. | Separate Vulkan demo and loader test. |

Decision: **do virgl first** as the OpenGL/EGL deliverable. Keep the ABI
command-stream shape shared with the eventual virtio Vulkan backend, but do not
claim or schedule Venus until a QEMU/host configuration actually offers capset 3
and the driver negotiates blob/context-init features. `scripts/build-mesa.ps1`
should gain an explicit opt-in virgl option now; enabling Venus should be a later
switch so the default softpipe build and `-RequireMesa` softpipe acceptance stay
unchanged.

## 7. Depth/stencil, MRT, and generic shader/state/resource

These need **no new ABI operation**; they are conformance work on the generic
resource/execbuffer path:

- **Depth/stencil.** `RESOURCE_CREATE` already carries format and bind, and the
  stream carries depth state and framebuffer attachment. The driver still has
  unused constants `GPU_VIRGL_FORMAT_Z24_UNORM_S8_UINT`,
  `GPU_VIRGL_BIND_DEPTH_STENCIL`, `GPU_VIRGL_DSA_DEPTH_HANDLE` and
  `GPU_3D_DEPTH_RESOURCE_ID`; the prior depth experiment was removed because it
  could not be verified on the current QEMU virgl setup. Re-verify with a simpler
  depth test, record host/QEMU versions, and advertise a depth feature bit only
  after it passes. If the host remains unreliable, report `UNSUPPORTED`; do not
  silently ignore depth.
- **MRT.** The framebuffer state inside the stream must be able to name several
  color surfaces and the shader several outputs. Remove any single-RT assumption
  from driver test plumbing, draw to at least two RTs, and read both back. Start
  with 4 attachments and set the advertised limit from what the host actually
  accepts.
- **Generic shaders/state.** The generic path must not inherit test-only limits
  (`GPU_VIRGL_SHADER_NUM_TOKENS` 256, shader text 320 bytes, fixed payload
  arrays). TGSI token count and state live in the bounded command stream; test
  with a shader/state combination that is not the fixed draw test. Venus later
  uses SPIR-V through the same execbuffer shape.
- **Generic resources.** Support non-square dimensions, mip levels, arrays,
  samples, target/format/bind combinations, multiple textures/samplers, and
  textures/uniforms, at least to the extent the host capset advertises. Client
  resources are MemoryObjects, not pre-reserved driver regions.

## 8. Staged deliverables

### P0 - Generic 3D core and larger command staging (driver-internal)

- In `kernel/user/virtio_gpu_2d.c`, add bounded large-command staging (for
  example `command3d_region`/`response3d_region`, 64 KiB/16 KiB from the DMA
  pool) and `virtio_command_ext()` used by a new `virtio_submit3d()`; keep
  `virtio_command()` as the wrapper for existing 2D/test paths so their limits
  and behavior do not change.
- Introduce a context table and resource table with allocators
  (`gpu_context_create/destroy`, `gpu_resource_create3d/destroy`,
  `gpu_context_attach`, `gpu_submit3d`) replacing context id 1 and resource ids
  100..107 in generic helpers. Either allocate test ids through the same table or
  reserve 100..107 explicitly so general resources cannot collide.
- Cache capsets in a small table (id, max version, max size, blob) instead of
  two special cases; keep the existing `virtio_query_capsets`,
  `virtio_query_capset_blob`, `virtio_query_capset2_blob` output markers.
- Parameterize shader submission/command construction so the test shaders still
  exist but are not the only possible shape.
- Acceptance: existing `-VirtioGpu3D` markers and full 2D acceptance still pass;
  a temporary in-driver submit over the new helper (optional marker) shows a
  >2 KiB stream is accepted. No ABI/endpoint change.

### P1 - `gpu_3d.h` v1, render endpoint, in-tree ABI client

- Add `kernel/include/abi/gpu_3d.h` with labels, statuses, packing helpers,
  fixed-size asserts, and version/feature/limit accessors. Do not edit
  `gpu_output.h` other than, at most, a comment pointing to the new file.
- Add the render role/manifest/kernel grant plumbing from section 4. Append the
  endpoint resource last so old handle numbers stay stable, and update the
  driver's capability constants.
- Implement the P1 operations in `virtio_gpu_2d.c` (`gpu_3d_handle_*`,
  `gpu_3d_validate_ref`) using the P0 helpers. Handle a second endpoint in
  `_start()`. Keep every existing output label and test marker.
- Add a native client (`kernel/user/virtio_gpu_3d_client.c`, or a prototype
  render service `kernel/user/virtio_gpu_render_service.c`) that receives the
  render endpoint + broker from the kernel, creates its own MemoryObject, runs
  query/context/resource/execbuffer/readback, sends malformed requests, and
  destroys everything. Build/stage it through `scripts/build-virtio-gpu-driver.ps1`
  and `scripts/run-wayland-qemu.ps1` behind a new opt-in switch, without
  changing existing `-VirtioGpu`/`-VirtioGpu3D` profiles.
- Acceptance: new markers (section 9) prove real capability transfer and ABI
  round trips, including negative requests; old 2D/v1/v2 and 3D self-test markers
  still pass in the same boot.

### P2 - Minimal DRM/VirtGPU render node

- Progress: `/dev/dri` contains `renderD128` reporting character device
  226:128 through `fstat`. Its stat/readdir/open visibility is gated on a
  registered GPU render provider, so profiles without a GPU driver keep the
  old hidden behavior. The node waits for the render endpoint before serving a
  GPU call, so an early Mesa probe does not fall back to softpipe. The Linux
  open path still recognizes the exact node name. A minimal synthetic `/sys`
  exposes `/sys/dev/char/226:128` and the VirtIO-GPU PCI
  uevent/vendor/device/subsystem metadata, allowing libdrm's `drmGetDevices2`
  to enumerate the node. The node proxies `DRM_IOCTL_VERSION`,
  `VIRTGPU_GETPARAM` and
  `VIRTGPU_GET_CAPS` through the render endpoint (GET_CAPS returns the capset
  blob via a temporary MemoryObject). It now also has a per-open resource
  table, creates GPU resources through RESOURCE_CREATE/ATTACH/INFO, returns the
  provider host id as `res_handle`, implements RESOURCE_INFO, MAP and
  GEM_CLOSE, and supplies `vfs_backend.shared_pages` so Linux mmap maps the
  resource backing. It also implements CONTEXT_INIT (capset-id parameter plus
  optional ring/debug parameters), EXECBUFFER (GEM handles converted to GPU ABI
  client handles and host ids left in the Mesa command stream), WAIT and
  TRANSFER_TO_HOST/FROM_HOST. The GPU 3D command bound is now 260 KiB to match
  Mesa's VIRGL_MAX_CMDBUF_DWORDS.
  `scripts/build-linux-drm-virtgpu-smoke.ps1` builds the mlibc Linux test;
  `run-wayland-qemu.ps1 -VirtioGpu -VirtioGpu3D -VirtioGpuDrmSmoke` verifies
  version, 3D features, capset IDs, fstat, a 1408-byte capset-2 blob,
  context init, resource create/info/map/mmap, transfer, execbuffer and WAIT.
  `-SkipGpu3DClient` runs that smoke without the trusted GPU client. PRIME and
  Mesa Wayland/GBM runtime integration remain open.
- The VT-d backend now prefers 48-bit second-level paging but falls back to
  39-bit/3-level tables when the host advertises only 39-bit SAGAW (QEMU 8.2
  under WSL). This lets the GPU driver obtain DMA domains on that host; QEMU
  11.1 still uses the 48-bit path.
- Remaining node work: RESOURCE_CREATE_BLOB, GEM_OPEN/FLINK, PRIME/syncobj
  only when a workload requires them, and context/resource capability
  reclamation.
- Known interaction: running the node resource smoke and the trusted 3D client
  concurrently currently produces a host transfer failure in the trusted
  client; each passes on its own. Multi-3D-client host-command/transfer
  behavior needs investigation before claiming concurrent render clients.
- Resource teardown remains deferred: node GEM_CLOSE/RESOURCE_DESTROY retires
  the provider resource, while the source backing capability and host resource
  stay until group/provider teardown. Reclaiming provider resource slots and
  backing capabilities is still open.
- Acceptance: a small Linux test (not Mesa yet) opens `/dev/dri/renderD128`, gets
  capset data, creates a context/resource, submits a known triangle, maps and
  checks pixels, and closes cleanly. A failed ioctl must return an error without
  faulting the display queue. Existing profiles unchanged.
- Capacity note: the native capability table was expanded from 32 to 128
  entries in kernel ABI 1.59 and to 2048 entries in kernel ABI 1.60
  (`KERNEL_ABI_FEATURE_LARGER_CAP_TABLE`).  The provider's GPU resources and
  the kernel capability table are now 1024/2048, which allows Blender's UI
  resource set to fit.  Resources are still retired rather than reclaimed, so
  a kernel-side reclamation authority remains open work; the old 64-resource
  ABI bound is no longer the active limit.

### P3 - Mesa virgl/EGL

- Done for the build side: `-EnableVirgl` builds gallium `virgl`, EGL/GLES/GBM
  and vendored libdrm; `build-mesa-demo.ps1 -EnableVirgl` links the EGL demo.
- Done for the runtime profile:
  `run-wayland-qemu.ps1 -MesaOnly -VirtioGpu -VirtioGpu3D -MesaVirglSmoke`
  stages the virgl EGL demo and runtime libraries, lets the kernel launch it
  from the boot framebuffer, and requires the `virgl` renderer plus the new
  pixel readback. The Mesa EGL surfaceless pbuffer test now reports
  `renderer=virgl`, reads back `20,71,184,255`, and emits
  `Mesa EGL 1.5 virgl rendered and presented 1280 x 800`. This profile skips
  the compositor-triggered driver-internal 3D selftests; the node-only and
  trusted-client profiles retain those checks.
- Host GL findings: Windows QEMU ANGLE exposes GL 2.1; Linux/WSL QEMU with
  Mesa D3D12 exposes host GL 4.6 but the guest virgl path reports GL 4.2
  because it exposes 13 vertex uniform blocks (host 14; GL 4.3 requires 14).
  A diagnostic `MESA_GL_VERSION_OVERRIDE=4.3FC` test produced GL 4.3 Core,
  GLSL 4.60 and correct readback but is not a clean conformance path.
- Still open: GBM window/PRIME presentation, Wayland EGL, a clean GL 4.3 host
  path, and Blender.

### P4 - Depth/stencil, MRT, generic-shader/state conformance

- Extend the ABI client and runner with the section 7 cases. The ABI should need
  no operation changes; if a case exposes a needed resource field (for example
  stride or array/sample flags), add it through the header's versioned packing.
- Acceptance: markers for depth, MRT and a non-fixed shader/state pass only when
  the host result is verified by readback; feature bits and documented support
  match the observed host behavior. A host that cannot do depth returns
  `UNSUPPORTED` and the profile succeeds with that explicit outcome, not a false
  claim.

### P5 - Venus and hardening

- Driver: query/caches capset 3, negotiate `VIRTIO_GPU_F_RESOURCE_BLOB` and
  `VIRTIO_GPU_F_CONTEXT_INIT`, support blob/host-visible resources and context
  init as required. Extend ABI (v2 additions if the v1 shapes are insufficient)
  without changing v1 behavior.
- Mesa: opt-in `vulkan-drivers=virtio`, venus-protocol, Vulkan loader/ICD and a
  Vulkan smoke test, gated on a host/QEMU that actually advertises Venus.
- Hardening: fuzz/invalid label, capability type/rights, offsets, handle lists,
  oversized streams, stale refs, resource lifetime while attached, duplicate
  destroys, client exit and service restart; verify display stays healthy under
  a 3D flood; run AArch64 with the SMMUv3 39-bit DMA constraints.

## 9. Test markers

Keep these existing markers and their assertions verbatim:

- `virtio-gpu: 2D control queue ready`
- `virtio-gpu: first frame presented`
- `Wayland compositor service: GPU output endpoint active`
- `virtio-gpu: 3D capset blob bytes`, `virtio-gpu: 3D capset blob checksum`,
  `virtio-gpu: 3D capset 2 blob bytes`, `virtio-gpu: 3D capset 2 blob checksum`
- `virtio-gpu: 3D draw verify passed`
- `virtio-gpu: 3D context cleanup passed`
- Existing per-test markers such as `3D clear red/blue verify passed`,
  `3D upload verify passed`, `3D object cleanup passed`

`scripts/run-wayland-qemu.ps1` currently requires the capset, draw and cleanup
markers for `-VirtioGpu3D` (around lines 3848-3856 and 4764-4767) and requires
the 2D present markers for `-VirtioGpu` (~4741-4743). Do not remove those
conditions when adding new profiles. The file has unrelated uncommitted changes,
so edits there must build on the current working tree rather than replace it.

Add (names are suggestions; keep one stable spelling in both emitter and runner):

- `virtio-gpu: 3D ABI query passed`
- `virtio-gpu: 3D ABI context passed`
- `virtio-gpu: 3D ABI resource passed`
- `virtio-gpu: 3D ABI execbuffer passed`
- `virtio-gpu: 3D ABI readback passed`
- `virtio-gpu: 3D ABI teardown passed`
- Negative: `virtio-gpu: 3D ABI invalid label rejected`,
  `... bad capability rejected`, `... oversize rejected`,
  `... foreign resource rejected`, `... stale reference rejected`
- Feature conformance: `virtio-gpu: 3D ABI depth passed` (or explicit
  `... depth unsupported`), `virtio-gpu: 3D ABI mrt passed`, and a
  non-fixed-shader marker.
- Mesa: a new virgl marker (for example
  `Mesa EGL 1.5 virgl rendered and presented W x H`) and a check that the GL
  renderer string is virgl. The existing
  `Mesa EGL 1.5 softpipe rendered and presented` marker must still pass for the
  baseline.

Profiles: keep `-VirtioGpu3D` as the self-test profile; add separate opt-in
switches for ABI, render-node/ABI, and virgl acceptance. Each new profile must
also assert the 2D init/present markers so 2D preservation is explicit.

## 10. Security and capability checklist

- Endpoint and broker are installed only by the kernel, only for the render role,
  only to a trusted render service or an explicit test client. The compositor's
  endpoint/frame broker stay unaffected. No PCI/BAR/MMIO/DMA authority is granted
  to clients.
- Validate every message: label, version, reserved words, `ipc_msg_t.cap_flags`,
  expected capability count/type/rights, and absence of a capability where none
  is allowed. Revoke transient capabilities; keep backing capabilities only for
  the resource lifetime and revoke on destroy.
- Never trust sizes or offsets from a client. Bounds-check MemoryObject size,
  command length, handle count, dimensions, levels/samples, array count and
  limits before issuing host commands. Copy command/handle data into driver-owned
  DMA before interpreting it.
- Scoped handles/generations, per-sender ownership, and no cross-client resource
  references. Negative tests must show stale/foreign handles are rejected without
  affecting other objects.
- Pass-through streams are semantically validated by the host, not the driver.
  The guest driver still enforces memory/command/handle bounds. Treat host
  responses as untrusted: verify fence flags/ids and response lengths as
  `virtio_command()` does now.
- Preserve the fail-closed path: client validation errors are ordinary error
  replies; malformed/timed-out completions still quarantine the queue and
  shutdown resets the device and confirms Bus Master off before revoking DMA/MMIO.
- Account for memory: client resources are broker-quota bounded; driver command
  staging/capsets/host resources are separately bounded; leave the 2D frame
  budget and queue/response space untouched.
- Lifetime: defer destroy of resources attached to a live context, destroy the
  context after its work completes, then release resources, following the known
  host-unref-hang constraint. Add a client-death cleanup path (the driver holds
  copied backing capabilities even if the client exits; v1 must not strand host
  resources). A dedicated per-client session/teardown operation may be needed.
- Scheduling: bound each 3D request and poll the display endpoint with priority
  so a render stream cannot starve presentation. Add a latency/regression test
  under a 3D flood. Consider a worker thread only if needed.

## 11. Open decisions before implementation

1. Is a v1 synchronous `EXECBUFFER` acceptable for the first Mesa virgl
   milestone (shim emulates WAIT), or must async fence-fd/syncobj be in v1? The
   recommendation is synchronous first.
2. Exact capset/context-init selection for VIRGL2 and Venus must be derived from
   Mesa's virgl/virtio code and virglrenderer, not guessed; confirm what QEMU's
   `virtio-gpu-gl-pci` + `egl-headless` actually offers before promising either.
3. Render-node scope: a narrow VirtGPU-only node is recommended; a full DRM/KMS
   implementation is out of scope for this plan.
4. Broker quota and capability rights for the render service/client need a
   concrete budget that leaves display presentation headroom.
5. Whether the in-tree ABI client becomes the production render service or stays
   a test harness; in either case P2 needs a per-open handle table above the ABI.
