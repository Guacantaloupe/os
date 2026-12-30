# VirtIO-input relative pointer backend

This document describes the capability-isolated Ring 3 VirtIO-input mouse
service added as an optional desktop pointer backend for QEMU. The first slice
is intentionally limited to a relative mouse event queue. Keyboard, absolute
tablet/touch coordinate mapping, the VirtIO-input status queue, MSI-X/INTx
interrupt delivery, and hot unplug are not implemented.

## Components

| Path | Role |
|---|---|
| `kernel/user/virtio_input_mouse.h` | Shared, host-testable VirtIO-input mouse event mapper and protocol constants |
| `kernel/user/virtio_input.c` | Ring 3 PCI driver service: modern VirtIO PCI transport, event virtqueue, polling, reset/fault handling, `CAP_INPUT` injection |
| `config/driver-virtio-input-x86_64.json` | x86-64 driver manifest (PCI Device capability, BAR4 MMIO, memory broker, `CAP_INPUT`) |
| `config/driver-virtio-input-aarch64.json` | AArch64 driver manifest |
| `scripts/build-virtio-input-driver.ps1` | Builds the driver ELF and manifest for x86-64 or AArch64 |
| `kernel/src/main.c` | Small x86-64 launch-path addition: recognizes the `user:os-wayland-pointer-smoke` boot tag and passes `--pointer-smoke` to the standalone Wayland demo |
| `kernel/src/main_aarch64.c` | AArch64 launch-path addition: recognizes `user:os-wayland-virtio-input-smoke` and passes `--virtio-input-smoke` alongside `--pointer-smoke` |
| `kernel/user/wayland_framebuffer_demo.c` | Adds the opt-in AArch64 vertical-wheel wait (`--virtio-input-smoke`) used by the AArch64 runner |
| `tests/virtio_input_mouse_host_test.c` | Host tests for event mapping, splitting, batching, malformed events and report limits |
| `tests/virtio_split_queue_host_test.c` | Existing split-queue tests extended to a full 64-entry event queue |
| `scripts/test-virtio-input-host.ps1` | Compiles and runs the host tests |

## Security and authority model

VirtIO-input is an input source: a driver holding `CAP_INPUT` can inject global
keyboard and pointer events. The existing kernel policy granted `CAP_INPUT`
only to exact EHCI USB HID controllers. This change extends that policy to the
exact VirtIO-input relative mouse identity used by QEMU:

- PCI vendor `0x1AF4`, device `0x1052`, class `0x090200`
  (Input device controller / Mouse).

The same identity check is duplicated where required:

- `scripts/make-driver-manifest.js` accepts `CAP_INPUT` for the EHCI class or
  this exact VirtIO-input mouse tuple.
- `kernel/src/drivers/manager.c` validates the x86-64 manifest policy.
- `kernel/src/drivers/manager_aarch64.c` validates the AArch64 manifest policy.
- `kernel/src/obj/device.c` rechecks the live PCI identity when installing the
  Device capability and again on every `SYS_INPUT_INJECT`.
- The AArch64 Device sandbox has the same check.

The manifest grants the Device capability `read`, `write`, `dma`, and `input`
rights, a four-page BAR4 MMIO grant, and an eight-page memory-broker quota.
No IRQ capability, MSI-X, or status queue is requested. The driver disables
PCI INTx and never enables MSI-X; the event queue is polled.

## Event mapping

Raw events are 8-byte little-endian VirtIO-input records
`{ type, code, value }`. Events are accumulated until `EV_SYN / SYN_REPORT`.
At the report boundary the service emits from 0 to 32 validated OS input
events; one report is guaranteed to fit the kernel's 32-event
`SYS_INPUT_INJECT` batch limit.

| VirtIO-input event | OS event |
|---|---|
| `REL_X`, `REL_Y` | `MOUSE_MOTION` with `x`, `y` relative to the current position. `REL_Y` is not negated: positive Y moves down, matching the OS ABI and QEMU's input convention. |
| `REL_WHEEL` | `MOUSE_AXIS` vertical (`+` = wheel up) |
| `REL_HWHEEL` | `MOUSE_AXIS` horizontal (`+` = right) |
| `BTN_LEFT`, `BTN_RIGHT`, `BTN_MIDDLE`, `BTN_SIDE`, `BTN_EXTRA` | `MOUSE_BUTTON` codes `LEFT`, `RIGHT`, `MIDDLE`, `SIDE`, `EXTRA` (OS codes 1, 3, 2, 4, 5) |
| `EV_SYN / SYN_REPORT` | Commits the report |
| Other event types, other keys, `REL_WHEEL_HI_RES`, `REL_HWHEEL_HI_RES` | Counted and ignored |
| Button values other than 0/1 | Counted and ignored; never forwarded |

Bounds and splitting:

- One motion report is saturated to ±32768 per axis and split into motion
  events of at most ±4096.
- One wheel report is saturated to ±128 per axis and split into axis events of
  at most ±16.
- One report may contain at most eight button transitions and at most 256 raw
  events. Exceeding either is a protocol fault and resets the device.
- A press and release inside one report are preserved in order.
- A maximum report is exactly 8 motion + 8 vertical wheel + 8 horizontal wheel
  + 8 button transitions = 32 events.

Any output event that does not satisfy the kernel's `input_event_valid`
limits is not generated. The driver also relies on the kernel re-validating
every injected batch.

On a queue/protocol fault, an external device reset, or injection failure the
service injects one `STATE_RESET` event so consumers clear stuck pointer and
button state, then resets and reinitializes the device. A device reset also
clears the mapper's internal state.

## Virtqueue and device lifecycle

- The modern VirtIO PCI capabilities (`common`, `notify`, `device`) must all be
  on BAR4 and inside the granted four pages. `common` must cover the queue
  registers and `device` must cover the 128-byte configuration union.
- Feature negotiation requires `VIRTIO_F_VERSION_1` and
  `VIRTIO_F_ACCESS_PLATFORM`. The device must therefore be attached with
  `iommu_platform=on` (and the runner must provide the IOMMU).
- The service selects the event queue (index 0), chooses the largest power of
  two up to 64 and at least 8 allowed by the device, posts one 8-byte event
  buffer per descriptor, and keeps every buffer posted.
- The event-queue descriptors, available ring, and used ring live in a
  two-page bidirectional DMA pool. The driver uses `SYS_DMA_SYNC` around every
  device handoff and verifies computed IOVAs against the live pool lease.
- Each poll iteration validates the used ring, rejects completions longer or
  shorter than one event, feeds valid events to the mapper, reposts the
  descriptor, and notifies the queue. Idle polls sleep one 100 Hz tick.
- Initialization has a bounded timeout for device reset and `DRIVER_OK`.
  Initialization failures are logged and retried every second.
- Shutdown writes device status 0 and waits for it to clear, disables PCI Bus
  Master, then frees the DMA pool and unmaps MMIO. If either reset or Bus
  Master disable cannot be confirmed, the service retains its mappings, logs
  that it is retaining DMA, and stops retrying instead of risking reuse of
  memory the device may still access.

## Building

Build just the driver and manifest:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-virtio-input-driver.ps1 -Architecture x86_64
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-virtio-input-driver.ps1 -Architecture aarch64
```

Build the x86-64 image with the driver and manifest staged into `esp/` and
added to the generated Limine configuration:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64.ps1 -VirtioInput
```

AArch64 keeps the driver opt-in through an environment variable because a
virtio-input device is not present in the default `virt` machine:

```powershell
$env:OS_AARCH64_VIRTIO_INPUT = '1'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-aarch64.ps1
```

The AArch64 build stages `esp_aarch64/driver-virtio-input-pointer.elf` and
its manifest and appends to the generated Limine configuration. Enabling this
variable without attaching a matching device makes the boot manifest launch
fail and log `boot launch failed for virtio-input-pointer-aarch64`; attach
the VirtIO-input mouse or leave the variable unset.

```text
module_path: boot():/driver-virtio-input-pointer.elf
module_string: driver:virtio-input-pointer-aarch64
module_path: boot():/driver-virtio-input-pointer.manifest
module_string: manifest:driver:virtio-input-pointer-aarch64
```

x86-64 uses the equivalent `driver:virtio-input-pointer-x86_64` tags.

## QEMU configuration and runtime acceptance

Attach the device behind its own IOMMU root port on QEMU `q35`:

```text
-device pcie-root-port,id=rp6,chassis=6,slot=6
-device virtio-mouse-pci,bus=rp6,iommu_platform=on,vectors=0,disable-legacy=on
```

`vectors=0` avoids MSI-X; the driver disables INTx and polls. `disable-legacy=on`
keeps the device a modern, non-transitional VirtIO PCI function so its PCI
device ID is `0x1052`. The machine must also provide an IOMMU for the device's
DMA capability (`intel-iommu` on x86-64 `q35`, or `iommu=smmuv3` on AArch64
`virt`); without `VIRTIO_F_ACCESS_PLATFORM` the service does not initialize.
A QMP socket is required for headless input injection:

```text
-qmp tcp:127.0.0.1:<port>,server=on,wait=off
```

The x86-64 runner already performs this setup with its `-VirtioInput` profile:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-wayland-qemu.ps1 -VirtioInput -WaitSeconds 240
```

That profile:

1. builds and stages `driver-virtio-input-pointer.elf` and its manifest;
2. adds the `user:os-wayland-pointer-smoke` boot tag using the existing demo
   ELF, so the x86-64 kernel launches the standalone demo with
   `--pointer-smoke` (the same tag mechanism AArch64 already used);
3. boots with the `virtio-mouse-pci` device on root port `rp6`;
4. waits for `Wayland pointer smoke ready` and injects relative motion plus a
   left click through QMP;
5. waits for `Wayland pointer axis wheel smoke ready` and injects a vertical
   wheel-up event;
6. passes only when the driver's markers and the compositor's
   `Wayland pointer axis wheel/value120/frame PASS` marker are present.

Expected driver markers:

```text
virtio-input: pointer ready = <queue-size>
virtio-input: pointer motion delivered
virtio-input: pointer button delivered
virtio-input: pointer wheel delivered
```

Expected compositor marker:

```text
Wayland pointer axis wheel/value120/frame PASS
```

This marker is printed by the existing pointer smoke only after the client
received enter, motion, the left click, and the vertical wheel event, so it
links the Ring 3 service's injection to the actual Wayland input path. The
`-VirtioInput` profile deliberately does not send the Explorer horizontal
wheel smoke because QEMU's `virtio-mouse-pci` HID emulation never emits
`REL_HWHEEL` (its wheel-left/right buttons are unmapped).

### AArch64 runner

The AArch64 Wayland runner also has a `-VirtioInput` profile:

```powershell
# One-time: build a kernel containing the CAP_INPUT policy and pointer-smoke
# launch support, and stage the AArch64 driver modules.
$env:OS_AARCH64_VIRTIO_INPUT = '1'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-aarch64.ps1

powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-aarch64-wayland-qemu.ps1 -VirtioInput -WaitSeconds 240
```

The AArch64 profile:

1. rebuilds and stages `driver-virtio-input-pointer.elf` and its manifest,
   reusing existing module lines instead of duplicating them;
2. adds `user:os-wayland-pointer-smoke` plus the new
   `user:os-wayland-virtio-input-smoke` tag. `main_aarch64.c` passes
   `--pointer-smoke --virtio-input-smoke` to the standalone demo; the second
   flag only adds a bounded vertical-wheel wait to the AArch64 pointer smoke
   and does not enable the serial-mouse parser;
3. replaces the second PL011's `msmouse` backend with `null` and omits the
   CherryUSB USB mouse/keyboard endpoints, so QEMU input-send-event cannot be
   consumed by a competing QMP input handler;
4. attaches the device on the SMMUv3-backed `virt` machine as
   `virtio-mouse-pci,bus=virtioinput-pcie,iommu_platform=on,vectors=0,disable-legacy=on`;
5. waits for `virtio-input: pointer ready` and the Wayland pointer-smoke
   ready marker, injects relative motion plus a left click without a QMP
   `device` field, then injects vertical wheel-up and wheel-down after the
   compositor prints its wheel-smoke-ready marker.

Expected AArch64 Wayland markers in addition to the driver markers below:

```text
Wayland AArch64 serial mouse enter/motion/click PASS
Wayland AArch64 virtio-input vertical-wheel PASS
```

The first marker is the existing AArch64 pointer-smoke marker (the name is
historical). The second is printed only after the client observed both
positive and negative vertical `axis_value120` events.

The default AArch64 base ESP already contains the mlibc runtime modules;
unlike the x86-64 profile, no per-profile mlibc staging is required. The
AArch64 runtime now passes on the current isolated kernel with the
`build/esp-aarch64-usbhid` base (pointer ready 64, motion, left click, vertical
wheel up/down, cursor role and Wayland serial-mouse/click assertions). The
serial log is `build/qemu-aarch64-wayland-virtioinput-retry.log`; see
[the mouse QEMU record](evidence/input/20261229-mouse-qemu.md#aarch64-virtio-input-mouse-retry-passed).
A clean full AArch64 image rebuild remains desirable, and QEMU's
`virtio-mouse-pci` still lacks horizontal-wheel injection.

The first profile attempt produced a zero-byte serial log because the runner's
serial-client connect condition omitted `$VirtioInput` while QEMU waited for
the PL011 socket client. The runner now includes it and captures QEMU stderr.

Failure markers to investigate:

```text
virtio-input: initialization rejected
virtio-input: DMA quiescence failed; retaining mappings
driver-manager: boot launch failed for virtio-input-pointer
virtio-input: device fault; resetting
```

Manual QMP injection for a pointer smoke uses the normal `input-send-event`
command. For example, after the driver reports `pointer ready`:

```json
{"execute":"input-send-event","arguments":{"events":[
  {"type":"rel","data":{"axis":"x","value":96}},
  {"type":"rel","data":{"axis":"y","value":64}}
]},"id":"vinput-move"}
{"execute":"input-send-event","arguments":{"events":[
  {"type":"btn","data":{"button":"left","down":true}}
]},"id":"vinput-left-down"}
{"execute":"input-send-event","arguments":{"events":[
  {"type":"btn","data":{"button":"left","down":false}}
]},"id":"vinput-left-up"}
```

QEMU routes `input-send-event` to the first matching input handler. When the
driver sets `DRIVER_OK`, the VirtIO-input mouse handler is activated and
moved to the head of QEMU's handler list, so it receives events ahead of the
default PS/2 mouse. If the driver has not initialized, the events can still
be consumed by the PS/2 mouse; the driver's own `pointer motion delivered`
markers are what distinguish a VirtIO-input run from a fallback run.

## Host tests

Run the host-side unit tests with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-virtio-input-host.ps1
```

They cover:

- motion/wheel mapping and the positive-Y / positive-wheel conventions;
- all five button codes and press/release ordering inside one report;
- motion and wheel splitting, saturation, and the exact 32-event maximum
  report;
- button-transition overflow, raw-event report overflow, and invalid/unknown
  event handling;
- a full 64-entry split virtqueue (all buffers posted, exhaustion, refill,
  completion validation, and 16-bit index wrap).

## Verification status

Verified (host and x86-64 QEMU, 2026-12-29):

- x86-64 and AArch64 driver builds and manifest generation;
- x86-64 and AArch64 kernel-object compilation for the modified
  `device.c`/manager authorization files, plus the modified x86-64 `main.c`;
- the AArch64 `-VirtioInput` runner script parses; the modified
  `main_aarch64.c` and the AArch64 `wayland_framebuffer_demo.c` object compile;
- host unit tests listed above;
- x86-64 QEMU runtime: `virtio-input: pointer ready = 64`, pointer motion,
  button and wheel delivered, and
  `Wayland pointer axis wheel/value120/frame PASS`. The QEMU run is recorded in
  [the mouse QEMU evidence](evidence/input/20261229-mouse-qemu.md) and
  `build/qemu-x86-wayland-virtio-input-virtioinput.log`.

Not verified or still limited:

- The AArch64 `-VirtioInput` runner profile is implemented and its PowerShell
  parses. The modified AArch64 `main_aarch64.c` and the AArch64 Wayland demo
  object compile, and the AArch64 driver/manifest build. No AArch64 QEMU guest
  has been started yet (QEMU was held by another long-running test), and the
  full AArch64 image has not been rebuilt from the current kernel sources. The
  existing `esp_aarch64/kernel.elf` predates this work, so the runtime profile
  requires a fresh AArch64 build. The AArch64 runtime markers and staging are
  therefore not yet verified end to end.
- The x86-64 `-VirtioInput` profile initially failed to boot the compositor
  because it did not stage the mlibc runtime modules; the profile now stages
  them. Its final profile summary also needed a `VirtioInput` branch so a
  successful in-loop marker set is not reported as `Wayland=False`. Both fixes
  are in the runner and the passing log is from the corrected run.
- The horizontal wheel mapping is host-tested only. QEMU's VirtIO-input mouse
  HID device does not emit `REL_HWHEEL`, and QMP wheel-left/right buttons are
  unmapped by QEMU, so no current QEMU profile can produce it.
- Side and extra buttons are mapped and the mapper tests cover them, but the
  runner's `-VirtioInput` profile only sends motion, left click, and vertical
  wheel; side/extra were not exercised end to end in QEMU.
- Tablet/absolute pointer, keyboard, status queue/LEDs, IRQ/MSI-X delivery,
  multiple simultaneous VirtIO-input mice, device hot unplug, and physical
  hardware are not implemented.
