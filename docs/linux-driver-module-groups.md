# Linux driver module groups

> **Status: disabled and unsupported.** Group packaging, group runner
> execution, and boot-image acceptance of `.kog` artifacts currently fail
> closed. The material below describes a previous design and the work required
> for a future implementation; it is not an enabled compatibility claim. Do not
> stage a `.kog` bundle, and do not claim NVIDIA (or any other multi-module)
> compatibility with these semantics.

The single `.ko` Linux compatibility path is unchanged: one module executes in
one guest instance with one guest address space, and the existing exact
profile/CRC/GPL/namespace checks and DBT W^X protections still apply.

## Why groups are disabled

- Each member is given its own `external_guest_memory` region and therefore its
  own guest address space. Linux kernel modules, however, share one address
  space. `group_export_dispatch` forwards raw pointer/struct arguments and
  return values between those instances without translation, so pointers,
  strings, linked structures, and heap objects are invalid as soon as they
  cross a member boundary.
- `driver_compat_linux_runner_context_t` is a single context shared by all
  members. Its PCI, MMIO, DMA, IRQ, workqueue, lock, page, and firmware state is
  keyed by guest addresses or has single-owner fields, but it has no
  member/instance ownership. Identical guest offsets in two members alias each
  other, and teardown cannot attribute or revoke state to the correct member.
- Private heaps cannot share objects. The experimental cooperative heap below
  covers basic allocations only. Cross-member page/SG accounting and
  ownership-scoped cleanup for non-root members remain unavailable.
- Export filtering, exact symbol CRC/GPL/namespace checks, function-only
  exports, and bounded callback fuel are necessary but not sufficient without
  the shared VM and accounting above.

Until those semantics exist and are validated against real modules, the
packagers reject `--group-profile`/`--group-bundle-output`, the image builder
rejects `.kog` and group staging metadata, and the group API fails closed. The
existing single-`.ko` path remains available.

## Cooperative heap prototype

The DBT exposes a bounded, caller-backed data arena that can be mapped at the
same guest address into up to four instances. The trusted runner sets each
member's allocation quota. Allocation metadata stays outside guest memory,
and freeing an exact allocation clears its contents and returns its quota to
the allocating member. Any attached member may free an allocation. Detaching
requires the arena to be empty.

The optional Linux runner context routes `kmalloc`, `kmalloc_trace`,
`kmalloc_array` and `kfree` through this arena when configured. Other
allocation paths, module data, stacks, callbacks, and device resources still
use their existing ownership rules. The arena maps the entire data range to
each member, so it is suitable only for members in one trust domain. It does
not provide per-allocation memory protection.

Host tests cover cross-instance pointer identity, clearing, quota exhaustion,
invalid frees, and concurrent allocation. The module-group runner and
packaging remain disabled until the other requirements below are met.

## Exact profile and bundle (future design)

The reserved future profile schema is `os-linux-module-group-v1`:

```json
{
  "schema": "os-linux-module-group-v1",
  "group_id": "0x4e5647524f555031",
  "modules": [
    {"role": "nvidia", "file": "nvidia.ko",
     "image_max": 25165824, "version": "620.85.02"},
    {"role": "nvidia-modeset", "file": "nvidia-modeset.ko",
     "image_max": 4194304, "version": "620.85.02"},
    {"role": "nvidia-drm", "file": "nvidia-drm.ko",
     "image_max": 1048576, "version": ""}
  ],
  "exports": [
    {"name": "nvidia_register_gpu", "provider": 0,
     "crc": "0x1234abcd", "gpl_only": false, "namespace": ""}
  ]
}
```

`modules` is ordered from dependency root to leaf and is limited to four
entries. Version strings are compared byte-for-byte with the module's
`.modinfo version=` value; an empty string means the module must have no
version record. `exports` lists every function that a later member may import
from an earlier member. Each name must resolve to exactly one defined global
function in the provider module, and its CRC must match the dependent module's
`__versions` record. Names are never inferred from all global symbols.

A future packager would concatenate the exact module bytes in profile order,
align each member to 16 bytes, and bind the whole bundle with SHA-256 through
the `driver-module:<id>:<sha256>` boot tag. The generated runner profile would
carry per-module offsets, sizes, image capacities, and versions. The generated
`generated_linux_driver_group.h` would be compiled into the runner; no runtime
profile file could retarget a module. This packaging path is currently
rejected, as is the generated runner.

## Import and lifecycle rules (future design, not active)

- A module import resolves in this order: an exact earlier group export, then a
  kernel shim allowed by the existing `Module.symvers`/allowlist/GPL/namespace
  policy. A name that exists in both tables is rejected as ambiguous.
- Group exports are function-only hostcall thunks. The handler runs the target
  module as a nested serialized guest callback. Recursive entry into a module
  that is already servicing a hostcall, exceeded fuel, or an elapsed deadline
  fails closed. Unsupported DRM or NVIDIA APIs are not synthesized.
- Secondary group members may use only the pure CPU/guest-memory shim subset
  (memory, strings, printk, locks, SG/page helpers). PCI, MMIO, IRQ, DMA,
  firmware, workqueue, and custom profile exports remain owned by module index
  0. This is deliberate: the current runner has one shared resource context,
  and reverse teardown revokes that context once against the root instance.
- Init runs in profile order. On load or init failure, later uninitialized
  members are destroyed, successfully initialized members run their exit hooks
  in reverse order, and the shared runner resources are revoked in reverse
  acquisition order before the process exits. Normal manager stop runs every
  exit hook in reverse order before resource cleanup.
- Each member gets a private guest storage range and one shared bounded
  code/data scratch range from an explicit Memory Broker. The runner rejects a
  group whose combined pages exceed the current 32,768-page system budget.

## Packaging (disabled)

There is no supported group packaging command. `package-linux-driver-compat.py`
and `package-nvidia-linux-driver.py` reject `--group-profile` (and the former
rejects `--group-bundle-output`) with an explicit error. The direct
`linux_module_group_profile.py` helper also fails closed before emitting a
bundle or header, and the x86-64 image builder rejects `.kog` images and
`module_group` staging metadata. The profile schema is retained only as a
reserved specification: [`config/nvidia-linux-module-group.schema.json`](../config/nvidia-linux-module-group.schema.json).

Use the existing single-`.ko` packaging path instead. A real NVIDIA group
remains blocked until its cross-module exports are enumerated, a shared guest
VM and pointer-translation contract exists, per-member ownership/accounting is
implemented, and the whole path is validated on real modules and hardware. No
NVIDIA multi-module compatibility is claimed.

## Remaining concrete work

1. Build a shared guest VM/address space: map all member code/data/heap/stack
   into one `driver_compat_x64_instance_t`-compatible address space (or a
   shared memory object) with globally unique relocated bases, shared heap and
   aliases, and one consistent instruction-boundary map.
2. Replace `group_export_dispatch`'s raw argument forwarding with a defined
   cross-module calling convention. Either guarantee all members share the
   same guest addresses or add validated pointer/struct translation and
   lifetime rules. Return values, callbacks, and asynchronous work must follow
   the same contract.
3. Scope every `driver_compat_linux_runner_context_t` table to a member or
   group owner: PCI/MMIO/DMA/IRQ/firmware/workqueue entries, mutex/spinlock/
   rwlock state, page/SG allocations, and `active_binding`/IRQ-enable state.
   Teardown must revoke each member's state in reverse acquisition order.
4. Implement group-wide guest-memory accounting (per-member and aggregate
   budgets, shared heap ownership, page/SG/DMA quotas) without weakening the
   existing Memory Broker capability checks or DBT W^X.
5. Preserve and extend the exact symbol CRC/GPL/namespace checks, function-only
   export validation, fuel/deadline bounds, and capability isolation; add
   negative tests for cross-member pointer misuse and ownership collisions.
6. Re-enable packaging and image staging only after the above is implemented
   and validated. The current compile-time guard, runtime `prepare` failure,
   shim group-binding rejection, and builder `.kog` rejection must not be
   bypassed before then.
