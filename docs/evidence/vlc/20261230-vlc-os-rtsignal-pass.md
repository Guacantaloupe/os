# VLC OS headless playback PASS after SIGCANCEL / real-time-signal fix

The normal VLC acceptance path now completes in the OS. The earlier hang was
`pthread_join` waiting for the decoder thread after `pthread_cancel()` could not
deliver glibc's `SIGCANCEL = 32`; the x86-64 real-time-signal implementation
and the signalfd fixes resolved the path.

## VLC acceptance

Command (WSL, repository root):

```sh
bash build/run-wsl-qemu-vlc-rtsignal.sh
```

- ESP: `build/wayland-only-vlc-esp-rtsignal` (x86-64 RT-signal kernel
  `B6CA5EB7...`, which has the pthread_cancel/SIGCANCEL support; VLC does not
  use the later signalfd multi-record fix).
- Serial log: `build/qemu-wsl-vlc-rtsignal.log`.

Key markers:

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

This is headless dummy-output playback of the generated WAV. A VLC window,
real audio-device output, video/GPU output and desktop-catalog integration
remain separate acceptance items.

## Signal probe and signalfd fixes

The normal VLC path uses `sigwait()` and `pthread_cancel()`; VLC does not use
signalfd. Two additional signalfd ABI defects exposed by the extended probe
were fixed separately:

- `signalfd(-1, ...)` reaches the kernel as zero-extended `0xffffffff` in the
  32-bit fd argument; the kernel now interprets the argument as `int32_t`.
- `linux_signalfd_read()` mixed a byte count with a record limit, so a read
  with two pending records returned only 128 bytes; it now uses a byte limit.

Final probe command:

```sh
bash build/run-wsl-qemu-rt-signal-probe.sh
```

- Probe kernel: `build/isolated-x86_64-kernel-rtsignal-signalfdread/kernel.elf`,
  SHA-256 `20E290ECBFBDF45309E8F0A123CDC2DD2AC631FF7D3C1A1CD29FBF510A5AB58B`.
- Probe ESP: `build/wayland-only-rt-signal-esp`.
- Serial log: `build/qemu-wsl-rt-signal-probe.log`.
- Final marker: `glibc signal probe: PASS`.

The final guest probe reported:

```text
glibc signal probe: pthread_cancel condvar/timedjoin PASS
glibc signal probe: RT handler/mask restore signal=34 PASS
glibc signal probe: RT handler/mask restore signal=64 PASS
glibc signal probe: standard before RT priority PASS
glibc signal probe: RT ascending priority PASS
glibc signal probe: sigwait RT SIGRTMIN+2 PASS
glibc signal probe: RT signalfd PASS
glibc signal probe: signalfd standard before RT order PASS
glibc signal probe: PASS
```

## Current signal topology and limits

x86-64 now supports signals 1–64 in pending masks, `tgkill`, action, masks,
`rt_sigreturn`, `sigwait`/`rt_sigtimedwait` and signalfd; standard signals are
selected before real-time signals and RT signals are selected in ascending
order. AArch64 and compat32 signal frames remain safe rejections. Real-time
signals still use one pending bit per signal (no multiple queued instances),
and `rt_sigqueueinfo`/`tkill`, SCTP-style EINTR/`SA_RESTART` interruption and
full UID/process-group permission semantics remain future work.

The VLC playback evidence is also referenced from
[the VLC target](../../targets/vlc.md) and the pthread-cancel record
[20261230-vlc-pthread-cancel-rt-signal-fix.md](20261230-vlc-pthread-cancel-rt-signal-fix.md).
