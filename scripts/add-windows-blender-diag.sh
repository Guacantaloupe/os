#!/usr/bin/env bash
# Add the diagnostic Wine GL launcher, WINEDEBUG profiles and clean prefix
# directory to an existing Windows Blender data volume.
#
# Host-side only; no QEMU. The image must not be attached to a loop device or
# used by a running QEMU. Existing normal launchers and the two Wine prefixes
# are left intact. The clean prefix is created only if it does not exist.

set -euo pipefail

IMAGE=/root/windows-blender-data-gpt.img
DIAG_LAUNCHER=
PROFILES_DIR=
ACTIVE_PROFILE=prewarmed-loader

usage() {
    cat <<'EOF'
Usage: scripts/add-windows-blender-diag.sh \
  --image <windows-blender-data-gpt.img> \
  --diag-launcher <wine-gl-launcher-diag.elf> \
  --profiles-dir <config> \
  [--active-profile prewarmed-loader]
EOF
}

die() { echo "add-windows-blender-diag: $*" >&2; exit 1; }
while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --diag-launcher) [ "$#" -ge 2 ] || die "missing --diag-launcher"; DIAG_LAUNCHER=$2; shift 2 ;;
        --profiles-dir) [ "$#" -ge 2 ] || die "missing --profiles-dir"; PROFILES_DIR=$2; shift 2 ;;
        --active-profile) [ "$#" -ge 2 ] || die "missing --active-profile"; ACTIVE_PROFILE=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ "$(id -u)" = 0 ] || die "must run as root (loop mount)"
[ -n "$DIAG_LAUNCHER" ] || die "--diag-launcher is required"
[ -n "$PROFILES_DIR" ] || die "--profiles-dir is required"
[ -f "$DIAG_LAUNCHER" ] || die "diagnostic launcher not found: $DIAG_LAUNCHER"
[ -d "$PROFILES_DIR" ] || die "profiles directory not found: $PROFILES_DIR"
[ -f "$PROFILES_DIR/wine-gl-diag-$ACTIVE_PROFILE.conf" ] || \
    die "active profile not found: $ACTIVE_PROFILE"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
    die "image is currently attached to a loop device: $IMAGE"
fi
if pgrep -af 'qemu-system' 2>/dev/null | grep -F "$IMAGE" >/dev/null; then
    die "a QEMU process appears to be using $IMAGE; refusing to modify it"
fi

FILE_BYTES=$(stat -c %s "$IMAGE")
TOTAL_SECTORS=$(( FILE_BYTES / 512 ))
PART_SECTORS=$(( TOTAL_SECTORS - 2048 - 32 - 1 ))
PART_BYTES=$(( PART_SECTORS * 512 ))
[ "$PART_BYTES" -gt 0 ] || die "bad image geometry"

MNT=$(mktemp -d /tmp/wblender-diag-add.XXXXXX)
LOOP=
cleanup() {
    [ -n "$LOOP" ] && umount "$MNT" 2>/dev/null || true
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
    rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT
LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
mount -t ext4 "$LOOP" "$MNT"

mkdir -p "$MNT/tests" "$MNT/users/w3/wineprefixes/wblender-clean"
chmod 0755 "$MNT/tests"
chmod 0700 "$MNT/users/w3/wineprefixes/wblender-clean"
cp "$DIAG_LAUNCHER" "$MNT/tests/wine-gl-launcher-diag.elf"
chmod 0755 "$MNT/tests/wine-gl-launcher-diag.elf"
for profile in "$PROFILES_DIR"/wine-gl-diag-*.conf; do
    [ -f "$profile" ] || continue
    cp "$profile" "$MNT/tests/"
    chmod 0644 "$MNT/tests/$(basename "$profile")"
done
cp "$PROFILES_DIR/wine-gl-diag-$ACTIVE_PROFILE.conf" "$MNT/tests/wine-gl-diag.conf"
chmod 0644 "$MNT/tests/wine-gl-diag.conf"

MANIFEST="$MNT/MANIFEST-WINDOWS-BLENDER.txt"
grep -v -E '^(diag-|clean-prefix:)' "$MANIFEST" > "$MANIFEST.tmp" || true
DIAG_SHA=$(sha256sum "$MNT/tests/wine-gl-launcher-diag.elf" | awk '{print $1}')
{
    cat "$MANIFEST.tmp"
    echo "diag-launcher: /data/tests/wine-gl-launcher-diag.elf sha256=$DIAG_SHA"
    echo "diag-config-active: $ACTIVE_PROFILE"
    echo "diag-profiles: $(cd "$PROFILES_DIR" && ls wine-gl-diag-*.conf | sed 's/^wine-gl-diag-//; s/\.conf$//' | tr '\n' ',' )"
    echo "clean-prefix: /data/users/w3/wineprefixes/wblender-clean (empty)"
} > "$MANIFEST"
rm -f "$MANIFEST.tmp"
sync
echo "staged diagnostic launcher sha256=$DIAG_SHA active=$ACTIVE_PROFILE"
