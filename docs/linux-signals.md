# Linux signal support

The Linux syscall layer currently implements a bounded, same-task signal
subset. `kill()` accepts signal 0 as a self-task probe, and accepts a positive
signal only when the target is the caller's own process ID (or PID 0, which is
treated as the caller's thread group). `tgkill()` accepts only the caller's
own TID and TGID. Other targets are denied; this is not cross-process signal
delivery or full POSIX process-group behavior.

Blocked standard signals through signal 31 are coalesced into pending bits and
can be consumed through `signalfd`. SIGKILL and SIGSTOP cannot be blocked.
Unblocked SIGKILL, SIGINT, SIGABRT, and SIGTERM take their default terminating
action and stop the whole current thread group. The recorded exit status uses
the shell convention `128 + signal`. This path does not build a userspace
signal frame.

Custom `sigaction` handlers, real-time queued signals, cross-task permission
checks, full process-group selection, stop/continue job control, and
signal-driven interruption/restart of blocking syscalls remain unsupported.
Other unblocked signal numbers fail closed instead of being silently dropped.
