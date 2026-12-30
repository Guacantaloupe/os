#!/usr/bin/env bash
# StageOnly installer for the Windows Blender XKB data and GUI probe.
#
# This mounts the separate /root/windows-blender-data-gpt.img read-write and
# must only be run when no QEMU is using that image. It is NOT run by the
# current StageOnly preparation. The XKB payload and probe are host-side staged
# under build/windows-blender-xkb-stage and build/windows-blender-tests-stage.
#
#   --apply     install /data/system/X11/xkb and /data/tests/blender_bg_probe.py
#               plus /data/tests/blender_gui_probe.py
#   --rollback  restore the pre-install XKB tree/probes (or remove installed ones)
#   --check     read-only: report whether the staged and installed files exist
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
IMAGE=${IMAGE:-/root/windows-blender-data-gpt.img}
PAYLOAD="$ROOT/build/windows-blender-xkb-stage/system/X11/xkb"
BG_PROBE="$ROOT/build/windows-blender-tests-stage/blender_bg_probe.py"
GUI_PROBE="$ROOT/build/windows-blender-tests-stage/blender_gui_probe.py"
MODE=${1:---check}

[ "$(id -u)" = 0 ] || { echo "must run as root" >&2; exit 1; }
[ -d "$PAYLOAD" ] || { echo "missing staged XKB payload: $PAYLOAD" >&2; exit 1; }
[ -f "$BG_PROBE" ] || { echo "missing staged BG probe: $BG_PROBE" >&2; exit 1; }
[ -f "$GUI_PROBE" ] || { echo "missing staged GUI probe: $GUI_PROBE" >&2; exit 1; }
[ -f "$IMAGE" ] || { echo "image not found: $IMAGE" >&2; exit 1; }
if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
    echo "image already attached: $IMAGE" >&2
    exit 1
fi
if pgrep -af 'qemu-system' 2>/dev/null | grep -F "$IMAGE" >/dev/null; then
    echo "QEMU is using $IMAGE; refusing" >&2
    exit 1
fi

FILE_BYTES=$(stat -c %s "$IMAGE")
TOTAL_SECTORS=$(( FILE_BYTES / 512 ))
PART_SECTORS=$(( TOTAL_SECTORS - 2048 - 32 - 1 ))
PART_BYTES=$(( PART_SECTORS * 512 ))
MNT=$(mktemp -d /tmp/wblender-xkb.XXXXXX)
LOOP=
cleanup() {
    [ -n "$LOOP" ] && umount "$MNT" 2>/dev/null || true
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
    rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT
if [ "$MODE" = "--check" ]; then
    LOOP=$(losetup -f --show -r -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
    mount -t ext4 -o ro "$LOOP" "$MNT"
else
    LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
    mount -t ext4 "$LOOP" "$MNT"
fi

XKB="$MNT/system/X11/xkb"
BACKUP="$MNT/system/X11/xkb.bak"
MARKER="$MNT/system/X11/xkb.stageonly-installed"
PROBES_MARKER="$MNT/tests/.blender-probes.stageonly-installed"
if [ "$MODE" = "--check" ]; then
    echo "staged_xkb=$PAYLOAD"
    [ -d "$XKB" ] && echo "installed_xkb=yes" || echo "installed_xkb=no"
    [ -d "$BACKUP" ] && echo "backup_xkb=yes" || echo "backup_xkb=no"
    [ -f "$MNT/tests/blender_bg_probe.py" ] && echo "installed_bg_probe=yes" || echo "installed_bg_probe=no"
    [ -f "$MNT/tests/blender_gui_probe.py" ] && echo "installed_gui_probe=yes" || echo "installed_gui_probe=no"
    [ -e "$MNT/tests/blender_bg_probe.py.stageonly-bak" ] && echo "backup_bg_probe=yes" || echo "backup_bg_probe=no"
    [ -e "$MNT/tests/blender_gui_probe.py.stageonly-bak" ] && echo "backup_gui_probe=yes" || echo "backup_gui_probe=no"
    exit 0
fi
if [ "$MODE" = "--apply" ]; then
    if [ -d "$XKB" ] && [ ! -e "$BACKUP" ]; then
        cp -a "$XKB" "$BACKUP"
    fi
    rm -rf "$XKB"
    mkdir -p "$(dirname "$XKB")"
    cp -a "$PAYLOAD" "$XKB"
    : > "$MARKER"
    mkdir -p "$MNT/tests"
    for pair in "$BG_PROBE:$MNT/tests/blender_bg_probe.py" "$GUI_PROBE:$MNT/tests/blender_gui_probe.py"; do
        src=${pair%%:*}
        dest=${pair#*:}
        if [ -f "$dest" ] && [ ! -e "$dest.stageonly-bak" ]; then
            cp -p "$dest" "$dest.stageonly-bak"
        fi
        cp "$src" "$dest"
    done
    : > "$PROBES_MARKER"
    sync
    echo "installed XKB: $(find "$XKB" -type f | wc -l) files"
    sha256sum "$XKB/rules/evdev" "$MNT/tests/blender_bg_probe.py" "$MNT/tests/blender_gui_probe.py"
    exit 0
fi
if [ "$MODE" = "--rollback" ]; then
    if [ -d "$BACKUP" ]; then
        rm -rf "$XKB"
        mv "$BACKUP" "$XKB"
        echo "restored XKB backup"
    elif [ -e "$MARKER" ]; then
        rm -rf "$XKB"
        echo "removed installed XKB (no previous XKB existed)"
    else
        echo "no XKB backup/marker to roll back"
    fi
    rm -f "$MARKER"
    for dest in "$MNT/tests/blender_bg_probe.py" "$MNT/tests/blender_gui_probe.py"; do
        if [ -e "$dest.stageonly-bak" ]; then
            mv "$dest.stageonly-bak" "$dest"
            echo "restored $dest"
        elif [ -e "$PROBES_MARKER" ]; then
            rm -f "$dest"
            echo "removed $dest (no previous probe existed)"
        fi
    done
    rm -f "$PROBES_MARKER"
    sync
    exit 0
fi
echo "usage: $0 --apply|--rollback|--check" >&2
exit 2
