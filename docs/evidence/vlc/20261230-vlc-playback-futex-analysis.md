# VLC playback futex waits: offline analysis

This analysis uses the saved sigwaitfix QMP thread table, the live VLC log,
VLC 3.0.20 source, and the kernel futex implementation.  No QEMU was started
and the data image was not mounted or modified.  Krita B was using the QEMU
and image at the time; the next guest-side diagnostic is prepared but not run.

## Facts from the sigwaitfix run

VLC group 54 had four threads:

- tid 54 (`linux-fork`) - main thread, `wake_deadline=130073`,
  `linux_futex_waiting=0`.  This is the rt_sigtimedwait polling sleep; the
  syscall is active.
- tid 55 (`linux-clone`) - `futex 0x40030738`, no timeout.
- tid 60 (`linux-clone`) - `futex 0x110495990`, no timeout.
- tid 62 (`linux-clone`) - `futex 0x12cc1b0c4`, no timeout.

All three clone waiters had `linux_futex_waiting=1`, `bitset=0xffffffff` and
`wake_deadline=0`.  There is no timed futex wait in the group.  The input
thread never repeated `waiting decoder fifos to empty`; its 100 ms
`ControlPop` timed wait is not the state it is in.

Thread roles follow creation order and the VLC log object pointers: tid 55 is
the playlist thread (object `0x400305f0`), tid 60 the input thread (object
`0x124000c90`), tid 62 the decoder thread (object `0x12cc1a8a0`).  The playlist
mapping below is independently confirmed by the futex address.  A future
guest-side stack/interpreter probe would be needed to make the tid 60/62 role
assignment equally direct.

## 1. Playlist: 0x40030738 is the playlist signal condvar, a normal wait

The playlist is `playlist_private_t`, whose first member is
`playlist_t public_data`.  On x86-64 with this VLC source:

```text
sizeof(playlist_t)               0x88
  fields after public_data ...   lock at 0xF8, signal at 0x120
  glibc pthread_cond_t futex     cond + 0x28
```

`pthread_cond_wait` in glibc computes the futex word as
`cond + 0x28 + 4 * group`; group 0 is the common case.  Therefore:

```text
playlist object                 0x400305f0
playlist.signal                 0x400305f0 + 0x120 = 0x40030710
signal futex word               0x40030710 + 0x28  = 0x40030738
observed tid 55 futex           0x40030738
```

This is an exact match for the playlist engine's normal `signal` condition
variable, not the playlist global mutex.  The playlist thread is idle waiting
for an input/event, which is expected while the input is stuck.

## 2. The other two waits are not audio-dummy waits

`modules/audio_output/adummy.c` has no thread:

- `start` only rewrites the sample format;
- `play` only calls `block_Release(block)`;
- `time_get` is `NULL`;
- there are no `vlc_clone` calls in `src/audio_output` (VLC 3.0 runs audio
  output callbacks in the caller/decoder thread).

The audio output object is `0x4026e5c0`; none of the three futex addresses is
in its allocation.  The three VLC clone threads are playlist, input and
decoder; there is no separate audio-dummy payload thread.  The adummy plugin
and audio timing are therefore not the waiting thread.

## 3. Input/decoder locks and the missing 100 ms retry

The input object and `input_thread_private_t` start at `0x124000c90`.  Its
control mutex/condvar (used by `ControlPop`, including the 100 ms timed wait)
would be in that private block.  The input thread's observed futex
`0x110495990` is far from `0x124000c90`, so the input thread is not blocked
on its own `lock_control` and is not in the `ControlPop` timed wait.

The input's EOF loop does:

```text
es_out_GetEmpty(p_es_out)      // EsOutControl locks p_sys->lock;
                               // input_DecoderIsEmpty locks p_fifo, p_owner->lock
if (!empty)
    print "waiting decoder fifos to empty"
    i_wakeup = now + INPUT_IDLE_SLEEP
ControlPop(..., i_deadline)
```

Since the input thread has no timed wait and no repeated message, it is most
consistent with being blocked inside an earlier `es_out_GetEmpty` call, on the
ES-output lock or a decoder FIFO/owner lock.

The decoder object is `0x12cc1a8a0`; `decoder_t` has a separately allocated
`decoder_owner_sys_t` and `block_fifo_t`.  The tid 62 futex `0x12cc1b0c4` is
`p_dec + 0x824`; that is in the decoder/FIFO/owner allocation area and is
consistent with a decoder-side `block_fifo` or owner wait.  The exact field
cannot be named without the `p_owner`/`p_fifo` pointers or a guest stack.

`input_DecoderIsEmpty` and `EsOutControl` touch three synchronization objects
in sequence (`p_sys->lock`, `p_fifo`'s lock, `p_owner->lock`); the decoder
thread normally waits on the block FIFO condvar.  A lost wake on the FIFO/
condvar or a lock cycle between input and decoder would leave exactly this
pattern: the input thread outside its timed control loop, the decoder thread
in an untimed FIFO/owner wait, and the playlist normally idle.  The current
evidence cannot distinguish "lost wake" from "lock cycle" without the futex
word/owner values.

## 4. Kernel futex audit

The implementation in `kernel/src/syscall/syscall.c` supports the private
WAIT, WAKE, WAIT_BITSET and WAKE_BITSET operations.  REQUEUE and PI operations
are not implemented; VLC/glibc do not use them for these default mutexes and
condition variables.

The parts relevant to this hang look correct:

- WAIT takes `sched_lock`, rechecks the 32-bit futex word, enqueues the waiter,
  sets `linux_futex_waiting`, sets `state=THREAD_BLOCKED`, and calls
  `schedule_locked()` under the same lock.  WAKE takes the same lock and
  matches PML4, address, and bitset.  The observed bitset is all ones, so it
  matches a WAKE/WAKE_BITSET that has a nonzero bitset.
- Timeout removal and wake removal both run under `sched_lock`; the scheduler
  tick removes the futex waiter and sets `linux_futex_timed_out`.
- WAKE removes the waiter and calls `sched_wake_locked`; if the waiter is still
  `on_cpu`, the scheduler stores `wake_pending`, and the outgoing-thread
  switch-out path promotes it to READY.  This deferred wake path is present.
- x86-64 CLONE_THREAD sets `child->pml4 = parent->pml4`; VLC group 54 threads
  share one page table.  A per-PML4 mismatch is not expected for these
  threads.
- The recent commit `aabd0575f` moved all FUTEX commands (and clock_gettime,
  clock_getres, set_tid_address, get_robust_list) out of the outer process
  lock.  It changed only the dispatch allowlist, not the futex queue/wake/timeout
  code.  The futex queue itself is protected by `sched_lock`; it does not rely
  on the process lock.  The commit's motivation (sched_unlock enabling
  interrupts while the process lock was held) is consistent with the code.
- No timed futex is involved in the three waits, so the timeout path is not
  the cause of this symptom.

I found no clear lost-wake defect in the current WAIT/WAKE/timeout code.  That
does not prove the OS is innocent: a race or a lock cycle can only be
classified with the futex word/owner and a trace.  The audit does rule out the
simple hypotheses of bitset mismatch, different PML4s, or an unsupported
requeue/PI operation for these VLC waits.

## Verdict (provisional)

- Not the audio-dummy thread or an audio timer: adummy has no thread, and no
  wait is near the audio output object.
- Not a per-PML4 futex-key mismatch: the VLC threads share their parent PML4.
- Not a bitset/requeue/PI mismatch: the observed waits have all-ones bitsets
  and no deadlines, and VLC uses the supported basic operations.
- The playlist thread is in a normal condvar wait.  The abnormal state is the
  input thread outside its 100 ms timed control wait, with the decoder thread
  also in an untimed wait.  The most likely category is a VLC input/decoder
  synchronization lost wake or lock cycle.  The recent process-lock move is
  not supported by the evidence as the cause.

## Prepared next diagnostics

1. **Futex word/owner read (no new ESP).**  A read-only QMP script is at
   `build/vlc-research/qmp-read-futex-words.py`.  On the next VLC hang it will:

   - read each group 54 thread's `pml4` (to prove they match) and
     `linux_futex_address`/bitset;
   - walk the VLC page table through QMP `xp` and print the 32-bit futex word
     and a 64-byte window around it.

   If the word is 0 and the waiter is queued, that is a lost wake; if it is
   held by another VLC thread, that is a lock cycle.  The script has only been
   syntax-checked; it has not been run against a QEMU.

2. **No-audio VLC variant (diagnostic only).**  Host validation passed:

   ```text
   vlc ... --aout dummy --vout dummy --play-and-exit --no-media-library \
       --no-audio /data/users/vlc/tmp/vlc-probe.wav
   exit 0
   ```

   The host log ([saved here](20261230-vlc-host-noaudio.log)) still initializes
   `adummy`, opens the WAV, reaches EOF, ends the playlist and exits; it has
   no `using audio decoder module` line.  This variant would be a separate
   diagnostic launcher/ESP; the normal acceptance logic and markers would
   remain unchanged.  It has not been built into an
   ESP.  If a guest no-audio run exits, the blocker is in the audio
   decoder/ES path; if it hangs, the input/ES/exit path is involved.

3. **Kernel futex trace (if the word read is ambiguous).**  Add a small
   group-54 trace ring recording WAIT/WAKE with tid, pml4, address, value,
   bitset, deadline, result, woken count, and the `on_cpu`/`wake_pending`
   outcome, dumped through the existing debug-syscall/serial path after a
   launcher timeout.  That would show an unpaired WAKE, a bitset/address/PML4
   miss, or a wake deferred without promotion.  No such kernel change has
   been made.

No new QEMU was started, no data image was mounted or modified, and no
Krita/File Manager/Settings files were touched.  Nothing was committed.
