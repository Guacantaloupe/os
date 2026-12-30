# Wineserver `cancel_terminating_thread_asyncs` spin analysis

Status: **host-side analysis only; no QEMU was started** (2026-12-29 local /
2026-12-30 UTC). The QMP evidence is from the diagnostic run
`build/windows-blender-gl-qemu-20261230T012420Z/`; all host tests used a
separate copy `/root/windows-blender-data-gpt-hosttest.img` of the data volume.
The original volume was not used by the host Wine tests.

## 1. What the QMP RIP points to

The quiet-period QMP samples had one vCPU in user mode at
`0x40023be0`/`0x40023bef`. In the pinned
`build/wine-wow64/rootfs/system/wine/11.0/bin/wineserver` the function
`cancel_terminating_thread_asyncs` is at file offset `0x23bb0`; the observed
addresses map to `0x23be0`/`0x23bef` with the ELF based at `0x400000`.

The Wine 11.0 source (`/root/wine-src-poll-11.0/server/async.c`, function at
line 791) is:

```c
void cancel_terminating_thread_asyncs( struct thread *thread )
{
    struct process *process = thread->process;
    struct async *async;

restart:
    LIST_FOR_EACH_ENTRY( async, &process->asyncs, struct async, process_entry )
    {
        if (async->thread != thread || async->terminated || async->canceled) continue;
        if (async->completion && async->data.apc_context && !async->event) continue;
        if (async->is_system) continue;
        cancel_async( async );
        goto restart;
    }
}
```

The disassembly matches that source:

```text
23bb0  cancel_terminating_thread_asyncs
23bb4  mov    0x88(%rdi),%r14        ; process = thread->process
23bbb  mov    0x118(%r14),%rax       ; head = process->asyncs.next
23bc2  add    $0x118,%r14            ; r14 = &process->asyncs
23bc9  cmp    %r14,%rax
23bcc  je     23c3c                  ; empty list
23be0  cmp    %rbx,-0x18(%rax)       ; async->thread == thread ?
...
23bef  mov    (%rax),%rax            ; next
23bf2  cmp    %r14,%rax
23bf5  jne    23be0                  ; list traversal
...
23bf9  ...                           ; checks bits, non-system
23c20  ...
23c2f  call   34930 <fd_cancel_async>
23c34  mov    (%r14),%rax            ; restart from list head
23c37  cmp    %r14,%rax
23c3a  jne    23be0
```

Thus the observed RIP is the **list traversal**, not the `fd_cancel_async` call.
`cancel_terminating_thread_asyncs` never removes the async from
`process->asyncs` itself; `cancel_async()` only sets `async->canceled` and calls
the fd cancel handler. The loop restarts at the head after each cancellation,
so it is inherently O(N²) when many asyncs belong to the terminating thread.

## 2. What must be true for this loop to spin indefinitely

With a well-formed, finite `process->asyncs` list the loop terminates: each
matching async gets `canceled` set and is skipped on the restart, and `canceled`
is not cleared by the code above. An indefinite stay in the traversal requires
at least one of:

1. a cyclic/corrupted `process->asyncs` list (the head/tail links no longer end
   at `&process->asyncs`);
2. an async repeatedly re-entering the list or repeatedly losing its
   `canceled/terminated` state;
3. an extremely long list with the O(N²) head-restart loop, making progress
   very slow under TCG but not literally infinite.

The QMP samples recorded only RIP, not RAX/RBX/R14 or list contents. They cannot
distinguish 1/2 from 3. A second diagnostic run should capture the active CPU's
full registers (RAX is the current list node; R14 is the head) and, if
possible, inspect the node chain. A cycle guard would be a diagnostic aid, not
a fix.

A known real-world occurrence of exactly this spin is documented by the LinDobe
project: wrong-process signals in separate Flatpak PID namespaces corrupted the
async list, after which the server was stuck in
`cancel_terminating_thread_asyncs`
([PR #73](https://github.com/le-birnes/LinDobe/pull/73)). That is a strong
confirmation that this function is the canary for async-list corruption, not
that it has an unconditional Wine dead loop.

## 3. Wine-side trigger: threadpool worker retirement

`DECL_HANDLER(terminate_thread)` (server/thread.c around line 1810) calls
`cancel_terminating_thread_asyncs(thread)` for a terminating thread. A
threadpool worker retires by returning from `threadpool_worker_proc` and calling
`RtlExitUserThread(0)` (`dlls/ntdll/threadpool.c` around lines 2356-2411),
which calls `NtTerminateThread(GetCurrentThread(), 0)`. The Unix thread becomes a
server `terminate_thread` request, and the server enters the loop above.

`THREADPOOL_WORKER_TIMEOUT` is 5000 ms in this Wine 11.0 source
(`dlls/ntdll/threadpool.c:99`). Wine bug
[60245](https://bugs.winehq.org/show_bug.cgi?id=60245) documents that a retiring
threadpool worker can own pending overlapped I/O and that its termination
cancels that I/O; a diagnostic build with the timeout raised to 60000 ms avoided
the tested failure. The bug report's fix series implements `ThreadIsIoPending`
and keeps such a worker alive. This machine has the same code path (worker
self-termination -> server async cancellation), and the OS run was extremely
slow under TCG, making the 5-second idle retirement much more likely than on
the host.

The current Wine source has the threadpool timeout of 5000 in the target tree as
well; the W3/W4 runs did not have a `+threadpool` trace, so this specific
trigger was not recorded in those logs.

## 4. OS thread-termination/signal/process-wait semantics

### 4.1 The wineserver and clients are not Unix parent/child

Wine's server daemonizes in `open_master_socket()` (`server/request.c` around
line 850): it forks, the parent exits after the child signals readiness, and
the real server calls `setsid()` and is reparented. Wine's Windows client
processes are also created via forked/exec'd or `__wine_unix_spawnvp` helper
paths. On the host, during the same-prefix ping run, `ps` showed the server and
the Windows client processes (`winedevice.exe`, `rpcss.exe`, `cmd.exe`) all
having PPID `/init`; the `wine` command was a child of the host test timeout,
not the server's parent. The observed lines are saved in
`build/hosttest-wine-process-tree-observed.txt`.

The OS's Linux signal permissions deliberately allow cross-process signals only
for **direct parent/child** (or self/same thread group); all other targets are
denied. This is documented in
[linux-signals.md](../../linux-signals.md) and implemented in
`linux_x86_64_signal_permission()` (`kernel/src/syscall/syscall.c`, around line
11877). The comment there says the restriction is intentional because there is
no UID model.

A host-only simulation of that rule (LD_PRELOAD denying `tgkill`/`kill` from
wineserver to non-self targets) produced 22 denied signals in one startup. The
host Wine still reached the Windows GL probe and did not spin, but left two
`winedevice.exe` zombies. Therefore the signal permission mismatch is a
**confirmed OS/Wine compatibility bug** that breaks thread suspend/kill
bookkeeping, but the restriction alone was not sufficient to reproduce this
particular spin under otherwise fast host conditions. It remains a likely
contributor on the OS, especially combined with the OS's other signal limits.

### 4.2 Other OS signal limits relevant to Wine

The OS documentation (`docs/linux-signals.md`) lists:

- handlers are entered only at a kernel entry/exit or synchronous fault; a
  thread spinning entirely in user space is not asynchronously interrupted;
- blocking syscalls are not interrupted/restarted; generic EINTR handling and
  `SA_RESTART` are not wired;
- At the time of this analysis, signals 32-64 were accepted by `rt_sigaction`
  but not delivered; `tkill`, `rt_sigqueueinfo`, and real-time queuing were
  unsupported.  (2026-12-30: current x86-64 source now delivers signals 32-64,
  including SIGCANCEL/SIGSETXID; multi-instance real-time queueing and `tkill`
  remain unsupported.)
- process groups and full UID/session permission checks are absent.

Wine's client blocks SIGUSR1 and relies on it for thread suspension; the server
uses `send_thread_signal()` -> `tgkill(SIGUSR1/SIGQUIT)`. If the target is a
user-spinning Wine client thread, the OS may not deliver the signal until the
thread next enters the kernel, while the server proceeds to mark/kill/cancel
state. A client blocked in a syscall may not be interrupted. This is a much
stronger OS-specific difference than the preload test, and it can leave the
server's async/thread state inconsistent.

### 4.3 `SYS_EXIT` marks the process record exited on every thread exit

`kernel/src/syscall/syscall.c` handles `SYS_EXIT` (the normal glibc pthread
exit path) as:

```text
case LINUX_X86_64_SYS_EXIT: {
    linux_child_mark_exited(linux_x86_64_tgid(t), ...);
    thread_exit_linux();
}
```

`linux_x86_64_tgid(t)` is the process/thread-group ID, so a **non-leader thread**
exiting marks the whole process's child record exited, sends the parent a
premature SIGCHLD (first exit), and overwrites the record's wait status. The
`wait4` implementation checks `linux_group_alive(child_pid)` and will not
actually reap a live group, which mitigates the premature-exit part, but the
premature SIGCHLD and wrong exit-status semantics remain. Linux should mark a
process exited only when the last thread exits (or on `exit_group`). This is a
concrete OS thread-termination/process-wait bug and is worth fixing irrespective
of the Wine spin.

The OS also lacks full `waitid` and stop/continue semantics, and process
groups; these are documented as partial.

### 4.4 Futex and process wait as causes

The wineserver is single-threaded; the spin is not a futex wait and the server
does not use the OS's client-side futex implementation. The OS futex is partial
(private wait/wake/bitset; no PI/requeue), but it is not the direct source of
this server loop. Process-wait semantics matter for Wine clients and helper
processes (double-forked/reparented), but the server itself does not waitpid the
Windows clients. The most relevant OS semantic issues are the signal permission,
non-asynchronous signal delivery, lack of EINTR, and the SYS_EXIT bookkeeping.

## 5. Host controls (same prefix, separate image copy)

- Same prewarmed prefix, same volume Wine, `WINEDEBUG=+loaddll`: 193
  `loaddll:build_module` lines, including `wineboot.exe`, `winemenubuilder.exe`,
  `winedevice.exe`, `rpcss.exe`, and the native probe
  `Z:\data\tests\wine-gl-x86_64.exe`. The host run reached the probe and did not
  spin; its Windows GL/display later failed on the host Mesa/Wayland setup. Log:
  `build/hosttest-wine-prefix-loaddll.log`.
- Host with `WINEDEBUG=+threadpool,+server,err+all` and a 15 s `cmd /c timeout`:
  the log contains `threadpool_worker_proc terminating worker thread for pool`
  traces, and the server stayed healthy (no cancel-loop spin). The helper
  command itself failed with `timeout.exe` input redirection (exit 101), not
  with the server spin. Log:
  `build/hosttest-wine-prefix-threadpool.log`.
- Host with the LD_PRELOAD signal restriction: 22 denied `tgkill`/`kill` calls
  from wineserver to non-self targets, two zombie `winedevice.exe`, still reached
  the probe, no server spin. Logs:
  `build/hosttest-wine-prefix-sigrestrict.log` and
  `build/hosttest-wine-sigrestrict-denied.log`.
- Host with `WINEDLLOVERRIDES=winemenubuilder.exe=d`: `winemenubuilder.exe` is
  not loaded, wineboot logs a failed run of it and continues, and the native
  probe still loads. Log:
  `build/hosttest-wine-prefix-no-menubuilder-probe.log`.

The host is much faster and has correct parent/child signal semantics; it is
therefore not a reproduction of the OS condition. It does show that the same
prefix is not inherently corrupt and that Wine 11.0's startup can complete to
the probe with normal Linux behavior.

## 6. Likely root cause and minimal bypasses

The observed loop is finite under a well-formed list. The most likely direct
trigger is **Wine threadpool worker retirement** during slow TCG startup: a
worker with pending asyncs calls `RtlExitUserThread`, the server enters
`cancel_terminating_thread_asyncs`, and the head-restart scan becomes O(N²) /
runs into an async-list inconsistency. The OS's restricted/non-asynchronous
signals and its SYS_EXIT thread-bookkeeping defect are additional, confirmed
OS/Wine incompatibilities that can leave the same thread/async state
inconsistent and should be fixed even if a Wine bypass masks the symptom.

Recommended order, least invasive first:

1. **Disable the helper whose last activity preceded the spin.** The last OS
   loader lines were `imm32.dll` in process 0034, which the host trace identifies
   as `winemenubuilder.exe`. The host control confirms
   `WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d` still reaches the
   probe. The v2 launcher now has a `WINEDLLOVERRIDES` config key and staged
   profiles:
   - `prewarmed-no-menubuilder` (`+loaddll`);
   - `prewarmed-no-menubuilder-trace` (`+threadpool,+server,+sync,err+all`);
   - `prewarmed-no-winedevice`, `prewarmed-no-wineboot` as further controls.
   This is the quickest test for whether the spin is in that helper.
2. **Threadpool-timeout test-only bypass.** Raise
   `THREADPOOL_WORKER_TIMEOUT` from 5000 to a much larger value (for example
   600000 ms), rebuild the x86-64 `ntdll.dll`, and run the same probe. This
   directly tests the bug 60245 trigger without changing the server model.
   A proper fix is the `ThreadIsIoPending`/worker-retention series from that
   bug, not the timeout change.
3. **OS fixes (recommended for Wine generally):**
   - allow cross-process signals like Linux (or add a UID/session model) so the
     detached wineserver can signal its clients; this is the parent/child
     restriction in `linux_x86_64_signal_permission()`;
   - implement asynchronous delivery to user-spinning threads and
     EINTR/`SA_RESTART` for blocking syscalls, or at least document/enforce the
     effect on Wine thread control;
   - make `SYS_EXIT` mark the process exited only when the last thread exits,
     preserving process wait status and avoiding premature SIGCHLD.
   These are larger kernel/ABI changes but address the root incompatibility.
4. **Wineserver diagnostic patch.** A test-only iteration guard or a full async
   list dump in `cancel_terminating_thread_asyncs` would confirm a cycle; the
   upstream "Keep cancelled async in a separate list" / MR7797 series is the
   relevant direction for canceled-async lifetime/scan behavior. Not applied
   here.
5. **Clean prefix / different server start.** A clean prefix adds (not removes)
   wineboot work; the host prewarmed prefix already reaches the probe. Starting
   `wineserver -f` does not make it the parent of orphaned clients and does not
   solve the OS permission issue. Use clean prefix only as a control.

## 6a. Fixed-kernel retest result

The 2026-12-30 run with the candidate fixed kernel
(`build/windows-blender-gl-diag-esp-futexfix`, kernel SHA-256
`a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`) and
`prewarmed-no-menubuilder-trace` still produced no GL marker. QMP twice caught
the server at the same `0x40023be0`/`0x40023bef` PC; a winedevice threadpool
worker had retired in process 0050. The v2 syscall-500 sampling worked this
time. Full details:
[20261229-windows-blender-futexfix-retest.md](20261229-windows-blender-futexfix-retest.md).
Thus the clock/futex/robust/tid/clone/execve lock fixes and the SYS_EXIT fix
were not sufficient for this spin.

The subsequent `prewarmed-no-winedevice` run bypassed the spin entirely: QMP
showed no `0x40023be0` user-mode PC, 89 `loaddll:build_module` events loaded,
and the WGL probe ran. It then failed in Wine's WGL EGL initialization with
`EGL_KHR_client_get_all_proc_addresses` missing at `choose_pixel_format`.
Thus this bypass confirms the winedevice/threadpool-worker trigger area but
leaves the root fix open; the new immediate blocker is EGL vendor loading. The
+wgl diagnostic showed an empty libglvnd client extension string and identified
the missing `libzstd.so.1` vendor dependency; that library was staged and the
post-fix retest passed the WGL probe with GL 4.3 core on virgl. See
[the no-winedevice run](20261230-windows-blender-no-winedevice.md),
[the +wgl run](20261230-windows-blender-wgl.md) and
[the GL pass](20261230-windows-blender-gl-pass.md).

## 7. Next diagnostic (v2)

The canonical `build/windows-blender-gl-diag-esp` now contains the v2 launcher
with counter/usleep syscall-500 sampling and the `WINEDLLOVERRIDES` config key.
After Krita releases QEMU:

1. Run the `prewarmed-no-menubuilder-trace` profile and check for a
   `WINE_GL_PROBE` marker, a `sample-begin` block, `threadpool_worker_proc
   terminating worker thread`, and `*sent signal*` / `*killed*` server lines.
2. If it passes, repeat without the override to compare; if it still spins, try
   `prewarmed-no-winedevice`/`prewarmed-no-wineboot`.
3. If the server trace shows no `threadpool` retirement, use the active CPU
   registers (RAX/R14) and the `+server` trace to decide between a cyclic list
   and a long head-restart scan.
4. Capture full active-CPU registers during the spin if it recurs; the v1 run
   only saved RIPs.
