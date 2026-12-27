# W6 x64 explorer lifetime / message-loop readiness (2026-12-26, offline)

Status: test-only offline analysis. No QEMU was started.

## Explorer-ready log

The captured background-explorer log from
`build/w6-clipboard-noexplorer/run-w6-clean-explorer-ready.img` is at
`/users/w3/w6-x64-explorer-ready.log`; it was read offline and saved as
`build/explorer-ready-from-image.log` (721 lines).

It shows:

- `0098:trace:explorer:manage_desktop display guid ...`
- `0098:trace:explorer:load_graphics_driver ... driver L"winewayland.drv"`
- driver init (with the expected missing-XKB/optional-clipboard messages)
- `desktop_wnd_proc` startup messages (0x80, 0x46, 0x83, 0x30f, 0x86,
  0x0006, 0x0007, 0x47, 0x0005)
- `initialize_display_settings` for DISPLAY1, 1280x800
- `display_settings_restorer_wndproc` messages and the explorer clipboard
  thread's `failed to create clipboard window err 0`
- then a long run of `get_shared_desktop` / `get_shared_queue` /
  `get_shared_input` traces

There is **no** `desktop message loop starting` marker and **no**
`desktop_wnd_proc got msg 0010` / message-loop-exiting line in this log.
So this particular background explorer created its desktop window and loaded
the graphics driver, then did not reach the message loop within the captured
interval. The winstation tail is not an error or a driver failure.

The important point is that the desktop window already existed before the
message-loop marker would be printed. The server's `get_desktop_window` only
needs `desktop->top_window`; it does not need a running explorer message loop.
`desktop_wnd_proc` lines show that server top window was created.

## Explorer exit: WM_CLOSE from the server close timeout

The W4 pass log has the exact exit sequence:

- `L4435 0098:trace:explorer:desktop_wnd_proc got msg 0010 wp 0 lp 0`
  (WM_CLOSE)
- `L4482 0098:trace:explorer:manage_desktop desktop message loop exiting`

`server/winstation.c` has only one WM_CLOSE path for the desktop:
`close_desktop_timeout()` posts `WM_CLOSE` (L416-L423), and
`remove_desktop_user()` starts that 1-second timeout when the desktop has only
the top-window owner's threads left (`desktop->users == process->running_threads`,
L445-L455). Explorer's `desktop_wnd_proc` handles `WM_CLOSE` by calling
`PostQuitMessage(0)` (`programs/explorer/desktop.c` L808). A lone background
explorer is therefore not a persistent desktop user; once it reaches its message
loop it is expected to be asked to quit.

The W4 x64 probe's own window was not created until **L4777**, after the
explorer's message loop start (L4427) and its WM_CLOSE/exit (L4435/L4482).
Thus the probe did not keep the explorer alive during that window: its window
was not yet present when the server started the close timeout. The same race
applies to a persistent x64 probe: its ready marker is after its own window is
created, but its own get_desktop_window-started explorer may have exited before
that.

This also explains why the background explorer with `WINEDEBUG=-all` was
unavailable after 120 s: without another x64 desktop user it processes the
queued WM_CLOSE and exits.

## Minimal way to keep a real x64 desktop/explorer ready

Use a persistent x64 **desktop holder** first, then start an x64 explorer, and
keep both alive:

1. Start the persistent x64 GUI probe (`/data/tests/wine-gui-x64-persist.exe`,
   existing test-only binary) and wait for
   `/data/users/w3/wine-gui-x64-persist.ready`. At that point the holder's own
   window exists and it is a desktop user.
2. While the holder stays alive, start background
   `wine explorer.exe /desktop` and wait for its desktop window to be created.
   `desktop_wnd_proc` / `load_graphics_driver` is sufficient readiness for
   `get_desktop_window`; `desktop message loop starting` is stricter than the
   i386 probe actually needs.
3. Run the i386 probe while the holder and explorer remain alive.
   The holder is now a second non-system desktop user, so the server's
   `desktop->users == top_window_owner->running_threads` condition cannot fire
   and the explorer is not asked to quit through the close timeout.

Caveat: if the holder's own explorer was already present, starting a second
explorer can duplicate it. In the observed persistent-probe run the i386 probe
still had to start an explorer, so no explorer/top window was present at that
point; in that case the missing combination is a holder that is ready *before*
the replacement background explorer is started.

The persistent x64 probe as currently written cannot cover the race by itself:
its initial explorer starts inside the probe's first window creation and the
driver load happens before the probe's window exists, so the explorer can time
out first. The holder becomes effective only once its own window exists.

## Trace reduction

The background explorer was run with `+explorer,+winstation`. The
`+winstation` channel produces the huge `get_shared_*` tail and writes it to an
ext4 file; that is unnecessary for readiness and may itself slow startup.
Use `+explorer` only for the message-loop marker, or `+explorer,+win` briefly if
the marker still does not appear. Drop `+winstation` from the explorer log.

## Bottom line

- The explorer-ready log shows a desktop window and loaded driver, but no
  message loop; no exit or WM_CLOSE in that log.
- A background explorer with no other desktop user will be closed by
  `close_desktop_timeout` once its message loop runs (W4 shows WM_CLOSE 0x0010).
- Use the persistent x64 probe as an already-ready holder, then start the x64
  explorer and use desktop-window readiness; keep both alive before running the
  i386 probe.

No QEMU was started by this analysis. Not a W6/WoW64 support claim.
