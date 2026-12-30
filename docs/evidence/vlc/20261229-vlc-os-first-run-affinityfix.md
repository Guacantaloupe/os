# VLC first OS run: libnuma/sched_getaffinity bitmask OOM

## Run

The first VLC OS acceptance run used:

- ESP: `build/wayland-only-vlc-esp-futexfix` (candidate futex/SYS_EXIT kernel,
  SHA-256 `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`)
- data volume: VLC-staged `/root/blender-data-gpt.img` (`/vlc` present)
- logs: [serial](20261229-vlc-os-first-run-serial.log),
  [stderr](20261229-vlc-os-first-run-serial.err)

It reached `linux-vlc: preflight PASS` and the OS Wayland compositor became
ready, but `vlc --version` then failed:

```text
318: linux-vlc: launcher start
351: wayland: launched persistent system compositor
414: linux-vlc: preflight PASS
416: Wayland welcome: compositor connection failed (errno=111)
419: Wayland compositor service: starting
426: Wayland compositor service ready at /os-wayland-0 width=1280 height=800 pointer_x=0 pointer_y=0
577: Out of memory allocating bitmask: Cannot allocate memory
578: linux-vlc: vlc --version exit status 1
579: linux-vlc: vlc-probe FAILED
```

## Root cause

This is not real memory exhaustion and not a missing VLC library.  The string
`Out of memory allocating bitmask` is from **libnuma 2.0.18**
(`numa_bitmask_alloc()`); the only VLC runtime DSO that links libnuma is
`libx265.so.199`.  VLC's `--version` path initializes libvlc and its codec
plugin bank, so it loads `libx265_plugin.so` -> `libavcodec.so.60` ->
`libx265.so.199` -> `libnuma.so.1`.  A host `LD_DEBUG=libs` run of the same
VLC runtime confirms those loads during `--version`:
[LD_DEBUG evidence](20261229-vlc-affinity-lddebug.txt).

libnuma's constructor calls `set_numa_max_cpu()`:

1. It starts with a 4096-bit bitmask (512 bytes) and calls the raw
   `sched_getaffinity` syscall through `syscall(__NR_sched_getaffinity, ...)`.
2. Linux accepts a mask larger than the kernel cpumask, writes the actual
   cpumask size and returns that size.  The OS implementation instead rejected
   every `len > 128` bytes with `EINVAL`.
3. libnuma treated `EINVAL` as "buffer too small", doubled the mask up to
   1 MiB, then left the loop with `n = -1` and stored `cpumask_sz = n*8 = -8`.
4. `numa_allocate_cpumask()` passed `(unsigned)-8` (4294967288) to
   `numa_bitmask_alloc()`, whose huge `calloc` failed and printed the misleading
   OOM message before `exit(1)`.

The host has no `/dev/dri` and no QEMU was started for this diagnosis.  The
also-visible QEMU stderr `libEGL`/GTK warnings are from the GTK display path,
not from this VLC failure.

## Compositor and startup order

The boot configuration contains the Wayland compositor and welcome modules and
the compositor does start: the serial log shows the compositor service ready at
`/os-wayland-0`.  `linux:smoke` starts at line 318, before the compositor launch
at line 351, and the compositor service is not ready until line 426.  The
welcome client tried to connect at line 416, before the service-ready line
426, and got `ECONNREFUSED` (errno=111).  That is a separate welcome-client
startup race.  The VLC launcher is the headless default probe
(`--intf dummy`, `--aout dummy`, `--vout dummy`); it does not wait for or use a
Wayland socket, and the VLC failure occurs later at line 577.  Compositor order
is therefore not the cause of the VLC failure.  A future VLC GUI mode will need
to wait for `/os-wayland-0` and add the Qt Wayland platform plugin.

## Kernel fix and rebuilt artifacts

Only `kernel/src/syscall/syscall.c` was changed for this fix (x86-64 and
AArch64 `sched_getaffinity`/`sched_setaffinity`): accept a user buffer of at
least 8 bytes regardless of larger lengths, copy/read only the 64-bit affinity
mask, and return 8 bytes from the get syscall.  This matches Linux's
oversized-buffer semantics.  The x86-64 kernel was rebuilt from the current
source, so it retains the existing futex/SYS_EXIT fixes.  The AArch64 source
cases were updated but no AArch64 kernel was built here.

- fixed kernel:
  `build/isolated-x86_64-kernel-affinityfix/kernel.elf`
  - size 1,856,608 bytes
  - SHA-256 `5b99388b39946563542fd593a6da6182b9a23bc5c595b9229aae230ba0a9c4e8`
  - Limine/BLAKE2b-512
    `919e5bee09cb1c8914d3c7ffd95d437726f4444fd8a81f865a0448a5d73e9793624911357f0a5eee468d3e69846ac6aaa289c94062b2983b9f81d1bc1662ab6c`
- new ESP: `build/wayland-only-vlc-esp-affinityfix`
  - copied from `build/wayland-only-vlc-esp-futexfix`
  - only `kernel.elf` and `limine.conf` differ
  - `node scripts/verify-limine-config.js build/wayland-only-vlc-esp-affinityfix`
    verified 38 Limine boot paths
  - `linux-smoke.elf` SHA-256 unchanged:
    `d7caec9a43af117311e9d7380714492ceebc3b9e198dd9bede42355f5bd96c45`
  - Limine `linux:smoke` module path/digest unchanged
- run script: `build/run-wsl-qemu-vlc-affinityfix.sh`
  - same QEMU profile and VLC-staged data image
  - serial log `build/qemu-wsl-vlc-affinityfix.log`
  - stderr log `build/qemu-wsl-vlc-affinityfix.err`
  - distinct OVMF vars, QMP socket and debug log

Expected serial markers on the retry:

```text
linux-vlc: launcher start
linux-vlc: preflight PASS
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: vlc --version exit status 0
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened PASS
linux-vlc: playback demux-wav PASS
linux-vlc: playback decoder-araw PASS
linux-vlc: playback audio-out-dummy PASS
linux-vlc: vlc-probe PASS
```

The retry has **not** been run here (QEMU is intentionally not started during
this diagnosis).  No new Krita-free kernel or larger VLC-staged image is
required for this failure: the data volume still contains the complete staged
`/vlc` tree (VLC binary and `libvlc-nonroot.so` hashes match the host runtime),
the launcher preflight passes, and `/users/vlc` was created by the first run.
The remaining risk is only what the retry may uncover after libnuma is fixed,
e.g. later VLC/pthread or playback paths.
