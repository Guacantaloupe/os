# VLC sigwaitfix OS run: sigwait works; playback hangs

> **2026-12-30 correction:** The QMP thread/futex addresses were later mapped
> exactly.  `tid60` was in `pthread_join` waiting for `tid62`; its futex word
> `0x3e` was tid62's TID in the target pthread descriptor, not a lock owner.
> `tid62` was idle on the decoder's empty `p_fifo` condition variable.  The
> root cause is that glibc `pthread_cancel` uses SIGCANCEL=32, which the OS
> signal layer rejected.  The lock/futex interpretation below is superseded by
> the [pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).

## Run outcome

The sigwaitfix ESP ran with the new x86-64 `rt_sigtimedwait` kernel.  The
launcher printed:

```text
linux-vlc: sigtimedwait PASS
linux-vlc: probe-wav PASS bytes=22094 path=/data/users/vlc/tmp/vlc-probe.wav
VLC version 3.0.20 Vetinari (3.0.20-0-g6f0d0ab126b)
linux-vlc: vlc --version exit status 0
linux-vlc: probe-wav-child PASS
```

It never printed `linux-vlc: headless WAV playback exit status`, the
playback PASS/FAIL markers, or `linux-vlc: vlc-probe`.  The launcher was inside
its blocking `waitpid()` for the playback VLC process, so it had no timeout or
failure path to print.  The serial stopped at 03:59:12 (mprotect trace lines);
the QEMU was still running until it was released through QMP `quit`.

The run script is `exec qemu-system-x86_64 ...`; QEMU's host exit status (or
the wrapper's exit 0 after the QMP quit) is not the guest VLC result.  The
missing `headless`/`vlc-probe` markers are exactly what a launcher blocked in
`waitpid` produces.  There was no marker timeout.

## What playback actually did

The live `/users/vlc/vlc-probe.log` was saved before the image was handed to
Krita: [live VLC log](20261230-vlc-os-sigwaitfix-live-vlc.log); the serial
record is [here](20261230-vlc-os-sigwaitfix-hang-serial.log).  It reaches:

```text
main stream debug: using access module "filesystem"
main input debug: `file:///data/users/vlc/tmp/vlc-probe.wav' successfully opened
wav demux debug: found Raw audio audio format
main decoder debug: using audio decoder module "araw"
main input debug: EOF reached
main audio output debug: output 'f32l' 44100 Hz Mono frame=1 samples/4 bytes
main input debug: Decoder wait done in 1500 ms
main input debug: waiting decoder fifos to empty
```

It does not continue.  The host success log, by contrast, immediately follows
`waiting decoder fifos to empty` with `killing decoder fourcc`, then removes
the modules, reaches `dead input`, `end of playlist, exiting`, and exits the
main libvlc.  The guest is stuck before teardown.

The input thread's EOF loop prints `waiting decoder fifos to empty` every
`INPUT_IDLE_SLEEP` (100 ms) if it keeps cycling.  The live log recorded one
message and did not grow for many minutes.  This is consistent with the input
thread being blocked on an untimed lock/futex before reaching its
`ControlPop()` 100 ms timed condvar wait.

## QMP thread state

Read-only QMP evidence: [thread table](20261230-vlc-os-sigwaitfix-hang-threads.txt),
[QMP status/registers](20261230-vlc-os-sigwaitfix-hang-qmp.txt), and
[host thread CPU snapshot](20261230-vlc-os-sigwaitfix-hang-host-threads.txt).
The guest was idle (CPU#0 `HLT=1`, all vCPU host threads in `futex_do_wait`).

VLC group 54 had four threads:

```text
tid 54 (linux-fork):  BLOCKED, futex_waiting=0, wake_deadline=130073
tid 55 (linux-clone): BLOCKED, futex_waiting=1, wake_deadline=0,
                      futex 0x40030738
tid 60 (linux-clone): BLOCKED, futex_waiting=1, wake_deadline=0,
                      futex 0x110495990
tid 62 (linux-clone): BLOCKED, futex_waiting=1, wake_deadline=0,
                      futex 0x12cc1b0c4
```

- The main thread is in the new `rt_sigtimedwait` polling sleep: it has a
  short `wake_deadline` (the polling loop) and no futex wait.  It did not exit
  early.  `sigtimedwait PASS` and this state show the syscall is working.
- All three playback threads are blocked in **untimed** futex waits
  (`wake_deadline=0`, `linux_futex_waiting=1`, bitset all ones).  None is in a
  timed condvar wait; the input thread's 100 ms timed wait is not active.
  The addresses are distinct, so they are waiting on separate locks.
- The launcher (`linux-smoke`, tid 31) is blocked waiting for the VLC child.
- The main VLC thread did **not** receive `pthread_kill(main, SIGTERM)`: the
  exit handler is invoked only after playback reaches playlist end, and the
  input/decoder path never gets there.  A `rt_sigtimedwait` cannot receive a
  signal that was never sent.

This is not the missing-syscall failure of probe2 and not a file-VFS failure:
the file opened, WAV/araw decoded, EOF was reached, and audio output was
initialized.  The later address mapping identified the remaining wait as
tid60 in `pthread_join` for tid62; the join futex word is the target TID, and
tid62 is idle on the empty decoder `p_fifo` because glibc `SIGCANCEL`=32 was
rejected by the OS signal layer.  This is neither a mutex lock cycle nor a
lost wake on a mutex.  The new sigwait code is not holding the process lock
while sleeping and is not the thread holding any of the VLC futexes.  See the
[pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).

## Disposition

The QEMU was released with QMP `quit` after the evidence above was saved.  No
new QEMU was started.  The data image was not mounted or written after the
Krita staging notice; the live VLC log was read with a read-only loop earlier,
before that notice.

Next step is the corrected real-time-signal/pthread-cancel path, not a futex
lock fix.  The x86-64 RT-signal kernel and VLC/probe ESPs are built (see the
[pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md)).
Once the QEMU slot is free:

1. run the signal/cancellation probe with
   `build/run-wsl-qemu-rt-signal-probe.sh` and require the final PASS;
2. run VLC acceptance with `build/run-wsl-qemu-vlc-rtsignal.sh` and require
   the playback markers;
3. keep `--no-audio` as the regression control.

This record itself claims no lock/futex fix; the corrected root cause and
real-time-signal fix are in the
[pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).
The QMP thread-table procedure and scripts are documented in
[QMP thread inspection](qmp-thread-inspection.md).
