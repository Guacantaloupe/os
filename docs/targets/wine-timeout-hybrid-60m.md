# Wine 11.0 DIAGNOSTIC-HYBRID-timeout60m W3 package/image

> **DIAGNOSTIC CONTINGENCY ONLY — NOT BASELINE.** No QEMU was run, the OS was
> not executed, and W3 is not claimed to pass. Existing baseline, 30m, CONTROL-5m
> and HYBRID artifacts were not modified. CONTROL-5m remains available under
> `build/wine-wow64-diagnostic-control-5m/`.

## Purpose

The HYBRID console (baseline console package + timeout-30m ntdll.so) reached
services IAT protect at about 5m19 but its parent boot-event wait still failed
at about 35m12 after the 30-minute extension. This 60-minute contingency tests
whether a longer wait lets wineboot complete.

## Method

Baseline console package with only
`system/wine/11.0/lib/wine/x86_64-unix/ntdll.so` patched. The inlined
`run_wineboot` code inside `init_startup_info` loads the timeout with:

```asm
; baseline 5-minute immediate
1343c: 48 b8 00 a2 2f 4d ff ff ff ff   movabs $0xffffffff4d2fa200,%rax
; patched 60-minute immediate
1343c: 48 b8 00 98 3b 9e f7 ff ff ff   movabs $0xfffffff79e3b9800,%rax
```

Only the 8-byte immediate at file offset `0x1343e` changes
(`-3,000,000,000` -> `-36,000,000,000`). This is a binary patch, not a Wine
rebuild; all other package members are byte-identical to the baseline package.
Do not present this as baseline evidence or as a support claim.

## Artifacts

Directory: `build/wine-wow64-diagnostic-hybrid-timeout60m/`

- Package:
  `wine-11.0-wow64-console-only-DIAGNOSTIC-HYBRID-timeout60m.tar.gz`
  (132,383,688 bytes), SHA-256
  `82fdc44dba03a6be655d5557a3608b8db0c842d32699f6412f950cd1c42ea70e`
- Patched ntdll.so: `ntdll-so-DIAGNOSTIC-HYBRID-timeout60m.so`, SHA-256
  `f0a602f1b713ec288f2f0b3f5eede95ee430b9ae830b848a996cff2d9ae20619`
- W3 image: `images/w3-data-gpt-DIAGNOSTIC-HYBRID-timeout60m.img`
  (806,371,840 bytes), SHA-256
  `823b478a19515c36eb9bd51fe105f18f9bd15e0b5ef594ba2dcb25ca9cc41b3c`
- Image manifest: `images/w3-data-manifest-DIAGNOSTIC-HYBRID-timeout60m.txt`,
  SHA-256 `63f7d25db8a078c6501c8d6a969e9815d68f8b903ae979b1487b7ecde37178f9`
- Image summary: `...-image.txt`, SHA-256
  `248aa1d927523fcc76e7adc99e86eb3825f83af9c5dbd393b0d480a76b663f48`
- Full details and checksums: `README-DIAGNOSTIC-HYBRID-timeout60m.md`,
  `hybrid-package-manifest.txt`, `SHA256SUMS-hybrid-timeout60m.txt`

The W3 image uses the same fresh 768 MiB ext4 seed/GPT procedure and pinned
console probe as the other W3 images; the seed was generated and removed.
Rootfs: 3,574 files, 34 directories, 461.6 MiB.

## Interpretation

Compare the tick where wineboot completes or the parent boot-event wait fails
against the HYBRID-30m run. A 60-minute wait that still fails at ~65 minutes
would not itself explain the boot-event failure; a completed wineboot would show
that the 30-minute extension was insufficient.
