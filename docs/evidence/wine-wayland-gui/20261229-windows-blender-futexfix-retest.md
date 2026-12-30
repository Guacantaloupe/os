# Fixed-kernel Windows Blender diagnostic retest (2026-12-29 local)

Status: **the wineserver async spin was NOT resolved**. QMP caught the same
`wineserver` PC (`0x40023be0`/`0x40023bef`) as the previous run; no
`WINE_GL_PROBE` marker and no Blender run occurred. The run was stopped after
two QMP confirmations to release QEMU; it was not left to the 1800 s timeout.

## Run identity

- Command:
  `scripts/run-windows-blender-gl-qemu.sh --esp build/windows-blender-gl-diag-esp-futexfix --image /root/windows-blender-data-gpt.img --timeout 1800 --display gtk --smp 8 --mem 4096`
- Run directory: `build/windows-blender-gl-qemu-20261230T040752Z/`
- ESP: `build/windows-blender-gl-diag-esp-futexfix`
- Kernel: `build/isolated-x86_64-kernel/kernel.elf`,
  SHA-256 `a11c8245a8c21e65e0a6e3f6470eceb472d16e3688c79686e98e5d7a2a6f24ba`,
  matching `build/round74-krita-esp3/kernel.elf`
- Launcher: v2, SHA-256 `5a6297bc65bf5e9ebd32ec3b98a669610b3f0053b4911136edf5fd3582303305`
- Active profile: `prewarmed-no-menubuilder-trace`
  (`WINEDEBUG=+threadpool,+server,+sync,err+all`,
  `WINEDLLOVERRIDES=mscoree,mshtml=;winemenubuilder.exe=d`, SAMPLE_SECONDS=30)
- Start 23:07:52 local; QMP confirmation 23:23:31/23:23:56; last serial write
  23:23:46; QEMU stopped by SIGTERM at about 23:24, after ~16 minutes.
  Supervisor result: `QEMU_EXITED` (manual stop, not timeout).
- No QEMU is running now.

## Progress and markers

- The launcher read the active config and started the x86-64 Wine probe
  command; `wineserver` started as PID 54.
- Four `new_process` requests were seen: `wineboot.exe`, `winemenubuilder.exe`,
  `services.exe`, `winedevice.exe`.
  The no-menubuilder override still caused a wineboot request for
  `winemenubuilder.exe`; it failed with `process_run_key ... (126)`, as on the
  host control.
- `+server` mapping trace: **19 unique module image names** were observed
  (server-visible images), including kernel32/kernelbase/advapi32/sechost/
  ucrtbase/msvcrt/rpcrt4/cryptbase/ntdll, services/wineboot/winedevice,
  ws2_32/userenv/setupapi/ntoskrnl, apisetschema, wineboot's winemenubuilder
  attempt, and mountmgr.sys. **`+loaddll` was not in this profile**, so this is
  not comparable to the earlier 51 `loaddll:build_module` count; a future run
  should include `+loaddll` if an exact module-load count is required.
- One threadpool worker retirement was seen:
  `0050:trace:threadpool:threadpool_worker_proc terminating worker thread for
  pool 00007FFFFE7F7110` (line 5871). It belongs to the winedevice process
  (process 0050 had `wine_threadpool_worker`).
- v2 syscall-500 sampling **did fire**: 20 `sample-begin` blocks with per-CPU
  task/RIP state. The first block's historical elapsed field is printed as 0
  (`samples * sample_seconds` before increment); the subsequent blocks are
  30 s apart.
- No `WINE_GL_PROBE PASS/FAILED`, no `GL_RENDERER`/`GL_VERSION`/`CONTEXT`,
  no `GL43`, and no `Z:\data\tests\wine-gl-x86_64.exe` process. The diagnostic
  launcher tests the GL probe only; it does not launch Blender, so there are
  no Blender startup/exit markers in this run.
- Errors seen: `init_logical_proc_info` status 0xc0000002, `getaddrinfo`
  failure, and wineboot's `winemenubuilder.exe` run failure (126).

## QMP evidence: same wineserver PC

Two QMP `info registers -a` snapshots were captured while the serial was
quiet. The first found CPU0 at:

```text
RIP=0000000040023be0 CPL=3 HLT=0
RAX=0000000040c82ef0 RBX=0000000040c84cd0 R14=0000000040acac08
```

The second found CPU4 at:

```text
RIP=0000000040023bef CPL=3 HLT=0
```

Both are the same `wineserver` `cancel_terminating_thread_asyncs` loop as the
previous run. Logs: `qmp-active-regs.log` and `qmp-active-regs-2.log` in the
run directory. There is no gdbstub in this runner; QMP was used for the
register comparison.

## Additional observation: client-side RIP

The v2 500 samples during the quiet period repeatedly caught a client thread
(`linux-fork`) at **`0x1000effa7`**, CPL=3, sys=user. **Correction
(2026-12-30):** exact disassembly of the overlay `win32u.so` maps offset
`0xeffa7` into the static `enumerate_devices()` raw-input helper in
`dlls/win32u/rawinput.c` (the function copies the
`...\Control\DeviceClasses\` registry path from `.rodata` at `0x17cd80`). The
earlier tentative `NtDCompositionReferenceSharedResourceOnDwmChannel` symbol
match was wrong. This is a different PC from the wineserver spin; the run did
not produce enough evidence to attribute it, and the later Blender background
and version runs hit the same raw-input PC. See
[the background/isolation analysis](20261230-windows-blender-background-isolation.md).

## Conclusion

The candidate kernel (clock/futex/robust/tid/clone/execve lock fixes and
SYS_EXIT fix) did **not** eliminate the wineserver async spin. The
no-menubuilder profile also did not: winedevice still loaded and its threadpool
worker retirement occurred, after which the server was found at the same
`cancel_terminating_thread_asyncs` PC. The earlier host-side root-cause
analysis remains the relevant frame: Wine threadpool-worker retirement /
async-list state plus the OS signal/thread-exit incompatibilities. The final
host maps still contain `/root/virgl-ubo/.../libvirglrenderer.so.1.8.8`
(`virgl-host-maps-final.txt`).

## Suggested next run

1. Use `prewarmed-no-winedevice` (or `prewarmed-no-wineboot`) to test whether
   the winedevice worker retirement is the trigger; the winemenubuilder
   override alone was insufficient.
2. Include `+loaddll` in the next profile if an exact module load count is
   needed (or accept the server mapping count as an approximation).
3. If the same server PC persists, the next step is the OS signal/thread
   semantics or a Wine threadpool-worker fix; the candidate kernel's locks and
   SYS_EXIT change did not address it.
4. Capture the client `0x1000effa7` context separately if it recurs; the
   win32u offset and the server spin should not be conflated.
