#!/usr/bin/env bash
# Build the vendored libglvnd 1.7.0 source as a glibc x86-64 runtime.
#
# This supplies the GLVND libEGL/libGL/libGLX/libGLdispatch/libOpenGL and GLES
# entry points around the glibc Mesa 26.3.1 EGL/GLES vendor.  It replaces the
# host Ubuntu libglvnd libraries in the Blender data image.  The compiler and
# glibc are the Ubuntu 24.04 WSL glibc 2.39 environment.
#
# Prerequisites in the WSL Ubuntu 24.04 builder:
#   apt-get install ninja-build libx11-dev libxext-dev libxfixes-dev \
#     x11proto-dev patchelf
#   a Python venv with Meson and ninja; pass its meson with --meson
#
# Example:
#   bash scripts/build-libglvnd-glibc.sh \
#     --source third_party/libglvnd-1.7.0 \
#     --build-dir /root/libglvnd-1.7.0-build \
#     --output build/libglvnd-glibc-runtime \
#     --meson /root/mesa-venv/bin/meson
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-libglvnd-glibc.sh --source DIR --build-dir DIR --output DIR [--meson PATH]
  --source     Vendored libglvnd 1.7.0 source tree.
  --build-dir  WSL-local Meson build directory (removed and recreated).
  --output     Runtime root written with lib/libEGL.so.1, libGL, libGLX,
               libGLdispatch, libOpenGL and GLES libraries.
  --meson      Meson executable (default: meson in PATH).
EOF
}
die() { echo "build-libglvnd-glibc: $*" >&2; exit 1; }
SOURCE=
BUILD=
OUTPUT=
MESON=$(command -v meson || true)
while [ "$#" -gt 0 ]; do
    case "$1" in
        --source) [ "$#" -ge 2 ] || die "missing --source"; SOURCE=$2; shift 2 ;;
        --build-dir) [ "$#" -ge 2 ] || die "missing --build-dir"; BUILD=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing --output"; OUTPUT=$2; shift 2 ;;
        --meson) [ "$#" -ge 2 ] || die "missing --meson"; MESON=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$SOURCE" ] || die "--source is required"
[ -n "$BUILD" ] || die "--build-dir is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$SOURCE/meson.build" ] || die "not a libglvnd source tree: $SOURCE"
[ -n "$MESON" ] && [ -x "$MESON" ] || die "Meson not found; pass --meson"
for tool in ninja patchelf readelf; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ "$BUILD" != "/" ] || die "refusing to use / as --build-dir"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"

MESON_VERSION=$("$MESON" --version)
echo "build-libglvnd-glibc: Meson $MESON_VERSION"
MESON_DIR=$(CDPATH= cd -- "$(dirname -- "$MESON")" && pwd)
export PATH="$MESON_DIR:$PATH"

rm -rf "$BUILD"
"$MESON" setup "$BUILD" "$SOURCE" \
  -Dbuildtype=release -Dstrip=true \
  -Dx11=enabled -Dglx=enabled -Degl=true
ninja -C "$BUILD" -j"${NINJA_JOBS:-4}"

rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib"
copy_lib() {
    src=$1
    dst=$2
    [ -e "$src" ] || die "missing build output: $src"
    cp -L "$src" "$OUTPUT/lib/$dst"
    case "$dst" in
        libGL.so.1|libGLX.so.0|libEGL.so.1|libOpenGL.so.0|libGLESv1_CM.so.1|libGLESv2.so.2)
            patchelf --set-rpath '$ORIGIN' "$OUTPUT/lib/$dst"
            ;;
    esac
}
copy_lib "$BUILD/src/EGL/libEGL.so.1" libEGL.so.1
copy_lib "$BUILD/src/GL/libGL.so.1" libGL.so.1
copy_lib "$BUILD/src/GLX/libGLX.so.0" libGLX.so.0
copy_lib "$BUILD/src/GLdispatch/libGLdispatch.so.0" libGLdispatch.so.0
copy_lib "$BUILD/src/OpenGL/libOpenGL.so.0" libOpenGL.so.0
copy_lib "$BUILD/src/GLESv1/libGLESv1_CM.so.1" libGLESv1_CM.so.1
copy_lib "$BUILD/src/GLESv2/libGLESv2.so.2" libGLESv2.so.2

{
    echo 'glibc libglvnd 1.7.0 runtime'
    for f in "$OUTPUT"/lib/*.so.*; do
        echo "$(basename "$f"): $(sha256sum "$f" | awk '{print $1}')"
    done
    echo "Built from: $SOURCE"
    echo "Meson: $MESON_VERSION"
} > "$OUTPUT/manifest.txt"
echo "build-libglvnd-glibc: wrote $OUTPUT"
