#!/usr/bin/env bash
# Repeatable staging of the Krita A2 software-rendering config.
#
# The GUI Krita launcher also enforces the same policy at every launch with a
# one-time <file>.os-raster-backup; this host path is for new/restarted data
# images and keeps a full host-side backup with exact metadata.
#
# Usage:
#   scripts/stage-linux-krita-raster-config.sh apply [--image PATH]
#   scripts/stage-linux-krita-raster-config.sh inspect [--image PATH]
#   scripts/stage-linux-krita-raster-config.sh restore [BACKUP_DIR] [--image PATH]
#
# Refuses while the image is attached to a loop device, mounted, or used by
# QEMU.  Never changes VLC or the Krita runtime.
set -euo pipefail

die() { echo "stage-linux-krita-raster-config: $*" >&2; exit 1; }
usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-krita-raster-config.sh <apply|inspect|restore> \
  [BACKUP_DIR] [--image PATH] [--offset BYTES] [--backup-dir PATH]
EOF
}

ROOT=$(cd "$(dirname "$0")/.." && pwd)
MODE=
IMAGE=${KRITA_DATA_IMAGE:-/root/blender-data-gpt.img}
OFFSET=1048576
RESTORE_BACKUP=
BACKUP_DIR=

while [ "$#" -gt 0 ]; do
    case "$1" in
        apply|stage|inspect|restore)
            [ -z "$MODE" ] || die "mode specified twice"
            MODE=$1; shift ;;
        --image) [ "$#" -ge 2 ] || die "missing --image value"; IMAGE=$2; shift 2 ;;
        --offset) [ "$#" -ge 2 ] || die "missing --offset value"; OFFSET=$2; shift 2 ;;
        --backup-dir) [ "$#" -ge 2 ] || die "missing --backup-dir value"; BACKUP_DIR=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        -*) die "unknown option: $1" ;;
        *)
            [ -z "$RESTORE_BACKUP" ] || die "unexpected argument: $1"
            RESTORE_BACKUP=$1; shift ;;
    esac
done
[ -n "$MODE" ] || { usage; exit 2; }
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
[ "$(id -u)" = 0 ] || die "must run as root"
for tool in losetup mount umount find cp python3 sha256sum awk grep mktemp rmdir \
            date pgrep sync; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
    die "image is attached to a loop device; refusing: $IMAGE"
fi
if grep -qF "$IMAGE" /proc/mounts 2>/dev/null; then
    die "image path appears in /proc/mounts; refusing: $IMAGE"
fi
if pgrep -af qemu-system-x86_64 2>/dev/null | grep -qF "file=$IMAGE"; then
    die "a QEMU using this image is running; refusing: $IMAGE"
fi

MOUNT=$(mktemp -d /tmp/krita-raster-config.XXXXXX)
LOOP=
cleanup() {
    [ -n "${LOOP:-}" ] && { sync; umount "$MOUNT" 2>/dev/null || true; losetup -d "$LOOP" 2>/dev/null || true; }
    rmdir "$MOUNT" 2>/dev/null || true
}
trap cleanup EXIT
LOOP=$(losetup -f --show -o "$OFFSET" "$IMAGE")
if [ "$MODE" = inspect ]; then
    mount -t ext4 -o ro "$LOOP" "$MOUNT"
else
    mount -t ext4 "$LOOP" "$MOUNT"
fi

CONFIG="$MOUNT/users/krita/config"
VLC_BIN="$MOUNT/vlc/usr/bin/vlc"
VLC_LIB="$MOUNT/vlc/libvlc-nonroot.so"
PROBE="$MOUNT/krita/probes/sitecustomize.py"
hash_optional() {
    if [ -f "$1" ]; then
        sha256sum "$1" | awk '{print $1}'
    else
        printf 'absent\n'
    fi
}
BEFORE_VLC=$(hash_optional "$VLC_BIN")
BEFORE_LIB=$(hash_optional "$VLC_LIB")
BEFORE_PROBE=$(hash_optional "$PROBE")

if [ ! -d "$CONFIG" ]; then
    if [ "$MODE" = apply ] || [ "$MODE" = stage ]; then
        echo "no Krita config directory at /users/krita/config; the GUI launcher will ensure it on first launch"
        exit 0
    fi
    die "missing Krita config directory at /users/krita/config"
fi

TOOL="$ROOT/scripts/stage-linux-krita-raster-config.py"
if [ "$MODE" = apply ] || [ "$MODE" = stage ]; then
    if [ -n "$BACKUP_DIR" ]; then
        BACKUP=$BACKUP_DIR
    elif [ -n "${KRITA_RASTER_BACKUP_DIR:-}" ]; then
        BACKUP=$KRITA_RASTER_BACKUP_DIR
    else
        BACKUP="$ROOT/build/krita-raster-config-backup-$(date +%Y%m%d-%H%M%S)"
    fi
    python3 "$TOOL" apply "$CONFIG" "$BACKUP"
    if [ -d "$BACKUP" ]; then
        printf '%s\n' "$BACKUP" > "$ROOT/build/krita-raster-config.latest"
        echo "backup: $BACKUP"
    fi
elif [ "$MODE" = inspect ]; then
    python3 "$TOOL" inspect "$CONFIG"
else
    if [ -n "$RESTORE_BACKUP" ]; then
        BACKUP=$RESTORE_BACKUP
    elif [ -n "$BACKUP_DIR" ]; then
        BACKUP=$BACKUP_DIR
    else
        [ -f "$ROOT/build/krita-raster-config.latest" ] || \
            die "no backup pointer and no BACKUP_DIR"
        BACKUP=$(cat "$ROOT/build/krita-raster-config.latest")
    fi
    python3 "$TOOL" restore "$CONFIG" "$BACKUP"
fi

AFTER_VLC=$(hash_optional "$VLC_BIN")
AFTER_LIB=$(hash_optional "$VLC_LIB")
AFTER_PROBE=$(hash_optional "$PROBE")
if [ "$BEFORE_VLC" != "$AFTER_VLC" ] || [ "$BEFORE_LIB" != "$AFTER_LIB" ] || \
   [ "$BEFORE_PROBE" != "$AFTER_PROBE" ]; then
    die "VLC or probe hash changed during $MODE"
fi
echo "VLC runtime and probe hashes unchanged"
