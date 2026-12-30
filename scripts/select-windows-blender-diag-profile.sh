#!/usr/bin/env bash
# Select or verify the active Wine diagnostic profile in the Windows Blender
# data volume.
#
# Run as root in the WSL builder. This only touches the separate
# /root/windows-blender-data-gpt.img. --list and --check mount it read-only;
# --profile mounts it read-write and copies one profile to
# /data/tests/wine-gl-diag.conf. It does not start QEMU. The profiles differ in
# PREFIX (host-prewarmed vs clean), WINEDEBUG channels and WINEDLLOVERRIDES.

set -euo pipefail

IMAGE=/root/windows-blender-data-gpt.img
PROFILE=
LIST=0
CHECK=0

usage() {
    cat <<'EOF'
Usage: scripts/select-windows-blender-diag-profile.sh \
  --image <windows-blender-data-gpt.img> \
  (--profile <name> | --list | --check [--profile <name>])

Profiles are /data/tests/wine-gl-diag-<name>.conf inside the volume and
config/wine-gl-diag-<name>.conf in the repository. Selecting a profile copies
it to /data/tests/wine-gl-diag.conf and updates the informational
diag-config-active line in MANIFEST-WINDOWS-BLENDER.txt. --check verifies the
active config against a named profile (or verifies the manifest against the
active config) without writing anything. To roll back, select the previous
profile (e.g. prewarmed-no-menubuilder-trace); all profile files remain.
EOF
}

die() { echo "select-windows-blender-diag-profile: $*" >&2; exit 1; }
while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --profile) [ "$#" -ge 2 ] || die "missing --profile"; PROFILE=$2; shift 2 ;;
        --list) LIST=1; shift ;;
        --check) CHECK=1; shift ;;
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

if [ "$LIST" = 1 ] || [ "$CHECK" = 1 ]; then
    LOOP=$(losetup -f --show -r -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
    mount -t ext4 -o ro "$LOOP" "$MNT"
else
    LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
    mount -t ext4 "$LOOP" "$MNT"
fi

ACTIVE="$MNT/tests/wine-gl-diag.conf"
MANIFEST="$MNT/MANIFEST-WINDOWS-BLENDER.txt"

if [ "$LIST" = 1 ]; then
    echo "Available profiles in $IMAGE:"
    echo "active profile: $(sed -n 's/^LABEL=//p' "$ACTIVE" 2>/dev/null | head -1)"
    echo "manifest active: $(sed -n 's/^diag-config-active: //p' "$MANIFEST" 2>/dev/null | head -1)"
    for profile in "$MNT"/tests/wine-gl-diag-*.conf; do
        [ -f "$profile" ] || continue
        echo "--- $(basename "$profile" .conf | sed 's/^wine-gl-diag-//')"
        cat "$profile"
    done
    exit 0
fi

if [ "$CHECK" = 1 ]; then
    [ -f "$ACTIVE" ] || die "active config missing: /data/tests/wine-gl-diag.conf"
    active_label=$(sed -n 's/^LABEL=//p' "$ACTIVE" | head -1)
    manifest_label=$(sed -n 's/^diag-config-active: //p' "$MANIFEST" 2>/dev/null | head -1)
    active_sha=$(sha256sum "$ACTIVE" | awk '{print $1}')
    echo "active-label: $active_label"
    echo "active-sha256: $active_sha"
    echo "manifest-active: $manifest_label"
    status=0
    if [ -n "$PROFILE" ]; then
        source_file="$MNT/tests/wine-gl-diag-$PROFILE.conf"
        [ -f "$source_file" ] || die "profile not found: $PROFILE"
        if cmp -s "$source_file" "$ACTIVE"; then
            echo "profile-match: $PROFILE=yes"
        else
            echo "profile-match: $PROFILE=no"
            status=1
        fi
        if [ "$manifest_label" != "$PROFILE" ]; then
            echo "manifest-match: no (expected $PROFILE)"
            status=1
        else
            echo "manifest-match: yes"
        fi
    else
        if [ -n "$active_label" ] && [ "$manifest_label" = "$active_label" ]; then
            echo "manifest-match: yes"
        else
            echo "manifest-match: no (manifest=$manifest_label active=$active_label)"
            status=1
        fi
    fi
    exit "$status"
fi

[ -n "$PROFILE" ] || die "--profile, --list or --check is required"
source_file="$MNT/tests/wine-gl-diag-$PROFILE.conf"
[ -f "$source_file" ] || die "profile not found: $PROFILE"
cp "$source_file" "$ACTIVE"
if [ -f "$MANIFEST" ]; then
    tmp="$MANIFEST.tmp.$$"
    grep -v '^diag-config-active:' "$MANIFEST" > "$tmp" || true
    printf 'diag-config-active: %s\n' "$PROFILE" >> "$tmp"
    mv "$tmp" "$MANIFEST"
fi
sync
echo "selected profile: $PROFILE"
cat "$ACTIVE"
