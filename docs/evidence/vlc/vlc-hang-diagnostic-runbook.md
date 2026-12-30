# VLC next-round hang diagnostics (runbook)

> **2026-12-30 update:** The hang is diagnosed as `pthread_join` waiting for
> the decoder thread because glibc SIGCANCEL=32 was not deliverable.  Do not
> rerun the old A/B futex-diagnostic sequence below on the old kernel.  The
> next commands are the prepared `build/run-wsl-qemu-rt-signal-probe.sh`
> (guest signal/cancellation probe) and
> `build/run-wsl-qemu-vlc-rtsignal.sh` (VLC acceptance) from the
> [pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).
> The old text remains as the historical procedure that led to the corrected
> mapping.

Preconditions:

- Krita B has released the QEMU and `/root/blender-data-gpt.img`.
- Only one VLC QEMU runs at a time; both runs use the same image.
- These commands start QEMU, so do not run them while another guest owns the
  image.  They are prepared but were not started while Krita B was active.
- The ordinary run is the unchanged acceptance command.  The no-audio run is
  a separate diagnostic and is not acceptance.

Current result: the `--no-audio` diagnostic (B) **passed**; its serial log is
[20261230-vlc-noaudio-run-serial.log](20261230-vlc-noaudio-run-serial.log).
Input/ES/exit and dummy-audio initialization are not the blocker; the normal
run's audio decoder/ES/output path is.  The immediate next action is the
ordinary run plus QMP futex-word/queue capture; B does not need to be rerun.

Run these from WSL (the scripts `cd` to the workspace themselves):

```sh
# A. ordinary sigwaitfix retest / acceptance attempt (run as a background job)
bash build/run-wsl-qemu-vlc-sigwaitfix.sh

# B. --no-audio diagnostic (only after A's QEMU is released; background job)
bash build/run-wsl-qemu-vlc-noaudio.sh
```

The two scripts use different serial logs and QMP sockets:

| Run | serial log | QMP socket |
| --- | --- | --- |
| A ordinary | `build/qemu-wsl-vlc-sigwaitfix.log` | `/tmp/os-vlc-sigwaitfix-qmp.sock` |
| B no-audio | `build/qemu-wsl-vlc-noaudio.log` | `/tmp/os-vlc-noaudio-qmp.sock` |

## Expected markers

A (ordinary, current known hang):

```text
linux-vlc: preflight PASS
linux-vlc: sigtimedwait PASS
linux-vlc: probe-wav PASS bytes=22094 path=/data/users/vlc/tmp/vlc-probe.wav
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
```

With the current blocker it then stops after VLC's
`main input debug: waiting decoder fifos to empty`; there is no
`headless WAV playback exit status` and no `linux-vlc: vlc-probe PASS`.
If it unexpectedly passes, expect `playback opened/demux/decoder/
audio-out-dummy PASS` and `linux-vlc: vlc-probe PASS`.

B (no-audio diagnostic, host-validated markers):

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
linux-vlc: playback eof PASS
linux-vlc: playback playlist-end PASS
linux-vlc: noaudio decoder-present no
linux-vlc: noaudio audio-out-dummy-present yes
linux-vlc: vlc-noaudio PASS
```

If B exits 0 with those markers, the audio decoder/ES path is implicated.
If B hangs, the input/ES/exit path is implicated.  The aout dummy object still
initializes (`audio-out-dummy-present yes`); this variant bypasses the audio
decoder/ES, not the aout core initialization.  The no-audio marker is
deliberately distinct from the acceptance marker.

## Futex-word capture while hung

Run the read-only capture while QEMU is alive:

```sh
bash build/vlc-research/collect-vlc-hang.sh \
    /tmp/os-vlc-sigwaitfix-qmp.sock build/vlc-hang-sigwaitfix

# or, for B
bash build/vlc-research/collect-vlc-hang.sh \
    /tmp/os-vlc-noaudio-qmp.sock build/vlc-hang-noaudio
```

This produces:

- `<prefix>-qmp.txt` - QMP status, CPUs and registers;
- `<prefix>-threads.txt` - live thread table with tid/group/state/pml4/futex
  address/bitset/waiting;
- `<prefix>-futex.txt` - each group 54 thread's PML4, futex word and 64-byte
  word window, plus the `linux_futex_queues` bucket chains.

Then release that QEMU before starting the next run:

```sh
python3 build/vlc-research/qmp-quit.py \
    --socket /tmp/os-vlc-sigwaitfix-qmp.sock
# or
python3 build/vlc-research/qmp-quit.py \
    --socket /tmp/os-vlc-noaudio-qmp.sock
```

The capture is passive and does not modify the guest or the acceptance
launcher/logic.  The default acceptance ESP/launcher and its checks are
unchanged; the no-audio diagnostic is a separate ESP with the same kernel and
only `linux-smoke.elf` plus its Limine digest replaced.

## Audio-path isolation variants (only after the futex-word result)

These use the same sigwaitfix kernel and VLC data image; each has a separate
diagnostic ESP/launcher.  They are not acceptance builds.

```sh
bash build/run-wsl-qemu-vlc-audiodiag.sh avcodec
bash build/run-wsl-qemu-vlc-audiodiag.sh no-stretch
bash build/run-wsl-qemu-vlc-audiodiag.sh resampler-ugly
bash build/run-wsl-qemu-vlc-audiodiag.sh aout-file
bash build/run-wsl-qemu-vlc-audiodiag.sh clock-sync0
```

One variant at a time, run as a background job.  The serial log is
`build/qemu-wsl-vlc-audiodiag-<variant>.log`; the QMP socket is
`/tmp/os-vlc-audiodiag-<variant>-qmp.sock`.  Capture/release with the same
`collect-vlc-hang.sh` and `qmp-quit.py` commands, using that socket and a
matching output prefix.

Expected common diagnostic markers:

```text
linux-vlc: preflight PASS
linux-vlc: sigtimedwait PASS
linux-vlc: probe-wav PASS ...
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
linux-vlc: headless WAV playback exit status 0
linux-vlc: playback opened PASS
linux-vlc: playback demux PASS
linux-vlc: playback eof PASS
linux-vlc: playback playlist-end PASS
... selected variant marker(s) PASS ...
linux-vlc: vlc-audiodiag PASS
```

Variant-specific markers:

- `avcodec`: `using audio decoder module "avcodec"`;
- `no-stretch`: `linux-vlc: audiodiag scaletempo-present no` (the launcher
  fails if scaletempo is present);
- `resampler-ugly`: `using audio resampler module "ugly"`;
- `aout-file`: `using audio output module "afile"` (host also uses the ugly
  resampler);
- `clock-sync0`: `--clock-synchro 0`, normal decoder/audio markers.

A `vlc-audiodiag PASS` is diagnostic, not acceptance.  If the variant hangs,
it has no `headless WAV playback exit status` and no final marker; capture
its QMP socket before releasing it.

## Kernel symbols

The current sigwaitfix kernel is sufficient for this capture; no debug kernel
or DWARF is required.  Its symbol table includes:

```text
threads             0xffffffff80385750
thread_count        0xffffffff80385758
linux_futex_queues  0xffffffff803acef0
```

If the word/queue data is ambiguous, a separate futex WAIT/WAKE trace kernel
would be required.  No such trace kernel/ESP is prepared yet.

See also: [playback futex analysis](20261230-vlc-playback-futex-analysis.md),
[audio-path isolation analysis](20261230-vlc-audio-path-analysis.md),
[QMP inspection](qmp-thread-inspection.md), and the
[no-audio ESP manifest](../../../build/wayland-only-vlc-esp-noaudio.manifest.txt).
