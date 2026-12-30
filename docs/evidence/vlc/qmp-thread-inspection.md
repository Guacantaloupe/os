# Inspecting the running VLC QEMU with QMP

This is a host-side, read-only diagnostic procedure.  Do not start a second
QEMU; connect only to the existing socket.

Socket used by the sigwaitfix VLC run:

```text
/tmp/os-vlc-sigwaitfix-qmp.sock
```

Read-only QMP commands:

```text
{"execute":"qmp_capabilities"}
{"execute":"query-status"}
{"execute":"query-cpus-fast"}
{"execute":"human-monitor-command","arguments":{"command-line":"info cpus"}}
{"execute":"human-monitor-command","arguments":{"command-line":"info registers"}}
```

QEMU's HMP `x` command reads guest virtual memory through the current CPU.
It can read the kernel thread table because kernel mappings are present in
every CPU address space.  HMP `x/s` is not supported in QEMU 8.2; read names
with `x/Nbx` and stop at NUL.

For the sigwaitfix kernel (`build/isolated-x86_64-kernel-sigwaitfix/kernel.elf`):

```text
threads             0xffffffff80385750  (thread_t **)
thread_count        0xffffffff80385758  (int)
linux_futex_queues  0xffffffff803acef0  (thread_t *[64])
```

The current kernel is sufficient for the initial VLC hang capture: the
symbols are present, the `thread_t` structure is laid out as below, and the
QMP flow reads memory through HMP `x`/`xp`.  No KASLR/DWARF or custom debug
kernel is needed.  A futex WAIT/WAKE trace ring would only be needed if the
word/queue data were ambiguous; no such trace kernel is prepared yet.

`thread_t` offsets used by the reader (this build):

```text
0x000 rsp
0x008 user_rip
0x238 id                (568)
0x240 name              (576)
0x248 state             (584; READY=0 RUNNING=1 BLOCKED=2 DEAD=3)
0x2a0 parent_id         (672)
0x2a8 group_id          (680)
0x2b8 cpu_ticks         (696)
0x2c0 wake_deadline_tick(704)
0x2c8 linux_futex_next  (712)
0x2d0 linux_futex_address(720)
0x2d8 linux_futex_pml4  (728)
0x2e0 linux_futex_bitset(736)
0x2e4 linux_futex_waiting(740; byte)
0x2e5 linux_futex_timed_out(741; byte)
```

The offsets are tied to the current `thread_t` layout and kernel build; obtain
new symbol addresses with `readelf -Ws kernel.elf` and recheck the struct when
the kernel changes.

Reproduction scripts in `build/vlc-research/`:

- `collect-vlc-hang.sh` - the repeatable hang flow: captures QMP status,
  thread table, futex words/windows, and futex queue chains while QEMU is
  alive.  It does not start/stop QEMU or touch the data image.
- `qmp-read-threads.py` - reads and prints the live thread table
  (`state`, `wake_deadline`, `linux_futex_waiting`, futex address, group id).
- `qmp-inspect.py` - status, CPUs and current-CPU registers.
- `qmp-read-futex-words.py` - translates group 54 futex VAs through the VLC
  PML4, prints the 32-bit futex word/window, and reads `linux_futex_queues`.
- `read-live-vlc-log.sh` - attaches the data image read-only and dumps
  `/users/vlc/vlc-probe.log` without mounting or modifying it.
- `qmp-quit.py` - sends QMP `quit` to release the QEMU.

Exact hang-capture commands (run while the relevant QEMU is still alive):

```sh
# ordinary sigwaitfix retest, full acceptance command
bash build/vlc-research/collect-vlc-hang.sh \
    /tmp/os-vlc-sigwaitfix-qmp.sock build/vlc-hang-sigwaitfix

# --no-audio diagnostic
bash build/vlc-research/collect-vlc-hang.sh \
    /tmp/os-vlc-noaudio-qmp.sock build/vlc-hang-noaudio
```

The three outputs are `<prefix>-qmp.txt`, `<prefix>-threads.txt` and
`<prefix>-futex.txt`.  The QMP connection is read-only; the normal launcher
acceptance logic is not involved or changed.  After the capture, release the
corresponding QEMU with:

```sh
python3 build/vlc-research/qmp-quit.py --socket /tmp/os-vlc-sigwaitfix-qmp.sock
# or
python3 build/vlc-research/qmp-quit.py --socket /tmp/os-vlc-noaudio-qmp.sock
```

Captured evidence from the sigwaitfix hang:

- [thread table](20261230-vlc-os-sigwaitfix-hang-threads.txt)
- [QMP status/registers](20261230-vlc-os-sigwaitfix-hang-qmp.txt)
- [host thread CPU snapshot](20261230-vlc-os-sigwaitfix-hang-host-threads.txt)
- [live VLC log](20261230-vlc-os-sigwaitfix-live-vlc.log)
- [serial log](20261230-vlc-os-sigwaitfix-hang-serial.log)
- analysis: [sigwaitfix hang](20261230-vlc-os-sigwaitfix-hang.md)

The thread table showed the VLC main thread (`linux-fork`, group 54, tid 54)
in the rt_sigtimedwait polling sleep with a short wake_deadline, while three
VLC playback threads (group 54, tids 55/60/62) were blocked in untimed futex
waits (`linux_futex_waiting=1`, `wake_deadline=0`) at distinct futex
addresses.  That snapshot ruled out the new sigwait syscall and file VFS.  A
later mapping, however, corrected the "playback-thread lock/futex wait"
interpretation: tid60's wait was a `pthread_join` join word in tid62's
pthread descriptor (the word 0x3e was tid62's TID), and tid62 was idle on the
decoder p_fifo condition variable because SIGCANCEL=32 was not deliverable.
The lock/futex wording in this procedure is therefore historical; see the
[pthread-cancel/SIGCANCEL fix record](20261230-vlc-pthread-cancel-rt-signal-fix.md).

For the full next-run sequence (ordinary retest, `--no-audio` diagnostic,
capture and release), see the
[VLC next-round diagnostic runbook](vlc-hang-diagnostic-runbook.md).
