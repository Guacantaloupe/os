# Linux `.ko` compatibility: support contract and feasibility

Date: 2026-12-25

This document records the audited state of the OS's Linux kernel-module
compatibility stack, the exact boundary of what has been demonstrated, and the
next verified vertical slice. "Perfect `.ko` compatibility" is not claimed and
is not currently technically justified.

## Bottom line

- The default supported Linux `.ko` path does **not execute module code in the
  OS kernel**. It is loaded by a per-driver Ring 3 user-mode runner and
  executed as a guest of the dynamic binary translator (DBT). Linux kernel
  services are emulated by a versioned shim/hostcall table; hardware authority
  is granted through manifest capabilities.
- A separate, compile-time-gated **test-only Ring 0 stage** now exists for two
  trusted boot-tagged Linux 6.8 identities: the synthetic
  `linux_ko_kernel_probe` (clean-booted successfully) and the real stock Ubuntu
  `nls_iso8859-1.ko` (host-tested, kernel-linked, fresh ESP staged, not yet
  booted). Its ABI adapter table is limited to `_printk`,
  `__x86_return_thunk`, `__fentry__`, `__register_nls`/`unregister_nls`, and
  the `module_layout` marker. It is not a user load path and does not replace
  the Ring 3 contract. See
  [linux-ko-kernel-stage1.md](linux-ko-kernel-stage1.md).
- The only validated target ABI is the pinned Ubuntu `6.8.0-31-generic`
  x86-64 profile (profile id `0x680031`), with that kernel's exact `vermagic`,
  `Module.symvers` CRCs, `.config`, and selected layout/BTF data. The DBT guest
  ISA is x86-64; an AArch64-host runner is an AArch64 ELF that interprets
  x86-64 guest module code.
- Single-module, exact-profile modules with fully resolved imports and
  dedicated tests have been loaded and executed. Real stock modules with
  documented QEMU evidence include Ubuntu 6.8 `libcurve25519.ko`, `crc8.ko`,
  `nls_iso8859-1.ko`, `ts_fsm.ko`, `ts_kmp.ko`, `libchacha.ko`,
  `crc32_generic.ko`, several crypto registration modules, and `e1000.ko`
  through initialization, netdev up/down, DHCP, and unload. Those artifacts are
  not present in the current worktree, so this change does not re-run them.
- Module groups (dependencies, multiple modules in one address space) are
  explicitly disabled. They are rejected at compile time, by the shim binding,
  and by `driver_compat_linux_group_prepare()`.
- A new `linux_header_ko_probe.ko` is built in this change from genuine Linux
  module source against the explicit Ubuntu headers and executed by the OS.
  This proves that the existing loader/DBT/runner are usable for a real
  ELF64 relocatable module built from kernel headers; it does not make
  arbitrary `.ko` files loadable.

## How a `.ko` actually runs here

The isolation boundary is the Ring 3 runner process, not a Linux kernel
within the OS kernel:

1. The kernel driver manager validates a boot manifest and its resource
   grants. An optional `driver_module_image` resource is a read-only
   capability; its size and SHA-256 are checked against the boot tag. This
   detects a mismatched payload; it is **not** module-signature authentication.
2. The runner is an ordinary OS Ring 3 program (built per driver). It maps
   the runner image, a private DBT guest image, and the module image, then
   parses and relocates the module with the in-process ELF64 loader.
3. Guest code executes in the DBT guest. Guest memory regions (code, read-only
   data, writable data, per-CPU data) are permission-checked. Guest code
   cannot form host pointers into kernel or runner memory.
4. Every Linux kernel API call that survives relocation is redirected to a
   hostcall thunk carrying a shim ID. The runner dispatches that ID through
   the shim registry. Unknown or denied imports reject the module before its
   init callback runs.
5. Device operations require explicit manifest authority: PCI identity/control,
   bounded MMIO BAR grants, IRQ endpoints, a DMA broker with IOMMU isolation,
   read-only firmware objects, or a guest-memory broker. The module has no
   default host pointer to any of these.
6. The runner models per-driver state (kernel data slots, per-CPU template,
   workqueues, timers, locks, tracked allocations, netdev objects) and
   enforces lifecycle/watchdog deadlines. Orderly stop quiesces and revokes
   runner resources.
7. Guest code never enters ring 0. Privileged actions are impossible by
   confinement, not by trusting the module.

This is an ABI-personality emulator inside a sandbox. It can be binary
compatible for a **defined set of module-visible APIs and behaviors**; it is
not equivalent to the module executing inside the Linux kernel. In particular
there is no general Linux scheduler, interrupt-context model, memory model,
or arbitrary kernel object graph inside the guest.

## Audit of the existing stack

### Loader and shim layer

- [driver_compat_elf64_loader.c](../../kernel/user/driver_compat_elf64_loader.c)
  and [driver_compat_elf64_loader.h](../../kernel/user/driver_compat_elf64_loader.h):
  compile-time-bounded x86-64 ELF64 `ET_REL` loader. It validates the exact
  expected `vermagic`, parses `.modinfo`, requires version records and matching
  CRCs when `modversions` is enabled, enforces GPL-only and namespace policy
  through the resolver, and supports explicitly absent weak imports. Function
  imports become shim IDs (never host addresses). It understands per-CPU and
  a fixed set of kernel-data slots, handles a bounded set of x86-64 relocations
  (`R_X86_64_64`, `32`, `32S`, `PC32`, `PC64`, `PLT32`, `GOTPCREL`,
  `GOTPCRELX`, `REX_GOTPCRELX`), and rejects unsupported sections, relocations,
  or imports. `__x86_return_thunk` and opt-in no-consumer `__fentry__` map to
  guest return sequences, not hostcalls.
- [driver_compat_linux_shims.c](../../kernel/user/driver_compat_linux_shims.c)
  and [driver_compat_linux_shims.h](../../kernel/user/driver_compat_linux_shims.h):
  shim registry ABI 76; the header declares 258 shim IDs, with subsets
  compiled in per profile (memory, string/printk, locks, workqueue/timer,
  DMA, PCI/MMIO, IRQ, netdev/skb/NAPI, firmware, textsearch, crypto/NLS
  registration, etc.). A single runner context owns the per-driver state.
  Bounds checks, ownership tags, and fail-closed paths are in the handlers.
- [driver_compat_linux_runner.c](../../kernel/user/driver_compat_linux_runner.c):
  the Ring 3 lifecycle: guest/module image mapping, capability setup, module
  load, init/exit callbacks, timer/work service, IRQ delivery, orderly stop,
  and failure cleanup. Lifecycle and callback execution have wall-clock and
  fuel limits.
- [driver_compat_linux_group.c](../../kernel/user/driver_compat_linux_group.c)
  / [driver_compat_linux_group.h](../../kernel/user/driver_compat_linux_group.h):
  **disabled**. `DRIVER_COMPAT_LINUX_GROUP_SUPPORTED` is `0`,
  `OS_LINUX_DRIVER_GROUP` is a compile error, the shim binding rejects every
  group field, and `driver_compat_linux_group_prepare()` returns failure
  before reading inputs. The code beneath it is a design sketch, not support.
  Reasons (documented in the file and
  [linux-ko-module-groups.md](../linux-ko-module-groups.md)): members need one
  shared address space, the runner resource tables are single-owner, heaps
  are per-module, data-symbol linking is incomplete, and rollback/ownership
  are not implemented.
- [driver_compat_linux_link_set.c](../../kernel/user/driver_compat_linux_link_set.c),
  [driver_compat_linux_shared_image.c](../../kernel/user/driver_compat_linux_shared_image.c),
  and their headers: host-tested linking/building of a common guest image for
  up to four modules. This is an address-space building block, not a live
  group runner, and is not connected to production group loading.
- Supporting pieces: `driver_compat_linux_weak_absence.c` (manifest-verified
  weak-symbol absence), `driver_compat_linux_netdev_bridge.c` and
  `driver_compat_linux_rx_handoff.c` (netdev registration and NAPI RX handoff
  to the OS network stack), `driver_compat_code_cache.c` (W^X native-code
  publication for DBT), `driver_compat_dbt.c` (guest interpreter), and
  `driver_compat_profile_api.h` (package-supplied, audited shim profiles).
- [nvidia_gsp_dma_stage.c](../../kernel/user/nvidia_gsp_dma_stage.c) is a
  native Ring 3 NVIDIA firmware/DMA staging preflight service, not a Linux
  `.ko` runner. It neither loads `nvidia.ko` nor gives `.ko` support.

### Packaging, tests, and documentation

- [package-linux-driver-compat.py](../../scripts/package-linux-driver-compat.py)
  builds the per-driver runner with generated Linux profile headers and an
  allowlist. It is the main policy gate for imports, symbols, resources, and
  firmware.
- [run-linux-ko-qemu.ps1](../../scripts/run-linux-ko-qemu.ps1) packages and
  boots the generic existing runner; fixture scripts cover specific synthetic
  modules. Host suites include
  [test-linux-driver-shim-host.ps1](../../scripts/test-linux-driver-shim-host.ps1),
  [test-linux-delayed-work-host.ps1](../../scripts/test-linux-delayed-work-host.ps1),
  [test-linux-work-layout-host.ps1](../../scripts/test-linux-work-layout-host.ps1),
  [test-linux-weak-import-loader.ps1](../../scripts/test-linux-weak-import-loader.ps1),
  [test-linux-link-set.ps1](../../scripts/test-linux-link-set.ps1), and
  [test-linux-shared-image-link.ps1](../../scripts/test-linux-shared-image-link.ps1).
- Existing documentation already records the module-loading architecture and
  historical validation: [driver-binary-sandbox.md](../driver-binary-sandbox.md),
  [linux-ko-module-groups.md](../linux-ko-module-groups.md),
  [driver-manifests.md](../driver-manifests.md), and
  [design.md](../design.md). The support-matrix entry is `linux-ko-runtime`
  (single-module profiles; multi-module groups disabled).
- The historical stock-module runs in those documents are not reproducible
  from the current worktree alone: the pinned stock `.ko` fixtures and their
  run logs are not checked in or present under `build/`. They are evidence
  recorded at the time, not a re-run performed by this change.

## Support contract

A `.ko` is in the currently supported class only when **all** of the following
hold:

1. It is an `ELF64` `ET_REL` object for x86-64, with no unsupported sections or
   relocations.
2. Its own `vermagic` exactly equals the selected target profile's vermagic
   (for the validated profile:
   `6.8.0-31-generic SMP preempt mod_unload modversions `).
3. `modversions` CRCs for its real imports and `module_layout` match the
   selected target's `Module.symvers`, and GPL/namespace policy is satisfied.
4. Every import is permitted by the allowlist and has a built-in or
   explicitly supplied, audited shim/data/per-CPU resolver. Unknown imports
   fail closed.
5. It is a single module. Dependencies and multi-module groups are not
   supported.
6. It is packaged with its runner and manifest. Any hardware access (PCI
   matching, BAR ranges, IRQ, DMA, firmware, extra memory) is explicitly
   granted; unmodeled hardware behavior remains unsupported.
7. It has been exercised through its intended init/exit path (and, for a
   device driver, its device path) with deterministic QEMU/serial evidence.

Current limitation classes:

| Class | Status |
| --- | --- |
| Simple provider modules with `init_module`/`cleanup_module` and allowlisted APIs | Demonstrated (stock and new header-built module) |
| Modules with no lifecycle symbols (library modules) | Demonstrated historically (e.g. `crc8.ko`, `libchacha.ko`) for load/active/unload; library functions not generally exercised |
| Registration-only drivers (crypto/NLS/textsearch) | Demonstrated for registration/teardown paths only; front-end semantics are not generally modeled |
| Pinned `e1000.ko` netdev lifecycle | Documented QEMU evidence including DHCP and unload; not re-run here |
| Synthetic workqueue/timer/vmalloc/delayed-work fixtures | QEMU-verified as synthetic ABI fixtures, not as arbitrary stock drivers |
| Arbitrary stock `.ko` from other kernel versions/profiles | Not supported |
| Modules with unresolved/unmodeled imports | Rejected; adding empty success stubs is not allowed |
| Multi-module dependency groups | Explicitly disabled and rejected |
| Real `.ko` on an AArch64 host | Not verified; AArch64-host evidence is for synthetic fixtures only |
| AArch64 `.ko` guest code | Not implemented (guest ISA is x86-64) |
| GPU/NVIDIA/AMD `.ko` execution | Packaging/preflight only; not a supported runtime path |
| Module signature/authenticity | Not implemented; boot SHA-256 detects mismatch only |

The remaining shim surface is not uniform. Some APIs are full behavior
implementations; some are narrow profile checks for one callsite; some are
diagnostic-only and intentionally discard output. The count of shim exports is
therefore not a coverage claim.

## Is user-mode execution sufficient for compatibility?

For the specific acceptance criteria above, yes: the module sees the modeled
Linux ABI and its callbacks run, and the sandbox is stronger security than
loading untrusted code in ring 0. For "perfect" compatibility, no:

- Real kernel modules rely on ambient kernel state (structs, list heads,
  locks, timers, notifier chains, per-CPU state, scheduling/preemption,
  interrupt context, memory allocation semantics, and version-specific
  layouts). This stack supplies only the modeled subset.
- Loading a stock `.ko` is only the beginning. Correctness of its callbacks,
  races, sleep/wakeup behavior, DMA ordering, and hardware interactions must
  each be implemented and tested for that module class.
- Exactness also requires the exact kernel build artifacts and profile. A
  different Ubuntu patch level, config, compiler, or symbol namespace is a
  different ABI contract.
- Module groups would require a shared guest VM, per-member resource
  ownership, data-symbol relocation, dependency-graph validation, and
  transactional rollback. None is production-connected.

Feasibility conclusion: continuing **incremental, per-module/per-profile**
support is feasible and has repeated evidence. "Load any `.ko` and behave
exactly as Linux" would amount to reimplementing a large, version-specific
part of the Linux kernel ABI and device semantics in user mode; claiming it
without those implementations is unsupported. The safe engineering target is
an explicit support contract plus fail-closed rejection, not a promise of
arbitrary `.ko` compatibility.

## Next verified vertical slice (this change)

### Genuine header-built module

- Source: [linux_header_ko_probe.c](../../tests/linux_header_ko_probe.c).
  It uses real Linux headers and module APIs (`<linux/module.h>`,
  `<linux/ktime.h>`, `<linux/slab.h>`, `<linux/string.h>`), real module
  metadata macros (`MODULE_LICENSE`, `MODULE_AUTHOR`, `MODULE_DESCRIPTION`,
  `MODULE_VERSION`), and real `module_init`/`module_exit` entry points.
- Build:
  [build-linux-header-ko.ps1](../../scripts/build-linux-header-ko.ps1) checks
  the pinned header-package and profile SHA-256 values, extracts the include
  trees, compiles with clang for
  `--target=x86_64-linux-gnu` using kernel ABI flags
  (`-D__KERNEL__ -DMODULE`, `-mcmodel=kernel`, `-mno-red-zone`,
  `-fno-PIE`, `-fno-sse`-family, `-fstack-protector-strong`,
  `-mfentry`, `-mfunction-return=thunk-extern`), then links a relocatable
  object with `ld.lld -r`. The probe is not ftrace-instrumented (`-pg` is not
  passed), so it has no `__fentry__` import.
- Metadata: because kbuild/modpost cannot run on the Windows host,
  [linux_header_module_metadata.py](../../scripts/linux_header_module_metadata.py)
  generates the modpost-style metadata: a real `__this_module` in
  `.gnu.linkonce.this_module`, `.modinfo` records including the exact
  `VERMAGIC_STRING` from the headers, and Linux-6.8-style packed `__versions`
  records (`record_size`, CRC, name) computed from the exact `Module.symvers`.
  This is **not** a kbuild/modpost product; it is a genuine ELF64 relocatable
  module compiled against explicit Linux kernel headers with faithfully
  reproduced metadata.
- Pinned build inputs: the Ubuntu common headers package
  `linux-headers-6.8.0-31_6.8.0-31.31_all.deb` and the architecture headers
  package `linux-headers-6.8.0-31-generic_6.8.0-31.31_amd64.deb`, plus the
  target `Module.symvers` and `.config`.
- Resulting imports:
  `__stack_chk_fail`, `__x86_return_thunk`, `_printk`, `kfree`, `kstrdup`,
  `ktime_get_real_ts64`, `strcmp`; `module_layout` is also version-recorded.
  The build manifest records hashes, the exact command flags, and the
  "kbuild/modpost not used" fact. The module bytes were identical across the
  build check and both QEMU runs (SHA-256
  `af386c2d0779c75545115a703a48fbf0d826e915294441426897ee74ab21a920`).

The module's init allocates and duplicates the marker string with `kstrdup`,
reads real time with `ktime_get_real_ts64`, compares it with `strcmp`, prints
two deterministic markers, and frees it. Its exit prints a deterministic
marker. The existing Ring 3 runner loads it, invokes the init callback, runs
the automatic orderly-stop path, invokes cleanup, and reports exit status 0.

### Deterministic QEMU markers

[test-linux-header-ko-qemu.ps1](../../scripts/test-linux-header-ko-qemu.ps1)
builds the module and boots the existing OS QEMU image through the existing
DBT runner (no Linux VM or kernel is runtime evidence). It requires, in this
order, in the guest's raw serial log:

```text
[user:linux-ko-header] linux-header-ko: init marker
[user:linux-ko-header] linux-header-ko: heap marker linux-header-ko
[user:linux-ko-header] driver-compat: guest init completed
[user:linux-ko-header] linux-header-ko: exit marker
[user:linux-ko-header] driver-compat: orderly stop completed
[user:linux-ko-header] driver-compat runner exit status = 0
```

The test also rejects known failure markers (`module rejected`, hostcall
rejected, shim rejected, panic). The raw serial log, build manifest, module,
allowlist, runner, and test-result JSON are kept together per run.

### A real compatibility limit found and fixed

The first run of the probe failed at `strcmp`: the pre-existing string shims
required a fixed 256-byte readable window and rejected a short string near the
end of a read-only section (`linux-ko: rejected shim 0x4c580010`). The fix in
[driver_compat_linux_shims.c](../../kernel/user/driver_compat_linux_shims.c)
shrinks the validated chunk at section boundaries rather than overreading into
the next section. A host regression in
[linux_driver_shim_host_test.c](../../tests/linux_driver_shim_host_test.c)
covers the RO-region-tail case and an unterminated-tail failure. This is a
concrete example of why shim behavior must be validated per real module path,
not merely counted.

## Test commands and raw evidence

Prerequisites for the header-module build (all SHA-256 values are checked by
the build script): the pinned Ubuntu packages
`linux-headers-6.8.0-31_6.8.0-31.31_all.deb` and
`linux-headers-6.8.0-31-generic_6.8.0-31.31_amd64.deb` under
`build/linux-headers-download/`; the target `Module.symvers` under
`build/real-linux-ko-ubuntu-6.8.0-31/root/usr/src/linux-headers-6.8.0-31-generic/`;
the target `boot/config-6.8.0-31-generic`; LLVM/clang, `ld.lld`,
`llvm-nm`, `llvm-readobj`, `llvm-objcopy`, Python, `zstd`, and Windows
`tar.exe`. QEMU runs additionally require `esp/kernel.elf` and the normal
Limine/OVMF QEMU setup used by the other driver tests.

Build a header module:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-header-ko.ps1 `
  -OutputDirectory build\linux-ko-header-test-buildcheck
```

Build, package, boot, and assert markers:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-header-ko-qemu.ps1 -RunLabel pass1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-header-ko-qemu.ps1 -RunLabel pass2
```

Host regression suites:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-driver-shim-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-delayed-work-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-work-layout-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-weak-import-loader.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-link-set.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-shared-image-link.ps1
```

Raw evidence locations for this slice:

- `build/linux-ko-header-test-pass1/` and `build/linux-ko-header-test-pass2/`:
  `linux_header_ko_probe.ko`, module objects and generated metadata,
  `allowlist.txt`, `linux-header-ko-runner.elf`, `build-manifest.json`,
  `test-result.json`, and `os-qemu/serial.log` (raw QEMU serial).
- `build/linux-ko-header-test-pass1-script.log` and
  `build/linux-ko-header-test-pass2-script.log`: script output, including
  package and QEMU progress.
- `build/linux-ko-header-test-evidence/initial/serial.log`: the earlier
  temporary run preserved before the official test directory was created.
  That run used the same source/imports and is superseded by pass1/pass2.

## Remaining work

1. Run the header-built probe and the existing stock-module regressions on
   AArch64-host; real `.ko` on AArch64 is currently unverified.
2. Keep the single-module contract explicit. Do not enable module groups until
   the shared VM, per-member ownership, dependency graph, data-symbol
   relocation, and rollback items in [linux-ko-module-groups.md](../linux-ko-module-groups.md)
   are implemented and tested.
3. Expand only per-module/per-class: add imports and layouts with dedicated
   host tests and QEMU paths; reject everything else. Do not add
   success-returning stubs for unmodeled APIs.
4. Re-establish the pinned stock `.ko` fixtures and logs (or record which
   historical evidence is no longer present) before citing them as current
   evidence. The e1000 and e1000e paths in particular need a fresh, pinned
   rerun in this worktree.
5. Decide whether module signature/authenticity (beyond boot-tag SHA-256)
   is required. It is not implemented today.
6. Add broader string/rodata boundary tests for other shims that still use
   fixed-size guest reads, and audit shims that intentionally discard output
   (diagnostic-only APIs) so their compatibility is not overstated.
