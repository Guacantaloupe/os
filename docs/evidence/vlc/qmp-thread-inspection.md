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
threads         0xffffffff80385750  (thread_t **)
thread_count    0xffffffff80385758  (int)
```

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

- `qmp-read-threads.py` - reads and prints the live thread table
  (`state`, `wake_deadline`, `linux_futex_waiting`, futex address, group id).
- `qmp-inspect.py` - status, CPUs and current-CPU registers.
- `read-live-vlc-log.sh` - attaches the data image read-only and dumps
  `/users/vlc/vlc-probe.log` without mounting or modifying it.
- `qmp-quit.py` - sends QMP `quit` to release the QEMU.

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
addresses.  That is the basis for classifying the hang as a playback-thread
lock/futex wait rather than the new sigwait syscall or file VFS.
