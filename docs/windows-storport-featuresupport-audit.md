# Storport `FeatureSupport` audit for Windows 10.0.26100.9974

## Scope and result

This audit compares the local `stornvme.sys` registration with the matching
local `storport.sys`. The OS runner still rejects the registration when it
contains feature bits outside the currently modeled mask. The matching
Storport entry path does not apply an all-bits validation mask. A full-image
scan confirms active consumers for both high bits: bit 30 controls NVMe
teardown, while signed comparisons on bit 31 gate SRB/MFND-related startup and
capability paths. Their contracts are not implemented by the runner; keep it
fail-closed until those behaviors are modeled and validated.

## Exact local images

| Image | File version | SHA-256 |
| --- | --- | --- |
| `C:\Windows\System32\drivers\storport.sys` | `10.0.26100.9974` | `e2b75b0355469eaca00dffeb049d3da6b4f3cb067d4fa023e58dc96337ffea5c` |
| `C:\Windows\System32\drivers\stornvme.sys` | `10.0.26100.9974` | `0c93c92a08e1b4f3936643fc35204fe5dbe7a6b5d469bef27773cb6ff1e9be3d` |

The StorNVMe `DriverEntry` callsite at RVA `0x12CAC` ORs `0xC003B1B8` into
`HW_INITIALIZATION_DATA.FeatureSupport`. The base of the structure is
`rbp-0x79`; the write at `[rbp+0x3f]` is therefore exactly field offset
`+0xB8`. Its initialized structure size is `0xD0`.

## Matching Storport observations

The local export table resolves `StorPortInitialize` to RVA `0x73760`.
Disassembly of the entry path shows:

- It accepts structure sizes `0x88`, `0xB0`, and `0xD0`.
- For the `0xD0` layout it reads `FeatureSupport` at `+0xB8`.
- It directly branches on selected documented features: bit 0, bit 14
  (`0x4000`), bit 15 (`0x8000`), and bit 18 (`0x40000`). The bit-18 check is
  reached only for size `0xD0`; bit 14 requires the extended-SRB flag.
- It does not mask the feature word against `0x0003FFFF` or reject bits 30/31
  in the inspected `StorPortInitialize` path.
- A helper at RVA `0x18A618` allocates a `0xE0`-byte object, copies the
  `0xD0`-byte initialization structure into it, and tests only
  `FeatureSupport & 0x40004000` in the inspected code before setting an
  internal adapter flag.
- A full-image scan finds 37 direct bit-30 tests against the copied
  `FeatureSupport` field, including RVAs `0xC5792` and `0xD22B6`. The matching
  public PDB names the function at RVA `0xD2230` as `DeleteNvmeAdapter`; the
  bit-30 test at `0xD22B6` gates cleanup that begins from adapter offset
  `0x470`. The helper at RVA `0xE8604`, named
  `NvmeAdapterDeleteNvmeController`, follows the list and invokes extended
  command cleanup helpers under a lock. The flag therefore controls a real
  NVMe teardown path; the stripped PDB does not establish the exact outer
  list type or public feature name.
- The scan finds no literal `test FeatureSupport, 0x80000000` operation and no
  combined `0xC0000000` mask, but this does not mean bit 31 is unused.
  Storport reads the sign of the 32-bit field with signed comparisons:
  - At RVA `0x194FD4`, PDB symbol `StorGetMFNDCapabilities` compares the
    copied `FeatureSupport` DWORD at `+0xB8` against zero and branches on
    signed nonnegative. A set bit 31 enters the branch. It then reads
    `SrbTypeFlags` at `+0xBC` and requires bit 1
    (`STORAGE_REQUEST_BLOCK`); if absent it returns
    `STATUS_NOT_SUPPORTED`. If present, it allocates a `0x80`-byte request
    object and enters the MFND capability path. `NvmeAdapterConnectController`
    repeats the signed check at RVA `0x197B0C` before related request setup.
  - Adapter startup at RVA `0x63E27` also compares `FeatureSupport` as a
    signed value and takes an additional initialization path when bit 31 is
    set. It separately checks `STORAGE_REQUEST_BLOCK` before calling its
    SRB-related helper.
  - `RaidAdapterQueryDeviceRelationsIrp` at RVA `0x35308` performs another
    signed comparison against the same copied `FeatureSupport` field. The
    sign controls whether the ordinary rescan/build-relations path runs; this
    means bit 31 also changes device-enumeration behavior.

  These indirect sign-bit tests are missed by scans for the literal mask.
  They prove bit 31 selects SRB/MFND-related behavior, but the public headers
  do not name this private high-bit feature and the full callback/request
  state needed to emulate it has not been established. A successful
  `StorPortInitialize` return alone would not prove those paths work.

Microsoft's public `HW_INITIALIZATION_DATA` documentation lists feature flags
through bit 17. The two high bits in `0xC003B1B8` are not named by that public
list. The Storport code preserves the full word. Bit 30 is read by later code,
so ignoring it would change behavior. Bit 31's public name remains unknown;
its sign-bit consumers identify SRB/MFND and device-enumeration behavior, but
the full contract remains unmodeled. It also remains rejected until that
behavior is modeled and tested.

## Reproduction

On a matching Windows installation:

```powershell
(Get-Item C:\Windows\System32\drivers\storport.sys).VersionInfo.FileVersion
Get-FileHash C:\Windows\System32\drivers\storport.sys -Algorithm SHA256
objdump -p C:\Windows\System32\drivers\storport.sys
objdump -d --start-address=0x140073760 --stop-address=0x140073db0 C:\Windows\System32\drivers\storport.sys
objdump -d --start-address=0x14018a618 --stop-address=0x14018a6ae C:\Windows\System32\drivers\storport.sys
objdump -d --start-address=0x140012c80 --stop-address=0x140012d20 C:\Windows\System32\drivers\stornvme.sys
```

The QEMU runner evidence is in
`build/windows-stornvme-qemu/qemu-20261208-123128.log`: DriverEntry runs, then
`StorPortInitialize` returns `STATUS_INVALID_PARAMETER`; the runner's
field-specific diagnostic reports unsupported feature bits with value
`0xC003B1B8`.

The latest saved QEMU run confirms the boundary precisely: the native guest
reaches `DriverEntry`, calls the shimmed `StorPortInitialize`, and is rejected
with registration failure reason 3 (`FeatureSupport` outside the implemented
mask). The captured registration reports `FeatureSupport=0xC003B1B8` and
`SrbTypeFlags=2` (Storage Request Block); no successful registration, adapter
extension publication, `HwFindAdapter`, `HwInitialize`, PnP start, MFND request,
device-relations query, or unload callback occurs in that run. Consequently,
the bit-30 and bit-31 callsite findings above are static binary/PDB analysis;
they are not observations of those paths executing under this OS. The normal
QEMU NVMe endpoint also cannot establish the positive MFND capability contract.

## Boundary

The current runner models registration, `HwFindAdapter`, `HwInitialize`, and a
serialized SRB I/O path. It does not model the private MFND capability request
or the bit-31 device-relations/rescan path. It also has no NVMe controller list,
extended-command ownership, or matching Storport teardown callback path for
the bit-30 cleanup. Thus accepting `0xC003B1B8` would let execution reach code
whose callback, state, and resource-lifetime contracts are absent; it would
not constitute StorNVMe support. Keep the feature mask fail-closed.

The smallest evidence-backed implementation milestone is to add the
registration-profile fields and lifecycle scaffolding for this exact image
pair, then model one bit-31 path at a time: (1) the extended-SRB-only MFND
capability request, with its exact input/output layout, completion behavior,
and ownership; (2) the signed-bit adapter-start branch; and (3) the
device-relations/rescan branch. Separately, track NVMe controller and extended
command allocations through the exact bit-30 delete path, including its lock
and cleanup ordering. Keep any path whose callbacks or resource state is not
implemented rejected.

Before enabling the profile, obtain a trace on a disposable Windows VM running
the exact image hashes above. Use kernel debugging to record callback order,
arguments, request structures, returned statuses, device-relations results,
and remove/unload cleanup. Exercise both the ordinary QEMU NVMe case and an
MFND-capable test endpoint; a normal QEMU NVMe device cannot establish the
positive MFND contract. Then add host tests for malformed/unsupported request
layouts, request ownership, add/remove transitions, cleanup ordering, and
rejection of all other profiles. The existing Windows host suite passes, but
it does not test these missing StorNVMe contracts.

Do not widen the runner's feature mask until those behaviors are implemented
and verified against the trace. The mask is currently the safety boundary,
not the remaining compatibility work itself.

Reference: [HW_INITIALIZATION_DATA (storport.h)](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_hw_initialization_data-r1).
