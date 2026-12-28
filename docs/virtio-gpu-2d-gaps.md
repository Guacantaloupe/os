# VirtIO-GPU 2D completeness gaps and prioritized plan

Audit snapshot: `main` at `fdff91c7` with the in-progress Fluent 2 edits in the
working tree. Those edits are unrelated to the 2D provider and were left
untouched; they do shift line numbers in
`kernel/user/wayland_framebuffer_demo.c`, so function names below are the stable
anchor and line numbers are indicative. `kernel/user/virtio_gpu_2d.c` had no
working-tree changes at the snapshot. This was a read-only audit: no QEMU run,
no existing file edited, no commit.

> Follow-up: the P0 first-display resource ID collision risk was addressed by
> bounding dynamic 2D resource IDs to 2..99 and avoiding the active resource.
> The disconnect path now disables the scanout, releases the active 2D
> resource, and clears the active-resource state; the hotplug QEMU test
> verifies disconnect, resize and restore. v2 PRESENT now separates malformed
> requests (`INVALID`) from provider/mapping/transfer failures (`ERROR`).
> Provider initialization now keeps trying later providers after a hotplug
> provider reports no current output, retaining the first one only as a
> fallback. The 3D DMA reservation now happens before EDID mode filtering, so
> advertised modes respect the final frame budget, and the v1 QUERY reply now
> reports the post-reservation `max_frame_bytes` instead of the raw pool size.
> The compositor now releases
> and revokes its GPU frame MemoryObject when the hotplug provider suspends;
> the hotplug test checks the frame-release marker and reallocates on resume.
> Source unmap and frame DMA-sync failures now mark the provider failed so the
> driver enters its terminal shutdown path. Full provider removal/recovery
> policy remains open.

Reviewed: `kernel/user/virtio_gpu_2d.c`,
`kernel/include/abi/gpu_output.h`,
`kernel/user/wayland_framebuffer_demo.c` (provider consumer), the Settings
caller in `kernel/user/wayland_welcome.c` and
`kernel/include/abi/desktop_session.h`, `docs/graphics.md`,
`scripts/run-wayland-qemu.ps1` (the repository runner is under `scripts/`; there
is no root-level `run-wayland-qemu.ps1`), `scripts/build-virtio-gpu-driver.ps1`,
`scripts/test-virtio-gpu-aarch64-qemu.ps1`,
`scripts/test-virtio-split-queue-qemu.ps1`, and
`tests/virtio_gpu_hotplug_simulation.h`.

## What already works

- The x86-64/AArch64 provider owns PCI capability discovery, DMA, MMIO and the
  control queue; PRESENT accepts only a read-only MemoryObject capability.
- ABI v2 has bounded output/mode enumeration, topology/output generations,
  STALE/NOT_FOUND/INVALID results and SET_MODE. The compositor checks
  generations and adopts the provider's current mode before allocating
  storage.
- Every control command uses a VirtIO fence; the reply fence flag and ID are
  checked, and a command timeout or malformed completion permanently faults
  the queue. The service resets the device and disables Bus Master before
  revoking DMA and MMIO (when quiescence succeeds).
- Present is full-frame: the compositor's XRGB8888 frame is copied into the
  provider backing, transferred with `TRANSFER_TO_HOST_2D` (or the 3D transfer
  for the GL function), flushed with `RESOURCE_FLUSH`, and selected as the
  scanout. The source stride is validated and padded rows are zero-filled.
- Hotplug is driven by the device-config display event and a re-query of
  `GET_DISPLAY_INFO`/`GET_EDID`. The test build substitutes a deterministic
  event source, and the compositor falls back to the firmware framebuffer
  (scaling the logical scene) when GPU presentation is unavailable.
- Settings can enumerate modes, query one mode, and request SET_MODE through
  the Desktop Session service without receiving the provider capability.

These pieces should be preserved. The gaps below are about making the provider
consistent under disconnect, mode change and failure, and about the limits of
the current evidence.

## Findings

Priority means implementation order, not severity alone: P0 is a correctness
or lifetime fix that should land before new surface area; P1 makes the existing
ABI contract complete and testable; P2 is new capability that should be a
separately approved project.

| ID | Priority | Gap | Evidence |
| --- | --- | --- | --- |
| F1 | P0 | **Disconnect does not tear down the host scanout or scanout resource.** The no-head branch of `virtio_refresh_display()` only clears `connected`, `scanout_selected` and the mode list. It does not disable the host scanout, does not unref `current_resource_id`, and leaves the scanout ID/geometry stale. On reconnect with the same geometry, `virtio_set_mode()` returns early and reuses that resource, so the resource/backing lifetime is not tied to the connection. | `virtio_gpu_2d.c:3011-3019`, `virtio_gpu_2d.c:2936-2941`, reconnect path `virtio_gpu_2d.c:3059-3063` |
| F2 | P0 | **Dynamic 2D resource IDs collide with reserved IDs and can wrap.** The initial 2D resource is ID 1, mode changes allocate `next_resource_id++`, and the 3D test resources use IDs 100-107 and are not all explicitly unreferenced by the 2D path. A long sequence of mode changes can reach those IDs; there is no disjoint range or no-wrap check (only a failure once the counter becomes zero). | `virtio_gpu_2d.c:56-65`, `virtio_gpu_2d.c:2841-2852`, `virtio_gpu_2d.c:2943-2946`; 3D cleanup in `virtio_cleanup_test_3d_resource()` |
| F3 | P0 | **A provider failure is not a terminal state for the compositor.** Present failure calls `compositor_gpu_output_suspend()`. For a v2 hotplug provider that only clears `gpu_output_ready` and sets `gpu_output_suspended`, so the periodic refresh probes the provider again. A failed re-enumeration is retried on subsequent polls. The driver also ignores `gpu_shutdown()`'s failure result and never leaves the terminal state. A shutdown failure can retain DMA/MMIO authority by design, but the service keeps accepting endpoint requests (returning errors). | `compositor_gpu_output_suspend()` at `wayland_framebuffer_demo.c:7206`, `compositor_gpu_output_present()` failure path, `compositor_gpu_output_refresh()`; `virtio_gpu_2d.c:3388-3425`, `virtio_gpu_2d.c:3443-3446`, `virtio_gpu_2d.c:3489-3492` |
| F4 | P1 | **A v2 failure can silently downgrade to v1.** `compositor_gpu_output_v2_select()` returns `-1` for an unsupported provider and for a malformed/failed v2 provider alike. `compositor_gpu_output_init()` treats every non-zero selection as v1 and sends a v1 QUERY. A provider that advertised v2 but failed later can therefore be accepted through the v1 path, bypassing generations and stale detection. | `compositor_gpu_output_v2_select()`, `compositor_gpu_output_init()` (the `selection == 0` branch) |
| F5 | P0 | **Present failures are collapsed and some local failures are not terminal.** `gpu_v2_present_request()` maps every `gpu_present_request()` failure to `ERROR`, so malformed requests (`INVALID`) cannot be distinguished from provider failure. A failed `SYS_MEMOBJ_UNMAP` after copying returns `-1` without faulting the provider, leaving a mapping whose state is not known; a DMA-sync failure in `virtio_transfer_and_flush()` similarly returns `-1` without the queue-fault marking used inside `virtio_command()`. | `virtio_gpu_2d.c:3084-3161`, `virtio_gpu_2d.c:3230-3245`, `virtio_gpu_2d.c:2880-2882`, compare `virtio_gpu_2d.c:938-944` |
| F6 | P1 | **Mode identity is resolution-only and refresh is always unknown, with no test or explicit invariant.** `gpu_mode_t` has no refresh field; `gpu_mode_add()` deduplicates by width/height only; DTD pixel clocks, CTA VIC timing and established/standard timing refresh values are discarded; MODE_AT packs zero refresh. That is currently honest because `SET_SCANOUT` selects a rectangle and has no physical timing argument, but a same-geometry setup would also hit `virtio_set_mode()`'s early return without advancing `output_generation`, and the change comparison ignores refresh. The provider cap is 64 modes while the ABI and Desktop Session allow 256; overflow is silent. | `virtio_gpu_2d.c:276-280`, `virtio_gpu_2d.c:1003-1024`, `virtio_gpu_2d.c:1035-1071`, `virtio_gpu_2d.c:3214-3215`, `virtio_gpu_2d.c:2936-2941`, `gpu_output.h:123-124`, `desktop_session.h:172` |
| F7 | P1 | **The mode list is built before the 3D reservation shrinks the DMA budget.** Startup reads display and EDID modes first, then reserves 3D test buffers and subtracts them from `max_frame_bytes`. Modes that passed the earlier filter can therefore be advertised but fail SET_MODE (or make startup fail on a GL-capable device). v1 QUERY also reports the pre-reservation maximum frame size. | startup order `virtio_gpu_2d.c:3359-3374`, reservation `virtio_gpu_2d.c:1548-1553`, `virtio_gpu_2d.c:3518-3522` |
| F8 | P1 | **A zero-output hotplug provider blocks later providers.** `compositor_gpu_output_init()` returns success as soon as a v2 hotplug provider reports zero outputs, without trying later provider endpoints. The first usable provider among the supplied endpoints may never be selected. | `compositor_gpu_output_init()`; v2 select returns 1 for zero-output hotplug providers |
| F9 | P1 | **Validation covers only the first frame and simulated marker ordering.** `Test-VirtioGpuHotplug` searches for strings and does not require a present at 1024x768 or after restoration. There is no acceptance test for SET_MODE, EDID mode parsing, refresh-unknown behavior, malformed present requests, fence/queue failure, provider failure fallback, or two outputs. Hotplug simulation is used only by the x86-64 runner; the AArch64 script stops at the first frame, and no pixel-level check of the GPU scanout is present. | `scripts/run-wayland-qemu.ps1:831-847` and its acceptance checks; `scripts/test-virtio-gpu-aarch64-qemu.ps1:102-106`; `tests/virtio_gpu_hotplug_simulation.h` |
| F10 | P2 | **Multi-output is not implemented.** The provider reports only one connected scanout as output ordinal 0, always PRIMARY, and holds one resource/backing. The compositor has one selected output state and one `wl_output` global. The ABI already allows 16 outputs and 256 modes. | `virtio_gpu_2d.c:1251-1273`, `virtio_gpu_2d.c:3170-3194`; `compositor_state` GPU fields; `docs/graphics.md` |
| F11 | P2 | **Only XRGB8888 is supported.** The ABI defines one format, the host resource is B8G8R8X8_UNORM, flags must be zero, and there is no format-enumeration message. That is a coherent single-format contract, not a bug, but format negotiation and alpha presentation are absent. | `gpu_output.h:32-35`, `virtio_gpu_2d.c:3099-3101`, `virtio_gpu_2d.c:1305` |
| F12 | P2 | **No pipelining or partial present.** One provider backing/resource and one compositor frame MemoryObject are used; every present copies, transfers and flushes a full frame synchronously, and the compositor maps/unmaps its frame object each time. The current synchronous fencing makes single-buffer reuse safe. Double buffering would need an asynchronous completion contract that v2 does not define. | `virtio_gpu_2d.c:2835-2854`, `virtio_gpu_2d.c:2874-2924`, `virtio_gpu_2d.c:3084-3161`; `compositor_gpu_output_present()` |

### Notes on modes and refresh

VirtIO-GPU 2D `SET_SCANOUT` takes a rectangle and a resource, not a timing or a
refresh rate. It is therefore correct for this provider to report refresh
`0` ("unknown or not selectable", per `gpu_output.h`) and to keep one selectable
mode per resolution. Do not make up refresh rates from EDID and then imply that
SET_MODE changes physical refresh. If the product wants EDID timing information
as read-only metadata, that is a new ABI (v3) decision; the v2 contract should
remain resolution-based unless that decision is made. The same reasoning applies
to the ABI `INTERLACED` flag: the provider excludes interlaced DTDs/VICs and
must not start advertising the flag without a selectable interlaced path.

## Prioritized plan

### S1 (P0): Tear down the scanout/resource on disconnect; release the compositor frame

Functions: `virtio_refresh_display()`, `virtio_set_mode()`,
`virtio_select_scanout()` (add a disable helper); compositor
`compositor_gpu_output_refresh()`, `compositor_gpu_output_disable()` and a new
frame-release helper.

Provider changes:

1. When no head is selected, disable the host scanout with the standard
   disable-scanout form (`SET_SCANOUT` with `resource_id = 0`, using the saved
   scanout ID), then unref `current_resource_id`. Only clear
   `current_resource_id`, `scanout_selected`, `connected`, the mode list and
   geometry after the control commands succeed. On a command failure, mark the
   provider terminal; do not half-apply.
2. Keep the guest `frame_region` DMA allocation across disconnect so a reconnect
   can allocate a fresh host resource cheaply.
3. Make the same-geometry path in `virtio_set_mode()` require a live
   `current_resource_id`; after S1 a disconnected provider has none, so
   reconnecting at the old geometry creates a new resource. Remove the stale
   resource fields (`resource_created`/`backing_attached` are write-only today)
   or use them consistently.
4. Generation behavior: bump topology/output generation once on transition to
   no output and once on reconnect, as today, but only after the host state has
   actually been cleared/new resource is ready.

Compositor changes:

- Add a small `compositor_gpu_output_release_frame()` that unmaps (if mapped),
  revokes read/write/grant and clears the frame MemoryObject handle, byte count,
  mapping and sequence. Call it when the provider reports zero outputs, and on
  terminal failure. Do not reuse `compositor_gpu_output_disable()` for the
  zero-output case because it clears the v2/hotplug state needed to notice a
  later connection.
- On reconnect, the existing `need_frame` path must see handle `-1` and allocate
  a new frame MemoryObject. This is what makes the statement in
  `docs/graphics.md` about recreating frame storage true.

Tests: extend `tests/virtio_gpu_hotplug_simulation.h` and
`Test-VirtioGpuHotplug` to require, in order: display disconnected, provider
reports scanout disabled/resource released, compositor suspends, reconnect
creates a new resource, a frame is **presented** at 1024x768, and a frame is
again presented after restoration. Add a test-only present marker in the
hotplug build rather than per-frame production logging. No QEMU was run for
this audit.

### S2 (P0): Give 2D scanout resources a disjoint, non-wrapping ID range

Functions: `virtio_set_mode()`, `virtio_create_surface()`, `gpu_state_t`
(`next_resource_id`); add an allocator helper next to `gpu_state_t`.

- Define a named 2D resource-ID range above the reserved `GPU_3D_RESOURCE_ID*`
  block and below `UINT32_MAX`; add static assertions that all fixed 3D IDs are
  below it. Allocate mode-change resources from that range and fail closed when
  exhausted instead of wrapping or colliding.
- Leave the initial resource ID (or move it into the same range) as a single
  documented decision; do not leave two different implicit policies.
- Keep IDs of unreferenced resources from being reused while a mode switch is
  in flight.

Tests: a small host test for the allocator (range boundary, no reuse, exhausted
state), plus the compile-time size/range assertions in the driver.

### S3 (P0): Classify present failures before making failures terminal

Functions: `gpu_present_request()`, `gpu_v2_present_request()`,
`virtio_transfer_and_flush()`, `gpu_dma_sync_range()`, `virtio_command()`.

- Split request validation from provider work so v2 PRESENT can return
  `INVALID` for bad capability rights/flags, format, zero sequence, wrong
  dimensions/stride, etc.; keep `NOT_FOUND`/`STALE` for output-reference
  checks. Reserve `ERROR` for provider/transport failure.
- Make source `SYS_MEMOBJ_UNMAP` failure and non-command DMA-sync failures
  terminal for the provider (or route them through one explicit provider-failure
  helper). Do not return a normal "bad request" result with an unknown source
  mapping still active.
- Keep v1 PRESENT's 0/-1 wire behavior unchanged; only v2 gets richer statuses.

Tests: negative PRESENT cases must produce the documented v2 status and leave
the scanout unchanged; forced provider/transport failure must produce `ERROR`
and the S4 terminal fallback. Do not test or "fix" this by lengthening the call
timeout.

### S4 (P0): Make provider failure terminal and remove retry polling

Functions: provider `_start()`, `gpu_shutdown()`, `virtio_refresh_display()`;
compositor `compositor_gpu_output_present()`,
`compositor_gpu_output_suspend()`, `compositor_gpu_output_refresh()`,
`compositor_gpu_output_init()`, `compositor_gpu_output_disable()`,
`compositor_display_mode_apply()`, `compositor_gpu_output_v2_set_mode()`.

Provider:

- Once `queue_faulted` or `provider_failed` is observed, enter a terminal state,
  call `gpu_shutdown()` once, log whether quiescence/shutdown succeeded, and
  never issue another device command. Do not restore `gpu_ready` and do not
  retry shutdown. A failed shutdown must not allow later requests to look
  healthy; reply with the existing error status.

Compositor:

- Add an explicit "provider failed" state distinct from "provider healthy but
  reporting zero outputs." On terminal provider/protocol failure, release the
  frame, stop using the endpoint and fall back to the firmware path.
- Keep suspension for the successful zero-output (no display) case. All other
  failed re-enumeration/allocation present-failure paths must not be re-probed
  on every idle poll. Delete or bypass the repeated
  `compositor_gpu_output_failure_generation`/stage retry behavior.
- A SET_MODE response of `STALE`/`NOT_FOUND`/`INVALID`/`UNSUPPORTED` remains a
  request outcome; a transport failure, malformed reply, or provider `ERROR` is
  terminal. The Settings caller already handles the former without retrying.
- Do not add retries, backoff loops or a larger call timeout. The documented
  6000-tick call timeout and 300-tick control-command timeout remain as they
  are; 12000 is a known-bad experiment, and repeated provider retries are
  explicitly out of bounds.

Tests: a test-only fault injection (compiled out of production) should make the
next command fail. Acceptance must observe the provider terminal marker, the
compositor fallback, continued firmware presentation, and **no further provider
re-enumeration calls** during a bounded observation window. Also check that a
provider reporting zero outputs remains suspended and is not marked failed.

### S5 (P1): Separate v2 "unsupported" from v2 "failed"; finish provider selection

Functions: `compositor_gpu_output_v2_select()`,
`compositor_gpu_output_init()`, `compositor_gpu_output_refresh()`.

- Return a small result classification from v2 selection: selected,
  no-output/hotplug, unsupported (a v1-style provider that did not provide a
  valid v2 reply), and failed (well-formed v2 reply with an error or invalid
  contract). Only "unsupported" may fall back to the v1 QUERY path. A failed v2
  provider must never be downgraded to v1.
- When scanning the up-to-four provider endpoints, remember the first
  zero-output hotplug provider but continue looking for an endpoint with a
  usable output. Use the remembered provider only if no active provider is
  available. Do not turn this into a retry of a failed endpoint.
- Runtime failover to another provider after failure is not required for 2D
  completeness; if wanted, add it as a separate project with explicit state
  handoff. Never implement it as a retry loop.

Tests: stage two provider endpoints in the test profile (the first reporting no
output, the second a normal output) and require the second to be selected; add a
negative case where a v2 failure is not sent down the v1 QUERY path.

### S6 (P1): Make the mode/refresh contract explicit and make mode state consistent

Functions: `gpu_mode_t`, `gpu_mode_add()`, `gpu_edid_timing_add()`,
`gpu_edid_cta_vic_add()`, `gpu_edid_parse_modes()`,
`virtio_read_edid_modes()`, `virtio_set_mode()`, `virtio_refresh_display()`,
`gpu_v2_control_request()`, `virtio_gpu_start()`,
`virtio_reserve_3d_test_buffers()`, `virtio_read_display()`,
`virtio_query_display()`-adjacent v1 reply code.

- Record the v2 provider invariant in code comments and tests: selectable mode
  identity is `(width, height)`; refresh remains zero; one mode per resolution;
  interlaced modes are excluded. Do not parse/populate EDID refresh into v2 as
  if it were selectable.
- If a future v3 adds read-only timing metadata, change the dedup key and
  refresh-change comparison then; do not leave a latent same-geometry bug. As a
  safety invariant now, make `virtio_set_mode()` advance `output_generation` if
  the active mode index/flags change even when the geometry is unchanged, and
  make the refresh path compare the complete mode state.
- Move `virtio_reserve_3d_test_buffers()` before `virtio_read_edid_modes()` in
  `virtio_gpu_start()` so every advertised mode is filtered by the final DMA
  budget. Report `gpu.max_frame_bytes`, not the pre-reservation capacity, from
  the v1 QUERY reply. Ensure scanout selection uses the same final budget.
- Do not silently present a 64-mode limit as the ABI maximum. Either keep it and
  document the provider bound and truncation behavior, or raise it to 256 only
  after removing/moving the `old_modes[GPU_MAX_MODES]` stack copy and adding
  tests. Do not grow freestanding stack use by 3 KiB without checking it.

Tests: host EDID/mode vectors for base DTD, CTA VIC, established/standard
timing, checksum failures, interlaced exclusion, preferred/current flags and
truncation; a budget test that reserves the 3D allowance and then confirms an
advertised mode can actually be selected; a same-resolution mode-index test for
the generation invariant.

### S7 (P1): Close the acceptance and documentation gaps

Existing harnesses to extend (do not run them as part of this audit):
`scripts/build-virtio-gpu-driver.ps1`, `scripts/run-wayland-qemu.ps1`,
`scripts/test-virtio-gpu-aarch64-qemu.ps1`,
`scripts/test-virtio-split-queue-qemu.ps1`, and
`tests/virtio_gpu_hotplug_simulation.h`.

Required additions, in order:

1. **Hotplug lifecycle**: require the S1 markers and a present after
   reconnect/restoration, not only configuration markers.
2. **Mode set**: drive the Settings/Desktop Session SET_DISPLAY_MODE path
   (or a direct trusted test request) with a known two-mode EDID fixture and
   require a new output generation, the new mode index and a presented frame at
   the new geometry. Use a deterministic test fixture; do not assume the QEMU
   device supplies a particular EDID mode list until that is demonstrated.
3. **Provider failure**: extend the existing simulation/test build with fault
   injection from S4 and assert terminal fallback/no re-probe.
4. **Negative ABI cases**: v2 PRESENT with unsupported format, zero sequence,
   nonzero flags, wrong rights, wrong dimensions/stride, stale generation and
   unknown/wrong output reference; check statuses and unchanged scanout.
5. **EDID/mode parser**: a host-side unit test is preferable to a QEMU-only
   test. Extract the pure mode/EDID helpers (or compile them with stubs) so
   malformed, duplicate, interlaced, oversized and budget-limited EDID cases
   are deterministic.
6. **Second architecture**: either extend
   `scripts/test-virtio-gpu-aarch64-qemu.ps1` with the same hotplug/lifecycle
   checks or explicitly record hotplug simulation as x86-64-only evidence.
7. **Pixel evidence**: the current acceptance checks log strings. If the QEMU
   build's QMP screendump exposes the VirtIO-GPU scanout, add a host-side pixel
   comparison; verify that capability first. If it does not, state that the
   test proves command completion rather than displayed pixels. Do not use a
   readback command the device does not support.
8. **Build gates**: keep the x86-64 and AArch64 provider builds (normal and
   `-SimulateHotplug` variants) and both compositor builds compiling with
   `-Werror`. Compile gates do not replace the runtime checks, and this audit
   did not invoke QEMU or rebuild the tree.

Documentation corrections to make after the code slices (not in this audit):

- `docs/graphics.md` currently says the compositor "recreates its frame storage
  on reconnect"; that is false until S1. It also says modes "fit its DMA budget"
  although the list is built before the 3D deduction (S6), and says shutdown
  "confirms Bus Master disable before revoking DMA and MMIO" although
  `gpu_shutdown()` can retain authority and return failure. Its statement that
  QEMU acceptance "covers simulated hotplug and resize" should match the
  strengthened tests. The `x86-64-only` description of the v2 provider is stale:
  `scripts/build-virtio-gpu-driver.ps1` builds it for AArch64 and the AArch64
  acceptance script exists.
- Keep the refresh-rate-unknown statement, but present it as a deliberate
  2D-provider limit, not a temporary parsing gap. Document single output,
  XRGB8888-only and the 64-mode provider bound until P2 decisions change them.
- Do not change the existing 6000-tick timeout documentation or imply that a
  larger timeout is a fix.

### S8 (P2): 2D formats — keep the contract explicit; add a version only if needed

The current contract is XRGB8888 (little-endian B8G8R8X8 host resource), with
present flags required to be zero. That is consistent and should not be
expanded speculatively. Keep negative tests for unsupported formats and
document the single-format limit.

If a concrete compositor requirement needs another format (for example an
alpha-capable format), add it as a new versioned ABI family alongside the
existing v1/v2 wire formats, with a format enumeration message and a
per-present format. The provider must map each advertised format to a host
format it actually supports, and the compositor must have a corresponding scene
packing path. Do not add a format ID, an alpha claim or a flag bit without that
end-to-end path and tests. Hardware cursor planes are not part of this ABI and
remain out of scope.

### S9 (P2): Multi-output — separate workstream, not a minimal slice

The provider currently has one `current_resource_id`, one `frame_region`, one
scanout ID and one mode list; the compositor has one GPU output state, one
frame MemoryObject and one `wl_output` global. Exposing all enabled scanouts
requires all of:

1. A provider-side refactor from single fields to a per-output structure, with
   no ABI behavior change, still reporting one output.
2. Per-output scanout resources/backings, EDID/mode lists, generations, and
   PRESENT routing by output reference. The DMA budget must be partitioned per
   output; the single `frame_region` cannot back two simultaneously visible
   scanouts.
3. Compositor output objects, per-output frame storage/scene composition (the
   current render path composes one scene), and Wayland `wl_output`/`xdg_output`
   state. This is not a small change to `compositor_gpu_output_*`.

Only then add tests with two simulated heads and, if the QEMU configuration
actually supports multiple scanouts, real-device coverage. Do not simply return
`output_count > 1`; without per-output resources and generations that would make
the ABI lie. The existing docs correctly list multi-monitor composition as
unimplemented.

### S10 (P2): Buffer reuse and pipelining — keep synchronous correctness first

The single provider backing/resource and the single compositor frame
MemoryObject are safe under the current contract because every transfer, flush
and scanout selection is fenced and synchronous. The mode-switch path reuses
the same guest backing while the old scanout resource is still selected until
the switch; that relies on the host completing transfers and using its own
resource storage. Document this assumption and do not extend the same backing
to concurrent scanouts.

Double buffering, asynchronous present completion and dirty-rectangle present
would require an ABI that defines completion/fence and damage semantics. v2's
sequence is echoed but carries no asynchronous completion contract. Add those
as a versioned extension with tests for buffer-in-flight lifetime; do not add a
second buffer or flags above the current zero-flags validation as an ad-hoc
change.

## Explicit non-goals and guardrails

- No timeout increase to 12000 ticks and no provider retry/backoff loops. Queue
  faults and transport failures stay terminal; recovery is firmware fallback or
  an explicit, separately designed provider handoff.
- No claims of selectable refresh, interlaced modes, alpha formats, hardware
  cursor, multi-output, physical hotplug validation or native vendor GPU support
  until the corresponding code and evidence exist.
- No changes to the unrelated in-progress Fluent 2 work or to VIRGL2 capset
  work while implementing these slices.
- The existing fenced control queue, read-only PRESENT capability, generation
  checks, ABI v1 compatibility, and firmware-fallback rendering are assets; do
  not replace them with a weaker async or retry design.
