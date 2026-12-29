#!/usr/bin/env bash
# Assemble the glibc Blender runtime from the OS-source Mesa, libglvnd, libdrm
# and Wayland builds.
#
# The resulting tree is suitable for stage-linux-blender-image-glibc-mesa.sh:
#   lib/libEGL_mesa.so.0 + libgallium + libgbm  (Mesa, Wayland+surfaceless)
#   lib/libEGL/libGL/libGLX/libGLdispatch/...   (libglvnd)
#   lib/libdrm.so.2 + libdrm_*                 (libdrm)
#   lib/libwayland-client/egl/cursor           (Wayland 1.26)
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/assemble-linux-blender-glibc-runtime.sh \
  --mesa-runtime DIR --libglvnd-runtime DIR --libdrm-runtime DIR \
  --wayland-runtime DIR --output DIR
EOF
}
die() { echo "assemble-linux-blender-glibc-runtime: $*" >&2; exit 1; }
MESA=
GLVND=
LIBDRM=
WAYLAND=
OUTPUT=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --mesa-runtime) [ "$#" -ge 2 ] || die "missing --mesa-runtime"; MESA=$2; shift 2 ;;
        --libglvnd-runtime) [ "$#" -ge 2 ] || die "missing --libglvnd-runtime"; GLVND=$2; shift 2 ;;
        --libdrm-runtime) [ "$#" -ge 2 ] || die "missing --libdrm-runtime"; LIBDRM=$2; shift 2 ;;
        --wayland-runtime) [ "$#" -ge 2 ] || die "missing --wayland-runtime"; WAYLAND=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing --output"; OUTPUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$MESA" ] || die "--mesa-runtime is required"
[ -n "$GLVND" ] || die "--libglvnd-runtime is required"
[ -n "$LIBDRM" ] || die "--libdrm-runtime is required"
[ -n "$WAYLAND" ] || die "--wayland-runtime is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$MESA/lib/libEGL_mesa.so.0" ] || die "Mesa runtime lacks libEGL_mesa.so.0"
[ -f "$MESA/lib/libgbm.so.1" ] || die "Mesa runtime lacks libgbm.so.1"
[ -f "$MESA/lib/dri/virtio_gpu_dri.so" ] || die "Mesa runtime lacks the virtio_gpu DRI driver"
[ -f "$GLVND/lib/libEGL.so.1" ] || die "GLVND runtime lacks libEGL.so.1"
[ -f "$GLVND/lib/libGL.so.1" ] || die "GLVND runtime lacks libGL.so.1"
if [ -n "$LIBDRM" ]; then
    [ -f "$LIBDRM/lib/libdrm.so.2" ] || die "libdrm runtime lacks libdrm.so.2"
fi
[ -f "$WAYLAND/lib/libwayland-client.so.0" ] || die "Wayland runtime lacks libwayland-client"
[ -f "$WAYLAND/lib/libwayland-egl.so.1" ] || die "Wayland runtime lacks libwayland-egl"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"
rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib"
cp -a "$MESA/lib/." "$OUTPUT/lib/"
cp -a "$GLVND/lib/." "$OUTPUT/lib/"
if [ -n "$LIBDRM" ]; then
    cp -a "$LIBDRM/lib/." "$OUTPUT/lib/"
fi
cp -a "$WAYLAND/lib/." "$OUTPUT/lib/"
[ -f "$OUTPUT/lib/libEGL_mesa.so.0" ] || die "combined runtime lacks Mesa vendor"
[ -f "$OUTPUT/lib/dri/virtio_gpu_dri.so" ] || die "combined runtime lacks the virtio_gpu DRI driver"
[ -f "$OUTPUT/lib/libdrm.so.2" ] || die "combined runtime lacks libdrm"
[ -f "$OUTPUT/lib/libwayland-client.so.0" ] || die "combined runtime lacks Wayland client"
[ -f "$OUTPUT/lib/libEGL.so.1" ] || die "combined runtime lacks GLVND libEGL"
[ -f "$OUTPUT/lib/libGLdispatch.so.0" ] || die "combined runtime lacks libGLdispatch"
echo "assembled glibc Blender runtime: $OUTPUT"
