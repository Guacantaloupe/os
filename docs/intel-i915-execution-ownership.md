# Intel i915 execution ownership gate

## Result

No RCS0 batch self-test is implemented or submitted. A read-only
`SYS_I915_GUC_PLAN` now revalidates the exact staged firmware/CSS profile and
reports WOPCM/GGTT geometry plus the missing execution prerequisites. It does
not grant a GT lease, bind PTEs, or prove that the active display is safe to
interrupt; all hardware-action flags stay zero. This is planning evidence,
not native GPU capability.

The separate opt-in [ADLP GuC read-only DMA staging](intel-guc-dma-staging.md)
service now proves a sealed device-read-only IOMMU lease for the exact
CSS+uKernel bytes with `SYS_DEVICE_DMA_VERIFY`. The kernel GuC plan also
revalidates that exact live mapping from the Device ledger and reports its
IOVA, clearing the missing-IOMMU-IOVA blocker. That IOVA is not a
GGTT/WOPCM binding and does not pass this ownership gate. The plan now makes
three additional gaps explicit: live WOPCM lock/layout state has not been
read, no owned GuC reset path exists, and no GuC interrupt/communication path
exists. Its `WOPCM_VALID` bit means only that the pinned GuC image fits the
assumed software partition; it does not describe the hardware registers.

`kernel/src/drivers/intel_i915_ggtt.c` has a bounded software allocator and
Gen8/ADLP PTE planner. A separate `SYS_I915_GUC_GGTT_SCAN_RESERVE` query now
reads the live GGTT for the exact `8086:A7A8` profile and records one
software-only reservation for the sealed 84-page stage. It accepts only the
upstream fixed 16 MiB GTTMMADR BAR with GSM at BAR0+8 MiB, reads at most 4096
PTEs (a 16 MiB GGTT aperture window) through a supervisor-only mapping,
and returns only a contiguous all-zero range's GGTT offset and reservation
cookie. The window starts at the 2 MiB WOPCM bias, stops before `GUC_GGTT_TOP`
and the final aperture guard page, and the query refuses MSI-X overlap or an
existing writable MMIO mapping/alias. The scan itself does not clear, write, or
invalidate any PTE. The per-device ledger is bound to that exact live DMA lease;
any stage unmap/revoke, capability teardown, or quarantine retains it while an
owned PTE or in-flight operation exists, and the kernel blocks later
user-writable MMIO mappings while it exists.

A separate capability-gated syscall can now install and remove only those
reserved 84 PTEs after revalidating the exact lease, cookie, firmware hash/CSS,
geometry, MSE-on/BME-off, and bounds. It writes the Gen12 GuC TLB invalidation
register under GT forcewake and verifies zeroed entries on removal. A failed
install leaves a per-entry write ledger; removal zeroes only entries proven to
belong to that same sealed lease/cookie and retains ownership for a retry rather
than overwriting a foreign PTE. This is not
an upload writer and does not establish GT/display ownership or drain cached
display translations. The IOMMU IOVA remains the page backing address for the
PTEs, not the GGTT source address to write into `DMA_ADDR_0`. Upstream i915
binds firmware pages into GGTT, then programs the GuC DMA source with that GGTT
offset and the destination as WOPCM. GuC upload/start, reset, WOPCM hardware
state, and interrupt paths remain absent.

The geometry and observation rules follow upstream i915's
[`intel_ggtt.c`](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/intel_ggtt.c)
(`gen6_gttmmadr_size`, `gen6_gttadr_offset`, `ggtt_probe_common`,
`gen8_ggtt_pte_encode`, `gen8_ggtt_read_entry`, and `init_ggtt`) and the
[`intel_guc.h`](https://github.com/intel-gpu/kernel/blob/main/drivers/gpu/drm/i915/gt/uc/intel_guc.h)
`GUC_GGTT_TOP` limit. `init_ggtt` preserves preallocated mappings and leaves
the aperture's last page as a guard, which is why this query treats only exact
zero PTEs inside the bounded candidate window as unoccupied.

Before any load, the kernel must observe whether `GUC_WOPCM_SIZE` and
`DMA_GUC_WOPCM_OFFSET` are already locked/valid; upstream preserves and checks
an existing layout, otherwise computes and verifies the partition. Upstream
also resets GuC and its interrupt state before loading. Boot completion is
polled from `GUC_STATUS` (the cited loader explicitly avoids an interrupt for
that wait), while post-boot GuC communication still needs an owned interrupt
route and handler. The current OS has none of the WOPCM observation/programming,
reset, or GuC interrupt/communication pieces. These require the display/GT
handoff first; no safe hardware-write slice is available before it.

The existing opt-in `intel_i915_gt_service` remains unchanged. It reads the
RCS0 `RING_INSTDONE` status register and writes the documented forcewake request
field to obtain that read. It does not submit batches, create GPU contexts, map
GPU memory, or perform modesetting. It is not a rendering driver.

## What the kernel currently enforces

- A live PCI Device capability holds an exclusive lease on a PCI function. The
  lease prevents another driver group from taking the same BDF, and capability
  creation clears inherited Bus Master and disables function interrupts.
- A `CAP_DMA` Device grant is rejected unless the requester path passes the
  current isolation check and a private IOMMU domain can be created. Bus Master
  cannot be enabled until the domain exists and at least one DMA mapping is
  live. Mapping changes temporarily stop Bus Master.
- These checks protect the PCI requester and mapped memory. They do not prove
  exclusive ownership of a GPU engine, GPU context, or display pipe, and they
  do not revoke the boot display.

## Display ownership is the blocker

The boot display is initialized from Limine's firmware framebuffer response.
The descriptor provides a pixel address and format, but no PCI BDF or Intel
display-engine ownership token. The kernel wraps the framebuffer in a
MemoryObject, and the Wayland compositor is authorized to map and write it
through Linux display syscalls. The kernel now has a reverse mapping registry
and a kernel quiesce operation that can revoke mappings created through the
registered Linux and native mapping APIs. It still has no global display owner,
handoff API, or GPU lease wired to this operation. Its GPU output path passes
provider endpoints and frame brokers to the compositor; if provider setup is
unavailable or rolls back, the compositor keeps using the firmware framebuffer.
That path is not a handoff proving that firmware scanout has stopped or that
the Intel display engine is no longer using device state.

The tracked mapping revoke slice is now implemented for mappings created by
Linux `DISPLAY_MAP`, native thread `SYS_MEMOBJ_MAP`, and native addrspace map
APIs. Mapping records are linked from the framebuffer MemoryObject under
`sched_lock`, which also serializes capability revoke/transfer and page-table
teardown. Linux display map state is updated atomically because global revoke
does not take a process lock.

A generation-bound quiesce now closes the known writer helpers and map
admission. `framebuffer_quiesce_status()` is only a writer-count query;
task-context `framebuffer_complete_quiesce()` must also succeed to revoke each
registered mapping and complete the existing VMM TLB shootdown. Partial revoke
failure leaves both writer and map admission closed. `framebuffer_resume()`
requires that successful completion generation and a drained registry. This
revokes mappings made through the known OS APIs, but it does not police kernel
code that writes through a raw `surface.pixels` pointer, change the boot mode,
stop firmware scanout, or transfer ownership of a display engine. No GPU lease
calls this API today.

Thus the kernel can now establish that its known CPU mapping and writer paths
are quiesced, but that result alone does not prove that the firmware-owned
display engine stopped using device state or that an Intel driver may safely
submit commands.

The PCI lease therefore cannot by itself authorize command submission. Even a
fixed scratch-only batch could hang RCS0; recovering from that hang may require
a reset that could affect the still-active display. DMA isolation alone does
not make that reset or engine transition safe.

## Upstream i915 prerequisites for an RCS0 batch

The upstream i915 documentation describes command execution as a coordinated
memory-management and engine-submission path, not as writing a batch address
to a ring register. It states that newer GPUs use a per-context PPGTT and that
the kernel driver manages GPU address translations, object residency, and
address relocation before submission. An OS IOMMU mapping protects the PCI
requester from unrelated host memory, but it does not create those GPU-visible
GGTT/PPGTT mappings or a valid engine context. See the upstream
[i915 memory-management and execution documentation](https://github.com/torvalds/linux/blob/master/Documentation/gpu/i915.rst)
and [GGTT implementation](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_ggtt.c).

For the selected `8086:A7A8` profile, upstream i915 classifies Raptor Lake-P
with Alder Lake-P platform data. Its Gen12 default uC policy enables GuC
submission outside the explicitly excluded platform cases. The initialization
path fetches and loads GuC firmware, configures WOPCM and communication, and
enables submission; the submission backend then manages engine contexts and
requests. A fixed `MI_NOOP`/`MI_BATCH_BUFFER_END` test still requires an
initialized RCS0 context, GPU address mappings for its ring and batch, and the
platform's supported submission backend. Relevant upstream references are
[i915 platform data](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/i915_pci.c),
[GuC initialization policy and lifecycle](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_uc.c),
[logical ring contexts](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_lrc.c),
and [GuC submission](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/uc/intel_guc_submission.c).

Completion and recovery also need an engine-aware lifecycle. Upstream reset
preparation stops submission and prepares the engines, then resets and
reinitializes GT/uC state and restores GGTT-related state. This OS has no such
Intel submission scheduler, context teardown, fence tracking, or reset/recovery
path. See upstream [i915 reset handling](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_reset.c)
and [engine submission](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_execlists_submission.c).

**No-submit gate:** Do not submit any Intel GPU command, enable PCI Bus Master
for i915 execution, program ring/context/GGTT state, or reset `8086:A7A8` until
the kernel has both (a) implemented and verified the upstream-required GPU
address-space, context, submission, completion, and recovery primitives, and
(b) verified the generation-bound display/device handoff and engine lease
described below. The current read-only forcewake/status service does not pass
this gate. This restriction preserves the existing display handoff gate; an
IOMMU lease or a fixed batch alone is not an exception.

## Required bootloader display handoff

The current Limine framebuffer response has no PCI BDF, display-engine
identity, ownership state, or generation token. The kernel reverse mapping
registry covers known CPU page mappings; it is not a display-owner registry and
does not identify the controller or scanout state. Without changing the
bootloader handoff and the OS display lifecycle, ownership cannot be proven
from the current framebuffer address alone.

A future handoff record needs at least:

- A monotonically changing handoff generation and a state such as
  `FIRMWARE_SCANOUT`, `QUIESCED`, or `OS_OWNED`.
- The display controller PCI identity and BDF, plus BAR identity/ranges that
  the kernel rechecks against its own PCI enumeration.
- The framebuffer physical range, format, mode, EDID identity, and its
  association with that display controller.
- Evidence that the bootloader stopped modifying the framebuffer and either
  disabled all display planes/pipes or explicitly transferred their active
  state. If it cannot relinquish scanout, it must report `FIRMWARE_SCANOUT`;
  the kernel must then deny GPU execution leases.

## Required kernel revoke-and-quiesce sequence

Before granting execution ownership, the kernel must call the existing
generation-bound quiesce and require successful completion, then verify a
bootloader-provided device/display handoff. The quiesce only covers registered
CPU mappings and known writer entry points; it does not stop firmware scanout.
Only after the device/display handoff is verified may the kernel grant an
engine-specific execution lease. Old framebuffer memory cannot be reused until
the generation is invalidated and all mappings and in-flight accesses have
drained. Reset remains prohibited while the display is not in a kernel-owned
state.

## Required kernel-enforced boundary

Before any native Intel execution service can start, the kernel needs a
generation-bound GPU execution lease for the exact PCI function and engine.
That lease must be separate from a normal PCI Device capability and granted
only after all of these conditions are proven:

1. The driver manager has the exclusive PCI function lease and a default-deny
   IOMMU domain attached to the requester.
2. Every ring, context, batch, and scratch allocation is backed by a kernel
   MemoryObject and explicitly mapped in that domain with minimal permissions.
   Bus Master remains disabled until those maps and invalidations complete.
3. A kernel-owned display state machine confirms the framebuffer owner has
   stopped presenting, all direct framebuffer mappings/capabilities have been
   revoked or quiesced, and the active display engine is either safely handed
   to the driver or proven independent of the execution operation.
4. The lease binds one engine (initially RCS0), one fixed kernel-authored test
   batch, one bounded completion/fence, and one timeout/recovery policy. It
   cannot authorize arbitrary user-provided command buffers or general MMIO.
5. Revocation first blocks new submissions, stops Bus Master, drains/unmaps DMA,
   waits for device quiescence, and only then releases the lease. A reset is
   prohibited while the kernel display state is not safely owned.

The proposed interface is a kernel object/capability, not a user-space boolean:

```text
GPU_EXEC_LEASE_ACQUIRE(device_cap, engine=RCS0, purpose=FIXED_SELFTEST)
    -> lease_cap only if PCI + IOMMU + display/engine ownership checks pass
GPU_EXEC_SELFTEST(lease_cap, test_id=FIXED_NOP_AND_SCRATCH)
    -> bounded status/fence result; no caller-supplied batch address
GPU_EXEC_LEASE_REVOKE(lease_cap)
    -> quiesce, DMA drain, and generation invalidation before release
```

The acquire operation must fail closed when the display owner cannot attest a
safe handoff. Its generation prevents stale capabilities from authorizing work
after device removal, owner teardown, failed quiescence, or recovery.

## Evidence in the current tree

- `kernel/src/display/framebuffer.c`: `framebuffer_init()` wraps the Limine
  framebuffer without changing display mode; `framebuffer_get_memobj()` exposes
  that kernel-owned backing object.
- `kernel/src/main.c`: Wayland startup enables GPU-output providers only when
  providers are registered; failure retains the firmware framebuffer. The
  compositor receives provider endpoints and frame brokers, not a GPU execution
  lease. `thread_set_linux_display_access()` grants the compositor access to the
  current framebuffer path.
- `kernel/src/syscall/syscall.c`: `OS_LINUX_SYS_DISPLAY_MAP` maps the current
  framebuffer into an authorized Linux process; `DISPLAY_UNMAP` removes that
  process's mapping. `framebuffer_complete_quiesce()` uses the MemoryObject
  reverse list to revoke all mappings created through the registered kernel
  APIs, including Linux process mappings.
- `kernel/src/obj/device.c`: PCI lease and DMA authorization live here.
  `device_install_pci_cap()` clears inherited Bus Master and interrupts;
  `device_set_bus_master()` requires a live domain and at least one mapping.
  Neither function tracks display ownership or GPU-engine ownership.
- `kernel/user/intel_i915_gt_service.c` and
  `docs/intel-i915-gt-service.md`: existing RCS0 forcewake/status operation;
  no ring submission or rendering.

## Next implementation gate

Extend the bootloader handoff with a display owner/generation contract that
identifies which PCI device the Limine framebuffer belongs to and safely
transfers or proves independent its scanout state. Then add an engine lease
that composes PCI exclusivity, IOMMU mappings, fixed batch validation, bounded
completion, and recovery rules. The framebuffer quiesce slice is only a CPU
mapping prerequisite; until the firmware/display handoff and engine lease are
implemented and verified, do not submit GPU batches, enable Bus Master for
i915 execution, or claim native Intel rendering support.
