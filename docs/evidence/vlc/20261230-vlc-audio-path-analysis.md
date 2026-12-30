# VLC audio-path isolation after the no-audio pass

> **2026-12-30 correction:** The later futex-word mapping identified tid60's
> wait as a `pthread_join` join word in tid62's pthread descriptor, not a
> VLC lock, and tid62 as idle on the empty decoder `p_fifo`.  The normal hang
> was caused by the OS rejecting glibc SIGCANCEL=32, not by the audio module
> stack.  The audio-path isolation below remains useful as a negative result,
> but its lock/futex classification and recommended futex diagnostic are
> superseded by the
> [pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).

## Result already obtained

The `--no-audio` diagnostic run passed.  The serial log is
[20261230-vlc-noaudio-run-serial.log](20261230-vlc-noaudio-run-serial.log):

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
linux-vlc: noaudio decoder-present no
linux-vlc: noaudio audio-out-dummy-present yes
linux-vlc: vlc-noaudio PASS
```

This proves that with no audio decoder/ES, the input, ES/exit path, WAV
open/demux, the 100 ms control path and the dummy audio-output initialization
all succeed.  The normal run's extra work is the audio decoder thread and the
audio decoder/ES/output path.

## Normal-run audio path and threads

The normal VLC group 54 has only four threads:

```text
tid 54 main        rt_sigtimedwait polling sleep
tid 55 playlist    playlist signal condvar (normal wait; exact mapping)
tid 60 input       untimed futex (blocked)
tid 62 decoder     untimed futex (blocked)
```

There is **no audio-output thread** in this VLC 3.0/adummy build.  The only
extra VLC thread in the normal run versus the passing no-audio run is the
audio decoder thread.  The normal `waiting decoder fifos to empty` stop is
therefore a decoder/input/aout synchronization point, not an output-thread
wait.

## Source audit of the audio path

- `modules/codec/araw.c`: no `vlc_mutex`, `vlc_cond`, `vlc_thread`,
  `pthread`, or wait calls.  The only `wait` match is a comment about the
  first PTS.
- `modules/audio_filter/scaletempo.c`: no lock/condition/thread/timer calls.
- `modules/audio_output/adummy.c`: `play` only calls `block_Release`,
  `flush` is a no-op, `time_get` is `NULL`.  No lock, condition, thread or
  timer.
- `modules/audio_output/file.c`: no lock/condition/thread/timer in the
  output path; it writes samples to a file.
- `src/audio_output`: no `vlc_clone`, no `vlc_cond`, no `vlc_timer` wait.
  The aout owner has four mutexes (`lock`, `req.lock`, `dev.lock`,
  `vp.lock`), but no condition-variable wait and no worker thread.
- `aout_DecPlay` holds `aout_OutputLock` (`owner->lock`) across the filter
  chain, volume, synchronization and the output plugin callback.  The normal
  decoder thread also calls `aout_DecFlush` at EOF after draining.
- `DecoderThread` waits on the decoder FIFO internal condition variable while
  idle; at EOF it drains, calls `aout_DecFlush`, then marks `drained` and
  signals `wait_acknowledge`.  `input_DecoderIsEmpty` locks the decoder FIFO
  and the decoder-owner lock under the ES-output lock.
- The normal group has no VLC timer thread.  The decoder/input condition
  variables include `p_fifo`'s internal condvar and the wait_acknowledge/
  wait_timed condvars; the observed three waits all have no deadline, so the
  timed `wait_timed`/ControlPop paths are not the current state.  If the
  audio-path blocker is an OS futex issue, it is an untimed mutex/condvar
  wake, not a missing timeout.

Consequences:

- A dedicated araw decoder wait or scaletempo wait is not present in source.
  Those modules have no blocking primitives of their own.
- A dedicated audio-output-dummy thread wait is not present; adummy has no
  thread or timer.  The no-audio run still initializes adummy and passes.
- A separate VLC timer thread is not present in the normal group.
- The remaining candidate is decoder/ES/aout-core synchronization (a mutex or
  condvar), or an OS futex lost-wake on one of those waits.  The normal futex
  word/queue values are needed to distinguish "unlocked mutex with a queued
  waiter" (lost wake) from "held mutex by a live thread" (lock cycle).

## Host-validated isolation matrix

All runs below used the same VLC 3.0.20 runtime, the same probe WAV, dummy
video/interface settings and host `/data`; no QEMU or data image was used.
All returned 0 on the host.

| Host variant | Observed effect | Interpretation if guest behavior differs |
| --- | --- | --- |
| normal | araw, scaletempo, audio_format, samplerate, adummy | baseline |
| `--no-audio` | no audio decoder or filters; adummy still initializes | passed already; rules out input/ES/exit and aout initialization |
| `--codec=avcodec` | decoder becomes `"avcodec"` | if it passes, araw-specific; if it hangs, not araw |
| `--codec=lpcm` | did not force lpcm; still `"araw"` | not usable for isolation |
| `--no-audio-time-stretch` | removes scaletempo | if it passes, scaletempo/time-stretch; if it hangs, not |
| `--audio-filter=` (empty) | scaletempo still loaded | not usable; time-stretch auto-loads scaletempo |
| `--audio-resampler=ugly` | samplerate replaced by ugly | if it passes, samplerate-specific |
| `--aout=file --audiofile-file=...` | output becomes `"afile"`; resampler becomes ugly | if it passes, adummy/output-format; changes resampler too |
| `--aout=amem` | host fell back to pulse | not usable as a silent alternative |
| `--audiofile-format=fl32` | `afile` rejected format string | not usable |
| `--clock-synchro=0` | audio path otherwise unchanged | clock/pacing isolation |
| `--no-video` | audio path unchanged | negative control; WAV has no video ES |

The `aout=file` variant changes the resampler to `ugly`, so it is not a pure
adummy-vs-aout test.  If it passes, also test `--audio-resampler=ugly` with
adummy to separate samplerate from the output plugin.

Host launcher validation logs:
[avcodec](20261230-vlc-host-audiodiag-avcodec.log),
[no-stretch](20261230-vlc-host-audiodiag-no-stretch.log),
[aout-file](20261230-vlc-host-audiodiag-aout-file.log),
[resampler-ugly](20261230-vlc-host-audiodiag-resampler-ugly.log),
[clock-sync0](20261230-vlc-host-audiodiag-clock-sync0.log).
Prepared ESP manifest: [audio-path diagnostic ESPs](../../../build/wayland-only-vlc-esp-audiodiag.manifest.txt).

## Recommended next step

### Priority 0: normal run plus read-only QMP futex-word/queue capture

The later pthread-cancel diagnosis supersedes this priority.  The futex-word
capture was performed and corrected the lock interpretation; the current next
step is the RT-signal probe/VLC acceptance in the
[pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).
The historical collection command follows:

```sh
# from WSL, background
bash build/run-wsl-qemu-vlc-sigwaitfix.sh

# while alive, after it reaches the known hang
bash build/vlc-research/collect-vlc-hang.sh \
    /tmp/os-vlc-sigwaitfix-qmp.sock build/vlc-hang-sigwaitfix

# release
python3 build/vlc-research/qmp-quit.py \
    --socket /tmp/os-vlc-sigwaitfix-qmp.sock
```

The serial still has no `headless WAV playback exit status` and no
`linux-vlc: vlc-probe PASS`; VLC's live log stops at `waiting decoder fifos
to empty`.  The collection prints the three group-54 waits, their PML4s,
their 32-bit futex words/windows, and the kernel futex queues.

Decision rule:

- futex word 0 (or unlocked) for a mutex whose waiter is queued: lost wake,
  pointing at an OS futex / wake bug or a missed VLC signal;
- word held / owner TID in another VLC thread: VLC lock cycle/deadlock;
- if the word is a normal p_fifo condvar or playlist signal, do not count it
  as a lost wake; the playlist signal is known normal.

The current kernel is sufficient for this capture (symbols `threads`,
`thread_count`, `linux_futex_queues`; HMP `x`/`xp`; no DWARF/KASLR issue).
The QMP flow does not modify the guest or acceptance logic.

### Priority 1: minimal parameter isolation, only if the word/queue result is not decisive

Each parameter variant uses a separate diagnostic launcher/ESP; the kernel is
unchanged.  These are now built and host-validated.  Recommended order:

1. `--codec=avcodec` — decoder substitution (no other audio change).
2. `--no-audio-time-stretch` — removes scaletempo; do not use empty
   `--audio-filter`, which leaves scaletempo auto-loaded.
3. `--audio-resampler=ugly` — resampler substitution.
4. `--aout=file --audiofile-file=/data/users/vlc/tmp/vlc-audiodiag-out.wav` —
   output substitution (know that it also uses the ugly resampler).
5. `--clock-synchro=0` — clock/pacing isolation.
6. `--no-video` — a negative control only.

Expected diagnostic markers for these should be the same as the normal
launcher except that the decoder/audio-output module marker is the selected
one; use a distinct `linux-vlc: vlc-audiodiag` result marker so they cannot
be mistaken for acceptance.  All of the above returned 0 in host tests; the
guest outcome is what distinguishes them.

Prepared variant ESPs and run commands (same sigwaitfix kernel):

```sh
bash build/run-wsl-qemu-vlc-audiodiag.sh avcodec
bash build/run-wsl-qemu-vlc-audiodiag.sh no-stretch
bash build/run-wsl-qemu-vlc-audiodiag.sh resampler-ugly
bash build/run-wsl-qemu-vlc-audiodiag.sh aout-file
bash build/run-wsl-qemu-vlc-audiodiag.sh clock-sync0
```

Each uses QMP socket `/tmp/os-vlc-audiodiag-<variant>-qmp.sock` and the
read-only capture/release flow.  `--no-video` was not built as an ESP (the
WAV has no video ES; source audit shows no video involvement); it is only a
control if needed.

These audio-path variants remain optional historical diagnostics; the actual
blocker required the RT-signal kernel, not an audio variant.  A futex
WAIT/WAKE trace kernel is not needed for the corrected pthread-cancel path.

No QEMU was started, the data image was not mounted or modified, and no
Krita/File Manager/Settings file was touched.  Nothing was committed.
