#!/usr/bin/env bash
# Select the active Wine diagnostic profile in the Windows Blender data volume.
#
# Run as root in the WSL builder. This only mounts the separate
# /root/windows-blender-data-gpt.img read-write, copies one profile to
# /data/tests/wine-gl-diag.conf and unmounts. It does not start QEMU. The
# profiles differ in PREFIX (host-prewarmed vs clean) and WINEDEBUG channels.

set -euo pipefail

IMAGE=/root/windows-blender-data-gpt.img
PROFILE=
LIST=0

usage() {
    cat <<'EOF'
Usage: scripts/select-windows-blender-diag-profile.sh \
  --image <windows-blender-data-gpt.img> \
  (--profile <name> | --list)

Profiles are /data/tests/wine-gl-diag-<name>.conf inside the volume and
config/wine-gl-diag-<name>.conf in the repository. The selected file is copied
to /data/tests/wine-gl-diag.conf. Existing host-prewarmed and clean prefixes
are not modified.
EOF
}

die() { echo "select-windows-blender-diag-profile: $*" >&2; exit 1; }
while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --profile) [ "$#" -ge 2 ] || die "missing --profile"; PROFILE=$2; shift 2 ;;
        --list) LIST=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ "$(id -u)" = 0 ] || die "must run as root (loop mount)"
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

MNT=$(mktemp -d /tmp/wblender-diag-select.XXXXXX)
LOOP=
cleanup() {
    [ -n "$LOOP" ] && umount "$MNT" 2>/dev/null || true
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
    rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT
LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
mount -t ext4 "$LOOP" "$MNT"

if [ "$LIST" = 1 ]; then
    echo "Available profiles in $IMAGE:"
    for profile in "$MNT"/tests/wine-gl-diag-*.conf; do
        [ -f "$profile" ] || continue
        echo "--- $(basename "$profile" .conf | sed 's/^wine-gl-diag-//')"
        cat "$profile"
    done
    exit 0
fi

[ -n "$PROFILE" ] || die "--profile or --list is required"
source_file="$MNT/tests/wine-gl-diag-$PROFILE.conf"
[ -f "$source_file" ] || die "profile not found: $PROFILE"
cp "$source_file" "$MNT/tests/wine-gl-diag.conf"
sync
echo "selected profile: $PROFILE"
cat "$MNT/tests/wine-gl-diag.conf"
