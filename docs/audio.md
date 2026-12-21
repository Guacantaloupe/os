# Audio Output

## Scope

The first hardware output path is an opt-in x86-64 VirtIO-Sound PCI driver
(`kernel/user/virtio_sound_output.c`, manifest
`config/driver-virtio-sound-x86_64.json`, build script
`scripts/build-virtio-sound-driver.ps1`). It is a private Ring 3 service used
only by the trusted Wayland compositor/audio server; ordinary applications do
not receive the device, the endpoint, or the PCM DMA broker. The fixed format
is interleaved stereo signed 16-bit little-endian PCM at 48 kHz.

Capability detection, initialization, protocol-level TX completion, and actual
audible playback are separate acceptance levels. The service is single-shot:
a failure in capability detection or initialization leaves the endpoint
answering `NOT_READY`, and a queue or device fault tears the device down instead
of retrying the stream. There is no probe-only mode and no partial capability
reply; a successful `INFO` therefore implies that the one initialization attempt
completed and the stream was started.

## Capability detection

- The manifest matches PCI vendor `1af4`, device `1059`, multimedia audio class
  `040100`, and grants the device capability, the first four BAR0 pages, a
  16-page DMA broker, and a private endpoint with the kernel's audio-output
  role (`DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT`, value 8).
- Inside `virtio_sound_start`, before resetting the device, the driver checks
  that BAR0 is memory, that the modern VirtIO common, notify, and device
  capabilities all lie inside the four-page grant, and that the device exposes
  at least four virtqueues. The capabilities must be in BAR0; the current
  manifest does not grant another BAR.
- It then maps MMIO and creates the two DMA pools: an 8-page pool for the four
  queue rings plus the control and event pages (six pages are allocated at
  startup), and a 4-page PCM staging pool. The PCM pool is mapped
  device-read-only; the queue pool is bidirectional.
- Capability detection success only means the resource grants, PCI capability
  layout, and queue count look usable. It does not reset the device, negotiate
  features, configure a queue, or start a stream. A failure here is folded into
  the all-or-nothing start failure; the service does not expose a separate
  capability-detection result.

## Initialization and stream setup

- Reset the device, enter ACK/DRIVER, negotiate `VIRTIO_F_VERSION_1` and
  `VIRTIO_F_ACCESS_PLATFORM`, enter FEATURES_OK, configure queues 0 (control),
  1 (event), 2 (TX), and 3 (RX), enable bus mastering, and publish DRIVER_OK.
- Read the device configuration (jacks, streams, channel maps) and verify that
  the configuration generation did not change during the read.
- Arm the event queue with one 8-byte event buffer before the first PCM control
  request, so event completions can be consumed while control commands are in
  flight.
- Query stream 0 with `PCM_INFO` and accept it only when it is an output
  stream, supports stereo, S16, and 48 kHz, advertises no unknown bits, and has
  zeroed padding.
- Send `SET_PARAMS` using the exact 24-byte VirtIO wire structure (8-byte PCM
  header, 16 KiB buffer and period, zero features, two channels, S16, 48 kHz,
  and one zero padding byte), then `PREPARE`, then `START`. The control
  descriptor length is the 24-byte structure size; it is not padded out to a
  larger request.
- Initialization success means the device reached DRIVER_OK, the four queues
  are enabled, the configuration read was stable, `PCM_INFO` was accepted, and
  the control requests returned `VIRTIO_SND_S_OK`. It does not mean that a TX
  descriptor has completed or that the host audio backend can be heard.

Normal shutdown attempts `STOP` and `RELEASE` when the stream is running and
the control queue is not faulted, then resets the device and disables bus
mastering before reclaiming DMA.

## Playback path

- `INFO` reports readiness and the fixed format. The service answers `OK` only
  after initialization and while neither the queue nor the device is faulted;
  in this single-shot service that also implies the stream is running. A write
  additionally checks the running state.
- `WRITE_PCM` carries exactly one `IPC_CAP_PRESENT`, `CAP_READ` MemoryObject
  and a frame count. The driver validates the frame limit (1..4096), the
  capability flags and rights, the object page count (1..32 pages), and
  `frame_count * 4 <= pages * 4096`.
- The driver maps the source read-only, copies the requested bytes into a
  device-read-only PCM lease, and unmaps the source before submitting. The
  staged lease is the only memory the TX data descriptor may reference.
- The TX chain has three descriptors: the 4-byte stream id (device-readable),
  the PCM data (device-readable), and the 8-byte status (device-writable).
  Every IOVA and DMA-sync lookup is checked against the live pool lease that
  owns the range, so an unallocated or stale range is never translated into a
  device address.
- The driver publishes head 0, waits for exactly one used entry with id 0 and
  length 8, synchronizes the status for the CPU, and requires the device status
  to be `VIRTIO_SND_S_OK`. Only then does it release the PCM lease and reply
  with the completed frame count and echoed sequence. A device completion with
  any other status is not treated as playback success.
- One request is in flight at a time; the service does not accept the next
  `WRITE_PCM` until the previous TX chain completes. This is the current
  backpressure mechanism.
- A control/PCM queue error, timeout, malformed completion, or DMA-sync
  failure sets the queue-faulted state. A non-`OK` device status, a failed PCM
  lease release, or an event-queue validation/DMA failure sets the
  device-faulted state. The service then stops answering `OK`, never
  republishes the old head, and tears the device down. It resets the device and
  disables bus mastering before releasing DMA. If reset or bus-master disable
  cannot be confirmed, it retains the DMA mappings instead of reclaiming memory
  the device might still own.
- The event queue only validates and rearms the known jack and PCM event
  types. It does not expose jack state to the desktop service and does not
  restart a stream after an XRUN event. The TX completion path does not depend
  on event delivery.

## Acceptance levels

These levels are cumulative observations, not synonyms. Passing a lower level
does not establish a higher one.

1. **Source/build integration**: the driver, manifest, and runner integration
   are produced. This is not a runtime observation. The manifest generator
   accepts the audio private-endpoint role used by the JSON
   (`DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT`, value 8) under the same constraints
   as the kernel: `arg1` may contain only the lifecycle bits (values 1 and 2)
   plus one of the GPU (value 4) or audio (value 8) service roles, so the two
   service roles are mutually exclusive and unknown bits are rejected. The
   audio role requires exactly `read`/`write` rights, rejects
   `grant`/`dma`/`input`, and keeps `arg2`, the parent, and reserved fields at
   zero; endpoint IDs stay below 32 and remain unique per manifest. The kernel
   defines these roles in `kernel/src/drivers/manifest.h` and repeats the checks
   when it parses boot manifests.
2. **Capability detection**: the manifest matches, BAR4 is memory, the modern
   common/notify/device capabilities fit the grant, at least four queues are
   exposed, MMIO maps, and both DMA pools are created. This stage is internal to
   startup and is not separately reported; by itself it does not prove device
   reset, feature negotiation, queue setup, or stream configuration.
3. **Initialization and stream setup**: the device accepts reset, feature
   negotiation, queue configuration, the stable device-configuration read,
   `PCM_INFO` for stream 0, the 24-byte `SET_PARAMS` request, `PREPARE`, and
   `START`, and the event queue is armed. `INFO` succeeds. This proves the
   control queue and stream setup, not that a TX descriptor completed.
4. **Protocol-level playback**: one or more `WRITE_PCM` calls return `OK` only
   after a TX used-ring completion with `VIRTIO_SND_S_OK`, the status was
   synchronized, and the PCM lease was released. This proves the TX chain and
   the DMA path completed for those requests, not that sound reached the host.
   QEMU's default `none` backend can complete this level while consuming audio
   silently.
5. **Actual audible playback**: a non-`none` QEMU audio backend, a PCM source
   (for example the compositor test tone), and observed host audio. Source
   inspection, a successful build, initialization, or a `WRITE_PCM` reply does
   not establish this level.

## Current limits

This is a single-stream playback path. Capture, mixer/volume controls, multiple
streams, sample-rate conversion, jack/channel-map enumeration, IRQ-driven
completion, direct zero-copy playback, and broader physical HDA/USB/Bluetooth
audio support are not implemented. Unsupported stream information or malformed
queue completion fails closed. There is no XRUN recovery, so an underrun can
leave the stream unusable until the service is restarted.

The QEMU runner can add the device and driver with
`scripts/run-wayland-qemu.ps1 -VirtioSound`. Its default `none` backend consumes
audio silently; pass `-AudioBackend dsound`, `sdl`, or another backend supported
by the installed QEMU build when audible output is needed. This opt-in profile
has a QEMU protocol smoke test. It verifies stream setup and three PCM TX
completions using the `none` backend. The test creates its own source object
inside the driver and calls the normal staging path. It does not verify the
Settings-to-compositor IPC route or audible host playback.

Run `scripts/test-virtio-split-queue-qemu.ps1 -BaseEsp <boot-directory>` with a
boot directory containing the compositor and its runtime modules. Add
`-Accel whpx` when Windows Hypervisor Platform is available. The script stages
an isolated boot directory and leaves the supplied boot files unchanged.
The modern QEMU sound device uses BAR4 for its VirtIO capabilities and can
also contain a separate MSI-X capability. Physical devices with a different
BAR layout need a matching resource grant and driver support.

GPU and sound share split-ring descriptor validation and completion tracking
in `kernel/user/virtio_split_queue.h`. Drivers retain responsibility for DMA
permissions, cache synchronization, notification and device reset. Only direct
split descriptors are supported. The host test is
`tests/virtio_split_queue_host_test.c`.

Implementation references: [OASIS VirtIO 1.2 Sound Device](https://docs.oasis-open.org/virtio/virtio/v1.2/csd01/virtio-v1.2-csd01.html#x1-5540005.14)
and [QEMU VirtIO Sound](https://www.qemu.org/docs/master/system/devices/virtio/virtio-snd.html).
