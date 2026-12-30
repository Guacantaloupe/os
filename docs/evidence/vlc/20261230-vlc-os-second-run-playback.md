# VLC second OS run: affinity fix passes, playback input does not open

> Follow-up: the probe2 run and host reproduction identified the root cause as
> the missing `rt_sigtimedwait` syscall (glibc `sigwait`), not a file VFS
> syscall.  The file/VFS candidates in this earlier record are superseded by
> [the sigwait root-cause record](20261230-vlc-sigwait-root-cause.md).

## Run

The second OS run used the affinity-fixed kernel/ESP and the VLC-staged data
image.  Logs:

- [serial](20261230-vlc-os-second-run-serial.log)
- [stderr](20261230-vlc-os-second-run-serial.err)

Markers (serial line numbers):

```text
318: linux-vlc: launcher start
414: linux-vlc: preflight PASS
416: Wayland welcome: compositor connection failed (errno=111)
1036: linux-vlc: vlc --version exit status 0
1635: linux-vlc: headless WAV playback exit status 0
1636: linux-vlc: playback opened FAIL
1637: linux-vlc: playback demux-wav FAIL
1638: linux-vlc: playback decoder-araw FAIL
1639: linux-vlc: playback audio-out-dummy PASS
1640: linux-vlc: vlc-probe FAILED
```

The affinity fix is verified: VLC printed its version and `--version` exited 0.
The playback marker pattern does **not** prove that playback succeeded.

## Why this is a real input failure, not just a missing log line

- The launcher's `-vv` capture worked: the log contained the `using audio
  output module "adummy"` debug line.  Verbosity/capture was active.
- On the host, a run with a **nonexistent input file** also exits 0 and prints
  the dummy audio output line, but not `successfully opened` or the
  demux/decoder lines: [host failed-open log](20261230-vlc-host-failed-open.log).
  The OS marker pattern matches that failed-input pattern.
- The generic `successfully opened` line (not module-specific) is absent, so
  VLC did not complete input open.
- The host `vlc --version` path itself loads all plugins, including
  `access/libfilesystem_plugin.so`, `demux/libwav_plugin.so` and
  `codec/libaraw_plugin.so`: [plugin-load evidence](20261230-vlc-host-plugin-load.txt).
  The three plugin files in the OS image also have identical SHA-256 to the
  host runtime: [image plugin hashes](20261230-vlc-image-plugin-hashes.txt).
  Plugin absence/corruption is therefore not the leading cause.
- The launcher's checks for the specific `wav`/`araw` module names were
  over-specific, but that is not the current blocker because the generic
  `successfully opened` check also failed.

The exact VLC error (for example `cannot open file ...`, a VFS error, or an
input-thread failure) was written to the guest's `/tmp/vlc-probe.log`.  The old
launcher never printed that file and `/tmp` is not persistent, so the text was
lost when QEMU stopped.  File visibility (launcher writes WAV, VLC reads it),
the VLC input thread, and OS VFS open semantics are the remaining candidates;
the next probe is designed to distinguish them.

## Probe2 changes

`tests/linux_vlc_launcher.c` (default probe) now:

- writes the probe WAV to `/data/users/vlc/tmp/vlc-probe.wav` and the VLC `-vv`
  log to `/data/users/vlc/vlc-probe.log` (persistent on the data image);
- writes and `fsync`s the WAV **before** the version run, then checks it from
  the launcher process and from a separately forked child process
  (`probe-wav`, `probe-wav-child`);
- accepts any demux/decoder module by checking generic
  `using demux module` / `using audio decoder module` lines, while still
  requiring `successfully opened` and the dummy audio output;
- dumps the playback log tail (up to 256 KiB) to serial when playback fails,
  and leaves the full log at `/data/users/vlc/vlc-probe.log`.

Host validation of the new probe passes:

- [host probe2 launcher log](20261230-vlc-host-probe2-launcher.log)
- [host probe2 VLC verbose log](20261230-vlc-host-probe2-vlc.log)

A host failure-path test temporarily hid
`access/libfilesystem_plugin.so`; the new launcher printed
`playback-log-begin`/`playback-log-end` and the VLC error
`no access modules matched`: [host forced-failure log](20261230-vlc-host-probe2-failure-log.txt).
That confirms the new instrumentation exposes the error instead of losing it in
guest `/tmp`.

Expected markers on the next OS run:

```text
linux-vlc: preflight PASS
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

If playback still fails, the serial log will include
`linux-vlc: playback-log path=/data/users/vlc/vlc-probe.log bytes=...` followed
by `linux-vlc: playback-log-begin` ... `linux-vlc: playback-log-end`; the full
log remains on the data image.

## Artifacts

- kernel: unchanged affinity-fixed
  `build/isolated-x86_64-kernel-affinityfix/kernel.elf`
  (SHA-256 `5b99388b39946563542fd593a6da6182b9a23bc5c595b9229aae230ba0a9c4e8`,
  Limine digest `919e5bee...ab6c`)
- ESP: `build/wayland-only-vlc-esp-probe2`, copied from the affinityfix ESP;
  only `linux-smoke.elf` and `limine.conf` differ; 38 Limine paths verify.
- `linux-smoke.elf` (new probe): SHA-256
  `95a805059fa2879581744f75572e163044ef4a9f14d48ca5f064e6f57460dac5`,
  Limine module digest
  `9b9275c9ea9bf7bb9277b76e305e681c417163809143731a53d3dc40fe353207538f449c5f9ff4d19d63f10ff92f8a2557c5cdfa97a655ba1840d1eaac789c39`.
- run script: `build/run-wsl-qemu-vlc-probe2.sh`
  - serial `build/qemu-wsl-vlc-probe2.log`
  - stderr `build/qemu-wsl-vlc-probe2.err`
  - QMP `/tmp/os-vlc-probe2-qmp.sock`
- old `build/run-wsl-qemu-vlc-affinityfix.sh` still points to the affinityfix
  ESP (old launcher); do not use it for this probe.

No QEMU was started for this analysis.  No Krita/Settings/Windows Blender file
was modified.  The kernel affinity fix is retained unchanged.  The data image
still contains the staged `/vlc` tree and its free-space state was not changed
by this preparation.
