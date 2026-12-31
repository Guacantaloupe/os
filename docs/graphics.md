# Graphics support

## Native GPU support is separate from driver compatibility

The OS's Intel, AMD, and NVIDIA GPU drivers must be native drivers for this
OS: they bind through its PCI/device model, use its memory and DMA interfaces,
implement its GPU control ABI, and connect to the OS display and graphics
services. Linux `.ko` and Windows `.sys` execution are optional compatibility
projects with their own isolated runners. Packaging or loading either format
does not count as native GPU support and is not required for the OS graphics
stack.

For a vendor GPU to count as supported, the native path needs to initialize
the device and required firmware, manage GPU memory and execution safely,
recover from faults, and provide a usable rendering/display path. A PCI probe,
MMIO read, module package, or compiled Mesa archive is an intermediate step,
not a working GPU driver.

## Device/capability model and compatibility table (2026-12-31)

A vendor-neutral query surface now exists in
`kernel/include/abi/gpu_info.h` (ABI v1): device identity and bus,
driver identity/version/firmware, per-kind memory, bounded connectors and
modes, display state, and indexed capability records with a status
(`supported`, `experimental`, `unsupported`, `unverified`) and a limitation
reason. It is served by the VirtIO-GPU reference provider on the display
endpoint; it grants no MMIO, DMA or display authority. The model in
`kernel/user/gpu_capability_model.h` merges driver, userspace and platform
layers by taking the weakest status, so a capability absent from every layer is
`unverified/not_validated`, not supported. Device discovery separately reports
recognized, bound, initialized, degraded and failed. The startup fallback
policy selects the GPU provider only when the driver is initialized and ready;
otherwise it keeps the firmware framebuffer (or a software framebuffer) so the
desktop/recovery surface remains reachable.

The VirtIO-GPU driver's own query answer reports its 2D path as supported, its
virgl 3D path as experimental, and Vulkan, media codecs, VSync, multi-output,
brightness/color, hardware cursor, rotation/scaling, power management and
hybrid graphics as unsupported with reasons. It does not claim OpenGL/GLES/EGL
(driver layer) or the software fallback (platform layer); those are separate
layers. No native Intel/AMD/NVIDIA/ARM driver answers this ABI yet.
`kernel/user/gpu_compat_table.h` registers PCI and device-tree families with
separate recognition, basic-display, desktop-acceleration, 3D-API,
application-compatibility, stability and physical-verification columns; only
VirtIO-GPU has QEMU-verified display stages, and every non-VirtIO family stays
probe-only, not implemented or unverified. See
[gpu-foundation.md](gpu-foundation.md) for the model, the compatibility table,
the process/lease policy and the remaining gaps.

## Current display path

The desktop compositor renders its scene in CPU memory. The default path sends
each packed frame through `OS_LINUX_SYS_DISPLAY_PRESENT`, and the kernel copies
the rows into Limine's linear firmware framebuffer. Mesa uses the `softpipe`
software renderer.

An opt-in x86-64 Wayland path can submit compositor frames to a Ring 3
VirtIO-GPU 2D service. The compositor still renders on the CPU; the driver
uploads and presents those frames. This path provides 2D presentation.
QEMU acceptance verifies driver initialization, compositor provider handoff,
and a first 1280x800 frame. A separate simulated hotplug test exercises
disconnection, a 1024x768 reconnection, and restoration to 1280x800.
Physical monitors and 3D acceleration still need hardware validation.

### VirtIO-GPU 3D status (in progress)

An opt-in `virtio-gpu-gl-pci` path now negotiates `VIRGL` and creates a virgl
context. The driver can query capsets, create a 3D render-target/scanout
resource with a backing, submit a surface/framebuffer/CLEAR virgl stream, read
the result back with `TRANSFER_FROM_HOST_3D`, and use a 3D SCANOUT resource for
display. QEMU `egl-headless` has verified red and blue CLEAR readbacks, a
guest-pattern upload/readback with `TRANSFER_TO_HOST_3D`, a resource-to-resource
virgl BLIT readback, minimal TGSI vertex/fragment shaders with vertex-buffer,
index-buffer, vertex-elements, rasterizer/blend/DSA/viewport state, a texture
resource with two sampler state/view units, a resource-backed fragment
uniform buffer, and an indexed DRAW_VBO triangle using a TGSI `TEX` fragment
shader whose left/right texture samples are read back. An invalid 3D resource-create request is rejected by
the host without breaking the provider. A GPU-presented frame is also
verified. There is still no general draw/shader pipeline or userspace API.

Both offered capsets are enumerated: VIRGL (id 1, version 1, 308 bytes) and
VIRGL2 (id 2, version 2, 1408 bytes). The driver now fetches both VIRGL and
VIRGL2 capset blobs with `GPU_CMD_GET_CAPSET` and validates their response
lengths and FNV-1a checksums (308 and 1408 bytes in the QEMU run). Both
validated blobs are now retained in driver memory for a future bounded
`CAPSET_BLOB` copy. `kernel/include/abi/gpu_3d.h` defines the first query-only
GPU 3D ABI slice (INFO, CAPSET_INFO, CAPSET_BLOB) with a host packing test.
The separate render endpoint is granted only to the in-tree boot client and
answers INFO, CAPSET_INFO and CAPSET_BLOB (with a client-writable MemoryObject);
startup self-tests include a blob-copy readback. The driver memory broker quota
is 4097 pages so that the self-test can allocate one temporary MemoryObject.
The query, context and resource labels are accepted only on the render
endpoint. The driver keeps bounded per-owner context and resource tables and
answers CONTEXT_CREATE, CONTEXT_DESTROY and SESSION_CLOSE with stale-reference
and ownership checks. Resources are created from a client descriptor, backed
by a client MemoryObject DMA-mapped into the GPU IOMMU, and reported through
RESOURCE_INFO. QEMU's virgl RESOURCE_UNREF can stall with a live backing, so
RESOURCE_DESTROY retires the client-visible resource while retaining the host
id and mapping until device/context teardown (`data[1]=1`). The backing
MemoryObject capability must remain alive while the resource is used: the
kernel's DMA mapping is authority-derived, so revoking it tears down the
mapping. On coherent x86-64 the GPU driver maps client backing with the
opt-in `DMA_DEVICE_SHARED` permission, so the client may keep or recreate a
writable CPU mapping while the GPU uses the same resource; the client test
verifies both pre-existing and remapped aliases. Kernel ABI 1.58 advertises
`KERNEL_ABI_FEATURE_DMA_SHARED_MAPPING` on x86-64 only; AArch64 still rejects
the shared bit pending its cache/SMMU coherence policy. The driver detaches context
resources before context teardown and the client now passes context and
resource create/attach/info/destroy, a resource-backed execbuffer submission
and its synchronous fence in QEMU. TRANSFER_TO_HOST/FROM_HOST mirror Mesa's
DRM transfer ioctls without a context reference; the client round-trips a
4096-byte pattern through a shared mapping while the GPU DMA lease is live.
Kernel ABI 1.59 expanded the native capability table to 128 handles and
advertised `KERNEL_ABI_FEATURE_LARGER_CAP_TABLE` on both architectures; the
boot client verifies 40 simultaneous GPU resource backings, beyond the old
32-handle limit. Kernel ABI 1.60 expands it further to 2048 handles so the
render node/provider can retain one backing capability per each of the
1024 GPU resources used by Blender's Wayland UI. The indexed draw
path uses a 32-bit index buffer (index type 4); 16-bit indices were verified
earlier. The driver manifest now reserves a separate GPU render endpoint role at slot 2
(handle 4); the kernel validates the role, keeps the display endpoint handles
stable, and logs `gpu-render: provider count=1`. The in-tree boot client
(manifest id 65070) is the only manifest allowed to receive that endpoint; it
runs INFO, CAPSET_INFO and CAPSET_BLOB through the render endpoint and reports
`virtio-gpu 3D client: query ABI PASS`. `/dev/dri/renderD128` reports character
device 226:128 and proxies Linux `VERSION`, `GETPARAM`, `GET_CAPS`,
`CONTEXT_INIT`, `RESOURCE_CREATE`, `RESOURCE_INFO`, `MAP`, `EXECBUFFER`, `WAIT`,
`TRANSFER_*` and `GEM_CLOSE`; the Linux smoke verifies the 1408-byte capset-2
blob, mapped resource readback, transfer, execbuffer and wait. The node becomes
stat/readdir discoverable when a render provider is registered, and a minimal
synthetic `/sys` supplies the DRM/PCI metadata needed by libdrm's
`drmGetDevices2`. The Mesa EGL surfaceless demo now reports `renderer=virgl`,
reads back the expected clear pixel, and emits
`Mesa EGL 1.5 virgl rendered and presented 1280 x 800`. GBM/PRIME and Wayland
EGL were subsequently verified through the Blender records. The Windows QEMU
ANGLE host exposes GL 2.1; a Linux/WSL QEMU with Mesa D3D12 exposes host GL 4.6
but the stock guest virgl path reports GL 4.2 because it exposes 13 vertex
uniform blocks (host 14, GL 4.3 requires 14). A diagnostic GL version override
reached GL 4.3 Core; the headless official Blender probe now also reports GL
4.3 Core with no guest override when the alternate host virglrenderer from
`scripts/build-host-virglrenderer-ubo15.sh` is selected
([evidence](evidence/linux-blender-headless/20261229-clean-gl43-ubo15.md)). The
node smoke and trusted 3D client pass separately; running both concurrently
still exposes a host transfer failure that needs investigation.

The first texture has two mip levels
and linear min/mag filtering; a 2x minified draw selects the solid-green
mip 1 and all sampled pixels read back green. The vertex shader also reads
the resource-backed uniform buffer and scales the triangle to 0.5, leaving
the background pattern outside the smaller triangle. A scissor rectangle
limited to the left 40 pixels clips the right-side sample back to the
background pattern, and RT0 alpha blending with constant alpha 0.5 blends the
drawn green with that background. A narrower x viewport (scale/translate 16,
16) clips the center sample back to the background pattern while the left
sample remains blended. A second draw with rasterizer back-face culling is
rejected, and a third draw with DSA alpha testing (ALWAYS) passes and blends
the left pixel a second time while the viewport still clips the center. A
previous LESS/ref=1.0 run verified alpha-test rejection. RT0 RGB blend
factors CONST_COLOR/INV_CONST_COLOR were verified with blend color
(0.25, 0.5, 0.75, 0.5), and the UV vertex attribute uses RG32F. The second
texture uses `R8G8B8A8_UNORM` and an orange fill; its channels were verified
through the blended readback. A depth-stencil framebuffer experiment was
removed after the depth pass path could not be verified reliably on this
QEMU virgl setup; no depth-test support is claimed. This is still not a
general 3D stack: there is no general draw/shader pipeline (fixed test
shaders/state/resources only), no MRT path and no depth/stencil path. The DRM
node and an offscreen Mesa EGL surfaceless virgl demo now run, but Mesa
Wayland/GBM, PRIME, GL 4.3, Venus and Blender remain open; there is still no
fault-recovery or fuzz test. The full 2D+3D acceptance also passes against
the standard `build/wayland-qemu-esp` product ESP base rather than only the
hybrid test base. A deferred lifecycle test destroys the 3D test objects and the
virgl context after the first frame, then recreates the context; it does not
run during startup. Explicit resource unrefs are avoided because the host
virgl path can hang while resources are still referenced; context teardown
releases them. The existing 2D `virtio-gpu-pci` path remains the default, and
general applications do not yet get GPU 3D acceleration.
The GPU output call timeout was raised from 1200 to 6000 ticks so a provider
running heavy deferred test sequences does not immediately trigger a firmware
framebuffer fallback at the compositor.

The compositor and driver communicate through the vendor-neutral GPU Output
ABI in `kernel/include/abi/gpu_output.h`. ABI v1 remains supported, while v2
adds bounded output and mode enumeration, generation-based stale-object
detection, and a set-mode request. Present transfers a read-only MemoryObject
capability and a sequence number; PCI, MMIO, DMA, and firmware authority stay
inside the driver. The x86-64 compositor can receive up to four provider
endpoints and selects the first provider with a usable output mode.
Multi-monitor composition remains unimplemented.

The current v2 provider is still VirtIO-GPU-specific and x86-64-only. It
reports one selected scanout. It polls display configuration events and
re-enumerates connected outputs after a change. The compositor suspends
presentation while disconnected and recreates its frame storage on reconnect.
When the device offers EDID, the provider
validates the EDID blocks and exposes bounded progressive resolutions from
base and CTA timings that fit its DMA budget. A mode change creates a new 2D
resource, uploads a cleared frame, switches the scanout, then advances the
output generation; control-queue commands require matching VirtIO fences. Only
control queue 0 is enabled; the cursor queue is not used. The driver reads back
the negotiated control-queue size and accepts only a power-of-two value no
larger than it requested, so descriptor and ring indexing cannot diverge from
the device. A command timeout or malformed completion permanently faults the
queue; shutdown resets the device and confirms Bus Master disable before
revoking DMA and MMIO. If EDID is absent or invalid, only the active resolution
is reported. Refresh rate is reported as unknown because this 2D VirtIO path
selects a scanout rectangle, not a physical monitor timing. Settings now reads
a bounded mode list through a versioned Desktop Session operation; only the
compositor holds the provider capability and forwards `SET_MODE`. It allocates
replacement scene, present, and frame MemoryObject storage before switching.
If a request is stale or fails, the current desktop state remains active.
After a successful switch, a later GPU present failure falls back to scaling
the scene into the original firmware framebuffer dimensions. The desktop and
Wayland output resources are updated after a successful switch. QEMU first-frame
acceptance covers simulated hotplug and resize using a test-only event source.
Physical hotplug, multi-monitor composition, persistent mode preferences, and
hardware cursor support still need implementation or validation. Intel, AMD, and NVIDIA drivers do not yet
implement this contract. The default VirtIO-GPU path remains CPU-rendered 2D
presentation; the opt-in GL path currently provides only the partial 3D
support described above.

To try an x86-64 QEMU session with VirtIO-VGA as the only display device, run:

```powershell
scripts/run-wayland-qemu.ps1 -VirtioVgaFramebuffer -ShowDisplay
```

`-VirtioVgaFramebuffer` disables QEMU's default VGA adapter and adds VirtIO-VGA
as the only VGA display behind a dedicated PCIe root port. UEFI GOP supplies
the framebuffer Limine passes to the OS. This firmware framebuffer profile has
not yet had guest boot/runtime acceptance. `-ShowDisplay` opens QEMU's GTK
window; without it the profile stays headless for serial-driven acceptance.

For the separate VirtIO-GPU path, run:

```powershell
scripts/run-wayland-qemu.ps1 -VirtioGpu -ShowDisplay
```

To exercise the simulated hotplug sequence with a matching test driver, run
`scripts/run-wayland-qemu.ps1 -VirtioGpu -SimulateGpuHotplug`.

This stages the optional driver and manifest, enables the Wayland compositor
endpoint handoff, and adds `virtio-gpu-pci` with MSI-X disabled. QEMU exposes
the device's modern control, notify, and device-config capabilities inside one
16 KiB 64-bit BAR4; the Ring 3 driver maps that BAR once and bounds-checks every
capability against the device BAR and manifest grant. It polls its control
queue and does not request interrupts. This QEMU path is not evidence of native
Intel, AMD, or NVIDIA support.

## Not implemented yet

- Native Intel, AMD, or NVIDIA GPU drivers. The current Windows PnP inventory
  lists only an NVIDIA RTX 4060 Laptop GPU (`10DE:28A0`); no Intel or AMD GPU
  is present in this development environment. This inventory does not prove
  the OS has initialized the NVIDIA device. The Intel and NVIDIA probe manifests are device
  profiles, not evidence of successful OS binding. The Intel profile has a
  GuC CSS preflight and an opt-in Ring 3 staging service that copies the pinned
  70.44.1 image into a broker MemoryObject, removes CPU write authority, and
  exports a read-only capability. A separate opt-in DMA stage advances that
  image to a sealed, device-read-only IOMMU lease using exact PCI `read,dma`
  and no BAR/MMIO resource; it still does not upload or start GuC. GuC has not
  been uploaded or executed. AMD has an opt-in Navi 31 PSP SOS staging service
  for profile `1002:744C`. The official 272,400-byte PSP 13.0 v2.0 image is
  pinned by SHA-256, and the preflight, CPU-only staging, and device-read DMA
  staging builders now parse its complete six-entry descriptor table. The DMA
  service places SysDrv and SOS in separate 1 MiB slots in a sealed 2 MiB
  broker-backed MemoryObject. Endpoint protocol v3 returns the aligned base IOVA
  and both component sizes; the device authority permits device-read mappings
  only. Revoking `CAP_READ` also revokes `CAP_DMA` and drains device mappings.
  An optional runtime
  manifest is generated but is not part of the default image. No AMD hardware
  is present here, Bus Master remains disabled, and no PSP command is sent.
  NVIDIA's 620.85.02 GSP/UCODES/AD102 inputs pass structural validation; its
  Ring 3 staging service also parses bootloader, booter-load, and booter-unload
  descriptors and prepares read-only DMA payloads. It builds a CPU-only SEC2
  handoff plan from the pinned NVIDIA source. Booter Load uses the WPR metadata
  mailbox, while Booter Unload uses its separate suspend/resume mailbox (`0xFF`
  when absent). It keeps Bus Master off and does not boot GSP. A WPR v1 layout
  calculator follows the release's two-step non-WPR alignment and requires a
  complete trusted device snapshot. The kernel now reads the three AD107 WPR
  hardware inputs through a fixed, read-only ABI; the full RM/policy provider
  still returns unavailable. If a complete provider result becomes available,
  the service creates a sealed, device-read-only DMA object for the metadata;
  A v21 CPU-only planner now checks the relative WPR, heap, GSP image,
  bootloader, FRTS, and VGA workspace intervals; it does not establish an
  absolute framebuffer base or reservation proof, so framebuffer placement
  remains unproven. No
  vendor service initializes or renders on a GPU.
  The kernel can now compare the boot framebuffer's validated physical range
  with assigned PCI BAR apertures. BAR sizing must restore the original PCI
  state, and unsupported or ambiguous topology fails closed; a unique
  containment result is not proof of active scanout ownership or permission to
  take over the display.
  A kernel framebuffer mapping-revoke/quiesce primitive now covers registered
  Linux/native CPU mappings but is not connected to a GPU lease or display
  engine handoff. AMD-Vi now has a fail-closed DMA translation backend with a
  QEMU-style IVHD pair/requester-scope parser, but it is not AMDGPU initialization
  or rendering and has no QEMU/physical runtime validation. NVIDIA's validated
  firmware files and staging outputs stay in ignored `build/`; they are not
  packaged into the default image and the service does not boot GSP or enable
  Bus Master.
  An x86-64 i915 `.ko` packaging and Limine staging path exists, but it needs an
  exact Linux ABI profile and matching firmware bundle; no vendor module has
  been loaded or hardware-validated yet. The Linux `.ko` runner also has
  bounded multi-BAR and BAR-subrange grant plumbing (up to six independent
  ranges with explicit BAR indices and offsets; NVIDIA/i915 emit extra
  `mmio_bar` grants after firmware resources), but this only authorizes and
  maps ranges; it does not initialize a GPU, boot GSP firmware, program
  BAR0/BAR1, submit commands, or provide display/3D support.
- An opt-in native AMD lease now recognizes only `1002:73BF` and `1002:744C`,
  maps two read-only BAR5 pages, and checks `mmIP_DISCOVERY_VERSION` at byte
  offset `0x5A800` for protocol value 4 before DMA setup. After a successful
  isolated IOMMU mapping, it reads `mmRCC_CONFIG_MEMSIZE` at byte offset
  `0x378C` to report capacity. The offsets apply the upstream `RREG32` dword
  index conversion. For Navi 31 (`1002:744C`) only, syscall 88 reads the fixed
  10 KiB IP Discovery TMR at `VRAM - 64 KiB` using kernel-owned MM_INDEX
  selectors. It requires a sealed device-read-only DMA lease, MSE on, BME off,
  no writable BAR alias, PMM/protected BAR checks, and no MSI-X table/PBA page
  overlap. The kernel drops the scheduler lock during the bounded read and
  revalidates the exact capability-bound lease before copyout. The driver
  checks the copied signature, size, directory bounds, and checksum. For
  Navi 31, userspace then parses the validated IP Discovery v4 records into a
  typed snapshot: IP and GC table headers/checksums, dies, bounded IP blocks,
  GC/MMHUB instance 0, and a derived `gmc_v11_0` GMC view (GMC has no
  discovery hardware ID). No parsed base is programmed into hardware. Navi 21
  skips this Navi 31-only operation. The TMR syscall currently runs only on
  x86-64; AArch64's generic kernel MMIO mapper still uses a supervisor-only
  writable mapping and does not expose this AMD TMR operation.
  No path enables PCI Bus Master or submits a command. Both exact AMD lease
  profiles compile; only those profiles were built for this milestone, and no
  AMD hardware was available, so register/TMR reads, topology parsing of a
  real table, AMD-Vi isolation, and teardown have not been exercised on
  hardware. No native GPU acceleration is available. A separate preflight validates the pinned Navi 31 PSP
  13.0 v2.0 SOS image and all six firmware descriptors. The image is available
  in the ignored build input directory and an optional profile was generated;
  it is not installed in the default boot image, and PSP is not started. This
  is bring-up groundwork, not an AMDGPU driver.
- NVIDIA's `620.85.02` GSP/UCODES and AD102 assets pass the bounded validator.
  The opt-in profile maps UCODES directly from its immutable read-only firmware
  object and copies the unaligned GSP ELF sections into page-aligned DMA
  objects, builds the Radix3 table, seals each broker-backed object against
  further CPU/device writes, then syncs and tears down the mappings. The
  generated service compiles with 18,206 IOMMU pages and a 4,502 page broker
  quota, with 18,206 source pages for a 22,708 page source-plus-broker total.
  The extra page is reserved for conditional WPR metadata DMA; the default
  snapshot provider returns unavailable. The service has not been run: Bus
  Master stays off, boot assets are not
  executed, and GSP is not started. The C service additionally validates the
  AD102 booter load/unload headers and image spans before allocating DMA
  outputs, then constructs a CPU-only SEC2 plan with separate Load WPR and
  Unload suspend/resume mailboxes (`0xFF/0xFF` when unload data is absent).
  This is not a hardware test or an NVIDIA driver.
- Intel's opt-in GuC 70.44.1 profile matches the Raptor Lake-P firmware profile.
  Its upload-preparation service builds an 84-page staging object, revokes CPU
  write authority, and exports only `CAP_READ`; that service creates no DMA
  mapping and writes no GT registers. A separate opt-in DMA-staging service
  advances the same pinned CSS+uKernel image to a sealed, device-read-only
  IOMMU lease: the manifest grants exact PCI `read,dma` only, with no BAR or
  MMIO resource; the service maps `DMA_DEVICE_READ` only, uses a kernel-selected
  IOVA, proves the exact live object/range with `SYS_DEVICE_DMA_VERIFY`, and
  exports `CAP_READ`. It does not program WOPCM, enable Bus Master, upload/start
  GuC, or render, and it is not part of the default image. A new read-only
  kernel plan revalidates the exact SHA-256/CSS, computes WOPCM geometry, reads
  ADLP GGTT geometry, and can match the sealed DMA-stage object to its exact
  live read-only mapping in the kernel's Device ledger. DMA-stage mode reports
  that real IOMMU IOVA and clears the missing-IOMMU-IOVA blocker; CPU-only
  staging still has no IOVA. The plan never treats an IOMMU IOVA as a GGTT
  offset. A separate fixed-register query now observes WOPCM size/lock and the
  GuC WOPCM offset under temporary forcewake; the upload plan remains blocked
  because the OS has no GT/display ownership, no validated WOPCM ownership or
  programming path, no upload/start path, and no GuC reset/interrupt paths. The
  read-only plan's action flags remain zero. A
  separate capability-gated syscall now installs and removes only the exact 84
  reserved PTEs for the sealed object, writes the Gen12 GuC TLB invalidation
  register under GT forcewake, and verifies zeroed entries on removal. The DMA
  staging service performs install-then-remove and leaves no PTE behind. This
  still does not establish GT/display ownership, and GuC has not been uploaded
  or executed; it is not an i915 rendering driver. A separate CPU-only layout
  preflight checks the pinned CSS image and computes an ADLP WOPCM plan from
  upstream i915 initialization rules. An explicit offline register snapshot
  adds a layout comparison; the preflight does not read or write live registers
  or generate a runtime loader. See
  [Intel ADLP GuC read-only DMA staging](intel-guc-dma-staging.md) and
  [Intel ADLP GuC GGTT PTE install/remove](intel-guc-ggtt-pte.md).
- Mesa hardware userspace integration. The opt-in x86-64 profile now compiles
  thin Iris, Nouveau, RadeonSI, and softpipe Gallium archives/winsys; these
  archives point into the build tree and are not standalone distributables. Its
  pinned native `mesa_clc` and `vtn_bindgen2` build path is included. These
  archives are not linked into a runtime library or packaged. None can talk to
  hardware without a matching native OS GPU ABI and kernel backend. This is a
  userspace build milestone, not Intel/AMD/NVIDIA driver support.
- DRM/KMS mode setting, hardware cursor, GPU memory management, a general 3D
  draw/shader command pipeline, Mesa virgl, and hardware-accelerated rendering.
- AArch64 physical GPU drivers and accelerated rendering.

The opt-in AArch64 VirtIO-GPU 2D service now uses a per-device SMMUv3
domain and the same restricted compositor endpoint and frame broker as x86-64.
The four-CPU QEMU test places the GPU behind an isolated PCIe root port,
negotiates platform DMA, and requires a presented frame. It also tests the
firmware framebuffer path without the GPU. The PCI isolation policy rejects
direct root-bus requesters without a validated upstream bridge.

Build with `scripts/build-virtio-gpu-driver.ps1 -Architecture aarch64`.
Build the kernel with `scripts/build-aarch64-kernel-isolated.ps1
-OutputDirectory build/aarch64-gpu-kernel`, then run
`scripts/test-virtio-gpu-aarch64-qemu.ps1`. Add `-FramebufferOnly` to test the
fallback. The test stages a private read-only boot tree and preserves the ESP.
This covers virtual 2D scanout and DMA isolation in QEMU, including the
compositor handoff. Physical GPU initialization and 3D acceleration remain
separate work.

The VirtIO-VGA option remains a firmware-framebuffer path. The separate
VirtIO-GPU option exercises a 2D driver path when enabled, but neither is native
Intel/NVIDIA support or 3D acceleration. Vendor source references are listed
in [GPU upstream references](gpu-upstream.md).

Opt-in x86-64 probes contain profiles for Intel UHD (`8086:A7A8`) and NVIDIA
RTX 4060 Laptop (`10DE:28A0`). The current host PnP inventory lists the NVIDIA
device only; the Intel profile is not hardware-validated in this environment.
A matched function gets a Device capability with read access and the limited
write authority needed by the kernel to enable PCI memory decoding, plus a
separate read-only capability covering only the first page of BAR0.
The probes report cached PCI identity and BAR descriptors and enumerate
conventional PM/MSI/PCIe/MSI-X and extended AER/Resizable-BAR capability
metadata. The Intel probe only maps and unmaps BAR0. The NVIDIA probe reads
  only the read-only `PMC_BOOT_0` and `PMC_BOOT_42` registers at BAR0+0/+0xA00
  and stops unless they report the expected Ada architecture and AD107 identity
  for the bound model. Neither probe writes a GPU
register or receives interrupt, Memory Broker, or DMA authority; neither
initializes or drives the GPU, and the firmware framebuffer remains active. Build
and include the optional probes by setting `OS_GPU_PCI_PROBES=1` for
`scripts/build-x86_64.ps1`; the default image does not start them. QEMU's
VirtIO profile cannot validate the host's physical Intel/NVIDIA identity, so
hardware evidence still needs a physical boot. This validates the bounded
BAR capability and MMIO page-table path only, not GPU initialization or
display support.
