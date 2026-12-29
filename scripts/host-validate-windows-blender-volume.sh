#!/usr/bin/env bash
# Host-only validation of the Windows Blender / Wine data volume.
#
# WARNING: run as root in the WSL builder. It mounts the image with a read-write
# loop device, starts Weston headless with the real /os-wayland-0 socket, and
# runs the volume's static launchers inside a private mount namespace where the
# volume is bind-mounted at /data. This is NOT an OS/QEMU result.
#
# For host validation only, the host's /usr/lib/x86_64-linux-gnu is bind-mounted
# over /data/wine-runtime/gl so the WSL host Mesa (llvmpipe, no /dev/dri) is
# used instead of the OS-only virgl Mesa bundle. The on-disk volume is not
# changed by that bind mount. Use --no-host-mesa to use the volume's own Mesa.
#
# The first launcher run creates the Wine prefix in the volume (host-prewarmed;
# it is not an OS result). The Blender launcher then reuses that prefix.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/host-validate-windows-blender-volume.sh \
  --image <windows-blender-data-gpt.img> \
  --log <log file> \
  [--launchers <dir with wine-gl-launcher.elf and wine-blender-launcher.elf>] \
  [--no-host-mesa] [--skip-gl] [--skip-blender] [--prepare-only]

--launchers updates the two launcher ELFs in the image and their manifest
hashes before testing. --prepare-only stops after the launcher update.
EOF
}

die() { echo "host-validate-windows-blender-volume: $*" >&2; exit 1; }

IMAGE=
LOG=
LAUNCHERS=
HOST_MESA=1
SKIP_GL=0
SKIP_BLENDER=0
PREPARE_ONLY=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --log) [ "$#" -ge 2 ] || die "missing --log"; LOG=$2; shift 2 ;;
        --launchers) [ "$#" -ge 2 ] || die "missing --launchers"; LAUNCHERS=$2; shift 2 ;;
        --no-host-mesa) HOST_MESA=0; shift ;;
        --skip-gl) SKIP_GL=1; shift ;;
        --skip-blender) SKIP_BLENDER=1; shift ;;
        --prepare-only) PREPARE_ONLY=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ "$(id -u)" = 0 ] || die "must run as root (loop mount)"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
[ -n "$LOG" ] || die "--log is required"
for tool in losetup mount umount weston timeout sha256sum sed find; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
if [ -n "$LAUNCHERS" ]; then
    [ -f "$LAUNCHERS/wine-gl-launcher.elf" ] || die "GL launcher missing in $LAUNCHERS"
    [ -f "$LAUNCHERS/wine-blender-launcher.elf" ] || die "Blender launcher missing in $LAUNCHERS"
fi

FILE_BYTES=$(stat -c %s "$IMAGE")
TOTAL_SECTORS=$(( FILE_BYTES / 512 ))
PART_SECTORS=$(( TOTAL_SECTORS - 2048 - 32 - 1 ))
PART_BYTES=$(( PART_SECTORS * 512 ))
[ "$PART_BYTES" -gt 0 ] || die "image is too small"

mkdir -p "$(dirname "$LOG")"
exec > >(tee "$LOG") 2>&1
echo "host Windows Blender volume validation start $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "image: $IMAGE ($FILE_BYTES bytes, partition ${PART_BYTES} bytes)"

MNT=$(mktemp -d /tmp/wblender-validate.XXXXXX)
LOOP=
WESTON_PID=
SOCKET_CREATED=0
cleanup() {
    [ -n "$WESTON_PID" ] && kill "$WESTON_PID" 2>/dev/null || true
    [ -n "$WESTON_PID" ] && wait "$WESTON_PID" 2>/dev/null || true
    [ "$SOCKET_CREATED" = 1 ] && rm -f /os-wayland-0
    [ -n "$LOOP" ] && umount "$MNT" 2>/dev/null || true
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
    rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT

LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
mount -t ext4 "$LOOP" "$MNT"

if [ -n "$LAUNCHERS" ]; then
    echo "--- updating launchers ---"
    cp "$LAUNCHERS/wine-gl-launcher.elf" "$MNT/tests/wine-gl-launcher.elf"
    cp "$LAUNCHERS/wine-blender-launcher.elf" "$MNT/tests/wine-blender-launcher.elf"
    chmod 0755 "$MNT/tests/"*.elf
    GL_SHA=$(sha256sum "$MNT/tests/wine-gl-launcher.elf" | awk '{print $1}')
    BL_SHA=$(sha256sum "$MNT/tests/wine-blender-launcher.elf" | awk '{print $1}')
    sed -i "s/^gl-launcher-sha256:.*/gl-launcher-sha256: $GL_SHA/" "$MNT/MANIFEST-WINDOWS-BLENDER.txt"
    sed -i "s/^blender-launcher-sha256:.*/blender-launcher-sha256: $BL_SHA/" "$MNT/MANIFEST-WINDOWS-BLENDER.txt"
    echo "installed launchers: GL=$GL_SHA BLENDER=$BL_SHA"
fi
if [ "$PREPARE_ONLY" = 1 ]; then
    sync
    echo "prepare-only complete"
    exit 0
fi

if [ -e /os-wayland-0 ]; then
    die "/os-wayland-0 already exists; refusing to replace it"
fi
XDG_RUNTIME_DIR=/ weston --backend=headless --socket=os-wayland-0 \
    --width=800 --height=600 --idle-time=0 --no-config > /tmp/wblender-weston.log 2>&1 &
WESTON_PID=$!
SOCKET_CREATED=1
for attempt in $(seq 1 30); do
    [ -S /os-wayland-0 ] && break
    sleep 0.2
done
if [ ! -S /os-wayland-0 ]; then
    echo "Weston did not create /os-wayland-0"
    tail -n 60 /tmp/wblender-weston.log
    exit 3
fi
echo "Weston /os-wayland-0 ready"

run_launcher() {
    local launcher=$1
    local label=$2
    local extra_env=$3
    echo "=== $label ==="
    set +e
    if [ "$HOST_MESA" = 1 ]; then
        env $extra_env unshare -m bash -c \
            'mount --bind "$1" /data && mount --bind /usr/lib/x86_64-linux-gnu /data/wine-runtime/gl && exec /data/tests/$2' \
            _ "$MNT" "$launcher"
    else
        env $extra_env unshare -m bash -c \
            'mount --bind "$1" /data && exec /data/tests/$2' _ "$MNT" "$launcher"
    fi
    local status=$?
    set -e
    echo "=== $label exit status $status ==="
    return $status
}

GL_STATUS=0
BL_STATUS=0
if [ "$SKIP_GL" = 0 ]; then
    HOST_ENV="WINE_HOST_TEST_NO_MESA_OVERRIDE=1"
    run_launcher wine-gl-launcher.elf "GL launcher" "$HOST_ENV" || GL_STATUS=$?
fi
if [ "$SKIP_BLENDER" = 0 ]; then
    HOST_ENV="WINE_HOST_TEST_NO_MESA_OVERRIDE=1"
    run_launcher wine-blender-launcher.elf "Blender launcher" "$HOST_ENV" || BL_STATUS=$?
fi

echo "host validation result: GL_STATUS=$GL_STATUS BL_STATUS=$BL_STATUS"
if [ "$SKIP_GL" = 0 ] && [ "$GL_STATUS" -ne 0 ]; then
    exit 1
fi
if [ "$SKIP_BLENDER" = 0 ] && [ "$BL_STATUS" -ne 0 ]; then
    exit 1
fi
echo "host Windows Blender volume validation done $(date -u +%Y-%m-%dT%H:%M:%SZ)"
