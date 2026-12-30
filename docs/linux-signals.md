# Linux signal support

## x86-64 user signal frames

x86-64 Linux processes now have per-thread signal masks, pending sets and
alternate signal stacks, process-shared dispositions, and an `rt_sigreturn`
frame path. The implementation is in `kernel/src/syscall/syscall.c` with the
userspace-entry trampoline in
`kernel/src/arch/x86_64/linux_signal_entry.S` and ABI layouts in
`kernel/include/abi/linux_signal_x86_64.h`.

- `rt_sigaction` stores dispositions for signals 1 through 64. On x86-64,
  catchable non-job-control signals 1-64 are queued and delivered, including
  glibc's `SIGCANCEL`=32 / `SIGSETXID`=33 and user real-time signals 34-64;
  the existing job-control stop signals (SIGSTOP/SIGTSTP/SIGTTIN/SIGTTOU) do
  not have a delivery path. Standard signals 1-31 take priority over
  real-time signals; real-time signals are selected in ascending number.
  Signals 32-64 use the existing one-pending-bit model (multiple instances of
  the same RT signal are coalesced). SIGKILL and SIGSTOP cannot be caught.
  `SA_SIGINFO`, `SA_ONSTACK`, `SA_RESTART`,
  `SA_RESTORER`, `SA_NODEFER`, and `SA_RESETHAND` are stored. A custom handler
  must carry a restorer, as on Linux.
- `sigaltstack` manages a per-thread alternate stack, reports `SS_ONSTACK`,
  and restores the stack description through `ucontext`. The minimum enabled
  size is 2048 bytes. `SS_AUTODISARM` is accepted and stored, but automatic
  disarming has not been implemented.
- `rt_sigprocmask` maintains a 64-bit per-thread mask. SIGKILL and SIGSTOP
  cannot be blocked. Signals 1-64 share the 64-bit pending mask and per-signal
  sender/code/status metadata; real-time signals use one pending bit per
  signal (not a multi-instance queue). Local queueing and mask changes advance
  the existing `signalfd` readiness generations. `rt_sigreturn` restores the
  full 64-bit mask, including real-time bits.
- x86-64 `rt_sigtimedwait` is implemented (glibc `sigwait`/`sigwaitinfo`/
  `sigtimedwait`). It selects pending blocked standard or real-time signals
  from the thread or process pending sets, fills the Linux `siginfo` layout,
  supports a timeout (EAGAIN on expiry), and waits with a short polling sleep
  so a signal queued by another thread wakes it. The syscall is dispatched
  without the process spinlock. AArch64 does not implement it yet.
- x86-64 `kill` and `tgkill` support self, sibling threads, and direct
  parent/child targeting (or PID 0 for the caller's thread group), and accept
  signals 1-64 except the unsupported job-control stop signals, including
  `SIGCANCEL`=32 and `SIGSETXID`=33. There is no UID/session model yet, so
  other targets are denied. Process groups
  (`kill(-pgid, ...)`), broadcasts, `tkill`, `rt_sigqueueinfo`, and
  multi-instance real-time queueing are unsupported.
- User handlers are entered at a syscall exit or a synchronous hardware
  exception for standard and real-time signals:
  SIGSEGV, SIGILL, SIGFPE, SIGBUS, SIGTRAP, SIGUSR1, SIGUSR2, SIGCHLD, SIGINT
  (plus the other standard default/catchable signals) and x86-64 real-time
  signals 32-64, including the glibc pthread-cancel signal. The process-wide
  pending set can wake a blocked target thread.
- A delivered handler gets a Linux x86-64 `rt_sigframe`: `siginfo` with
  `si_signo`/`si_code`/sender/status where available, `ucontext`, `sigcontext`,
  and an FXSAVE-format FPU state. The interrupted general registers, RIP, RSP,
  RFLAGS, mask, and FPU state are restored by `rt_sigreturn`. Invalid return
  frames fail closed. `si_uid` is reported as 0 because the OS has no UID model.
- Default actions follow the standard signals: terminating signals stop the
  thread group with status `128 + signal`; SIGCHLD and other ignored-by-default
  standard signals are discarded; real-time signals default to termination
  unless a handler is installed; SIGCHLD is emitted when a child exits, is
  killed, or dumps. Stop/continue job control is not implemented.
- Synchronous faults enter this path only for user-mode x86-64 interrupted
  contexts. Kernel faults still use the original kernel handlers. A compatibility
  interrupted context (CS=0x23) uses the existing 64-bit Wine/WoW64 handler
  frame path; no 32-bit signal-frame ABI is implemented. The int80 compatibility
  dispatcher exposes no signal-number syscalls (`kill`, `tgkill`,
  `rt_sigaction`, `rt_sigprocmask`, `rt_sigreturn` and real-time operations
  all return ENOSYS), so it cannot request or install a 32-bit RT handler.

## Signalfd limits

The previous `signalfd` behavior for blocked signals, `poll`/`read`, and
edge-triggered epoll is preserved. On x86-64 the signalfd mask may include
signals 32-64, and `read()` returns the pending `si_code`/`si_status`
metadata for those signals as it does for standard signals. A single `read()`
returns all pending records that fit up to the requested record count (capped
at 64), with standard signals before real-time signals, matching Linux. The fd
argument follows the Linux `int` syscall ABI (glibc's `signalfd(-1, ...)` create
form passes -1 in a 32-bit register). AArch64 still rejects real-time signalfd masks
because it has no handler-frame path. Local queueing and `signalfd` watch-mask
updates advance readiness generations. A
signal queued by another process is visible in the pending set and can be
read, but its remote queue path does not advance the signalfd generation used
for EPOLLET wakeups yet.

## Thread exit and process wait

x86-64 `SYS_exit` ends only the calling thread. The kernel records the process
exit (wait status, one `SIGCHLD`, vfork completion, and child detachment) only
when the last live thread of the thread group exits. The decision is made under
the scheduler lock in the thread-exit hook (`syscall_thread_exit_locked()`) with
the dying thread still counted live, so concurrent exits are serialized and
exactly one thread observes the last-member condition. The status staged by
`SYS_exit` is per-thread; an exit already recorded by `SYS_exit_group` or a
fatal signal wins and is not overwritten. `SYS_exit_group` and fatal-signal
exits keep their whole-group behavior.

AArch64 has no child-process/wait model in this kernel (`wait4` returns
`-ECHILD`; `clone` supports only `CLONE_THREAD`), so its `SYS_exit` continues to
terminate only the calling thread and needs no matching change.

Validation: `tests/linux_glibc_thread_exit_wait_probe.c` checks that a
non-leader exit (and a leader exit while a worker lives) does not produce a
premature `SIGCHLD` or wait status, that the last thread's `SYS_exit` status is
reported, and that concurrent `SYS_exit` calls produce exactly one process exit.
Build it with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-glibc-probe.ps1 -OutputDirectory build\linux-exit-wait-probe -Dynamic -ThreadExitProbe
```

and run it as the Linux smoke with `-LinuxSmokeImage
build/linux-exit-wait-probe/glibc-thread-exit-wait-probe.elf` and
`-GlibcRuntimeDirectory build/linux-exit-wait-probe/runtime`. Required markers:
`glibc thread-exit-wait probe: non-leader exit did not signal PASS`,
`glibc thread-exit-wait probe: last thread exit status PASS`,
`glibc thread-exit-wait probe: concurrent last-thread exit PASS`, and
`glibc thread-exit-wait probe: PASS`.

## Known blockers

- Blocking syscalls are not interrupted and restarted. `SA_RESTART` is stored
  but does not change syscall behavior; generic interrupted-syscall `EINTR`
  handling is not wired.
- Signal delivery happens at a kernel entry/exit transition. A thread spinning
  entirely in userspace without a syscall or exception is not asynchronously
  interrupted.
- Compat32 signal frames and compat `rt_sigreturn` are not implemented; the
  int80 compatibility dispatcher exposes only a small helper set and returns
  ENOSYS for signal-number syscalls.
- Real-time signals 32-64 are delivered as one coalesced pending instance per
  signal; `rt_sigqueueinfo`, `tkill` and multi-instance real-time queues are
  not implemented.
- Process groups, UID/session permission checks, stop/continue job control,
  `SA_NOCLDSTOP`/`SA_NOCLDWAIT`, and complete `SIGCHLD` stop/continue
  semantics are absent.
- `rt_sigpending`, `sigsuspend`, `pause`, `tkill`, and `rt_sigqueueinfo` are
  not implemented. AArch64 `rt_sigtimedwait` is also not implemented.
- AArch64 keeps the older self-target/default-fatal signal subset; only the
  x86-64 path implements user signal frames and real-time signal delivery.
  AArch64 keeps returning `EOPNOTSUPP` for signals above 31 rather than
  queueing signals it cannot deliver.

## Validation

The focused glibc probe is
`tests/linux_glibc_signal_probe.c`; build it with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-linux-glibc-probe.ps1 -OutputDirectory build/x86-glibc-signal-probe -Dynamic -SignalProbe
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\build-x86_64-kernel-isolated.ps1 -OutputDirectory build/x86-glibc-signal-gate-kernel
```

Run it as the Linux smoke in the Wayland-only QEMU gate with
`-LinuxSmokeImage build/x86-glibc-signal-probe/glibc-signal-probe.elf` and
`-GlibcRuntimeDirectory build/x86-glibc-signal-probe/runtime`.

The extended probe now includes a standard `sigwait` regression,
`pthread_cancel` of a condvar waiter followed by `pthread_timedjoin_np`, RT
handler/mask-restoration checks (including signal 64), standard/RT ordering,
RT `sigtimedwait`, RT `signalfd`, and a mixed standard/RT signalfd read-order
check.  Host validation passes all of these markers:
[20261230 host probe log](evidence/linux-glibc-signal/20261230-rt-signal-host-probe.log).
The first guest run passed `pthread_cancel`, RT handler/mask, standard/RT
priority and RT sigwait but failed at `rt-signalfd` with `EBADF`.  The kernel
now interprets signalfd4's 32-bit fd argument as `int32_t` (glibc passes the
create form's -1 zero-extended).  The second guest run passed RT signalfd but
a two-record mixed standard/RT read returned one record (128 bytes) because
`linux_signalfd_read` compared the copied byte count with the record limit;
the read loop now uses a byte limit.  The probe's failure diagnostic also
separates the read result from errno.  The guest rerun with the signalfdread
kernel/probe is pending.  The pre-fix kernel is expected to fail at the
`pthread_cancel condvar/timedjoin` marker with ETIMEDOUT or an EOPNOTSUPP
pthread_cancel error because signal 32 is rejected.

The Wayland epoll/signalfd smoke keeps SIGUSR1 blocked while it checks
signalfd queue and watch-mask transitions. It no longer expects a pending
default-fatal signal to survive `SIG_UNBLOCK`; Linux delivers the signal at
that point, so the old unblock/reblock assertion would terminate the process.

The VLC launcher's default probe checks `sigtimedwait({SIGUSR1}, 100 ms)` with
SIGUSR1 blocked: Linux returns EAGAIN after the timeout, while a missing
syscall returns ENOSYS immediately.  The sigwaitfix VLC OS run passed this
marker, and its main thread then blocked in the syscall as intended.  The
subsequent playback hang was later identified as the input thread waiting in
`pthread_join` for the decoder thread because glibc's `SIGCANCEL`=32 was not
deliverable; see the
[pthread-cancel/SIGCANCEL fix record](evidence/vlc/20261230-vlc-pthread-cancel-rt-signal-fix.md).
The VLC signal-wait investigation and the host LD_PRELOAD reproduction are in
the [VLC sigwait root-cause record](evidence/vlc/20261230-vlc-sigwait-root-cause.md).
