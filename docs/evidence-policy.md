# Evidence and support-claim policy

This project distinguishes code that exists from behavior that has been demonstrated. A claim in a compatibility matrix, release note or status page must be backed by an execution record or a clearly named open gap.

## Status vocabulary

`config/support-matrix.json` uses only these status values:

| Status | Meaning |
| --- | --- |
| `implemented` | Code is present, but the claimed behavior has no recorded host, QEMU or hardware acceptance. |
| `compiled` | The component builds for the listed architecture(s); no runtime acceptance is implied. |
| `host-verified` | A host tool, unit test or simulated test passed. |
| `qemu-verified` | The exact recorded build/config passed on the listed QEMU architecture. Does not imply physical-hardware support. |
| `hardware-verified` | The exact recorded build passed on the named physical model and firmware. QEMU evidence is not a substitute. |
| `released` | The item is part of a delivered release, with its gate evidence and release record. |

A probe, a successful compile, an API export count, a downloaded firmware image or a screenshot does not establish a higher status.

## Gate evidence

- Tests are invoked through `scripts/verify-gates.ps1` using the entries in `config/validation-gates.json`. Existing `test-*`/`run-*` scripts remain the source of test behavior.
- Every gate run writes full logs and `summary.json`/`summary.md` under `build/validation/<gate>/<timestamp>/`.
- A summary that is promoted as durable evidence belongs in `docs/evidence/<gate>/` and records:
  - repository commit and whether the working tree was dirty;
  - gate ID, architecture, commands and step results;
  - build ID/product version when available;
  - date/time, host/toolchain context and log paths.
- Raw large logs stay in `build/` or other artifacts; only compact summaries are committed. Evidence must be enough for someone else to rerun the gate.
- Critical desktop/core gates run at least twice consecutively from the same documented steps. A failure stops the gate; no later pass hides an earlier failure without a new run record.
- If a test or gate is known flaky, the matrix must say so. The gate stays open until the flake is fixed or explicitly quarantined with its own status.

## QEMU and physical hardware

- `qemu-verified` entries name the QEMU architecture/profile, the image/build inputs, the test command and the resulting log.
- `hardware-verified` entries record at least: vendor, model, firmware/BIOS version, CPU, memory, storage/network/input devices relevant to the claim, build commit and the exact test. A probe or driver load alone is not hardware support.
- A feature proven only in QEMU remains `qemu-verified`; it does not become `hardware-verified` because the same source compiles on a physical machine.
- If the required reference hardware is unavailable, the hardware gate is reported as not passed rather than replaced by QEMU evidence.

## Relationships between documents

- `config/support-matrix.json` is the machine-readable source for support claims; `docs/support-matrix.md` is generated from it.
- [current-development-status.md](current-development-status.md) is a dated snapshot with links to gates/evidence. Historical entries remain historical and must not contradict the current matrix without being marked superseded.
- Architecture, driver, file-manager and application detail pages may explain behavior and limitations, but they must not introduce a `qemu-verified`/`hardware-verified` claim that is absent from the matrix.
- When a claim changes, update the matrix entry, its test command/evidence and any affected detail page in the same change.

## Negative and security evidence

For capability, isolation, parsing and recovery changes, record at least one failing/denied case in addition to the passing case. Examples: revoked capability rejected, malformed package/driver image rejected, DMA/MMIO outside the granted range denied, dead service recovered without using unowned resources, and interrupted update preserving the previous slot. A passing happy path is not enough for a security-relevant claim.
