#!/usr/bin/env bash
# Overlay the assembled VLC runtime into an existing OS GPT data image at /vlc.
#
# This is the only script that modifies the shared data image.  It refuses to
# run while the image is attached to any loop device, backs up the image by
# default, verifies free space, keeps existing /data content untouched, and
# materializes symlinks/hardlinks because the lwext4 data filesystem is
# file/directory-only.
#
# It is intentionally NOT run by the phase-1 host work: the shared image is
# in use by the Krita bring-up and the merge is left to an explicit later step.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-vlc-image.sh \
  --image /root/blender-data-gpt.img \
  --runtime /root/vlc-3.0.20/runtime \
  [--offset 1048576] [--backup PATH] [--no-backup] [--reserve-mib 64]
EOF
}

die() { echo "stage-linux-vlc-image: $*" >&2; exit 1; }

IMAGE=
RUNTIME=
OFFSET=1048576
BACKUP=
NO_BACKUP=0
RESERVE_MIB=64

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --runtime) [ "$#" -ge 2 ] || die "missing --runtime"; RUNTIME=$2; shift 2 ;;
        --offset) [ "$#" -ge 2 ] || die "missing --offset"; OFFSET=$2; shift 2 ;;
        --backup) [ "$#" -ge 2 ] || die "missing --backup"; BACKUP=$2; shift 2 ;;
        --no-backup) NO_BACKUP=1; shift ;;
        --reserve-mib) [ "$#" -ge 2 ] || die "missing --reserve-mib"; RESERVE_MIB=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$IMAGE" ] || die "--image is required"
[ -n "$RUNTIME" ] || die "--runtime is required"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
[ -d "$RUNTIME" ] || die "runtime directory not found: $RUNTIME"
[ -f "$RUNTIME/usr/bin/vlc" ] || die "not a VLC runtime: $RUNTIME/usr/bin/vlc is missing"
[ -f "$RUNTIME/usr/lib/x86_64-linux-gnu/vlc/plugins/video_output/libgl_plugin.so" ] || \
    die "not a VLC runtime: the GL video output plugin is missing"
[ -f "$RUNTIME/libvlc-nonroot.so" ] || die "VLC runtime lacks the uid shim"
[ "$(id -u)" = 0 ] || die "must run as root"
for tool in losetup mount umount find cp df awk sync mktemp grep rmdir readlink \
            tr tail wc id mkdir; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done

# Never write an image another process may be using.
if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
    die "image is currently attached to a loop device; refusing to modify it: $IMAGE"
fi
if grep -qF "$IMAGE" /proc/mounts 2>/dev/null; then
    die "image path appears in /proc/mounts; refusing to modify it: $IMAGE"
fi
# QEMU can use a raw image directly without a loop device.
for fd in /proc/[0-9]*/fd/*; do
    target=$(readlink "$fd" 2>/dev/null) || continue
    [ "$target" = "$IMAGE" ] && die "a process has the image open; refusing to modify it: $IMAGE"
done

# Build an OS-ready copy: regular files only, no symlinks, no hardlinks.
FLAT=$(mktemp -d /tmp/vlc-stage-flat.XXXXXX)
cleanup() {
    [ -n "${MOUNT:-}" ] && umount "$MOUNT" 2>/dev/null || true
    [ -n "${LOOP:-}" ] && losetup -d "$LOOP" 2>/dev/null || true
    [ -n "${MOUNT:-}" ] && rmdir "$MOUNT" 2>/dev/null || true
    rm -rf "$FLAT" 2>/dev/null || true
}
trap cleanup EXIT

echo "Materializing $RUNTIME ..."
cp -r --preserve=mode,ownership,timestamps "$RUNTIME/." "$FLAT/"
dangling=$(find "$FLAT" -xtype l | wc -l)
find "$FLAT" -xtype l -delete
while IFS= read -r -d '' link; do
    target=$(readlink -f "$link") || die "cannot resolve symlink: $link"
    if [ -d "$target" ]; then
        die "runtime contains a directory symlink (not supported by this stager): $link"
    fi
    tmp="$link.vlc-stage-copy"
    cp --preserve=mode,ownership,timestamps "$target" "$tmp"
    rm -f "$link"
    mv "$tmp" "$link"
done < <(find "$FLAT" -type l -print0)
[ "$(find "$FLAT" -type l | wc -l)" = 0 ] || die "materialization left symlinks"
[ "$(find "$FLAT" -type f -links +1 | wc -l)" = 0 ] || die "materialization left hardlinks"

NEED_BYTES=$(find "$FLAT" -type f -printf '%s\n' | awk '{ s += $1 } END { print s + 0 }')
NEED_KIB=$(( (NEED_BYTES + 1023) / 1024 ))
RESERVE_KIB=$(( RESERVE_MIB * 1024 ))
echo "OS-ready VLC tree: $NEED_KIB KiB (~$((NEED_KIB / 1024)) MiB), removed $dangling dangling symlink(s)."

if [ "$NO_BACKUP" = 0 ]; then
    if [ -z "$BACKUP" ]; then
        case "$IMAGE" in
            *.img) BACKUP="${IMAGE%.img}-pre-vlc.img" ;;
            *) BACKUP="$IMAGE.pre-vlc" ;;
        esac
    fi
    [ ! -e "$BACKUP" ] || die "backup already exists: $BACKUP"
    echo "Backing up $IMAGE to $BACKUP ..."
    cp --sparse=always --reflink=auto "$IMAGE" "$BACKUP"
    [ -f "$BACKUP" ] || die "backup was not created: $BACKUP"
else
    echo "Skipping image backup (--no-backup)."
fi

if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
    die "image became attached during backup; refusing to modify it: $IMAGE"
fi
LOOP=$(losetup -f --show -o "$OFFSET" "$IMAGE")
MOUNT=$(mktemp -d /tmp/vlc-stage-mount.XXXXXX)
mount -t ext4 "$LOOP" "$MOUNT"
[ -d "$MOUNT/blender" ] || die "mounted filesystem is not the OS data image (no /blender)"
[ ! -e "$MOUNT/vlc" ] || die "refusing to replace existing /vlc on the image"
AVAIL_KIB=$(df -k --output=avail "$MOUNT" | tail -1 | tr -d ' ')
if [ "$AVAIL_KIB" -lt $((NEED_KIB + RESERVE_KIB)) ]; then
    die "not enough free space: need $NEED_KIB KiB + reserve ${RESERVE_KIB} KiB, have $AVAIL_KIB KiB"
fi
echo "Free space before: $AVAIL_KIB KiB; reserve: ${RESERVE_KIB} KiB."

mkdir -p "$MOUNT/vlc"
cp -a "$FLAT/." "$MOUNT/vlc/"
sync
[ -f "$MOUNT/vlc/usr/bin/vlc" ] || die "staged image lacks /vlc/usr/bin/vlc"
[ -f "$MOUNT/vlc/usr/lib/x86_64-linux-gnu/vlc/plugins/video_output/libgl_plugin.so" ] || \
    die "staged image lacks the VLC GL plugin"
[ -f "$MOUNT/vlc/libvlc-nonroot.so" ] || die "staged image lacks the uid shim"
[ -f "$MOUNT/vlc/usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5" ] || \
    die "staged image lacks libQt5WaylandClient (QtWayland client subset)"
[ -f "$MOUNT/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-generic.so" ] || \
    die "staged image lacks the QtWayland QPA platform plugin"
AFTER_KIB=$(df -k --output=avail "$MOUNT" | tail -1 | tr -d ' ')
echo "Free space after:  $AFTER_KIB KiB."
umount "$MOUNT"
rmdir "$MOUNT"
MOUNT=
losetup -d "$LOOP"
LOOP=
trap - EXIT
rm -rf "$FLAT"
echo "Staged VLC runtime into ${IMAGE}:/vlc"
if [ "$NO_BACKUP" = 0 ]; then echo "Backup: $BACKUP"; fi
