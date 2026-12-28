#!/usr/bin/env bash
# Build the pinned Mesa 26.3.1 source as a glibc-linked headless virgl stack.
#
# This produces the OS source's Mesa (not the Ubuntu host Mesa package) as a
# GLVND EGL vendor (`libEGL_mesa.so.0`) plus libgallium/libgbm for the glibc
# Blender runtime.  The surrounding GLVND runtime is built separately by
# scripts/build-libglvnd-glibc.sh and merged with this tree by
# scripts/assemble-linux-blender-glibc-runtime.sh.  The compiler and glibc are
# the Ubuntu 24.04 WSL glibc 2.39 environment, not a self-hosted build inside
# the OS.
#
# Prerequisites inside the WSL Ubuntu 24.04 builder:
#   apt-get install ninja-build libdrm-dev libzstd-dev libudev-dev \
#     libexpat1-dev libglvnd-dev patchelf
#   python3 -m venv /root/mesa-venv
#   /root/mesa-venv/bin/pip install 'meson>=1.5' mako PyYAML packaging
#
# Example:
#   wsl.exe -d os-w6-driver-stage -- bash \
#     /mnt/c/Users/scree/Desktop/os/scripts/build-mesa-glibc.sh \
#     --source /mnt/c/Users/scree/Desktop/os/third_party/mesa-26.3.1 \
#     --build-dir /root/mesa-glibc-virgl-glvnd \
#     --output /mnt/c/Users/scree/Desktop/os/build/mesa-glibc-os-runtime \
#     --meson /root/mesa-venv/bin/meson
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-mesa-glibc.sh --source DIR --build-dir DIR --output DIR [--meson PATH]
  --source     Pinned Mesa 26.3.1 source tree.
  --build-dir  WSL-local Meson build directory (removed and recreated).
  --output     Runtime root written with libEGL_mesa, libgallium and libgbm.
  --meson      Meson executable (default: meson in PATH). Must be >= 1.5.
EOF
}

die() { echo "build-mesa-glibc: $*" >&2; exit 1; }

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
[ -f "$SOURCE/meson.build" ] || die "not a Mesa source tree: $SOURCE"
[ -n "$MESON" ] && [ -x "$MESON" ] || die "Meson >= 1.5 not found; pass --meson"
for tool in ninja patchelf readelf; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ "$BUILD" != "/" ] || die "refusing to use / as --build-dir"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"
[ "$(basename "$SOURCE")" ] || die "invalid source path"

MESON_VERSION=$("$MESON" --version)
echo "build-mesa-glibc: Meson $MESON_VERSION"
# Meson invokes `python3` from PATH for its Mako/YAML/packaging imports.  A
# venv Meson must therefore put its own directory first so it uses that venv's
# interpreter rather than the system python3.
MESON_DIR=$(CDPATH= cd -- "$(dirname -- "$MESON")" && pwd)
export PATH="$MESON_DIR:$PATH"

rm -rf "$BUILD"
"$MESON" setup "$BUILD" "$SOURCE" \
  -Dbuildtype=release -Dstrip=true \
  -Dplatforms= \
  -Dgallium-drivers=virgl -Dvulkan-drivers= \
  -Dglx=disabled -Degl=enabled -Dgbm=enabled \
  -Dllvm=disabled -Dglvnd=enabled \
  -Dbuild-tests=false -Dtools= \
  -Dgallium-va=disabled -Dvideo-codecs=
ninja -C "$BUILD" -j"${NINJA_JOBS:-4}"

GALLIUM=$(find "$BUILD/src/gallium/targets/dri" -maxdepth 1 -type f \
    -name 'libgallium-*.so' -printf '%f\n' | sort | tail -n 1)
[ -n "$GALLIUM" ] || die "libgallium output not found"
[ -f "$BUILD/src/egl/libEGL_mesa.so.0.0.0" ] || die "libEGL_mesa output not found"
[ -f "$BUILD/src/gbm/libgbm.so.1.0.0" ] || die "libgbm output not found"

rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib/gbm"
cp -L "$BUILD/src/egl/libEGL_mesa.so.0.0.0" "$OUTPUT/lib/libEGL_mesa.so.0"
cp -L "$BUILD/src/gallium/targets/dri/$GALLIUM" "$OUTPUT/lib/$GALLIUM"
cp -L "$BUILD/src/gbm/libgbm.so.1.0.0" "$OUTPUT/lib/libgbm.so.1"
if [ -f "$BUILD/src/gbm/backends/dri/dri_gbm.so" ]; then
    cp -L "$BUILD/src/gbm/backends/dri/dri_gbm.so" \
        "$OUTPUT/lib/gbm/dri_gbm.so"
fi
# The build-tree RUNPATH points at Meson's directory layout.  The OS runtime
# is flat under /data/blender/lib, so make the EGL library self-relative.
patchelf --set-rpath '$ORIGIN' "$OUTPUT/lib/libEGL_mesa.so.0"
readelf -d "$OUTPUT/lib/libEGL_mesa.so.0" | grep -E 'NEEDED|RUNPATH' || true

{
    echo 'glibc Mesa 26.3.1 headless virgl GLVND runtime'
    echo "libEGL_mesa: $(sha256sum "$OUTPUT/lib/libEGL_mesa.so.0" | awk '{print $1}')"
    echo "libgallium: $(sha256sum "$OUTPUT/lib/$GALLIUM" | awk '{print $1}')"
    echo "libgbm: $(sha256sum "$OUTPUT/lib/libgbm.so.1" | awk '{print $1}')"
    echo "Built from: $SOURCE"
    echo "Meson: $MESON_VERSION"
} > "$OUTPUT/manifest.txt"
echo "build-mesa-glibc: wrote $OUTPUT"
