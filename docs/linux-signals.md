# Linux signal support

## x86-64 user signal frames

x86-64 Linux processes now have per-thread signal masks, pending sets and
alternate signal stacks, process-shared dispositions, and an `rt_sigreturn`
frame path. The implementation is in `kernel/src/syscall/syscall.c` with the
userspace-entry trampoline in
`kernel/src/arch/x86_64/linux_signal_entry.S` and ABI layouts in
`kernel/include/abi/linux_signal_x86_64.h`.

- `rt_sigaction` stores dispositions for signals 1 through 64. Catchable
  non-stop standard signals 1-31 are queued and delivered. Actions may also be
  registered for signals 32-64 (needed by glibc pthread) and for catchable
  stop signals, but those signals are not queued or delivered yet. SIGKILL and
  SIGSTOP cannot be caught. `SA_SIGINFO`, `SA_ONSTACK`, `SA_RESTART`,
  `SA_RESTORER`, `SA_NODEFER`, and `SA_RESETHAND` are stored. A custom handler
  must carry a restorer, as on Linux.
- `sigaltstack` manages a per-thread alternate stack, reports `SS_ONSTACK`,
  and restores the stack description through `ucontext`. The minimum enabled
  size is 2048 bytes. `SS_AUTODISARM` is accepted and stored, but automatic
  disarming has not been implemented.
- `rt_sigprocmask` maintains a 64-bit per-thread mask. SIGKILL and SIGSTOP
  cannot be blocked. Standard signals 1-31 are coalesced pending bits with
  sender/code/status metadata; local queueing and mask changes advance the
  existing `signalfd` readiness generations.
- x86-64 `rt_sigtimedwait` is implemented (glibc `sigwait`/`sigwaitinfo`/
  `sigtimedwait`). It selects pending blocked standard signals from the thread
  or process pending sets, fills the Linux `siginfo` layout, supports a timeout
  (EAGAIN on expiry), and waits with a short polling sleep so a signal queued
  by another thread wakes it. The syscall is dispatched without the process
  spinlock. AArch64 does not implement it yet.
- `kill` and `tgkill` support self, sibling threads, and direct parent/child
  targeting (or PID 0 for the caller's thread group). There is no UID/session
  model yet, so other targets are denied. Process groups (`kill(-pgid, ...)`),
  broadcasts, `tkill`, `rt_sigqueueinfo`, and real-time queuing are unsupported.
- User handlers are entered at a syscall exit or a synchronous hardware
  exception for these standard signals:
  SIGSEGV, SIGILL, SIGFPE, SIGBUS, SIGTRAP, SIGUSR1, SIGUSR2, SIGCHLD, and
  SIGINT (plus the other standard default/catchable signals). The process-wide
  pending set can wake a blocked target thread.
- A delivered handler gets a Linux x86-64 `rt_sigframe`: `siginfo` with
  `si_signo`/`si_code`/sender/status where available, `ucontext`, `sigcontext`,
  and an FXSAVE-format FPU state. The interrupted general registers, RIP, RSP,
  RFLAGS, mask, and FPU state are restored by `rt_sigreturn`. Invalid return
  frames fail closed. `si_uid` is reported as 0 because the OS has no UID model.
- Default actions follow the standard signals: terminating signals stop the
  thread group with status `128 + signal`; SIGCHLD and other ignored-by-default
  signals are discarded; SIGCHLD is emitted when a child exits, is killed, or
  dumps. Stop/continue job control is not implemented.
- Synchronous faults only enter this path for user-mode x86-64 interrupted
  contexts. Kernel faults still use the original kernel handlers. Compat32
  interrupted contexts and compat signal frames are rejected by the existing
  fatal path.

## Signalfd limits

The previous `signalfd` behavior for blocked signals, `poll`/`read`, and
edge-triggered epoll is preserved. Local queueing and `signalfd` watch-mask
updates advance readiness generations. A signal queued by another process is
visible in the pending set and can be read, but its remote queue path does not
advance the signalfd generation used for EPOLLET wakeups yet.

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
- Compat32 signal frames and compat `rt_sigreturn` are not implemented.
- Signals 32-64 are accepted by `rt_sigaction` but not delivered.
- Process groups, UID/session permission checks, stop/continue job control,
  `SA_NOCLDSTOP`/`SA_NOCLDWAIT`, and complete `SIGCHLD` stop/continue
  semantics are absent.
- `rt_sigpending`, `sigsuspend`, `pause`, `tkill`, and `rt_sigqueueinfo` are
  not implemented. AArch64 `rt_sigtimedwait` is also not implemented.
- AArch64 keeps the older self-target/default-fatal signal subset; only the
  x86-64 path implements user signal frames.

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

The Wayland epoll/signalfd smoke keeps SIGUSR1 blocked while it checks
signalfd queue and watch-mask transitions. It no longer expects a pending
default-fatal signal to survive `SIG_UNBLOCK`; Linux delivers the signal at
that point, so the old unblock/reblock assertion would terminate the process.

The VLC launcher's default probe checks `sigtimedwait({SIGUSR1}, 100 ms)` with
SIGUSR1 blocked: Linux returns EAGAIN after the timeout, while a missing
syscall returns ENOSYS immediately.  The sigwaitfix VLC OS run passed this
marker, and its main thread then blocked in the syscall as intended.  The
subsequent playback hang was in unrelated untimed futex waits.  The VLC
signal-wait investigation and the host LD_PRELOAD reproduction are in the
[VLC sigwait root-cause record](evidence/vlc/20261230-vlc-sigwait-root-cause.md).
