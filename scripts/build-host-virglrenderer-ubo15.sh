#!/bin/sh
# Build an alternate host virglrenderer for the GL 4.3 uniform-block probe.
#
# The stock Ubuntu 24.04 virglrenderer reports
#   caps->v1.max_uniform_blocks = GL_MAX_VERTEX_UNIFORM_BLOCKS + 1 - 1
# where the +1 accounts for the ordinary default uniform block and the -1
# reserves a slot for the optional VirglBlock helper.  With a host D3D12 Mesa
# limit of 14 vertex uniform blocks, guest Mesa receives 14 constant buffers,
# then reserves one for ordinary uniforms and exposes GL 4.2 (13 blocks).
#
# This alternate build reports max + 1 (15), giving guest Mesa 14 usable
# uniform blocks.  It is a host-side experiment for testing whether Blender and
# Krita can run without MESA_GL_VERSION_OVERRIDE.  It is not the stock host
# stack and must be selected explicitly with LD_LIBRARY_PATH.
#
# Usage:
#   sh build/build-host-virglrenderer-ubo15.sh
#   LD_LIBRARY_PATH=/root/virgl-ubo/lib/x86_64-linux-gnu \
#       sh build/run-wsl-qemu-blender-gui.sh
set -eu

SRC=/root/virgl-src
BUILD=/root/virgl-ubo-build
PREFIX=/root/virgl-ubo
TARBALL="$SRC/virglrenderer_1.0.0.orig.tar.bz2"
URL=https://launchpad.net/ubuntu/+archive/primary/+sourcefiles/virglrenderer/1.0.0-1ubuntu2/virglrenderer_1.0.0.orig.tar.bz2
SHA256=b27b9b84c3a9ab62f87152e624914f150c6e582d0798b06d80d91e4a8aab3705

mkdir -p "$SRC"
if [ ! -f "$TARBALL" ]; then
    curl -L --fail --retry 3 -o "$TARBALL" "$URL"
fi
echo "$SHA256  $TARBALL" | sha256sum -c -
if [ ! -d "$SRC/virglrenderer-1.0.0" ]; then
    tar xf "$TARBALL" -C "$SRC"
fi

sed -i 's/caps->v1\.max_uniform_blocks = max + 1 - 1;/caps->v1.max_uniform_blocks = max + 1;/' \
    "$SRC/virglrenderer-1.0.0/src/vrend_renderer.c"
grep -q 'caps->v1\.max_uniform_blocks = max + 1;' \
    "$SRC/virglrenderer-1.0.0/src/vrend_renderer.c"

if [ ! -f "$BUILD/build.ninja" ]; then
    meson setup "$BUILD" "$SRC/virglrenderer-1.0.0" \
        --prefix="$PREFIX" \
        -Dplatforms=egl -Ddrm=disabled -Dvenus=false \
        -Dtests=false -Dcheck-gl-errors=false
fi
ninja -C "$BUILD" install
echo "patched virglrenderer installed under $PREFIX"
echo "use: LD_LIBRARY_PATH=$PREFIX/lib/x86_64-linux-gnu"
