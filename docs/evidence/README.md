# Evidence summaries

Files here are compact, committed records promoted from `build/validation/<gate>/<timestamp>/summary.md`. Raw logs stay under `build/` and are not committed. The evidence policy is described in [evidence-policy.md](../evidence-policy.md).

Naming: `<gate>/<YYYYMMDD-HHMMSS>.md`, using the UTC timestamp of the gate run. A summary identifies the repository commit and dirty state, the commands, per-step results and any missing markers.

To promote a run, verify that its `summary.json` reports a clean tree, add the raw-log directory line to the copied Markdown, commit it with the related change, and reference it from [current-development-status.md](../current-development-status.md) or the support matrix where appropriate.
