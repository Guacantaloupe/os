#!/usr/bin/env bash
# Stage the verified official 7-Zip 26.07 x64 MSI into the Windows data volume.
# Host-only; never start QEMU. This script must not be run while QEMU uses the
# image. The MSI is the official fallback for the SFX ShellLink/COM stall.
set -euo pipefail

MODE=${1:---stage}
IMAGE=${IMAGE:-/root/windows-blender-data-gpt.img}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${MSI_SRC:-$ROOT/build/winapps-audit/7z2607-x64.msi}
EXPECTED=0b3eed0aafd44d1a22052d84f487ab563fc05ba46260c3181436f2b9f4c3b82b

[ "$(id -u)" = 0 ] || { echo "must run as root" >&2; exit 1; }
[ -f "$IMAGE" ] || { echo "image not found: $IMAGE" >&2; exit 1; }
if losetup -j "$IMAGE" 2>/dev/null | grep -q .; then
  echo "image already attached: $IMAGE" >&2
  exit 1
fi
if pgrep -af 'qemu-system' 2>/dev/null | grep -F "$IMAGE" >/dev/null; then
  echo "QEMU is using $IMAGE; refusing" >&2
  exit 1
fi
if [ "$MODE" = "--stage" ]; then
  [ -f "$SRC" ] || { echo "missing MSI: $SRC" >&2; exit 1; }
  GOT=$(sha256sum "$SRC" | awk '{print $1}')
  [ "$GOT" = "$EXPECTED" ] || { echo "MSI SHA-256 mismatch: $GOT" >&2; exit 1; }
fi

FILE_BYTES=$(stat -c %s "$IMAGE")
TOTAL_SECTORS=$(( FILE_BYTES / 512 ))
PART_SECTORS=$(( TOTAL_SECTORS - 2048 - 32 - 1 ))
PART_BYTES=$(( PART_SECTORS * 512 ))
MNT=$(mktemp -d /tmp/wblender-7zipmsi.XXXXXX)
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

DEST="$MNT/winapps/installers/7z2607-x64.msi"
SUMS="$MNT/winapps/installers/SHA256SUMS"
MANIFEST="$MNT/winapps/installers/7ZIP-MSI-MANIFEST.txt"
MARKER="$MNT/winapps/7zip-msi.stageonly-installed"

if [ "$MODE" = "--check" ]; then
  echo "installed=$([ -f "$DEST" ] && echo yes || echo no)"
  echo "marker=$([ -e "$MARKER" ] && echo yes || echo no)"
  if [ -f "$DEST" ]; then sha256sum "$DEST"; fi
  cat "$MANIFEST" 2>/dev/null || true
  exit 0
fi
if [ "$MODE" = "--rollback" ]; then
  rm -f "$DEST" "$MANIFEST"
  if [ -f "$SUMS" ]; then
    grep -v '  7z2607-x64.msi$' "$SUMS" > "$SUMS.tmp" || true
    mv "$SUMS.tmp" "$SUMS"
  fi
  rm -f "$MARKER"
  sync
  echo "removed 7-Zip MSI staging"
  exit 0
fi
[ "$MODE" = "--stage" ] || { echo "usage: $0 [--stage|--check|--rollback]" >&2; exit 2; }

mkdir -p "$MNT/winapps/installers"
cp -- "$SRC" "$DEST"
if [ -f "$SUMS" ]; then
  grep -v '  7z2607-x64.msi$' "$SUMS" > "$SUMS.tmp" || true
  mv "$SUMS.tmp" "$SUMS"
fi
( cd "$MNT/winapps/installers" && sha256sum 7z2607-x64.msi >> SHA256SUMS )
cat > "$MANIFEST" <<EOF
Official 7-Zip 26.07 x64 MSI (fallback for SFX ShellLink/COM stall)
source: https://github.com/ip7z/7zip/releases/download/26.07/7z2607-x64.msi
sha256: $EXPECTED
signature: NotSigned (official vendor release, hash matches official release asset)
silent: msiexec /i Z:\\data\\winapps\\installers\\7z2607-x64.msi /qn /norestart
EOF
: > "$MARKER"
sync
echo "staged official 7-Zip MSI: $DEST"
