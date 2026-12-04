#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

# Keep the shell entry point on the same complete, verified build path as the
# Windows build. The old duplicate assembler list had drifted from the kernel
# and omitted its VFS, block-device, and driver-manager sources.
powershell.exe -NoProfile -ExecutionPolicy Bypass \
    -File scripts/build-aarch64.ps1
