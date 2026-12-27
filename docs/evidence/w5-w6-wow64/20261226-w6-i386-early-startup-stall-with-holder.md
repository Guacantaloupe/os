# W6 holder-first run: i386 probe early-startup stall (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started.

## What the serial shows

`build/qemu-x86-wayland-only-w6-explorer-holder-whpx.log`:

- L2968: persistent x64 holder ready after 32 s;
- L2969-L2972: background x64 explorer started with the holder alive;
- L3553: background explorer logs an XKB/driver initialisation error;
- L3554-L3704: background explorer still emits module-mapping/mprotect
  activity;
- L3706: after 120 s, `waitpid=0 exited=0` (process alive, not necessarily
  ready or idle);
- L3709: i386 probe launched;
- L3713: normal low-mmap pair start for the i386 probe process;
- L3741: normal second low mmap (`flags=32`);
- log ends. There is no `get_load_order`, no main-exe/module mapping, no
  `get_desktop_window`, no i386 driver load, and no W6 marker.

The low-mmap pair is the **normal pair for every Wine process creation** and
is not the failure. In successful runs (e.g. the explorer-sleep log L2934/L2962)
the very next lines after the second low mmap are
`get_load_order ... main exe` and `map_image_into_view` for the probe.
Here those lines never appear. The i386 process therefore stops **before the
module loader starts**, not at the i386 driver and not at `get_desktop_window`.

This also means the absent `get_desktop_window started explorer` line is
expected: the probe has not reached user32 yet. It says nothing about whether
the background explorer had a top window.

## Background explorer top window

The holder run started the background explorer with `WINEDEBUG=-all`, and no
explorer log was captured. The serial only shows its driver load and ongoing
module mappings. The process being alive (`waitpid=0`) does not prove its
message loop started or its top window was created. The prior no-holder
explorer-ready run with `+explorer,+winstation` did show `desktop_wnd_proc`
startup messages, which means the server top window was created before the
message loop marker; however that run never reached the message-loop marker.
In the holder run, no such log was collected.

For the next run, poll one of:

- `desktop message loop starting` with `WINEDEBUG=+explorer` only (no
  `+winstation`);
- at minimum the `desktop_wnd_proc`/driver-loaded line if only top-window
  readiness is needed.

The background explorer was still emitting module-mapping activity immediately
before the i386 probe was launched at L3709. A fixed 120 s wait is therefore
not a readiness check; the explorer may still have been in startup.

## Why the i386 probe stalls at the low mmap

Correlated facts:

- holder-only runs (no live background explorer) previously let the i386
  probe pass this exact low-mmap pair and reach `get_load_order`/module
  mapping;
- adding a live background explorer makes the i386 probe stop immediately
  after its low mmap pair, before any Wine module trace;
- no loader_section timeout is present, so the stall is not the previously
  seen i386 driver loader-lock path;
- CPU is active.

The stall is in the i386 **early Wine process/loader/server handshake**, before
`get_desktop_window` and before the i386 driver. The background explorer is the
main new runtime state, so it is the leading causal candidate (active startup,
CPU/loader/server contention, or a lock/resource held while it is starting).
The current logs cannot distinguish those possibilities because the i386
process has no Wine trace output yet and the background explorer has no trace
log.

## Minimal next tests

1. **Use real readiness, not a 120 s sleep.** Start the holder, then the
   background explorer with `WINEDEBUG=+explorer` only (drop `+winstation`);
   wait for `desktop message loop starting` (or the `desktop_wnd_proc` line if
   only top-window readiness is enough). Keep the holder alive. Only then
   start the i386 probe.
2. If the explorer never reaches the message loop, trace it with
   `+explorer,+win,+module` and find the last window/module. The previous
   tail was dominated by winstation shared-object polling; do not use
   `+winstation` for this readiness run.
3. If the i386 probe still stalls after the explorer is confirmed ready/idle,
   add `+server,+sync,+thread,+timestamp` to the i386 probe trace (its current
   trace has none of these). If no trace appears at all, the blocked state is
   before ntdll/loader logging, so the next step is a kernel/process-startup
   trace.
4. Diagnostic isolation: confirm the holder-only control still passes the i386
   low-mmap pair; optionally SIGSTOP the background explorer after its top
   window exists and then start the i386 probe. If SIGSTOP lets it proceed, the
   explorer's active startup/activity is blocking the new Wine process, not
   the i386 driver.

No QEMU was started by this analysis. Not a W6/WoW64 claim.
