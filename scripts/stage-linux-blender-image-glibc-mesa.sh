#!/usr/bin/env bash
# Overlay a glibc Mesa runtime into an existing Blender GPT ext4 data image.
#
# The Blender data image is a GPT disk whose ext4 filesystem starts at 1 MiB.
# The new libEGL_mesa/libgallium/libgbm replace the Ubuntu host-Mesa bridge
# vendor files under /blender/lib.  The image's GLVND libEGL/libGL/runtime is
# retained; the EGL vendor JSON points at the new libEGL_mesa.so.0.  Older
# host-Mesa files remain in place as an emergency fallback.
#
# Run as root in the WSL builder after scripts/build-mesa-glibc.sh.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-blender-image-glibc-mesa.sh \
  --image /root/blender-data-gpt.img \
  --runtime /path/to/mesa-glibc-os-runtime \
  [--offset 1048576]
EOF
}

die() { echo "stage-linux-blender-image-glibc-mesa: $*" >&2; exit 1; }
IMAGE=
RUNTIME=
OFFSET=1048576
while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --runtime) [ "$#" -ge 2 ] || die "missing --runtime"; RUNTIME=$2; shift 2 ;;
        --offset) [ "$#" -ge 2 ] || die "missing --offset"; OFFSET=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$IMAGE" ] || die "--image is required"
[ -n "$RUNTIME" ] || die "--runtime is required"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
[ -f "$RUNTIME/lib/libEGL_mesa.so.0" ] || die "runtime lacks lib/libEGL_mesa.so.0"
[ -f "$RUNTIME/lib/libgbm.so.1" ] || die "runtime lacks lib/libgbm.so.1"
for tool in losetup mount umount sync; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ "$(id -u)" = 0 ] || die "must run as root"

LOOP=$(losetup -f --show -o "$OFFSET" "$IMAGE")
MOUNT=$(mktemp -d /tmp/blender-image.XXXXXX)
cleanup() {
    umount "$MOUNT" 2>/dev/null || true
    losetup -d "$LOOP" 2>/dev/null || true
    rmdir "$MOUNT" 2>/dev/null || true
}
trap cleanup EXIT
mount -t ext4 "$LOOP" "$MOUNT"
[ -d "$MOUNT/blender/lib" ] || die "mounted image has no /blender/lib"
[ -f "$MOUNT/blender/lib/libEGL.so.1" ] || \
    die "image lacks the GLVND libEGL.so.1 that loads the Mesa EGL vendor"
readelf -d "$MOUNT/blender/lib/libEGL.so.1" 2>/dev/null | \
    grep -q 'libGLdispatch' || \
    die "image libEGL.so.1 is not GLVND; the Mesa vendor cannot be used"
cp -a "$RUNTIME/lib/." "$MOUNT/blender/lib/"
sync
trap - EXIT
cleanup
echo "staged glibc Mesa into $IMAGE"
