# VLC third OS run: root cause is a missing rt_sigtimedwait, not file VFS

> Follow-up: the sigwaitfix OS run passed `sigtimedwait PASS` and reached
> WAV/araw decode, EOF and audio output, then hung.  The later futex mapping
> corrected the initial "three untimed futex waits" reading: `tid60` was in
> `pthread_join` waiting for the decoder thread, whose SIGCANCEL=32 could not
> be delivered; `tid62` was idle on the empty decoder `p_fifo`.  See the
> [sigwaitfix hang record](20261230-vlc-os-sigwaitfix-hang.md) and the
> [pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).
> The missing-syscall fix is verified; the remaining blocker was the
> real-time-signal/pthread-cancel path.

## Third OS run (probe2)

The probe2 run produced the complete VLC `-vv` log.  Markers:

```text
linux-vlc: probe-wav PASS bytes=22094 path=/data/users/vlc/tmp/vlc-probe.wav
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened FAIL
linux-vlc: playback demux FAIL
linux-vlc: playback decoder FAIL
linux-vlc: playback audio-out-dummy PASS
linux-vlc: playback-log path=/data/users/vlc/vlc-probe.log bytes=13806
linux-vlc: vlc-probe FAILED
```

The complete serial log including the echoed VLC log is
[20261230-vlc-os-third-run-serial.log](20261230-vlc-os-third-run-serial.log).
The relevant internal order is:

```text
main libvlc debug: exiting                         <-- before input read
main playlist debug: processing request ...
main playlist debug: starting playback of new item
main stream debug: using access module "filesystem"
main libvlc debug: removing all interfaces
main playlist debug: destroying
main playlist debug: incoming request - stopping current input
cache_read stream debug: starting pre-buffering
cache_read stream debug: pre-buffering done 0 bytes in 0s - 0 KiB/s
cache_read stream error: cannot pre fill buffer
main demux debug: no demux modules matched
main playlist debug: dead input
```

The filesystem access module opened successfully (`using access module
"filesystem"`); there is no `cannot open file` or `read error` message.  The
`cache_read` failure is a **symptom of the input being stopped during VLC
shutdown**, not evidence of a read syscall returning 0.

## Why the main thread exits early

VLC 3.0.20's `bin/vlc.c` blocks signals and then calls `sigwait()` after
`libvlc_playlist_play()`.  The exit handler sends SIGTERM to the main thread
at playback end (`pthread_kill`).  `sigwait` is implemented by glibc via
`rt_sigtimedwait(2)` (x86-64 syscall 128), which the OS did not implement.
`sigwait()` therefore returned immediately with ENOSYS, and VLC (which ignores
the return value) proceeded to `libvlc_release()`.  That destroys the playlist
and stops the input while it is still starting.

Host evidence:

- Host success log: `main libvlc debug: exiting` appears **after**
  `successfully opened` (line 235; playback had already succeeded).
- Host reproduction with a small LD_PRELOAD override making `sigwait()` return
  ENOSYS immediately, using the same valid WAV and VLC arguments:
  [host no-sigwait reproduction](20261230-vlc-host-no-sigwait-repro.log).
  It shows the same early main exit, playlist destruction, stopping the input,
  successful filesystem access, 0-byte cache prefill, no demux modules and dead
  input.  This isolates the failure to the signal path, not file VFS.
- glibc 2.39 `sigwait` disassembly calls `__sigtimedwait`, which executes
  syscall 128 with an 8-byte sigset; VLC ignores the return value:
  [glibc sigwait disassembly](20261230-vlc-glibc-sigwait-disasm.txt).

Therefore the lseek/fstat/read/pread/O_NONBLOCK/stat-layout hypotheses are not
the cause of this symptom.  The OS's file open, fstat and pread paths were
also exercised successfully by the launcher and by the filesystem access
module's successful open.

## Fix

`kernel/src/syscall/syscall.c`:

- adds `linux_x86_64_rt_sigtimedwait`: validates the set/info/timeout,
  dequeues a pending signal from the thread or process pending masks, fills
  `linux_x86_64_siginfo_t`, supports timeout expiry with EAGAIN, and waits
  with a small polling sleep so a signal queued by `pthread_kill`/`tgkill`
  wakes it;
- dispatches x86-64 syscall 128;
- adds syscall 128 to the dispatch-without-process-lock list so the wait does
  not hold the process spinlock.

`kernel/include/abi/linux_x86_64.h`:

- adds `LINUX_X86_64_SYS_RT_SIGTIMEDWAIT = 128`.

`tests/linux_vlc_launcher.c`:

- default probe adds a `sigtimedwait({SIGUSR1}, 100 ms)` check with SIGUSR1
  blocked.  On Linux the timeout returns EAGAIN; with the missing syscall it
  returns ENOSYS immediately.

Host launcher validation after the fix:
[20261230-vlc-host-sigwaitfix-launcher.log](20261230-vlc-host-sigwaitfix-launcher.log)
shows `linux-vlc: sigtimedwait PASS` followed by the normal probe-wav and
playback PASS markers.

## Artifacts

- kernel: `build/isolated-x86_64-kernel-sigwaitfix/kernel.elf`,
  1,856,664 bytes, SHA-256
  `e09e7f845797815ba877defc1dd63b0cda0c78d8ae541b7623271e53243de5c0`,
  Limine BLAKE2b-512
  `98b3f6fe2dcb79c0b6cf4662bdcf1f52763e849423290c8bf9d0a0b4b2676a0ae089ff35649a705b1cbbe23cb6d51a0e1376410127e71095f895decbae3bf813`;
  the earlier affinity fix remains in this source/build.
- launcher: SHA-256
  `9782869b007b350a6fa6ad1344cdcb42db8672b9bcd7863ec7ee52ab984f4fd3`.
- ESP: `build/wayland-only-vlc-esp-sigwaitfix`, copied from the probe2 ESP;
  only `kernel.elf`, `linux-smoke.elf` and `limine.conf` changed; 38 Limine
  paths verify.
- run script: `build/run-wsl-qemu-vlc-sigwaitfix.sh`;
  serial `build/qemu-wsl-vlc-sigwaitfix.log`.

Expected markers on the next OS run:

```text
linux-vlc: preflight PASS
linux-vlc: sigtimedwait PASS
linux-vlc: probe-wav PASS bytes=22094 path=/data/users/vlc/tmp/vlc-probe.wav
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened PASS
linux-vlc: playback demux PASS
linux-vlc: playback decoder PASS
linux-vlc: playback audio-out-dummy PASS
linux-vlc: vlc-probe PASS
```

If playback still fails, the serial tail will include the full VLC `-vv` log;
the new `sigtimedwait` marker separately distinguishes a missing syscall from
a later signal/playback problem.  No QEMU was started for this analysis; no
Krita/File Manager/Settings file was modified.
