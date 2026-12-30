# VLC playback hang: pthread_join on tid62 and SIGCANCEL (signal 32)

## Correction of the earlier futex/lock interpretation

The sigwaitfix run's QMP thread snapshot was later mapped with the full VLC
source and a host `pthread_join` probe.  The earlier "untimed mutex/lock wait"
interpretation was incorrect:

- `tid62`'s futex at `0x12cc1b0c4` is the `wait` condition variable of the
  decoder's empty `p_fifo`.  `p_fifo` base `0x12cc1b070`; the block-fifo layout
  is `lock` +0x00, `wait` +0x28, `p_first` +0x58, `pp_last` +0x60,
  `i_depth` +0x68.  The empty FIFO has `p_first=0`, `pp_last=&p_first`,
  `i_depth=0`, `i_size=0`; `DecoderThread` is in its idle wait path
  (`src/input/decoder.c:1609-1615`) and holds no `p_owner`/aout lock.  Word 0
  is a normal condition-variable state, not a lost-wake mutex.
- `tid60`'s futex at `0x131399990` is a glibc `pthread_join` join word.  The
  target thread's `struct pthread` is at `0x1313996c0`; the join word is
  `target+0x2d0` and the futex value `0x3e=62` is **tid62 itself**, not a
  mutex owner.  The host probe [joinprobe.c](../../../build/vlc-research/joinprobe.c)
  confirmed `pthread_join` waits on target descriptor `+0x2d0` with the target
  TID as the futex value.
- The address moves between runs (`0x110495990` in the earlier capture,
  `0x131399990` in the later one), with the same low 12 bits, because it lives
  in the target decoder thread's stack/TLS mapping.  The decoder `p_fifo` and
  playlist condition variable addresses are stable.

The input log stops after `waiting decoder fifos to empty` and never prints
`killing decoder fourcc`.  That matches `input_DecoderDelete()`:
`vlc_cancel(decoder)` (decoder.c:1991), `vlc_join(decoder)` (decoder.c:2015),
then `DeleteDecoder()` logs `killing decoder fourcc` (decoder.c:1819) only
after the join returns.

## Root cause

`vlc_cancel()` is `pthread_cancel()` (`src/posix/thread.c:584-587`).  On
x86-64 glibc 2.39, `pthread_cancel()` uses **SIGCANCEL = `__SIGRTMIN` = 32**
for the target-thread wake/cancellation handshake.  The OS signal layer only
supported standard signals 1-31:

- `LINUX_SIGNAL_STANDARD_MAX` is 31;
  `linux_x86_64_signal_validate_number()` rejects signals above 31 with
  `EOPNOTSUPP`, and `tgkill` calls that validator.
- `linux_x86_64_signal_dequeue()` only scanned signals 1-31.
- `rt_sigaction` already stored actions through signal 64, so glibc could
  install its SIGCANCEL handler, but the signal could not be sent or dequeued.
- `rt_sigreturn` truncated the restored mask to 31 bits, which would drop
  real-time mask state.

The decoder therefore never woke from its `p_fifo` condition wait; the input
thread's `pthread_join` waited forever.  This is neither a lock cycle nor a
lost wake on a mutex.  The `--no-audio` run passes because it has no decoder
thread to cancel/join.

## Kernel fix

`kernel/src/syscall/syscall.c`:

- x86-64 signal validation/support now accepts the real-time 32-64 range
  (SIGCANCEL=32 and SIGSETXID=33 included); the `tgkill` path can wake a
  blocked target.  The pre-existing standard signal set (1-31, except the
  unsupported job-control stop signals) is unchanged.
- `linux_x86_64_signal_dequeue()` scans in signal-number order (standard
  1-31, then real-time 32-64 ascending), matching Linux pending-signal
  priority.
- `rt_sigreturn` restores the full 64-bit mask and then removes only the
  unblockable SIGKILL/SIGSTOP bits.  The host inspection of the action
  installed by glibc `pthread_cancel` for signal 32 shows flags
  `0x14000004` (`SA_RESTORER|SA_RESTART|SA_SIGINFO`) and a non-null restorer,
  so the existing x86-64 rt_sigframe path applies to the cancellation handler.
- x86-64 `signalfd` accepts real-time signal masks and returns per-signal
  `si_code`/`si_status`; signalfd reads can drain up to the full 64-signal
  set.
- The 64-bit pending masks and 65-entry sender/code/status arrays already
  covered all 64 signals; no new allocation shape was needed.

AArch64 and the 32-bit compatibility path remain safe rejections:

- AArch64 has no `rt_sigaction`/`rt_sigreturn` handler-frame path, so
  `linux_signal_queue()` still returns `EOPNOTSUPP` for signals above 31 and
  AArch64 signalfd still rejects real-time masks.  The shared signal code
  compiles for AArch64; no RT delivery is claimed there.  AArch64 has the
  same practical pthread_cancel gap (SIGCANCEL=32 cannot be delivered); fixing
  it requires the AArch64 signal-frame/sigreturn/sigtimedwait slice first.
- The int80 compatibility dispatcher intentionally exposes only getpid, exit,
  modify_ldt and the TLS helpers.  Signal-number syscalls (including
  `tgkill`, `rt_sigaction`, `rt_sigprocmask`, `rt_sigreturn` and RT
  operations) fall through to ENOSYS; no 32-bit signal frames or RT signal
  ABI were added.  The existing 64-bit Wine/WoW64 handler path for compat
  interrupted contexts is unchanged.

## Validation probe

`tests/linux_glibc_signal_probe.c` now adds, after the existing standard
signal tests:

1. a standard `sigwait` regression using SIGUSR2;
2. a worker blocked in `pthread_cond_wait`, `pthread_cancel()` from the main
   thread, and `pthread_timedjoin_np()` with an absolute CLOCK_REALTIME
   deadline (2 s); the pre-fix kernel is expected to fail with ETIMEDOUT (110)
   or an EOPNOTSUPP pthread_cancel error;
3. SIGRTMIN and SIGRTMAX handlers, a signal-64 mask restoration check, and
   standard-before-RT/uniform-RT ordering via `rt_sigtimedwait`;
4. RT `sigtimedwait` and RT `signalfd` checks.

Host validation passes all markers:
[host probe log](../../linux-glibc-signal/20261230-rt-signal-host-probe.log).
The guest pre-fix failure is established by the QMP join-wait evidence and
the signal gate source; the new probe was not booted on the old kernel because
the QEMU is currently owned by the Windows +wgl desktop run.  A post-fix guest
run is pending and must reach the final
`glibc signal probe: PASS` marker.

## Build and validation commands

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build\isolated-x86_64-kernel-rtsignal
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-glibc-probe.ps1 -OutputDirectory build\x86-rt-signal-probe -Dynamic -SignalProbe
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-aarch64-kernel-isolated.ps1 -OutputDirectory build\isolated-aarch64-kernel-rtsignal-eval
```

Host probe (all markers PASS):

```bash
cd /mnt/c/Users/scree/Desktop/os/build/x86-rt-signal-probe
./runtime/glibc-ld-linux-x86-64.so.2 --library-path runtime ./glibc-signal-probe.elf
```

The x86-64 and AArch64 kernel builds both exited 0.  The AArch64 build is an
evaluation compile only; it retains the intentional `EOPNOTSUPP` for signals
above 31.  Host probe log: [20261230-rt-signal-host-probe.log](../../linux-glibc-signal/20261230-rt-signal-host-probe.log).

## Build artifacts

- x86-64 kernel: `build/isolated-x86_64-kernel-rtsignal/kernel.elf`,
  1,856,664 bytes, SHA-256
  `B6CA5EB7D1879EBA9C1EEE4FCBC5D11018775EA01E359867495738F8D8651162`,
  Limine BLAKE2b-512
  `5511c62ce4a03ff78c23b8131ce1fb581bea46d6751b33dae5b5e296225392e092815d3ed3256ddc119465e2a29a30cc5b6cfc2c52003d280cea120c5b5fd9c9`
  ([kernel manifest](../../../build/isolated-x86_64-kernel-rtsignal.manifest.txt)).
  The existing affinity and x86-64 `rt_sigtimedwait` changes remain.
- VLC acceptance ESP: `build/wayland-only-vlc-esp-rtsignal` (kernel +
  unchanged sigwaitfix VLC launcher; 38 Limine paths verify).
  [manifest](../../../build/wayland-only-vlc-esp-rtsignal.manifest.txt).
- Guest probe ESP: `build/wayland-only-rt-signal-esp` (kernel + the signal
  probe as `linux-smoke.elf`; no data disk attached by its run script;
  38 paths verify).
  [manifest](../../../build/wayland-only-rt-signal-esp.manifest.txt).
- Pre-fix A/B control ESP: `build/wayland-only-rt-signal-probe-prefix`
  (previous sigwaitfix kernel + the same signal probe), run with
  `build/run-wsl-qemu-rt-signal-probe-prefix.sh`; it is expected to stop at
  the pthread-cancel ETIMEDOUT marker.
  [manifest](../../../build/wayland-only-rt-signal-probe-prefix.manifest.txt).
- Probe binary: `build/x86-rt-signal-probe/glibc-signal-probe.elf`, SHA-256
  `EB13C497B06F6B65F78E32675A55598D98C8B7122D0DA02FF89D3DDF07E3ED82`.
- AArch64 evaluation compile: `build/isolated-aarch64-kernel-rtsignal-eval/kernel.elf`
  (built exit 0; no RT signal delivery enabled).
- Prepared run scripts (not executed):
  `build/run-wsl-qemu-vlc-rtsignal.sh` and
  `build/run-wsl-qemu-rt-signal-probe.sh`.
- Guest acceptance commands when the QEMU slot is free:
  `bash build/run-wsl-qemu-rt-signal-probe.sh` (no data disk) and
  `bash build/run-wsl-qemu-vlc-rtsignal.sh` (VLC acceptance).  The optional
  pre-fix control is `bash build/run-wsl-qemu-rt-signal-probe-prefix.sh`.

## Remaining limits

- Signals 32-64 use the existing coalesced pending model: one pending instance
  per signal per thread/process.  `rt_sigqueueinfo`/`tkill` and multiple
  queued instances of the same real-time signal remain unimplemented.
- Generic blocking syscalls still do not implement EINTR/SA_RESTART; the
  futex wait path is woken by the signal and the syscall-exit signal delivery
  path handles the pending signal, which is what pthread_cancel needs.
- No 32-bit signal frame ABI is implemented; this is intentional.
- AArch64 has the same real-time signal gap and remains at the standard-signal
  subset until its signal-frame path is implemented.
