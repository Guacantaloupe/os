#!/usr/bin/env bash
# Stage extracted app trees into /data/winapps/apps. Host-only; must not be run
# while QEMU owns the image. Source trees were extracted from the audited
# installers into /root/winapps-apps.
set -euo pipefail

MODE=${1:---stage}
IMAGE=${IMAGE:-/root/windows-blender-data-gpt.img}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=${APPS_SRC:-/root/winapps-apps}
APPS=(7zip kimi deepseek osu vscode zoom)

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
for a in "${APPS[@]}"; do
  [ -d "$SRC/$a" ] || { echo "missing app tree: $SRC/$a" >&2; exit 1; }
done

FILE_BYTES=$(stat -c %s "$IMAGE")
TOTAL_SECTORS=$(( FILE_BYTES / 512 ))
PART_SECTORS=$(( TOTAL_SECTORS - 2048 - 32 - 1 ))
PART_BYTES=$(( PART_SECTORS * 512 ))
MNT=$(mktemp -d /tmp/wblender-apps.XXXXXX)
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

DEST="$MNT/winapps/apps"
BACKUP="$MNT/winapps/apps.bak"
MARKER="$MNT/winapps/apps.stageonly-installed"
MANIFEST="$MNT/winapps/apps/MANIFEST-APPS.txt"

if [ "$MODE" = "--check" ]; then
  echo "installed=$([ -d "$DEST" ] && echo yes || echo no)"
  echo "backup=$([ -d "$BACKUP" ] && echo yes || echo no)"
  echo "marker=$([ -e "$MARKER" ] && echo yes || echo no)"
  [ -d "$DEST" ] && du -sh "$DEST" 2>/dev/null || true
  cat "$MANIFEST" 2>/dev/null || true
  exit 0
fi
if [ "$MODE" = "--rollback" ]; then
  if [ -d "$BACKUP" ]; then
    rm -rf "$DEST"
    mv "$BACKUP" "$DEST"
    echo "restored previous apps tree"
  elif [ -e "$MARKER" ]; then
    rm -rf "$DEST"
    echo "removed staged apps tree (no previous tree)"
  else
    echo "no apps backup/marker to roll back"
  fi
  rm -f "$MARKER"
  sync
  exit 0
fi
[ "$MODE" = "--stage" ] || { echo "usage: $0 [--stage|--check|--rollback]" >&2; exit 2; }

if [ -d "$DEST" ] && [ ! -e "$BACKUP" ]; then
  mv "$DEST" "$BACKUP"
elif [ -d "$DEST" ] && [ -e "$BACKUP" ]; then
  echo "both apps and apps.bak exist; refusing" >&2
  exit 1
fi
NEED_KB=0
for a in "${APPS[@]}"; do
  SIZE_KB=$(du -sk "$SRC/$a" | awk '{print $1}')
  NEED_KB=$((NEED_KB + SIZE_KB))
done
AVAIL_KB=$(df -Pk "$MNT" | awk 'NR==2 {print $4}')
if [ "$AVAIL_KB" -lt $((NEED_KB + 262144)) ]; then
  echo "insufficient space: need ${NEED_KB} KiB + 256 MiB headroom, free ${AVAIL_KB} KiB" >&2
  exit 1
fi
mkdir -p "$DEST"
for a in "${APPS[@]}"; do
  cp -a "$SRC/$a" "$DEST/$a"
done
cat > "$MANIFEST" <<'EOF'
Windows app-direct trees (extracted, no installer registry/service claims)
Source: host /root/winapps-apps, extracted from the audited installers.
7zip: portable 7z.exe/7zG.exe/7zFM.exe, from 7z2607-x64.exe; console 7z.exe i.
  exe SHA-256 7z.exe bb01856d2733130c4ab11c24b102963f18c55d8da331cba117e2b46255f6d99f
  exe SHA-256 7zG.exe a38609eb2552977e0f7b8282f4e24e6678fa79f4e913c02bc5f275061dc4f6d1
kimi: NSIS app-64.7z tree, Kimi Code.exe; Electron; app-direct, no installer.
  exe SHA-256 fa8f54863aba11b94a41b83172e179b108f8a0b2e5473266f4d1d65c610da2d4
deepseek: NSIS app-64.7z tree, DeepSeek Harness.exe; Electron 44.11.5; app-direct.
  exe SHA-256 fb6a8253a1c83107cb7edcdf51922e9b3b31ba9205848d7fd3be448979f10b0c
osu: Velopack lib/app tree, lib/app/osu!.exe; .NET/SDL/BASS; app-direct.
  exe SHA-256 3e27c4f297a32a9e2660e2360b65badfe6dc30a2512299024a97e7b4b6b59904
zoom: ZoomFull.cab tree, Zoom.exe; extracted app only; installer services/WebView2/
      firewall/tasks/registry are NOT reproduced by this tree.
  exe SHA-256 afe9614f51c14b599c00e6cb7bd4441b668eec07207e40a7a5ede00e7aaf90dd
vscode: official Windows x64 portable ZIP (VSCode-win32-x64-1.151.1.zip), not
        extracted from the Inno UserSetup (innoextract 1.9 cannot unpack Inno
        6.4). Source: official update.code.visualstudio.com/1.151.1 channel;
        ZIP SHA-256 4e6ab3d7468ea9c0aeb743c81a38af44031605be9e410f62d6f830ed5e46d75a.
  exe SHA-256 687df4b5cb1ba3858099dbeabe15e1b2b564ceae2b9533c59fcc709aa5b6806f
Notes:
- These are app-direct compatibility tests, NOT installer success claims.
- Kimi/DeepSeek/osu may need app data/registration; osu may need Velopack context.
- Zoom extracted app may lack services/protocol registration; installer required for full product.
- No VSCode/Inno/7z/NSIS app tree is present in this staging (innoextract 1.9
  cannot unpack Inno 6.4 VSCode, 6.3 R0, or newer Cheat Engine).
EOF
: > "$MARKER"
sync
echo "staged app trees: ${APPS[*]}"
