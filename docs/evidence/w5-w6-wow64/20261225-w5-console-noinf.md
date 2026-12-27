# W5 console test-only noinf variant (2026-12-25)

- Result: **built and statically verified offline; no QEMU was started.**
- This is a **test-only** variant using the same noinf/noexplorer harness
  semantics as the W3 noinf runs. It is not baseline wineboot/Wine/OS evidence,
  not a support claim, and not a W5 or WoW64 pass.
- The verified baseline W5 seed/launcher/image and all W3/W4 artifacts were not
  modified.
- Context: W3 noinf produced real Win32 console markers twice with `wineboot`
  status 1. The current root-cause investigation points at shared-session
  file-backed `MAP_PRIVATE` coherence and win32u `init_once` recursion; W5 noinf
  is a secondary test and must not be presented as fixing those problems.

## Launcher artifacts

Directory: `build/x86-wine-w5-console-noinf/`

- Base source: `tests/linux_wine_w5_console_launcher.c`, SHA-256
  `8f5d9e05b6a13173080edfbbc63783ace968d5c5e8b7d80df69c7a9695862435`.
- Variant source: `linux_wine_w5_console_launcher_noinf.c`, SHA-256
  `abb0880dc8e8570c0a072c52ae465d532dca661a4145bbc346496bf714b4d6be`.
- Exact diff: `launcher-source.diff`, SHA-256
  `cb0c15dd6b4c6295737f85f2c2e1be5621e48c2e1aa8b27223ce05b0c958efd0`.
- Primary launcher: `wine-w5-console-launcher-noinf.elf`, SHA-256
  `f0d0eab0f77d3370d796bc2e332b862e03992a33d01e865822a2e38125b64a8a`
  (805,688 bytes; `WINEDEBUG=-all`).
- Diagnostic launcher: `wine-w5-console-launcher-noinf-debug.elf`, SHA-256
  `3a34511fbfab5c327d294b2c6e3d00a64cb31e0819abc23bfcfefdd7eae87a17`
  (805,688 bytes; `-DW5_WINE_DEBUG_LEVEL=1`).
- Both are static x86-64 `ET_EXEC` with no `PT_INTERP` and no dynamic section.

Changes from the official W5 launcher:

1. After the `w5console` prefix is verified clean and before `wineboot --init`,
   write `.update-timestamp` = `disable\n` into the prefix.
2. Set `WINEBOOTSTRAPMODE=1`.
3. Set `WINEDLLOVERRIDES=mscoree,mshtml,explorer.exe=`.
4. **Test-only W5 deviation:** if `wineboot --init` returns nonzero, print it
   and continue to the i386 console probe instead of aborting at
   `FAILED stage=wineboot`. The official W5 launcher requires status 0; W3 noinf
   runs showed status 1 while still producing the real Win32 marker. W5 noinf
   must continue to exercise the 32-bit path.

The probe, prefix, probe log path, exact probe marker, final W5 marker and
wineserver cleanup are unchanged. The new serial observations are:

```text
linux-wine-w5: update-timestamp=disable seeded
linux-wine-w5: test-only noinf workaround active
linux-wine-w5: test-only noinf: wineboot status=1; continuing to i386 console probe
```

Existing W5 success evidence still required:

```text
linux-wine-w5: console-probe-output-begin
wine wow64 console test PASS
linux-wine-w5: console-probe-output-end
linux-wine-w5: expected-console-marker="wine wow64 console test PASS" marker=1
linux-wine-w5: i386 console probe exit status 0
linux-wine-w5: W5 console probe PASS marker=1
```

## Fresh run image

- `build/w5-console-noinf-run/w5-console-data-gpt-noinf.img`, 806,371,840 bytes,
  SHA-256 `07f8a3e8479dd903765d89d0fd914941571d7c7e45e4f3ccd737a7bac60eb79a`.
- Generated from the verified W5 seed
  `build/wine-wow64/w5-console-data-seed.img`
  (`1e1cbe08a6f83270fa4bea1370393464f729890ef4a3fa5a2f4f9cd330c4fe26`) with
  `scripts/make-os-data-gpt-image.py`. The `/data` partition hash is exactly the
  seed hash; the canonical W5 image `e136566a...` was not modified.
- Image verification: `build/w5-console-noinf-run/image-verification.txt`; run
  bundle manifest: `build/w5-console-noinf-run/RUN-MANIFEST-W5-NOINF.txt`.

## Blockers / limits

- No QEMU was run; the lead has not granted the QEMU slot. This staging does not
  produce any W5 or WoW64 marker.
- W5 noinf is test-only. `WINEBOOTSTRAPMODE=1` and the skipped wine.inf install
  leave the prefix without normally installed fake DLL/registry state; only the
  builtin-PE bootstrap path is being exercised.
- The root shared-session / win32u issues are unresolved. W5 noinf is a
  secondary probe, not a fix and not baseline acceptance.
- A nonzero `wineboot` status is expected in the noinf experiment (W3 noinf saw
  status 1); the variant continues only to test the 32-bit probe. Do not treat
  the variant as proving baseline `wineboot` correctness.
- The primary binary is the normal `-all` build; use the debug binary only for
  diagnostics.

Use the primary noinf launcher with the fresh image above once the lead grants
the QEMU slot.
