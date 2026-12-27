# W5 noinf `wow64win.dll` copy: offline analysis (2026-12-25)

- Result: **offline evidence indicates extreme copy slowness, not an established
  deadlock.** No QEMU was started by this analysis. The previously hung v3f VM
  was stopped by the lead before the read-back below.
- This is test-only analysis. It does not change baseline W5 artifacts and does
  not claim any W5/WoW64 pass.

## Evidence from the stopped v3f image

In the stopped v3f run image
`build/w5-console-noinf-v2-run/w5-console-data-gpt-noinf-v3f-manual.img`
(run started ~19:32:21; stopped ~19:37:47; serial
`build/qemu-x86-wayland-only-w5-noinf-v3f-manual-whpx.log`), the v3f launcher
had copied the helpers **before** wineboot. The prefix system32 files were:

| File | Source size | Destination at stop | Source SHA-256 | Destination SHA-256 |
| --- | ---: | ---: | --- | --- |
| `wow64.dll` | 167,936 | 167,936 (complete) | `2b2868b249b83005a737e157fbe38cc588371f91e4f9b9edd613f9740dcdb533` | same (complete) |
| `wow64cpu.dll` | 28,672 | 28,672 (complete) | `ced6a953ee6c66a3476cfbc5ce3e1384910bee58c9d66ca04e2cad58d733ae0a` | same (complete) |
| `wow64win.dll` | 364,544 | 332,800 (partial) | `1a1e873b68f2eff8ddf0b4c1312ec33caba503daeffb557a4bd9ca43e8f567a3` | first 332,800 bytes hash `390427d32e40de12a39b91f9524c7770bd6e56357fcc88017a8d9b75b5f8b6a1`, matching the source prefix |

The partial `wow64win.dll` was therefore correct data, not corrupt or a
missing-source failure: it had reached 332,800 of 364,544 bytes (91.3%).
`wow64.dll` and `wow64cpu.dll` completed and matched exactly. The source files
have ordinary contiguous extents and no unusual flags:

```text
wow64.dll     inode 3460, 164 blocks, extent (0-163):496698-496861
wow64cpu.dll  inode 3461,  28 blocks, extent (0-27):496862-496889
wow64win.dll  inode 3462, 356 blocks, extent (0-355):496890-497245
```

The serial log printed the completed `copied wow64.dll` and `copied
wow64cpu.dll` markers, but not `copied wow64win.dll`; the v3f run was stopped
while that copy was still being written.

## Why it is slow: x86-64 write staging is 256 bytes

The kernel's x86-64 write path is not the optimized read path:

- `kernel/src/syscall/syscall.c` `LINUX_X86_64_SYS_WRITE` stages user writes
  through `uint8_t buffer[256]` and calls `vfs_write` once per 256 bytes.
- `linux_x86_64_pread_write()` uses `CHUNK = 256` for writes (the read path
  uses the separate 64 KiB staging fix documented in
  `linux-large-file-read.md`).
- `vfs_write` then calls the lwext4 backend; each 256-byte write reaches
  `ext4_fwrite`, which starts/stops a filesystem transaction. The copy of
  364,544 bytes therefore issues 1,424 small journaled writes:
  - wow64.dll: 656 writes (completed)
  - wow64cpu.dll: 112 writes (completed)
  - wow64win.dll: 1,424 writes; the stopped image had completed 1,300 writes
    (332,800 / 256), only 124 writes short of complete.

The copy was moving at roughly 1.5–1.7 KiB/s over the observed run time. At that
rate the remaining 31,744 bytes would need about another 19–22 seconds. This is
consistent with the partial, byte-correct file left at the stop, and does not
show a hard stall.

The source read path is not the suspected bottleneck: the 64 KiB read path is
the already-fixed implementation, and the partial destination hash is exact.
Changing the launcher's copy buffer to a larger size is not useful: 64 KiB is
the syscall maximum and larger values return `EINVAL`; smaller values only add
syscalls. The internal 256-byte staging remains regardless. Changing the
destination name/directory or copy source path would not change this write
path. The source file's extent/flags are ordinary; its larger block count is the
significant difference.

## Minimal test proposal

1. **Cheapest confirmation (no code change):** rerun the v3f launcher/image with
   a longer wait and let the `copied wow64win.dll` marker appear. If it appears
   after roughly another 20 seconds, the issue is confirmed as slow writes, and
   the following i386 probe result becomes the next meaningful observation.
   Adding a serial marker after each 64 KiB chunk would make this visible.
2. **If waiting is undesirable - preferred robust workaround:** pre-stage the
   three x86_64 helper DLL files directly in the W5 image prefix at
   `users/w3/wineprefixes/w5console/drive_c/windows/system32/`, then use a
   skip-clean launcher variant that does not perform the runtime copy. Keep the
   noinf semantics (`.update-timestamp=disable`, `WINEBOOTSTRAPMODE=1`,
   `explorer.exe=` override, continue on nonzero wineboot). This avoids the
   slow write path completely.
3. **Small launcher-only alternative:** replace the three `copy_file` calls with
   `symlink()` from the prefix paths to
   `/data/system/wine/11.0/lib/wine/x86_64-windows/<name>`. The kernel has
   absolute-symlink support, but Wine-loader following of a prefix helper
   symlink is not yet verified. This is a smaller test than a pre-staged image
   but less certain than option 2.

Options that are not likely to help for this specific observation: different
destination name, different copy source, or a larger copy buffer. The evidence
points at the number of 256-byte journaled writes in the OS write path, not
source-specific content or a Wine lock.

If an actual hard stall is still suspected, the decisive diagnostic is a
launcher that prints a marker after each 64 KiB chunk during the copy: either it
advances past 332,800, or it stalls at a repeatable boundary. Without a QEMU
run no further live distinction is possible.

No QEMU was started by this analysis. Baseline W5 artifacts and the lead's v3f
image were only read.
