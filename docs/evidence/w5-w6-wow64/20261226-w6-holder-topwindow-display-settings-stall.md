# W6 holder+explorer top-window run: display-settings stall and i386 low-mmap stall (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started.

## Top window was reached; message loop was not

`build/qemu-x86-wayland-only-w6-explorer-holder-ready2-whpx.log`:

- L2968: persistent x64 holder ready after 32 s;
- L2969-L2972: background x64 explorer started with holder alive;
- L3573: `background explorer readiness ready=1 exited=0 after=22s`;
- L3574: `kill(SIGSTOP)` failed with `Operation not supported`;
- L3577: i386 probe launched;
- L3581/L3609: normal low-mmap pair for the i386 probe;
- log ends; no module loader/ntdll trace, no i386 driver, no W6 marker.

The explorer's captured `+explorer` log is only 15 lines
(`build/explorer-holder-ready2-from-image.log`). It has:

- `manage_desktop`, driver load, `desktop_wnd_proc` startup messages;
- `initialize_display_settings Device ... current display mode ...`;
- then nothing.

It has **no** `desktop message loop starting`, no
`display_settings_restorer_wndproc`, and no clipboard-thread trace.
`desktop_wnd_proc` was reached at 22 s, but that marker occurs before
`initialize_display_settings` and before the message loop. The launcher used
`desktop_wnd_proc` as the readiness string, so it started the i386 probe while
the explorer was still in startup (possibly inside/after
`initialize_display_settings`).

The background explorer was alive at the 22 s poll, but the captured log ends
at display-settings initialization. Top-window readiness is therefore not
explorer readiness.

## Two stalls appear once both holder and explorer are present

- Background explorer: last `+explorer` line is the display-settings device
  line; it never reaches the message loop.
- i386 probe: the normal low-mmap pair is followed by no module loader trace.
  This is before `get_desktop_window`/user32, so the absent
  `get_desktop_window started explorer` trace is expected and does not mean the
  i386 probe reached an explorer-start decision.

The holder-only run (no background explorer) previously let the i386 probe pass
this low-mmap point. The no-holder explorer-ready run (with
`+explorer,+winstation`) passed display settings and reached display-restorer /
clipboard activity, then entered the winstation polling tail. The new
combination correlates both stops with the presence of the holder and the
simultaneous i386 launch. Two hypotheses remain:

1. the background explorer is stalled in/around `initialize_display_settings`
   (possibly because the holder's visible window/driver affects the display
   change); or
2. the i386 probe's early startup and the explorer's display-settings operation
   contend on a shared Wine/server lock, so each stops where it was when the
   other started.

The second is plausible because the i386 probe has not reached any Wine module
trace and the explorer has not reached the message loop; the Wine server or a
global client lock could be involved.

## Minimal next experiments

1. **Run holder + background explorer with the i386 probe disabled**, with
   `WINEDEBUG=+explorer,+server,+timestamp` (optionally `+win`). Wait for
   `desktop message loop starting`. This determines whether the explorer can
   finish startup with the holder present, without i386 interference.
2. If the explorer still stops around display settings, test whether the
   holder's visible top-level window is responsible: hide/destroy the holder
   window (or use a message-only holder) after its ready marker, keep the
   process alive, and rerun. Do not use `+winstation` for these runs.
3. If the explorer reaches the message loop when i386 is absent, the fix is to
   wait for that message-loop marker (not `desktop_wnd_proc`) before starting
   the i386 probe, and to keep the holder alive.
4. If the i386 probe still stalls after the explorer is confirmed at message
   loop, enable `+server,+sync,+thread,+timestamp` on the i386 probe (it
   currently has none of these) and inspect its last server request/thread
   state. If even those produce no output after the low mmap, the stall is
   before ntdll/loader instrumentation and needs kernel-side process/thread
   state output. No `loader_section` wait has been observed at this point.

## SIGSTOP is not supported by this OS

`kill(SIGSTOP)` returns EOPNOTSUPP by design in this OS:

- `kernel/src/syscall/syscall.c`: `linux_x86_64_signal_supported()` returns 0
  for `LINUX_SIGSTOP` and for signals 20-22 (L11551-L11557);
- `linux_x86_64_signal_validate_number()` returns `-LINUX_EOPNOTSUPP`
  (L11723-L11730), which `linux_x86_64_kill()` returns at L11737-L11738;
- `rt_sigaction` rejects SIGSTOP/SIGKILL with EINVAL (L11812-L11814).

There is no process-stop/job-control state here. This is not a Wine or
permission failure. A Linux `kill(SIGSTOP)`-based pause test cannot be used.
Alternatives for a pause test are a Windows-level `SuspendThread`/
`NtSuspendProcess` test helper, or a test-only holder that waits on a named
event; no OS change is needed for the immediate tests.

No QEMU was started by this analysis. Not a W6/WoW64 claim.
