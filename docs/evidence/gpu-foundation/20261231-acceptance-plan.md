# GPU foundation: prepared QEMU / StageOnly acceptance cases

Prepared 2026-12-31. **None of these cases was executed for this phase.** They
are the concrete next validation set; each case states whether it needs QEMU,
physical hardware, or only host/StageOnly inspection.

The new `GPU_INFO` query labels are served without a capability on the
VirtIO-GPU display endpoint and render endpoint. The current trusted 3D client
holds the render endpoint, so a small addition to that client can exercise the
queries in QEMU without a new kernel grant; the compositor's display endpoint
can also answer them, and Settings forwarding still needs a Desktop Session
operation. The cases below assume such a query probe exists; until then only
the malformed-label and missing-provider paths are indirectly covered by
existing 2D checks.

## Host / StageOnly (no guest boot)

| Case | Method | Pass condition |
| --- | --- | --- |
| ABI/query decoding | existing host tests | five host tests pass; pack/unpack and validation consistent |
| Capability merge | existing host tests | weakest layer wins; missing = unverified; unsupported dominates |
| Fallback decision | existing host tests | only initialized+ready uses GPU; failed/bound/degraded/discovered use firmware then software then recovery |
| Lease/reset policy | existing host tests | foreign/stale/revoked denied; session close and reset invalidate |
| Compatibility table | existing host tests | no non-VirtIO claimed; no physical-validation claim |
| Image staging | StageOnly build/stage | driver ELF/manifest and any query client staged; no QEMU boot claimed |
| Settings row model | existing host tests | driver/API/acceleration/fallback reason rows render with correct severity |

StageOnly cannot prove the provider actually answers the labels; that requires
the QEMU cases below.

## QEMU x86-64 (VirtIO-GPU)

Use a profile with the VirtIO-GPU driver, the display endpoint delegated to the
compositor, and (for the 3D cases) `-VirtioGpu3D`.

| Case | Setup | Pass condition (proposed markers) |
| --- | --- | --- |
| Q1 device discovery | normal VirtIO-GPU boot | `INFO` capability count > 0, connector count 1; `DEVICE` reports PCI, vendor 1AF4 device 1050, state initialized; driver identity `VIRTIO_GPU`; `engine: GPU_INFO device pass` |
| Q2 capability truthfulness | same boot, with and without virgl | without virgl: `RENDER_3D` unsupported/not implemented; with virgl/context: `RENDER_3D` experimental/partial; `VULKAN` unsupported; `VSYNC`, media, multi-output, hardware cursor, rotation, scaling, brightness/color, power, hybrid unsupported; no driver-layer OpenGL/GLES/EGL entries; `engine: GPU_INFO caps pass` |
| Q3 malformed requests | send wrong version, reserved word, unexpected capability, out-of-range index | each returns INVALID/NOT_FOUND; queue stays healthy; a following `PRESENT` and 3D request still succeed; `engine: GPU_INFO invalid rejected` |
| Q4 missing/failed provider fallback | boot without the driver manifest, and separately fault the queue/device | desktop reaches firmware framebuffer / software composition; compositor logs provider loss; `DISPLAY_STATE`/platform model reports fallback reason; user input and recovery surface still respond; no dead desktop |
| Q5 EDID and mode list | boot with an EDID-capable display and the simulated hotplug profile | connector flags connected+primary and EDID valid; `edid_bytes` > 0; mode count and current index match the existing 2D mode list; mode switch still updates generation |
| Q6 simulated hotplug | existing `-SimulateGpuHotplug` sequence | disconnect -> connector/display generation changes and presentation suspends; reconnect at 1024x768 -> new generation and frame; restore 1280x800 -> frame; old mode references are stale |
| Q7 fence timeout / reset epoch | trigger a bounded control-queue fault or a reset in QEMU | queue/device becomes FAILED; `INFO` reset epoch advances; old 3D handles/resource references return STALE/NOT_FOUND; resources are no longer usable; compositor falls back |
| Q8 EDID invalid/absent | display without EDID or malformed EDID | EDID capability is unverified or unsupported with a reason; only the active mode is reported; no false EDID claim |
| Q9 Settings forwarding | Desktop Session query to the compositor provider | Settings rows show driver, state, API/acceleration statuses and fallback reason; unsupported/unverified items are not shown as supported |

Until Q1-Q9 have runtime records, the `GPU_INFO` labels remain build-verified
only for the provider.

## QEMU AArch64

| Case | Setup | Pass condition |
| --- | --- | --- |
| A1 2D query + SMMU | existing AArch64 VirtIO-GPU profile | `INFO`/`DEVICE`/`CAPABILITY_AT` answer; `SHARED_MEMORY` reports unsupported/not exposed; the frame path still works through SMMUv3 |
| A2 firmware fallback | `-FramebufferOnly` equivalent | without the GPU driver the firmware framebuffer desktop still boots; no query provider is claimed |

## Physical hardware (not QEMU; currently no passing case)

| Case | Hardware | Required before a passing result |
| --- | --- | --- |
| P1 Intel | 8086:A7A8 or other i915/xe target | native i915/xe driver: firmware upload, GT/display ownership, modeset, memory manager, command submission, reset; current row is probe-only |
| P2 AMD | 1002:73BF / 1002:744C | native amdgpu: PSP/SMU/GMC/firmware, display, memory manager, rings, reset; current row is probe-only |
| P3 NVIDIA | 10DE:28A0 (development host) | native nouveau/nova: GSP boot, memory, display, channels, reset; current row is probe-only |
| P4 ARM boards | Mali Panfrost/Panthor, Adreno, VC4/V3D, Tegra | device-tree enumeration, clocks/power/SMMU, firmware where needed, native driver; current rows are not-implemented |

QEMU cannot satisfy P1-P4. A QEMU result for VirtIO-GPU says nothing about
those physical families, and a userspace GL probe says nothing about Krita,
Blender, VLC or a general application's GPU acceptance.
