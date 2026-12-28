#!/usr/bin/env bash
# Build the lightweight glibc EGL/libGL probe used to validate the OS-source
# glibc Mesa 26.3.1 GLVND stack.  The probe is a Linux smoke module; it links
# to the host GLVND libEGL and resolves libGL at runtime to verify both paths.
#
# Run in the Ubuntu 24.04 WSL builder with libglvnd-dev installed.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-linux-glibc-egl-probe.sh [--output FILE]
Default output: build/glibc-egl-probe.elf
EOF
}
OUTPUT=build/glibc-egl-probe.elf
while [ "$#" -gt 0 ]; do
    case "$1" in
        --output) [ "$#" -ge 2 ] || { echo "missing --output" >&2; exit 2; }; OUTPUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
REPO_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
gcc -O2 -Wall -Wextra \
    -o "$OUTPUT" "$REPO_ROOT/tests/glibc_egl_probe.c" \
    -Wl,-rpath,/data/blender/lib -Wl,--disable-new-dtags \
    -lEGL -ldl -lm
echo "built $OUTPUT"
readelf -d "$OUTPUT" | grep -E 'NEEDED|RPATH' || true
