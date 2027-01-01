#!/usr/bin/env bash
# Stage the audited Windows installers into the separate Windows Blender data
# volume at /data/winapps/installers. Host-only; no QEMU is started.
#
# Usage: scripts/stage-windows-winapps-installers.sh [--stage|--check|--rollback]
# Default: --stage. The source is /mnt/c/Users/scree/Downloads; the image must
# not be attached to a loop device or used by QEMU.
set -euo pipefail

MODE=${1:---stage}
IMAGE=${IMAGE:-/root/windows-blender-data-gpt.img}
SRC=${SRC:-/mnt/c/Users/scree/Downloads}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MATRIX="$ROOT/build/winapps-audit/winapps-compatibility-matrix.md"

FILES=(
  "ChromeSetup (1).exe"
  "KimiCode-win-x64 (1).exe"
  "r0_arena_setup_v3.1.39.exe"
  "ChatGPT Installer (1).exe"
  "deepseek-harness-0.4.0-rc.2-win-x64.exe"
  "7z2607-x64.exe"
  "Spotify - Music and Podcasts Installer.exe"
  "ZoomInstallerFull.exe"
  "VSCodeUserSetup-x64-1.151.1.exe"
  "install.exe"
  "CheatEngine77 (1).exe"
)

[ "$(id -u)" = 0 ] || { echo "must run as root" >&2; exit 1; }
[ -f "$IMAGE" ] || { echo "image not found: $IMAGE" >&2; exit 1; }
[ -f "$MATRIX" ] || { echo "missing matrix: $MATRIX" >&2; exit 1; }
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
MNT=$(mktemp -d /tmp/wblender-winapps.XXXXXX)
LOOP=
cleanup() {
  [ -n "$LOOP" ] && umount "$MNT" 2>/dev/null || true
  [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
  rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT
if [ "$MODE" = "--check" ] || [ "$MODE" = "--rollback" ]; then
  LOOP=$(losetup -f --show -r -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
  mount -t ext4 -o ro "$LOOP" "$MNT"
else
  LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
  mount -t ext4 "$LOOP" "$MNT"
fi

BASE="$MNT/winapps"
DEST="$BASE/installers"
BACKUP="$BASE/installers.bak"
MARKER="$BASE/installers.stageonly-installed"

if [ "$MODE" = "--check" ]; then
  echo "installed=$([ -d "$DEST" ] && echo yes || echo no)"
  echo "backup=$([ -d "$BACKUP" ] && echo yes || echo no)"
  echo "marker=$([ -e "$MARKER" ] && echo yes || echo no)"
  if [ -d "$DEST" ]; then
    for name in "${FILES[@]}"; do
      if [ -f "$DEST/$name" ]; then
        printf '%s  %s\n' "$(sha256sum "$DEST/$name" | awk '{print $1}')" "$name"
      else
        printf 'MISSING  %s\n' "$name"
      fi
    done
  fi
  exit 0
fi

if [ "$MODE" = "--rollback" ]; then
  if [ -d "$BACKUP" ]; then
    rm -rf "$DEST"
    mv "$BACKUP" "$DEST"
    echo "restored previous /data/winapps/installers"
  elif [ -e "$MARKER" ]; then
    rm -rf "$DEST"
    echo "removed staged /data/winapps/installers (no previous directory)"
  else
    echo "no winapps installer backup/marker to roll back"
  fi
  rm -f "$MARKER"
  sync
  exit 0
fi

if [ "$MODE" != "--stage" ]; then
  echo "usage: $0 [--stage|--check|--rollback]" >&2
  exit 2
fi

if [ -d "$DEST" ] && [ ! -e "$BACKUP" ]; then
  mv "$DEST" "$BACKUP"
elif [ -d "$DEST" ] && [ -e "$BACKUP" ]; then
  echo "both $DEST and $BACKUP exist; refusing to overwrite" >&2
  exit 1
fi
mkdir -p "$DEST"
for name in "${FILES[@]}"; do
  [ -f "$SRC/$name" ] || { echo "missing source: $SRC/$name" >&2; exit 1; }
  cp -- "$SRC/$name" "$DEST/$name"
done
cp -- "$MATRIX" "$DEST/README.md"
( cd "$DEST" && sha256sum "${FILES[@]}" > SHA256SUMS )
{
  echo "Windows app installer staging (host-only)"
  echo "source: $SRC"
  echo "matrix: winapps-compatibility-matrix.md"
  echo "count: ${#FILES[@]}"
  echo "note: 7z2607-x64.exe is NotSigned by vendor; its SHA-256 matches the official ip7z/7zip 26.07 release."
  echo "installers:"
  ( cd "$DEST" && sha256sum "${FILES[@]}" )
} > "$DEST/MANIFEST-WINAPPS.txt"
: > "$MARKER"
sync
echo "staged ${#FILES[@]} installers in /data/winapps/installers"
echo "manifest: /data/winapps/installers/MANIFEST-WINAPPS.txt"
