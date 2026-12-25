# G3 milestone: Wine preloader low-address reservation

> Status: **loader policy implemented and tested in x86-64 QEMU**. Wine's
> `wine-preloader` now reserves its low Windows range without the previous
> `failed to reserve range 0000000000110000-0000000068000000` warning. This
> removes one Wine/WoW64 address-space conflict; it is not a Wine, WoW64,
> 32-bit Windows or SteamSetup support claim.

## Why this matters

`lib/wine/x86_64-unix/wine-preloader` reserves
`0x110000-0x68000000` (`PROT_NONE`, `MAP_FIXED`, `MAP_NORESERVE`) before it
loads the Wine loader and `ld.so`. Those reservations keep the 32-bit Windows
low address space available for PE images and allocations under Wine/WoW64.
The warning was non-fatal in W3 (Wine reached `wineserver`), but leaving the
preloader's own image at `0x40000000` inside that range gives every Wine
process a host mapping inside the 32-bit Windows address space and causes the
preloader to drop the entire low reservation. That conflicts with the
preloader's WoW64 purpose, so it is treated as a loader-policy bug for
Wine/WoW64 rather than as cosmetic noise.

## Loader policy

`kernel/src/arch/x86_64/elf.c` already kept the Linux stack high and mapped
dynamic PIEs at `ELF64_PIE_BASE = 0x40000000` with the interpreter at
`ELF64_INTERPRETER_BASE = 0x60000000`. Wine's preloader is a **static PIE**
(`ET_DYN` with no `PT_INTERP`, built with `-static-pie`), like a normal Linux
static PIE executable.

The change adds:

```text
ELF64_STATIC_PIE_BASE = 0x0000555555554000
```

- `ET_DYN` **with** `PT_INTERP` (the existing glibc dynamic/fork/spawn/signal/
  runtime probes) keeps `ELF64_PIE_BASE = 0x40000000`; their interpreter stays
  at `0x60000000` and `AT_BASE` remains `0x60000000`.
- `ET_DYN` **without** `PT_INTERP` (static PIE, including Wine's preloader)
  now loads at the Linux-like high base above 4 GiB.
- A high static PIE cannot use the old low `brk` ceiling (`0x80000000`), so it
  gets the same bounded heap budget above its image, clamped below the high
  stack. The low dynamic PIE/ET_EXEC heap policy is unchanged.

The process that performs the low reservation is the static PIE preloader
itself. The earlier `bin/wine` process (dynamic PIE plus the `ld.so` interpreter
at the old low bases) re-execs `wine-preloader` before Wine initializes its
Windows address-space machinery, so those low mappings do not survive that
exec. The preloader then maps the main Wine loader and `ld.so` itself with
`wld_mmap` hint 0, which the OS allocator places at `0x100000000` or above,
outside the Windows low range.

No `syscall.c`, FAT, or `/tmp` stat code was changed.

## Evidence

Manual run summary:
[20261225-050444.md](../evidence/wine-preloader-layout/20261225-050444.md).

### Wine preloader warning removed

The W3 console harness was run with the layout-slice kernel and the current
tree's W3 data disk and launcher:

```powershell
scripts\run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 180 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-w3-kernel-preloader/kernel.elf `
  -LinuxSmokeImage build/x86-wine-console-probe/wine-console-launcher.elf `
  -GlibcRuntimeDirectory build/wine-wow64/os-glibc-runtime `
  -DataDisk build/wine-wow64/w3-data-gpt.img -MemoryMiB 2048 `
  -StageLabel w3-console-preloader
```

Serial log: `build/qemu-x86-wayland-only-w3-console-preloader.log`. It has
**zero** occurrences of `preloader: Warning` or `linux mmap failed`; the
previous run had one warning per Wine invocation for
`0x110000-0x68000000`. The preloader reservation succeeded. Wine then advanced
to the next external blocker:

```text
wineserver: fcntl /tmp/.wine-0/server-0-e23/lock: Invalid argument
```

That `/tmp` server-lock failure is owned by the steam-launch `/tmp` slice and
is not addressed here. W3 remains unpassed.

### Existing glibc layout expectations preserved

A rebuilt dynamic glibc probe was run with the same kernel:

```text
glibc x86-64 dynamic Linux runtime probe: main PASS
glibc dynamic probe: AT_BASE=0x60000000 sin=0.479426
glibc dynamic probe loaded: base=0x40000000 <main>
glibc dynamic probe loaded: base=0x100000000 /lib/libm.so.6
glibc dynamic probe loaded: base=0x1000ec000 /lib/libc.so.6
glibc dynamic probe loaded: base=0x60000000 /lib64/ld-linux-x86-64.so.2
```

The runner exited 0 and reported `Wayland QEMU acceptance passed`
(`build/glibc-dynamic-preloader-regression-qemu.out`); serial log:
`build/qemu-x86-wayland-only-glibc-dynamic-preloader-regression.log`.

### New standalone static-PIE layout gate

`tests/linux_static_pie_layout_probe.c` is a freestanding static PIE (no libc,
no interpreter). It verifies its own image is above 4 GiB and attempts the
preloader's exact `MAP_FIXED|MAP_PRIVATE|MAP_ANON|MAP_NORESERVE` `PROT_NONE`
reservation of `0x110000-0x68000000`.

`scripts/build-linux-static-pie-layout-probe.ps1` builds it as an `ET_DYN` with
no `PT_INTERP`; `config/validation-gates.json` registers the
`linux-static-pie-layout` gate with two Wayland-only runs. Required markers:

```text
static pie layout probe: base high PASS
static pie layout probe: wine low reservation PASS
static pie layout probe: PASS
Wayland QEMU acceptance passed
```

Probe SHA-256: `5573C1DA63ED0998564F60F3CD18903A8909E14A85F7CAA67619926EC2A9DA5F`.

Two gate attempts on the shared dirty tree did not complete cleanly: the
`20261225-045440` run passed the probe markers but the existing Wayland
xdg-decoration suite failed at server-side restore (`errno=11`/`EAGAIN`); the
`20261225-045800` rebuild panicked in another agent's uncommitted
`kernel/src/arch/x86_64/x86_wow64_compat_selftest.c` before the probe ran. The
standalone probe markers pass with the stable layout kernel
`build/x86-w3-kernel-preloader/kernel.elf`; an earlier equivalent probe run
with the same kernel completed Wayland acceptance before the co-tenant Wayland
rebuild, and later rebuilt-Wayland runs hit the xdg-decoration EAGAIN failure
independently of this loader change. The registered two-run gate needs a
rerun after the co-tenant tree changes settle.

## Commands

```powershell
scripts\build-linux-static-pie-layout-probe.ps1 `
  -OutputDirectory build/x86-static-pie-layout-probe

scripts\run-wayland-qemu.ps1 -WaylandOnly -WaitSeconds 420 `
  -BaseEsp build/desktop-settings-base `
  -KernelImage build/x86-static-pie-layout-kernel/kernel.elf `
  -LinuxSmokeImage build/x86-static-pie-layout-probe/static-pie-layout-probe.elf `
  -StageLabel static-pie-layout
```

## Limits

- Only **static PIE** placement changed. Dynamic PIE mains stay at
  `0x40000000` and interpreters at `0x60000000` to preserve the existing
  glibc gates; a dynamic Wine preloader build would still collide with the low
  reservation.
- The static PIE base is fixed at `0x555555554000` (no ASLR/randomization).
- The standalone probe proves the kernel layout and reservation mechanics
  without Wine; the gate wraps it. The W3 log proves the real Wine preloader no
  longer warns; it does not yet prove a WoW64 32-bit PE low-address allocation
  under Wine, and W3 remains blocked by the `/tmp` `fcntl` lock failure.
- No Wine, WoW64, 32-bit Windows or SteamSetup support is claimed.
