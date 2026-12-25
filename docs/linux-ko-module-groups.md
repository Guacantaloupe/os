# Linux `.ko` module groups: status and implementation boundary

See [Linux `.ko` support contract and feasibility](targets/linux-ko-support-contract.md)
for the audited support boundary, the Ring 3 DBT execution model, stock-module
evidence status, and the 2026-12-25 header-built `.ko` vertical slice.

## Current status

The group loader is deliberately disabled. `driver_compat_linux_group_prepare()`
returns `-1` before reading inputs or mutating the runner binding, and
`DRIVER_COMPAT_LINUX_GROUP_SUPPORTED` is `0`. The code below that return is a
retired implementation sketch; it must not be treated as usable support.

The existing sketch already has bounded bundle/profile validation, ordered
module loading and initialization, reverse-order exit/cleanup, exported-symbol
metadata, symbol-type checks, and version checks. The normal `.ko` loader also
has the strict per-profile `vermagic`, symbol CRC, namespace, GPL-only import,
and unknown-import rejection checks. Those checks are useful building blocks,
but they do not make the group implementation safe.

The ELF loader now has an opt-in linking path for a common guest address
space. It rebases code and data, resolves imports to checked guest addresses
through a caller-supplied policy resolver, and assigns separate per-CPU slots.
Per-CPU exports are rejected in this mode. `driver_compat_linux_shared_image_build()`
combines up to four linked images into a bounded DBT image with separate
RX, read-only and RW regions, a common kernel per-CPU template, and a unified
hostcall table. The caller supplies the per-CPU base and must enforce symbol
policy and module placement. The builder checks per-CPU alignment and overlap.

`scripts/test-linux-shared-image-link.ps1` assembles two ELF modules and
executes them in one DBT instance. It covers cross-module calls, data pointers,
per-CPU slots, hostcall routing, write protection and rejected layouts. This
builder is currently exercised by host tests. It is not connected to the
production group runner and does not provide resource ownership or teardown.

The DBT now has a bounded shared-data alias API for a trusted runner backing.
It translates guest loads/stores and host copy operations through that backing,
checks permissions and address-span overflow, and refuses mappings that overlap
the instance or its private guest memory. This is only a per-instance primitive:
the group loader does not install it, create a common address-space allocator,
or provide shared code/data/heap/per-CPU layouts, and group loading remains
disabled. Shared aliases can occupy an unused low canonical guest range above
the instance's private image so a bounded `R_X86_64_PC32` relocation can reach
them; the alias is rejected if it overlaps private memory, MMIO, DMA, or another
alias. The interpreter serializes shared-alias reads, writes, host copies, and
`LOCK`/`XCHG` instructions and `CMPXCHG16B` within one runner process. Register-indexed bit
operations validate the resolved word address. Direct host access to the backing
requires quiescence, and operations on each DBT instance must be serialized.
`CMPXCHG16B` requires an aligned, fully readable and writable 16-byte span.
Host tests exercise concurrent `LOCK XADD` and `LOCK CMPXCHG16B` from two
instances, mismatch results and invalid targets. This primitive does not
provide a shared VM.

Linux DMA allocation records now carry the owning DBT image generation.
Lookup, synchronization, release, and shutdown check that generation.
Shutdown rejects mixed ownership before changing bus-master state. The
device-wide bus-master controls and TX pool remain single-owner resources,
so this check does not enable group loading.

Workqueue, work-item and timer records also carry the owning DBT image
generation. Queue lookup, cancellation, callback dispatch and completion
validate ownership. The timer-list head remains in one guest's private heap,
so the timer runtime rejects a different image until the owning image releases
it after all work and timers have stopped. The orderly runner shutdown releases
that head. These checks do not provide a shared Linux workqueue or timer
implementation for module groups.

Run `python scripts/linux_module_group_profile.py PROFILE.json --audit-only`
to inspect group dependencies without creating a bundle. The report includes
provider-first order and external imports. An invalid profile order exits with
status 2. Cycles, incompatible symbol types, GPL restrictions, missing
namespaces, and mismatched version CRCs fail the audit. Kernel imports still
require the exact-kernel symbol audit. Packaging remains disabled.

The ELF loader now reserves
`DRIVER_COMPAT_ELF64_KERNEL_DATA_SHARED_ADDRESS` as an opt-in resolver result:
an exact group resolver can provide a low guest address for an imported or
provider-local `STT_OBJECT`, and `R_X86_64_64` may target that shared address.
The Linux shim resolver does not yet return this sentinel, and the group binding
remains rejected, so this relocation path is not active support.

The disabled group profile ABI has been extended to describe explicit function
or data-object exports. Data entries carry the provider, exact object size,
power-of-two alignment, shared-window offset, and read-only or read/write
permissions. The dormant prepare path reserves the bounded shared backing,
maps each declared object at one guest address in every loaded member, and
copies the provider's initialized bytes before any init hook. This does not
solve pointers embedded inside exported objects, shared heaps, cross-member
callbacks that carry private pointers, or runner resource ownership; none of
this path is enabled while group prepare and packaging fail closed.

## Why the old group design cannot be enabled

1. **The production group runner lacks a common address space.** Each member has a separate DBT
   instance and external guest-memory backing. The group export bridge forwards
   the provider's raw register arguments to another member. Any pointer or
   aggregate referring to caller memory is therefore interpreted in the wrong
   backing region. Linux modules in one kernel share addresses, so translating
   only the top-level pointer is not enough: nested pointers, callbacks,
   embedded list links, and stored pointers must keep their identity too.
2. **The runner state has a single-owner model.** `driver_compat_linux_runner_context_t`
   tracks PCI, MMIO, DMA, IRQ, work, locks, and pages by guest address and has
   singleton ownership fields. Many resource records still lack member
   ownership at teardown, and independent guests can reuse addresses.
3. **The runtime memory broker is not yet a shared virtual-memory implementation.**
   Group-created memory segments alone do not make each module's code, data,
   heap, percpu region, stacks, and pointers coexist in one checked guest
   address space. The current generic guest range checks and hostcall boundary
   must recognize all member ranges while preserving per-member W^X and
   accounting.
4. **The dormant group bridge accepts only function exports.** The dormant resolver accepts
   `STT_FUNC` exports. Real module dependency graphs can export data symbols;
   such symbols need relocation to the provider's shared guest address, not a
   callable hostcall thunk.
5. **Dependency order is trusted profile order.** The profile does not encode
   or validate a dependency graph from module imports. A safe loader must prove
   every provider exists and is loaded before a consumer is relocated, reject
   cycles/unresolved symbols, and ensure profile CRC/namespace/GPL metadata
   matches the exact kernel build artifacts.
6. **Failure rollback must cover started code and resources.** A failed init
   may leave work, IRQs, DMA, PCI bus mastering, MMIO leases, or callbacks
   pending. Reverse exit hooks and freeing module memory are insufficient until
   the shared runner tracks every resource by `(group, member)` and quiesces
   asynchronous activity before revoking shared memory.

## Safe implementation sequence

1. Keep group loading disabled while integrating the DBT shared-data alias into
   a group-wide checked guest VM, with one allocator and stable addresses for
   every member's code/data/heap/per-CPU regions. The current alias API alone
   does not provide that VM; continue rejecting host pointers/MMIO as guest
   pointers.
2. Add member ownership IDs to every runner resource record and require the
   owner on allocation, callback dispatch, cleanup, and forced teardown.
3. Extend relocation metadata so function imports can target checked guest
   entry points and data imports can target checked shared guest ranges. A
   first data-symbol slice must redirect both provider-local references and
   importer undefined references to one profile-declared shared address; merely
   mapping the alias after load leaves provider relocations pointing at its
   private data image. Keep strict exact-profile symbol CRC, namespace,
   license-policy, and export-type checks for both paths.
4. Derive or verify dependency edges from the modules' unresolved imports and
   the profile's provider table. Topologically order modules; reject cycles,
   duplicate providers, ambiguous symbols, and mismatched metadata before
   allocating executable guest state.
5. Make preparation transactional: stage all relocations as non-executable,
   publish the group only after every member verifies, then initialize in
   dependency order. On failure, stop initialized members in reverse order,
   quiesce callbacks/work/IRQs, disable bus mastering, revoke DMA/MMIO grants,
   erase guest memory, and release capabilities. If quiescence or revocation
   fails, keep the group failed and retain the backing needed to prevent
   use-after-free.
6. Re-enable the feature only after host tests cover malformed/cyclic graphs,
   cross-member pointer identity, data and function relocations, failed init
   rollback, resource ownership, and concurrent callback teardown, followed by
   QEMU validation with a real multi-module hardware driver bundle.

## Acceptance boundary

The shared-image linker and builder establish a tested address-space slice.
The production runner still needs a shared heap and runtime resource ownership,
callback dispatch, and teardown. Until those exist, the
correct behavior is to reject module groups and claim support only for the
single-module/profile combinations that have been verified end to end.
