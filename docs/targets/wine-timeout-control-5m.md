# Wine 11.0 timeout control: rebuilt 5-minute package and baseline+30m-ntdll hybrid

> **DIAGNOSTIC CONTROLS ONLY — NOT BASELINE.** No QEMU was run and the OS was
> not executed. These packages/images exist to separate rebuild effects from
> the 30-minute boot-event timeout change. The original baseline and the
> timeout-30m diagnostic artifacts were not modified.

## Purpose

An original 5-minute console package reached the services IAT protect at about
tick 535s, whereas the full timeout-30m diagnostic rebuild was still loading
modules at about 15.5 minutes. These controls determine whether that timing
difference is a rebuild effect or the timeout/ntdll change:

- **CONTROL-5m**: full rebuild with the original upstream source (env.c timeout
  still 5 minutes), same isolated builder/configure profile as the 30m build.
- **HYBRID**: original baseline package with only the timeout-30m rebuilt
  `system/wine/11.0/lib/wine/x86_64-unix/ntdll.so` swapped in.

## CONTROL-5m artifacts

Directory: `build/wine-wow64-diagnostic-control-5m/`

- Package: `console/wine-11.0-wow64-console-only-DIAGNOSTIC-CONTROL-5m.tar.gz`
  (137,236,778 bytes), SHA-256
  `9412cf28c51423e4eb7b517e4daf4cbbe1276ecda608fec6f203c4db096cd8a7`
- W3 image: `images/w3-data-gpt-DIAGNOSTIC-CONTROL-5m.img` (806,371,840 bytes),
  SHA-256 `15ac06fb9ddc041f371f5cb95c82e54853eb3937f1cb25d4ae036d884356d1df`
- Image manifest: `images/w3-data-manifest-DIAGNOSTIC-CONTROL-5m.txt`
- Image summary: `images/w3-data-manifest-DIAGNOSTIC-CONTROL-5m-image.txt`
- Source: original `build/wine-wow64-cache/wine-11.0.tar.xz`
  (`c07a6857933c1fc60dff5448d79f39c92481c1e9db5aa628db9d0358446e0701`),
  no env.c patch; same builder and `configure-console-only.args` as the 30m
  diagnostic build. Build manifest:
  `console/build-manifest-console-only-DIAGNOSTIC-CONTROL-5m.txt`
  (source hash `c07a...`).
- Full details and checksums: `README-CONTROL-5m.md` and
  `SHA256SUMS-control-5m.txt`. The W3 seed was created then removed; the image
  is a fresh 768 MiB ext4 seed/GPT build.

## HYBRID artifacts

Directory: `build/wine-wow64-diagnostic-hybrid-ntdll30m/`

- Package:
  `wine-11.0-wow64-console-only-DIAGNOSTIC-HYBRID-baseline-ntdll30m.tar.gz`
  (132,283,712 bytes), SHA-256
  `5da95c7a2445c37ec25c65b24110d3553f47f76666bf0b51ecc8d04a8f613d0e`
- W3 image: `images/w3-data-gpt-DIAGNOSTIC-HYBRID-baseline-ntdll30m.img`
  (806,371,840 bytes), SHA-256
  `2089b9a289a57a84eb21bd5996e19ab94f4df95ea8af94746175f31376c9287b`
- Image manifest: `images/w3-data-manifest-DIAGNOSTIC-HYBRID-baseline-ntdll30m.txt`
  (3,608 entries), SHA-256
  `68855dce9310bd83b37c7ff9034ed22d293f3b796a2bd0297f7ac3f85c2280c9`
- Image summary: `images/w3-data-manifest-DIAGNOSTIC-HYBRID-baseline-ntdll30m-image.txt`,
  SHA-256 `6f02f01d812a1d59ce8a36d2a684427fdacf9024e574929ef64ddf95ba73c3b7`
- All files except `system/wine/11.0/lib/wine/x86_64-unix/ntdll.so` are
  byte-identical to the original baseline package. Baseline ntdll.so:
  `de81fc9f95c2fdefa23366b9f916c91fc3ec2d36f7ca6277e7cb6ae70ba2cd27`;
  timeout-30m ntdll.so:
  `6d0d53b870a4f6764b2247373f91a0a9714a6ac63be5cd7769d43fec33cad2c5`.
- Full details and checksums: `README-DIAGNOSTIC-HYBRID.md` and
  `SHA256SUMS-hybrid.txt`.

## Distinguishing tests

Run exclusive W3 tests under the same kernel and identical launch conditions:

1. **Baseline original 5m** vs **CONTROL-5m** — measures the rebuild effect at
   the same 5-minute timeout.
2. **CONTROL-5m** vs **timeout-30m diagnostic** — measures the timeout/ntdll
   difference with the same rebuild process.
3. **Baseline original 5m** vs **HYBRID** — isolates the timeout-30m ntdll
   change with all other files from baseline.
4. **HYBRID** vs **timeout-30m diagnostic** — measures the effect of the other
   rebuilt files while both carry the timeout-30m ntdll.so.

Compare the tick at which the same event occurs (for example services IAT
protect), not only whether modules are still loading at a wall-clock cutoff.
