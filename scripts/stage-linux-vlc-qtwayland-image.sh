#!/usr/bin/env bash
# Add the Qt5 Wayland client subset to an existing VLC runtime at /vlc on an
# OS GPT data image.  This is an overlay for images that already have the
# headless VLC runtime; it does not replace the VLC tree or touch /blender.
#
# This script mounts the image.  Do not run it while QEMU or any other process
# owns the image.  The host runtime must already contain qtwayland5 and
# libqt5waylandclient5 (assembled by scripts/fetch-linux-vlc-runtime.sh).
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-vlc-qtwayland-image.sh \
  --image /root/blender-data-gpt.img \
  --runtime /root/vlc-3.0.20/runtime \
  [--offset 1048576] [--backup PATH] [--no-backup] [--dry-run]

--dry-run builds and checks the overlay file list without mounting or writing
the image.  It is safe while the image is in use.
EOF
}

die() { echo "stage-linux-vlc-qtwayland-image: $*" >&2; exit 1; }

IMAGE=
RUNTIME=
OFFSET=1048576
BACKUP=
NO_BACKUP=0
DRY_RUN=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --runtime) [ "$#" -ge 2 ] || die "missing --runtime"; RUNTIME=$2; shift 2 ;;
        --offset) [ "$#" -ge 2 ] || die "missing --offset"; OFFSET=$2; shift 2 ;;
        --backup) [ "$#" -ge 2 ] || die "missing --backup"; BACKUP=$2; shift 2 ;;
        --no-backup) NO_BACKUP=1; shift ;;
        --dry-run) DRY_RUN=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$IMAGE" ] || die "--image is required"
[ -n "$RUNTIME" ] || die "--runtime is required"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
[ -d "$RUNTIME" ] || die "runtime directory not found: $RUNTIME"
[ "$(id -u)" = 0 ] || die "must run as root"
for f in \
    usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5.15.13 \
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-generic.so \
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-egl.so \
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libxdg-shell.so; do
    [ -e "$RUNTIME/$f" ] || die "runtime lacks QtWayland file: $f"
done
for tool in losetup mount umount find cp df awk sync mktemp grep rmdir readlink \
            tr tail wc id mkdir sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done

if [ "$DRY_RUN" = 0 ]; then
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
fi

RELATIVE_FILES=(
    usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5.15.13
    usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5.15
    usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-generic.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-egl.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-decoration-client/libbradient.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-graphics-integration-client/libdrm-egl-server.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-graphics-integration-client/libshm-emulation-server.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libfullscreen-shell-v1.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libivi-shell.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libwl-shell.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libxdg-shell-v5.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libxdg-shell-v6.so
    usr/lib/x86_64-linux-gnu/qt5/plugins/wayland-shell-integration/libxdg-shell.so
)

FLAT=$(mktemp -d /tmp/vlc-qtwayland-flat.XXXXXX)
cleanup() {
    [ -n "${MOUNT:-}" ] && umount "$MOUNT" 2>/dev/null || true
    [ -n "${LOOP:-}" ] && losetup -d "$LOOP" 2>/dev/null || true
    [ -n "${MOUNT:-}" ] && rmdir "$MOUNT" 2>/dev/null || true
    rm -rf "$FLAT" 2>/dev/null || true
}
trap cleanup EXIT

for rel in "${RELATIVE_FILES[@]}"; do
    [ -e "$RUNTIME/$rel" ] || die "runtime lacks overlay file: $rel"
    mkdir -p "$FLAT/$(dirname "$rel")"
    # The OS data filesystem is file/directory-only; materialize symlinks.
    cp -L --preserve=mode,ownership,timestamps "$RUNTIME/$rel" "$FLAT/$rel"
done
[ "$(find "$FLAT" -type l | wc -l)" = 0 ] || die "overlay contains symlinks"

if [ "$DRY_RUN" = 1 ]; then
    echo "Dry run: no image was mounted or modified."
    echo "Overlay files:"
    (cd "$FLAT" && find . -type f -printf '  %p %s bytes\n' | sort)
    echo "Overlay total bytes: $(cd "$FLAT" && find . -type f -printf '%s\n' | awk '{ s += $1 } END { print s + 0 }')"
    echo "Overlay manifest SHA-256:"
    (cd "$FLAT" && find . -type f -print0 | sort -z | xargs -0 sha256sum)
    exit 0
fi

if [ "$NO_BACKUP" = 0 ]; then
    if [ -z "$BACKUP" ]; then
        case "$IMAGE" in
            *.img) BACKUP="${IMAGE%.img}-pre-qtwayland.img" ;;
            *) BACKUP="$IMAGE.pre-qtwayland" ;;
        esac
    fi
    [ ! -e "$BACKUP" ] || die "backup already exists: $BACKUP"
    echo "Backing up $IMAGE to $BACKUP ..."
    cp --sparse=always --reflink=auto "$IMAGE" "$BACKUP"
    [ -f "$BACKUP" ] || die "backup was not created: $BACKUP"
else
    echo "Skipping image backup (--no-backup)."
fi

ISO=$(mktemp -d /tmp/vlc-qtwayland-mount.XXXXXX)
MOUNT=$ISO
LOOP=$(losetup -f --show -o "$OFFSET" "$IMAGE")
mount -t ext4 "$LOOP" "$MOUNT"
[ -d "$MOUNT/blender" ] || die "mounted filesystem is not the OS data image (no /blender)"
[ -d "$MOUNT/vlc" ] || die "image has no /vlc tree; run stage-linux-vlc-image.sh first"
[ -f "$MOUNT/vlc/usr/bin/vlc" ] || die "image /vlc is not the headless VLC runtime"
[ -f "$MOUNT/vlc/usr/lib/x86_64-linux-gnu/vlc/plugins/gui/libqt_plugin.so" ] || \
    die "image /vlc lacks the VLC Qt GUI plugin"

cp -a "$FLAT/." "$MOUNT/vlc/"
sync
for rel in "${RELATIVE_FILES[@]}"; do
    [ -f "$MOUNT/vlc/$rel" ] || die "staged image lacks $rel"
done
umount "$MOUNT"
rmdir "$MOUNT"
MOUNT=
losetup -d "$LOOP"
LOOP=
trap - EXIT
rm -rf "$FLAT"

echo "Staged QtWayland client subset into ${IMAGE}:/vlc"
echo "Added files:"
printf '  %s\n' "${RELATIVE_FILES[@]}"
if [ "$NO_BACKUP" = 0 ]; then echo "Backup: $BACKUP"; fi
