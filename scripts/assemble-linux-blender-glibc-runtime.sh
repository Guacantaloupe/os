#!/usr/bin/env bash
# Assemble the glibc Blender runtime from the OS-source Mesa and libglvnd builds.
#
# The resulting tree is suitable for stage-linux-blender-image-glibc-mesa.sh:
#   lib/libEGL_mesa.so.0 + libgallium + libgbm  (Mesa)
#   lib/libEGL/libGL/libGLX/libGLdispatch/...   (libglvnd)
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/assemble-linux-blender-glibc-runtime.sh \
  --mesa-runtime DIR --libglvnd-runtime DIR --output DIR
EOF
}
die() { echo "assemble-linux-blender-glibc-runtime: $*" >&2; exit 1; }
MESA=
GLVND=
OUTPUT=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --mesa-runtime) [ "$#" -ge 2 ] || die "missing --mesa-runtime"; MESA=$2; shift 2 ;;
        --libglvnd-runtime) [ "$#" -ge 2 ] || die "missing --libglvnd-runtime"; GLVND=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing --output"; OUTPUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$MESA" ] || die "--mesa-runtime is required"
[ -n "$GLVND" ] || die "--libglvnd-runtime is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$MESA/lib/libEGL_mesa.so.0" ] || die "Mesa runtime lacks libEGL_mesa.so.0"
[ -f "$MESA/lib/libgbm.so.1" ] || die "Mesa runtime lacks libgbm.so.1"
[ -f "$GLVND/lib/libEGL.so.1" ] || die "GLVND runtime lacks libEGL.so.1"
[ -f "$GLVND/lib/libGL.so.1" ] || die "GLVND runtime lacks libGL.so.1"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"
rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib"
cp -a "$MESA/lib/." "$OUTPUT/lib/"
cp -a "$GLVND/lib/." "$OUTPUT/lib/"
[ -f "$OUTPUT/lib/libEGL_mesa.so.0" ] || die "combined runtime lacks Mesa vendor"
[ -f "$OUTPUT/lib/libEGL.so.1" ] || die "combined runtime lacks GLVND libEGL"
[ -f "$OUTPUT/lib/libGLdispatch.so.0" ] || die "combined runtime lacks libGLdispatch"
echo "assembled glibc Blender runtime: $OUTPUT"
