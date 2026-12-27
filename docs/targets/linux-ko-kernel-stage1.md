# Linux `.ko` kernel-mode stage-1 (trusted boot-module test)

Date: 2026-12-27

Status: the **synthetic** Linux-6.8 stage-1 module now clean-boots in Ring 0
(`build/qemu-x86-linux-ko-kernel-stage1-clean-whpx.log`: Linux `.ko` PASS plus
Win32 smoke, no panic). The trusted loader has been extended and staged for
**one real stock Ubuntu module, `nls_iso8859-1.ko`**, using only
`__fentry__`, `__register_nls`, and `unregister_nls` plus the existing
`__x86_return_thunk`/`module_layout` checks. The stock module path is
host-tested and kernel-linked and a fresh Linux-only ESP is staged, but it has
**not yet been booted in QEMU**. This is not general kernel-mode `.ko` support
and makes no "perfect `.ko` compatibility" claim.

## First target boot and fix (2026-12-27)

The first combined boot with both stage-1 modules
(`build/qemu-x86-driver-kernel-stage1-whpx.log`) showed:

```text
linux-ko-kernel: unmap failed; retaining module pages
linux-ko-kernel: stage1 load FAILED
windows-sys-kernel-stage1: FAIL code=-8
```

The Windows-only boot (`build/qemu-x86-windows-sys-stage1-whpx.log`) showed
`windows-sys-kernel-stage1: FAIL code=-11` (PROTECT). Both loaders share the
`vmm_map_kernel_module_range` / `vmm_protect_kernel_module_range` /
`vmm_unmap_kernel_module_range` helpers added for this stage.

Root cause: Limine 12.11.1 builds every intermediate page-table entry with
`PT_TABLE_FLAGS = VALID | WRITE | USER` (see
[Limine v12.11.1 `common/mm/vmm.c`](https://raw.githubusercontent.com/Limine-Bootloader/Limine/v12.11.1/common/mm/vmm.c),
`PT_TABLE_FLAGS` and `get_next_level`; the caller's `map_pages` flags omit USER
and only apply to leaves), including tables under the supervisor-only kernel
image. Only the leaf mappings are supervisor (no USER). Our `kernel_module_leaf_locked()` rejected `ENTRY_USER` at every
level, so after `map_page_in` successfully created the module leaf, both
`protect` and `unmap` failed on the inherited USER bit in the parent PML4/PDPT/
PD entries. The host harness could not catch this because its VirtualAlloc
page tables are not Limine's.

Fix: `kernel_module_leaf_locked()` now tolerates USER in intermediate entries
(x86-64 user access requires U/S=1 in every level, and our leaf has no USER)
and still rejects USER at the leaf. This fixes both the Linux and Windows
stage-1 paths because they use the same helpers. The Linux-only module and ESP
are restaged from the fixed kernel; the platform now prints explicit
reserve/protect failure markers for the next boot.

Confirmed: the fixed synthetic stage-1 kernel was subsequently booted cleanly
(`build/qemu-x86-linux-ko-kernel-stage1-clean-whpx.log`) with
`stage1 load/init/exit/unload/PASS` markers and the later Win32 smoke passing,
no panic. The stock-module extension below was built after that clean boot;
its own QEMU boot is still pending.

## Result in one paragraph

The OS has a bounded in-kernel ELF64 relocatable-module loader for the x86-64
kernel (`kernel/src/drivers/linux_ko_kernel_loader.c`), a small Linux-ABI
adapter table (`_printk`, `__x86_return_thunk`, `__fentry__`,
`__register_nls`/`unregister_nls`, and the `module_layout` modversions
marker), and a boot hook that loads trusted Limine boot modules, calls their
`init_module` and `cleanup_module` in the current kernel context, and unmaps
them. It accepts exactly two stage-1 identities:

- `linux-ko:kernel-stage1` → `linux_ko_kernel_probe` (the synthetic genuine
  Linux-header module), which clean-booted in Ring 0.
- `linux-ko:stock-nls-iso8859-1` → the real stock Ubuntu 6.8
  `nls_iso8859-1.ko` (from `linux-modules-6.8.0-31-generic`), which registers
  an opaque NLS table in `init_module` and unregisters it in `cleanup_module`.

The stock module has four imports: `__fentry__`, `__register_nls`,
`__x86_return_thunk`, and `unregister_nls`. Its loader and lifecycle are
host-tested with the same loader source and explicit SysV ABI stubs; a fresh
kernel and Linux-only ESP are staged, but **the stock module has not yet been
booted in Ring 0**. A host regression executes both modules, checking
relocated init/exit, RX/R/RW protection, teardown, reload, NLS
registration/unregistration, and mismatched-name rejection. A complete
x86-64 kernel image was built and linked with the hook enabled. This remains a
test-only trusted-image path, not arbitrary `.ko` support.

## Architecture boundary: what is blocked and why

The project's checked-in architecture does not permit third-party driver code
to enter host Ring 0. [design.md](../design.md) states the selected binary
driver architecture as one compatibility VM + DBT + software sandbox per
driver, with the driver unable to enter host ring 0/EL1 or directly touch
other drivers or host memory, and explicitly says that directly executing
third-party drivers in host Ring 0 is not the security solution. The Linux
shim/runner stack in this repository implements that model in Ring 3. Windows
`windows_sys_kernel_stage1.c` is a similarly scoped trustworthy test-module
stage, not a change to that policy.

Therefore:

- **Blocked by the project architecture:** arbitrary/untrusted `.ko` files
  loaded into the OS kernel. The kernel has no module loader currently, and
  the security model deliberately avoids one. Adding an unrestricted
  kernel-mode `.ko` loader would place all Linux-ABI and hardware semantics
  (and all module bugs) in Ring 0 and bypass the DBT/SFI isolation boundary.
  This is a policy/design constraint, not a CPU limitation.
- **Not blocked:** a trusted, test-only ELF image compiled into or staged as a
  trusted boot module, using an explicitly bounded ABI adapter table, under
  a compile-time test flag. That is the stage implemented here. It remains
  inside the existing pattern: the module is a trusted OS test artifact, not
  a user-supplied driver. The boot hook is off unless
  `OS_LINUX_KO_KERNEL_STAGE1=1` is passed to the x86-64 kernel build, and there
  is no syscall, filesystem, or device path that loads a module.
- If the persistent objective requires **arbitrary third-party** Linux
  drivers to execute natively in Ring 0, that is an architecture decision
  requiring an explicit security policy (for example, trusted signed modules
  with signature enforcement, or moving execution under hardware/VM
  isolation). Neither exists in the repository today. The closest compliant
  step available now is this gated trusted test loader, followed by more
  boot-verified test modules in the same bounded pattern; it must not be
  re-described as arbitrary `.ko` support.

## Implementation

### Test module (genuine Linux object)

- Source: [linux_ko_kernel_probe.c](../../tests/linux_ko_kernel_probe.c).
  It uses real `<linux/module.h>`, `<linux/init.h>`, `<linux/kernel.h>`,
  `pr_info`, `module_init`, `module_exit`, and `MODULE_*` metadata.
- Built by [build-linux-header-ko.ps1](../../scripts/build-linux-header-ko.ps1)
  with `-Source tests/linux_ko_kernel_probe.c -ModuleName
  linux_ko_kernel_probe -NoStackProtector` against the pinned Ubuntu
  6.8.0-31-generic header packages and exact `Module.symvers`.
- Output: `build/linux-ko-kernel-stage1/linux_ko_kernel_probe.ko`
  - ELF64 `ET_REL`, `EM_X86_64`
  - `.modinfo`: `license=GPL`, `version=1.0`, exact
    `vermagic=6.8.0-31-generic SMP preempt mod_unload modversions `
  - `__versions`: `module_layout` (CRC `0xba863f72`), `__x86_return_thunk`
    (CRC `0x5b8239ca`), `_printk` (CRC `0x122c3a7e`)
  - imports: `__x86_return_thunk`, `_printk`
  - real `init_module`/`cleanup_module`, `.gnu.linkonce.this_module`, and
    `.init.data`/`.exit.data` pointer relocations
- Stack protection is disabled for this fixture (`-NoStackProtector`) because
  the Linux-built module would read the kernel GS-based Linux canary, which is
  not the OS kernel's canary layout. No SSE/FP state is used. The module is
  built with clang plus generated modpost-style metadata, not kbuild/modpost
  (the host cannot run Linux kbuild); the ELF object and module metadata are
  still genuine Linux-header artifacts.

### Stock Ubuntu module (real upstream `.ko`)

- Source artifact: `linux-modules-6.8.0-31-generic_6.8.0-31.31_amd64.deb`
  from Ubuntu, SHA-256
  `3F17F2C279257EB50E40DA44390BDF8272C440CA078831C348773D1314B5C2FE`.
- Member:
  `lib/modules/6.8.0-31-generic/kernel/fs/nls/nls_iso8859-1.ko.zst`;
  decompressed and pinned at
  `build/linux-ko-kernel-stage1-stock/nls_iso8859-1.ko` with SHA-256
  `0001E53D1D957F94ADCF9C51FA1AC5B6B4D6E088F549472248C772F06803568C`.
- ELF64 `ET_REL`, `EM_X86_64`; `.modinfo` has
  `name=nls_iso8859_1`, `license=Dual BSD/GPL`, and the exact same
  `vermagic=6.8.0-31-generic SMP preempt mod_unload modversions `.
- Imports: `__fentry__`, `__register_nls`, `__x86_return_thunk`,
  `unregister_nls`; `__versions` also contains `module_layout`.
- Real stock module sections include `__mcount_loc`, `.return_sites`,
  `.call_sites`, `__patchable_function_entries`, alloc `.note.gnu.build-id`
  and `.note.Linux`, `.bss`, `.data`, `.rodata.str1.8`, `.modinfo`,
  `__versions`, `.gnu.linkonce.this_module`, and the init/exit code. The
  loader now accepts alloc SHT_NOTE sections and tolerates alignment padding
  after the final packed `__versions` record (the stock section ends with a
  short zero tail).
- The stock module has no stack-protector import and the loader provides no
  Linux GS canary. The two supported modules are intentionally the only
  accepted identities.

### Loader

[linux_ko_kernel_loader.c](../../kernel/src/drivers/linux_ko_kernel_loader.c)
and [linux_ko_kernel_loader.h](../../kernel/src/drivers/linux_ko_kernel_loader.h):

- Bounded ELF64 checks: magic/class/data, `ET_REL`, `EM_X86_64`, section table
  bounds, section file spans, one `.symtab`/string table pair, one `.modinfo`,
  one `__versions`.
- Parses Linux-6.8 packed `__versions` records, including the zero padding
  that follows the final record in a real distro module. Requires the expected
  module name, one of the two supported GPL-compatible licenses (`GPL` or
  `Dual BSD/GPL`), exact expected vermagic, and `module_layout` CRC.
- Every undefined import must have a version record whose CRC matches the
  caller-supplied ABI resolver; unknown symbols or mismatched CRCs reject the
  image before entry.
- Supports only `R_X86_64_64`, `32`, `32S`, `PC32`, and `PLT32` relocations;
  unsupported types fail closed.
- Places allocated sections (PROGBITS, NOBITS, and SHT_NOTE metadata such as
  `.note.gnu.build-id`/`.note.Linux`) into separate code, read-only data, and
  writable data regions. Rejects executable+writable sections,
  TLS/group/compressed sections, absolute/common symbols, and malformed
  relocation targets.
- Allocates one contiguous region through the supplied memory object, copies
  sections, applies relocations, finds global `init_module` and optional
  `cleanup_module`, then protects code RX, rodata R, data RW (no W+X).
- Lifecycle: `linux_ko_kernel_module_load()`, `..._start()` (calls
  `init_module`; nonzero return marks FAILED), `..._stop()` (calls
  `cleanup_module` only if ACTIVE), `..._unload()` (refuses ACTIVE modules,
  releases the mapping). The module image is caller-owned and not retained.

### Kernel ABI/symbol table

[linux_ko_kernel_abi.c](../../kernel/src/drivers/linux_ko_kernel_abi.c) and
its header hold the entire stage-1 ABI:

| Linux 6.8 symbol | OS implementation |
| --- | --- |
| `_printk` (CRC `0x122c3a7e`) | Strips the `KERN_INFO` (`\0016`) prefix and forwards to the OS `kvprintf`; returns 0 |
| `__x86_return_thunk` (CRC `0x5b8239ca`) | Naked two-byte `ret` adapter |
| `__fentry__` (CRC `0xbdfb6dbb`) | Same naked RET adapter; no ftrace callback exists |
| `__register_nls` (CRC `0x8ca5626b`) | Bounded 32-entry opaque pointer registry; NULL `-EINVAL`, duplicate `-EEXIST`, full `-ENOSPC` |
| `unregister_nls` (CRC `0x4913f103`) | Removes the matching opaque pointer; returns void |
| `module_layout` (CRC `0xba863f72`) | Version-record marker only; address is not used |

Any other import is rejected. These adapters provide C calling-convention and
registration/teardown compatibility for the two supported modules, not Linux
kernel semantics and not a general kernel API. NLS charset conversion is not
modeled and the opaque `nls_table` pointer is never dereferenced. There is no
Linux scheduler, interrupt context, RCU, locking, memory model, namespace/GPL
policy beyond the hardcoded identities, module parameters, or module
signature verification.

### Kernel platform and VMM arena

[linux_ko_kernel_platform.c](../../kernel/src/drivers/linux_ko_kernel_platform.c)
provides the single-slot mapping operations:

- Refuses unless `smp_cpu_count() == 1` and no module slot is active.
- Allocates contiguous frames with PMM and maps them in a supervisor-only
  arena at `0xFFFFFFFFC0000000` (16 MiB range) through new helpers in
  [vmm.c](../../kernel/src/arch/x86_64/vmm.c) /
  [vmm.h](../../kernel/src/mm/vmm.h): `vmm_map_kernel_module_range`,
  `vmm_protect_kernel_module_range`, and `vmm_unmap_kernel_module_range`.
- The arena is near the kernel image because x86-64 Linux ELF
  `R_X86_64_PC32`/`PLT32` relocations have a ±2 GiB reach. (PE `.sys` imports
  use 64-bit IAT slots and do not need that constraint; the Windows stage-1
  loader in the current tree concurrently switched to this same arena and its
  helpers. The older `vmm_kernel_image_*` helpers remain in `vmm.c` but are no
  longer that loader's active mapping path.) The Linux arena is inside ±2 GiB
  of the kernel image at `0xFFFFFFFF80000000`.
- `protect` validates every leaf before changing any and rejects user/OWNED/
  large mappings; `unmap` clears leaves and the platform returns the frames to
  PMM. Intermediate page-table pages are not reclaimed in this stage, and
  there is no cross-CPU TLB shootdown because the loader is single-CPU only.

### Boot hook and build integration

- [linux_ko_kernel_stage1.c](../../kernel/src/drivers/linux_ko_kernel_stage1.c)
  tries the two boot tags independently:
  `linux-ko:kernel-stage1` (expected name `linux_ko_kernel_probe`) and
  `linux-ko:stock-nls-iso8859-1` (expected name `nls_iso8859_1`). Each present
  tag is loaded, started, stopped, and unloaded in sequence; absent tags are
  skipped. It prints deterministic markers labeled `stage1` or `stock-nls`.
- [main.c](../../kernel/src/main.c) includes the hook and calls it only under
  `#ifdef OS_LINUX_KO_KERNEL_STAGE1`, **before** `smp_start_aps()` so only one
  CPU is online and no TLB shootdown is needed.
- [build-x86_64.ps1](../../scripts/build-x86_64.ps1) and
  [build-x86_64-kernel-isolated.ps1](../../scripts/build-x86_64-kernel-isolated.ps1)
  add `-DOS_LINUX_KO_KERNEL_STAGE1=1` when the environment variable
  `OS_LINUX_KO_KERNEL_STAGE1=1` is set. The drivers directory is already
  globbed by the x86-64 build; the AArch64 source list is untouched.
- Staging is provided by
  [stage-linux-ko-kernel-stage1.ps1](../../scripts/stage-linux-ko-kernel-stage1.ps1):
  `-ModuleKind synthetic` builds the synthetic module; `-ModuleKind stock-nls`
  pins the exact stock `nls_iso8859-1.ko` hash and stages the
  `linux-ko:stock-nls-iso8859-1` tag. It writes `limine-module.conf` and
  `staging.json`, and optionally updates a specified ESP copy with the boot
  module and recomputes Limine hashes. It never starts QEMU. The kernel image
  itself must be built with `OS_LINUX_KO_KERNEL_STAGE1=1` for the hook to
  exist.

## Test commands and evidence

### Host loader regression (actual run)

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test-linux-ko-kernel-loader-host.ps1
```

It:

1. Builds `linux_ko_kernel_probe.ko` with the real pinned headers and verifies
   the pinned stock `nls_iso8859-1.ko` SHA-256.
2. Compiles the same loader source with Windows host callbacks and explicit
   SysV-ABI module entry/stub convention.
3. Maps each module with `VirtualAlloc`/`VirtualProtect`, checks code RX,
   rodata R, data RW, runs real `init_module` and `cleanup_module`, verifies
   markers (synthetic) or NLS registration/unregistration (stock), rejects
   unload while ACTIVE, unloads and reloads each image, and rejects a
   mismatched module name.
4. Compiles the new kernel objects plus `vmm.c` and `main.c` with the exact
   x86-64 kernel flags and the boot hook enabled.

Observed PASS lines (host-test log saved at
`build/linux-ko-kernel-stage1/host-test.log`):

```text
PASS stage-1 loader relocated and ran real Linux .ko init/exit
PASS stage-1 loader enforced code RX, rodata R, data RW and teardown
PASS stage-1 loader reload after teardown
PASS stage-1 loader rejects a mismatched module name
PASS stock nls_iso8859-1.ko relocated and ran init/exit in host harness
PASS stock NLS registry registered on init, unregistered on exit, and mapping released
PASS stock nls_iso8859-1.ko reload after teardown
Kernel object build PASS: build\linux-ko-kernel-stage1\kernel-object-build.log
```

This is **loader logic and ELF/ABI evidence in the host process**, not Ring 0
execution evidence. The synthetic module's Ring 0 boot is recorded separately
above; the stock module's kernel boot is still pending.

### Kernel link build (actual run, no boot)

```powershell
$env:OS_LINUX_KO_KERNEL_STAGE1='1'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-x86_64-kernel-isolated.ps1 `
  -OutputDirectory build\linux-ko-kernel-stage1-kernel
```

The isolated kernel build completed and linked
`build/linux-ko-kernel-stage1-kernel/kernel.elf`. `main.o` has an undefined
reference to `linux_ko_kernel_stage1_selftest`, and the linked image contains
`linux_ko_kernel_module_load`, `linux_ko_kernel_abi_resolve`,
`linux_ko_kernel_stage1_selftest`, and the test adapter symbols. The build
prints pre-existing unrelated warnings (for example a `main.c` pointer-bool
warning and ACPICA unused-parameter warnings); they were not introduced by this
slice. The clean-boot synthetic kernel (Limine USER-parent fix + diagnostics)
was SHA-256
`2E4F41052B918DAA3A136817EF94E3254B52C0BDCF5F8B85F652126D7E615583`
(`build/linux-ko-kernel-stage1/kernel-build-fixed.log`, `EXIT=0`). After
adding the stock-NLS ABI/loader path, the current kernel is SHA-256
`61821D6DE13E2710AE731D3C462886DF05E61823618F7BA0AC63ED598522ECCC`
(`build/linux-ko-kernel-stage1/kernel-build-stock.log`, `EXIT=0`). The linked
image contains `linux_ko_kernel_abi_resolve`, `linux_ko_kernel_register_nls`,
`linux_ko_kernel_unregister_nls`, `linux_ko_kernel_module_load`, and
`linux_ko_kernel_stage1_selftest`. The pre-fix log is `kernel-build.log`.

### Staging (actual run, no QEMU)

Synthetic module staging (default):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stage-linux-ko-kernel-stage1.ps1
```

This produced `build/linux-ko-kernel-stage1-stage/linux_ko_kernel_probe.ko`,
`limine-module.conf`, and `staging.json`. Module SHA-256:
`58c285140871fe0fcb52b4e6c68185378239e87c3be89648ab01576ac7aa36e8`.
The synthetic Linux-only ESP `build/linux-ko-kernel-stage1-esp-linuxonly`
contains the clean-booted kernel (`2E4F41...`) and the
`linux-ko:kernel-stage1` tag. Its clean-boot serial markers were observed in
`build/qemu-x86-linux-ko-kernel-stage1-clean-whpx.log`.

Stock NLS module staging (this extension):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\stage-linux-ko-kernel-stage1.ps1 `
  -ModuleKind stock-nls `
  -OutputDirectory build\linux-ko-kernel-stage1-esp-stock-nls-stage `
  -EspDirectory build\linux-ko-kernel-stage1-esp-stock-nls `
  -KernelImage build\linux-ko-kernel-stage1-kernel\kernel.elf
```

This produced a **fresh** ESP from the current `esp` boot fixture set:
`build/linux-ko-kernel-stage1-esp-stock-nls` contains the current kernel
(`61821D...`), only the `linux-ko:stock-nls-iso8859-1` module entry (no
`windows-sys:wdm-ioctl` and no synthetic Linux stage-1 tag), and the stock
`nls_iso8859-1.ko` (SHA-256 `0001E53D...`). Limine hashing recomputed the
current **15 Limine boot paths**; staging metadata is
`build/linux-ko-kernel-stage1-esp-stock-nls-stage/staging.json`. This is a
staged boot candidate, not a runtime result. Expected stock-module serial
markers once it is booted:

```text
linux-ko-kernel: stock-nls load PASS (elf64 relocatable, N bytes)
linux-ko-kernel: stock-nls init PASS
linux-ko-kernel: stock-nls NLS registration PASS
linux-ko-kernel: stock-nls exit PASS
linux-ko-kernel: stock-nls NLS unregistration PASS
linux-ko-kernel: stock-nls unload PASS
linux-ko-kernel: stock-nls PASS
```

These stock markers have **not** yet been observed in a booted OS.

## Explicit limitations

- **Not arbitrary `.ko` support.** Exactly two module identities are accepted
  (synthetic `linux_ko_kernel_probe` and stock `nls_iso8859_1`), with only
  `_printk`, `__x86_return_thunk`, `__fentry__`, `__register_nls`,
  `unregister_nls`, and the `module_layout` marker; five relocation types
  (`64`, `32`, `32S`, `PC32`, `PLT32`) are supported. No module dependencies,
  symbol namespaces, GPL enforcement,
  module parameters, multiple concurrent modules inside one address space,
  arbitrary exported-symbol tables, or Linux kernel objects.
- **Trusted-code loader, not a sandbox.** A loaded module runs in the current
  kernel context with full kernel privilege. A fault, bad write, infinite
  loop, or interrupt-context violation can panic or corrupt the OS. There is
  no DBT/SFI translation, IRQ/watchdog, or capability check for module code.
- **Single-CPU boot window.** The base requires one online CPU and runs before
  `smp_start_aps()`. There is no cross-CPU TLB shootdown, address
  randomization, or page-table-page reclamation. Only one module slot exists.
- **Test-only gating.** The boot hook exists only under
  `OS_LINUX_KO_KERNEL_STAGE1=1`; there is no user-mode load syscall, filesystem
  module loader, or default production path. Staging the module without that
  kernel build flag results in the hook being absent.
- **Linux ABI is nominal, not implemented.** `_printk` maps to the OS console,
  `__x86_return_thunk`/`__fentry__` are local RET stubs, and the NLS shims only
  store/remove an opaque table pointer. NLS charset conversion and consumers
  are not implemented. All CRCs/vermagic are profile checks, not evidence that
  the rest of Linux 6.8 semantics exist.
- **Boot evidence is partial.** The synthetic module's Ring 0 boot,
  init/exit/unload, and clean Win32 smoke boot are recorded. The stock
  `nls_iso8859-1.ko` path has host-loader and kernel-link evidence and a staged
  ESP, but its Ring 0 boot has not yet been run in QEMU.
- **AArch64 is untouched.** This stage is x86-64 only.
- **Architecture conflict remains.** For the production goal of loading
  third-party kernel-mode Linux drivers, the project must explicitly revisit
  the isolation architecture or define a signed/trusted kernel-module policy.
  This stage intentionally does not silently bypass that decision.

## Remaining work

1. Boot the fresh stock-NLS ESP (`build/linux-ko-kernel-stage1-esp-stock-nls`)
   in QEMU when QEMU is permitted, capture the `stock-nls ... PASS` serial
   markers and any failure, and confirm the NLS table is unregistered and the
   module pages/active slot are released before the rest of the boot.
2. Decide and document the security policy for kernel-mode drivers: whether
   only trusted built-in/boot modules are allowed, whether verification of
   boot-module hashes/signatures is required, and whether the production
   loader may ever load external files.
3. Harden the loader before broader testing: stack protector/GS-canary and
   `__stack_chk_fail` handling, SSE/FP context rules, per-CPU TLB shootdown if
   load moves after AP startup, module slot reuse/address randomization,
   page-table cleanup, and ABI coverage beyond these six symbols.
4. Keep the Ring 3 DBT compatibility path as the default for untrusted
   drivers. Do not present this test stage as a replacement for the
   per-module Ring 3 support contract or as arbitrary `.ko` compatibility.
