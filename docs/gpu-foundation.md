# GPU foundation: device model, capability states and discovery

Status: **first-phase foundation only.** This document describes the
generic GPU device/capability query model, the driver-family compatibility
table, the startup fallback policy and the process-isolation boundary that now
exist in the tree. It does not add native Intel, AMD or NVIDIA drivers, and it
does not upgrade the existing VirtIO-GPU evidence beyond what is recorded in
[graphics.md](graphics.md). QEMU success is not physical-hardware validation;
an OpenGL probe is not Krita or Blender acceptance.

## What changed in this phase

| Area | Artifact | State |
| --- | --- | --- |
| Vendor-neutral GPU query ABI | `kernel/include/abi/gpu_info.h` | Implemented, ABI v1; host-tested pack/unpack and validation |
| Capability merge / fallback model | `kernel/user/gpu_capability_model.h` | Implemented, host-tested |
| Process/lease ownership policy | `kernel/user/gpu_lease_model.h` | Implemented reference policy, host-tested |
| Driver-family compatibility table | `kernel/user/gpu_compat_table.h` | Implemented, host-tested; no fake driver support |
| Settings page model | `kernel/user/gpu_status_page.h` | Pure row model, host-tested; UI wiring needs a Desktop Session query |
| Current userspace evidence layer | `kernel/user/gpu_userspace_caps.h` | Declared layer: OpenGL/EGL experimental-QEMU, GLES unverified, Vulkan/media unsupported, software fallback supported |
| VirtIO-GPU reference query provider | `kernel/user/virtio_gpu_2d.c` | Implements the query labels; x86-64 and AArch64 builds pass |
| VirtIO counterexample to "driver exists = all supported" | `kernel/user/virtio_gpu_2d.c` | Per-capability states/reasons; driver claims no GL/EGL |
| Reset invalidation of 3D objects | `kernel/user/virtio_gpu_2d.c` | Invalidates contexts/resources and advances generations on successful shutdown/reset |
| Host validation | `scripts/test-gpu-foundation-host.ps1` | 5 host tests pass (see evidence) |

The driver-side `GPU_INFO` labels are served without a capability on the
display endpoint and on the render endpoint (read-only queries grant no
authority). A later compositor/Settings change can forward them through a
versioned Desktop Session operation; this phase deliberately keeps the
compositor wire format unchanged.

## 1. Capability model

### Layers and merging

A capability layer is what one authoritative component can prove:

- the **driver layer** (the GPU provider answers `GPU_INFO` on its display or
  render endpoint);
- the **userspace layer** (Mesa/GL/GLES/EGL/Vulkan, drivers, media runtime);
- the **platform layer** (compositor presentation/fallback, firmware
  framebuffer, display manager).

A capability ID absent from a layer is *no opinion*, not *unsupported*. The
effective state is the weakest state reported by any layer:

`UNSUPPORTED < UNVERIFIED < EXPERIMENTAL < SUPPORTED`

Every known capability ID that no layer reports becomes
`UNVERIFIED / NOT_VALIDATED`. This is the concrete guard against "the driver
exists, so everything is supported". `SUPPORTED` is only valid with reason
`NONE`; every other state must carry a limitation reason.

The merge, reason/status consistency checks, device-state transitions and the
display fallback decision are in `gpu_capability_model.h` and are covered by
`tests/gpu_capability_model_test.c`.

### Capability IDs

`gpu_info.h` freezes numeric IDs for: display output, accelerated 2D, general
3D, OpenGL, OpenGL ES, Vulkan, EGL, DMA-BUF, VSync, page flip, multiple
outputs, hotplug, EDID, rotation, scaling, brightness, color management,
hardware cursor, GPU reset, power management, hybrid graphics, process
isolation, shared memory, DMA/IOMMU, video decode, video encode, fence
timeout, KMS modesetting and software fallback.

Each record has a status, a reason code and one provider detail word. Reason
codes include not implemented, driver missing, probe only, firmware missing,
userspace missing, partial implementation, not validated, QEMU only, needs
physical hardware, disabled by policy, IOMMU required, device unsupported,
resource limit, EDID unavailable, not exposed, driver failed, blocked and
simulation only.

The ABI deliberately does not make `RENDER_3D` or `VULKAN` implicit from
another capability. A provider that has a virgl context and has not validated
a general Vulkan path reports Vulkan `UNSUPPORTED`.

### GPU information ABI

`gpu_info.h` defines fixed 48-byte IPC messages, labels disjoint from
`gpu_output.h` v1/v2 and `gpu_3d.h`, and a versioned status in every reply:

| Query | Reply data | Notes |
| --- | --- | --- |
| `INFO` | capability count, connector count, provider flags, reset epoch | counts bounded by 64/16 |
| `DEVICE` | vendor/device/subsystem/revision, bus kind, discovery state | PCI BDF or zeroed for DT |
| `DRIVER` | driver ID/version, driver state, firmware ID/version/presence flags | numeric identities, stable enums |
| `MEMORY` | per-kind total and used bytes | total 0 means "not exposed", never zero by assumption |
| `CAPABILITY_AT` | capability ID, status, reason, flags, detail | absent = no opinion |
| `CONNECTOR_AT` | connector ID/type/flags, mode count, EDID bytes, current mode | connector count bounded |
| `DISPLAY_STATE` | provider view of path, dimensions, provider flags | fallback choice belongs to the platform |
| `LOCATION` | bounded UTF-8 location string in 8-byte chunks | max 64 bytes |

Unknown labels/versions, reserved words, prohibited capabilities and
out-of-range indices return `INVALID`/`NOT_FOUND` and must not fault the
provider. The provider query surface grants no MMIO, DMA or display authority.

### Discovery and fallback states

`DEVICE` distinguishes `DISCOVERED` (recognized), `BOUND`, `INITIALIZED`,
`DEGRADED` and `FAILED`; `UNKNOWN` is the initial value. The transition model
does not allow `DISCOVERED` to jump to `INITIALIZED`. Only
`INITIALIZED` + a ready provider owns the display. `DEGRADED`, `FAILED`,
`BOUND` and `DISCOVERED` all fall back, in this order, to:

1. the firmware framebuffer, if it survived;
2. a software framebuffer path, if available;
3. recovery/console only, if neither exists.

The fallback decision and its reason are `os_gpu_display_choose()` in the
model. The reason values distinguish "GPU recognized, not bound", "bound, not
initialized", "initialization failed", "degraded", "provider lost" and
"no GPU device". The existing compositor already suspends GPU presentation and
keeps the firmware framebuffer path when a provider fails; this model makes
the states and reasons explicit for tests, logs and Settings instead of
inferring them from provider presence.

## 2. VirtIO-GPU as the first complete reference provider

The query surface in `kernel/user/virtio_gpu_2d.c` now answers the labels
above. Its capability list is a driver-layer list; it intentionally omits
OpenGL/GLES/EGL and the software fallback, which are userspace/platform
layers.

Driver-layer claims (with `gpu_ready` false, all are reported as unavailable
with `DRIVER_FAILED`):

| Capability | Claim | Reason |
| --- | --- | --- |
| Display output | supported | — |
| Accelerated 2D | supported | CPU scene, driver 2D upload/present |
| General 3D | experimental | partial implementation; virgl self-test/ABI path |
| Vulkan | unsupported | not implemented; no Venus/capset 3 |
| DMA-BUF | experimental | partial implementation; PRIME via render node |
| VSync | unsupported | not implemented |
| Page flip | experimental | partial; scanout switch, no vblank queue |
| Multiple outputs | unsupported | not implemented; one selected scanout |
| Hotplug | experimental | simulation only |
| EDID | supported when a valid EDID was parsed, else unverified/not exposed | runtime detail = byte count |
| Rotation/scaling/brightness/color | unsupported | not implemented |
| Hardware cursor | unsupported | not implemented; cursor queue unused |
| GPU reset | experimental | partial; reset on shutdown, no recovery path |
| Power management | unsupported | not implemented |
| Hybrid graphics | unsupported | device cannot do this |
| Process isolation | experimental | partial; per-sender ownership and generation checks, not full DRM isolation |
| Shared memory | supported on x86-64 only | AArch64 reports not exposed |
| DMA/IOMMU | supported | platform DMA negotiated |
| Video decode/encode | unsupported | not implemented |
| Fence timeout | supported | control-queue fence parsing and timeout |
| KMS modesetting | experimental | partial; VirtIO mode switch, no KMS |

The provider reports `INITIALIZED` when a scanout is connected, `DEGRADED`
when the driver is ready but no output is connected, and `FAILED` after a
shutdown/reset. Existing VirtIO behavior is preserved: 2D present, EDID mode
parsing, display
configuration events, simulated hotplug, mode switching, control-queue fence
validation and the fail-closed queue/shutdown path are unchanged. The
provider records EDID byte count for the connector query and the PCI identity
for the device query. On a successful shutdown/reset it now clears the
per-owner 3D context/resource tables, advances their generations, clears
per-session fences and increments a reset epoch reported by `INFO`. That makes
old client references stale by construction; the host resource ids and
deferred backing mappings remain a lifetime-retention issue until host
resource reclamation is implemented.

This provider still does not implement a general 3D pipeline, Vulkan,
hardware cursor, VSync/page flip, multi-output composition, media codecs,
power management or reset recovery. A successful query is not evidence for
those capabilities.

## 3. Process-level ownership boundary

The boundary is enforced by the GPU provider, not by the compositor:

- 3D references are `(handle, generation)` values scoped to the sender
  process group; a foreign process group gets `NOT_FOUND` and a stale
  generation gets `STALE`;
- contexts and resources are per-owner tables; `SESSION_CLOSE` releases only
  the caller's objects;
- the render endpoint is granted only through a manifest role, not to ordinary
  applications;
- resource backing stays a client MemoryObject capability; revoking it tears
  down the device mapping, and the provider never accepts a user pointer or
  raw IOVA;
- reset invalidates objects and advances generations.

`kernel/user/gpu_lease_model.h` records this policy as a lease (owner, rights,
epoch, generation) plus a bounded object table. It adds the explicit
lease-rights checks (`SUBMIT`, `TRANSFER`, `SHARE`, `ADMIN`) and the
reset-epoch invalidation the first phase needs. Host tests cover foreign
access, stale generations, missing rights, quota, session close and reset.

**Phase boundary:** this is not full DRM-level isolation. There is no
per-process GPU virtual address space, per-context command validation of host
streams, IOMMU domain per client, or independent reset-domain accounting.
Those need a DRM/KMS-style GPU scheduler and memory manager. The driver
reports `PROCESS_ISOLATION` as `EXPERIMENTAL/PARTIAL_IMPLEMENTATION` until that
exists. Clients must not treat the current reference scope as a security
boundary for hostile device commands; host streams are validated by the host
(and bounded by the guest driver) as documented in the 3D plan.

## 4. Driver-family compatibility table

`kernel/user/gpu_compat_table.h` registers:

| Family | Bus/ID | Target driver | Recognition | Display | Desktop accel | 3D API | Apps | Stability | Physical |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| UEFI GOP / boot framebuffer | UEFI GOP | uefi-gop/simple-fb | QEMU | QEMU | n/a | not implemented | QEMU | partial | n/a |
| VirtIO-GPU | PCI 1AF4:1050 | virtio-gpu | QEMU | QEMU | QEMU | partial | partial | partial | n/a |
| AMD Navi 21 | PCI 1002:73BF | amdgpu | probe only | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| AMD Navi 31 | PCI 1002:744C | amdgpu | probe only | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| Intel Raptor Lake-P UHD | PCI 8086:A7A8 | i915, xe | probe only | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| NVIDIA RTX 4060 Laptop/AD107 | PCI 10DE:28A0 | nouveau, nova | probe only | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| ARM Mali Midgard/Bifrost | DT arm,mali-midgard | panfrost | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| ARM Mali Valhall/CSF | DT arm,mali-valhall-csf | panthor | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| Qualcomm Adreno | DT qcom,adreno | freedreno, msm | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| Broadcom VC4 | DT brcm,bcm2835-vc4 | vc4 | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| Broadcom V3D | DT brcm,bcm2711-v3d | v3d | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |
| NVIDIA Tegra | DT nvidia,tegra20-gr3d | tegra | not implemented | not implemented | not implemented | not implemented | not implemented | not implemented | unverified |

The AMD "probe only" rows refer to the existing opt-in lease/preflight code
(`amd_gpu_lease.c`, PSP staging). The Intel row refers to the PCI probe and
GuC staging/preflight experiments; the NVIDIA row refers to the PCI probe and
GSP/UCODES staging plans. None of them initializes or drives the GPU. The
table's consistency rule refuses a row whose runtime stage is more advanced
than its recognition stage; no row claims physical-hardware validation.

Each row also carries target driver names, evidence paths and limitation
text. "Not implemented" means no native driver path is present in this tree;
it is not a statement that the hardware is unsupported forever.

## 5. Userspace and media boundary

Current actual boundary (do not read this as one combined "GPU works"):

- Mesa virgl OpenGL/EGL/GLES and DMA-BUF/PRIME: QEMU-virtio-gpu records only;
  no Vulkan/Venus; no video decode/encode runtime.
- Software rendering (`softpipe`) and software composition remain the default
  and the fallback.
- Wayland composition of a linux-dmabuf window is recorded for Blender's GUI
  probe but is not general application acceptance.
- Krita hardware GL remains blocked (software/SHM display works); Blender
  headless and GUI probes pass through the OS render node; VLC and Windows
  Blender are tracked in their own documents and are unaffected by this
  change.

The userspace layer is represented in the model as its own capability layer;
the Mesa/Qt/Wine/media components should each publish their own layer rather
than borrowing the driver's claims. `kernel/user/gpu_userspace_caps.h` records
the current image's userspace declaration: OpenGL and EGL
`EXPERIMENTAL/QEMU_ONLY`, GLES `UNVERIFIED/NOT_VALIDATED` (built but no direct
runtime record), Vulkan and video decode/encode `UNSUPPORTED/NOT_IMPLEMENTED`,
DMA-BUF `EXPERIMENTAL/PARTIAL_IMPLEMENTATION`, and software fallback
`SUPPORTED`. It is a recorded-evidence declaration, not a runtime probe, and
must be replaced by per-component probes as they appear. The `Vulkan`
capability remains `UNSUPPORTED` at the driver layer until a Vulkan path is
implemented and validated.

### Driver package and firmware metadata

Version metadata already pinned in the repository, kept separate from native
driver claims:

- VirtIO-GPU: in-tree driver artifact and manifest, no firmware.
- AMD Navi 31: PSP 13.0 v2.0 image (272,400 bytes) preflight/staging; not
  installed in the default image and not started.
- NVIDIA AD102: 620.85.02 GSP/UCODES/AD102 validation and staging plans; GSP
  is not booted and Bus Master is not enabled.
- Intel ADLP: GuC 70.44.1 CSS/uKernel staging and read-only plan; not
  uploaded/started and not an i915 rendering driver.
- Linux `.ko` packages (i915 and others) are compatibility-path packages, not
  native drivers, and are tracked in the driver packaging documents.

These are metadata/staging boundaries, not shipped driver packages for native
Intel/AMD/NVIDIA GPUs.

## 6. Settings and status presentation

`kernel/user/gpu_status_page.h` is the pure Settings "Graphics" page model. It
takes a device snapshot (bus, discovery state, driver, display path, fallback
reason, merged capability layer, compatibility row) and emits bounded rows:
graphics device, driver, device state, display path, then one row per
capability with status, limitation reason and a severity (info/notice/warning/
error). Unsupported and unverified capabilities are visible as such.

The compositor does not yet forward `GPU_INFO` to Settings. The next step is a
versioned Desktop Session operation that queries the compositor's provider
capability and passes the bounded result to this page model. Until then the
Settings UI continues to use its existing driver list; the model is
host-tested and ready for that wiring.

## 7. Validation and gates

Host tests (no QEMU):

```
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-gpu-foundation-host.ps1
```

They compile and run five tests with `gcc -std=c11 -Wall -Wextra -Werror`:

- `tests/gpu_info_abi_test.c` — ABI labels, packing, limits, status/reason
  consistency;
- `tests/gpu_capability_model_test.c` — layer merge, defaults, unsupported
  dominance, unverified propagation, state transitions, display fallback;
- `tests/gpu_lease_model_test.c` — lease rights, foreign/stale/revoked
  rejection, object quotas, session close and reset invalidation;
- `tests/gpu_compat_table_test.c` — table invariants, known PCI/DT lookups,
  and that non-VirtIO families are not claimed;
- `tests/gpu_status_page_test.c` — Settings rows show driver/API/acceleration
  status and fallback reasons without promoting presence to support.

Build checks (no QEMU): the VirtIO-GPU driver was rebuilt for x86-64 and
AArch64 with `scripts/build-virtio-gpu-driver.ps1` (clang freestanding
`-Werror`), including the 3D client manifest for x86-64.

The kernel driver manager does not yet publish a per-device
`DISCOVERED`/`BOUND`/`DEGRADED` state for GPUs, and there is no ACPI or
device-tree GPU enumeration in the kernel. The model and the query ABI define
those states; the VirtIO PCI provider reports `INITIALIZED` or `FAILED` for
itself. UEFI GOP remains a firmware framebuffer path rather than an enumerated
GPU driver.

Still required (not done in this phase):

- kernel device-manager publication of recognized/bound/degraded GPU state,
  ACPI and device-tree GPU enumeration, and a Settings Desktop Session query;
- QEMU acceptance for the new `GPU_INFO` labels: provider answers, malformed
  requests do not fault the queue, and the query works before and after a
  provider fault;
- StageOnly/QMP cases for Settings forwarding, disabled provider,
  disconnected connector and reset-epoch change;
- physical hardware for Intel/AMD/NVIDIA and ARM boards; all of their
  compatibility rows remain probe-only/not implemented/unverified;
- real reset recovery (re-entering `DISCOVERED`/`BOUND`/`INITIALIZED` after a
  reset), host resource reclamation, per-client DRM isolation and native
  drivers. QEMU cannot substitute for the physical-hardware columns.

## 8. Non-goals and explicit non-claims

- This is not a general multi-vendor GPU driver base yet. Only the VirtIO-GPU
  reference provider answers the query surface.
- The capability table is not a support promise. `supported` entries are
  QEMU/virtual-device evidence; no physical hardware row is verified.
- A driver existing, a compositor provider being present, an OpenGL probe
  passing, or a QEMU run completing does not make Krita, Blender, VLC or an
  arbitrary application GPU-accepted.
- The current process boundary is not DRM-level isolation and does not make
  hostile command streams safe; the host validates the stream and the guest
  driver only bounds it.
