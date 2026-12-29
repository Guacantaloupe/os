#!/usr/bin/env bash
# Create the standalone Windows Blender / Wine data volume (8 GiB by default).
#
# WARNING: run this in the WSL/Linux builder, as root. It creates a new sparse
# ext4/GPT image and never modifies the shared /root/blender-data-gpt.img used
# by Krita. The image must not already exist. The Windows Blender archive is
# downloaded into the mounted image (or a caller-provided cache), verified, and
# extracted; it can be removed afterwards to save host space.
#
# The volume layout (inside the ext4, mounted as /data by the OS):
#   system/wine/11.0                pinned wayland-gui package + GL overlay
#   wine-runtime/gl                 glibc Mesa 26.3.1 + virgl/EGL
#   wine-runtime/lib                Wine Wayland/font closure DSOs
#   wine-runtime/egl_vendor.json    EGL vendor discovery for libEGL
#   blender-win/                    official Windows Blender 5.2.6
#   tests/                          Win32 probes + static Linux launchers
#   share/fonts/dejavu, system/fontconfig/fonts.conf
#   users/w3/...                    prefix, tmp, run, fontcache
#
# This script is host-only staging. It does not boot QEMU and makes no OS or
# Windows Blender acceptance claim.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-windows-blender-volume.sh \
  --image <new .img path> \
  --wine-package <wine-11.0-wow64-wayland-gui.tar.gz> \
  --overlay <build/wine-wayland-gl-overlay> \
  --gl-runtime-lib <build/blender-glibc-os-runtime/lib> \
  --wine-gui-runtime <build/wine-gui-runtime> \
  --fonts <build/wine-gui-runtime/fonts> \
  --fontconfig <config/wine-gui-fonts.conf> \
  --probes <build/win32-wine-tests> \
  --launchers <build/x86-wine-gl-launcher> \
  [--partition-mib 8192] \
  [--blender-url URL] [--blender-sha256 HEX] \
  [--keep-archive] [--archive-cache PATH]

The script creates a GPT disk with one OS_DATA partition at 1 MiB, formats the
partition as 1 KiB-block ext4 with the feature set used by the existing OS data
images, mounts it, and stages the files above. The Blender archive is verified
against the expected SHA-256 before extraction.
EOF
}

die() { echo "stage-windows-blender-volume: $*" >&2; exit 1; }

IMAGE=
PARTITION_MIB=8192
WINE_PACKAGE=
OVERLAY=
GL_RUNTIME_LIB=
WINE_GUI_RUNTIME=
FONTS=
FONTCONFIG=
PROBES=
LAUNCHERS=
BLENDER_URL=https://ftp.blender.org/release/Blender5.2/blender-5.2.6-windows-x64.zip
BLENDER_SHA256=005457c5228eb777adadc3587a8d8eef864cac730b92001f6cffd1918c1f033e
KEEP_ARCHIVE=0
ARCHIVE_CACHE=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --partition-mib) [ "$#" -ge 2 ] || die "missing --partition-mib"; PARTITION_MIB=$2; shift 2 ;;
        --wine-package) [ "$#" -ge 2 ] || die "missing --wine-package"; WINE_PACKAGE=$2; shift 2 ;;
        --overlay) [ "$#" -ge 2 ] || die "missing --overlay"; OVERLAY=$2; shift 2 ;;
        --gl-runtime-lib) [ "$#" -ge 2 ] || die "missing --gl-runtime-lib"; GL_RUNTIME_LIB=$2; shift 2 ;;
        --wine-gui-runtime) [ "$#" -ge 2 ] || die "missing --wine-gui-runtime"; WINE_GUI_RUNTIME=$2; shift 2 ;;
        --fonts) [ "$#" -ge 2 ] || die "missing --fonts"; FONTS=$2; shift 2 ;;
        --fontconfig) [ "$#" -ge 2 ] || die "missing --fontconfig"; FONTCONFIG=$2; shift 2 ;;
        --probes) [ "$#" -ge 2 ] || die "missing --probes"; PROBES=$2; shift 2 ;;
        --launchers) [ "$#" -ge 2 ] || die "missing --launchers"; LAUNCHERS=$2; shift 2 ;;
        --blender-url) [ "$#" -ge 2 ] || die "missing --blender-url"; BLENDER_URL=$2; shift 2 ;;
        --blender-sha256) [ "$#" -ge 2 ] || die "missing --blender-sha256"; BLENDER_SHA256=$2; shift 2 ;;
        --keep-archive) KEEP_ARCHIVE=1; shift ;;
        --archive-cache) [ "$#" -ge 2 ] || die "missing --archive-cache"; ARCHIVE_CACHE=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ "$(id -u)" = 0 ] || die "must run as root (loop mount + ext4 format)"
for path in "$IMAGE" "$WINE_PACKAGE" "$OVERLAY" "$GL_RUNTIME_LIB" "$WINE_GUI_RUNTIME" \
            "$FONTS" "$FONTCONFIG" "$PROBES" "$LAUNCHERS"; do
    [ -n "$path" ] || die "a required argument is missing"
done
[ ! -e "$IMAGE" ] || die "refusing to overwrite existing image: $IMAGE"
for tool in python3 mke2fs mount umount losetup curl sha256sum tar find cp awk du df sync; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ -f "$WINE_PACKAGE" ] || die "Wine package not found: $WINE_PACKAGE"
[ -d "$OVERLAY/x86_64-unix" ] || die "overlay directory not found: $OVERLAY"
[ -d "$GL_RUNTIME_LIB" ] || die "gl runtime not found: $GL_RUNTIME_LIB"
[ -d "$WINE_GUI_RUNTIME" ] || die "Wine GUI runtime not found: $WINE_GUI_RUNTIME"
[ -d "$FONTS" ] || die "font directory not found: $FONTS"
[ -f "$FONTCONFIG" ] || die "fontconfig not found: $FONTCONFIG"
[ -d "$PROBES" ] || die "probe directory not found: $PROBES"
[ -d "$LAUNCHERS" ] || die "launcher directory not found: $LAUNCHERS"
for module in win32u.so winewayland.so opengl32.so; do
    [ -f "$OVERLAY/x86_64-unix/$module" ] || die "overlay module missing: $module"
done
for probe in wine-gl-x86_64.exe wine-gl-i386.exe wine-gui-x86_64.exe; do
    [ -f "$PROBES/$probe" ] || die "probe missing: $probe"
done
for launcher in wine-gl-launcher.elf wine-blender-launcher.elf; do
    [ -f "$LAUNCHERS/$launcher" ] || die "launcher missing: $launcher"
done

REPO=$(cd "$(dirname "$0")/.." && pwd)
[ -f "$REPO/tests/blender_bg_probe.py" ] || die "tests/blender_bg_probe.py is missing"
PART_BYTES=$(( PARTITION_MIB * 1024 * 1024 ))
[ "$PART_BYTES" -ge 64 ] || die "partition too small"
mkdir -p "$(dirname "$IMAGE")"
python3 "$REPO/scripts/make-os-data-gpt-blank-image.py" \
    --output "$IMAGE" --partition-mib "$PARTITION_MIB"

LOOP=
MOUNT=
cleanup() {
    [ -n "$MOUNT" ] && umount "$MOUNT" 2>/dev/null || true
    [ -n "$MOUNT" ] && rmdir "$MOUNT" 2>/dev/null || true
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null || true
}
trap cleanup EXIT

LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PART_BYTES" "$IMAGE")
# Match the feature set of the existing OS data images; the 1 KiB block size
# and the absent 64bit/metadata_csum/flex_bg features are deliberate.
mke2fs -q -t ext4 -b 1024 -I 256 -F -L WBLENDER \
  -O has_journal,dir_index,filetype,extent,sparse_super,large_file,^ext_attr,^resize_inode,^64bit,^metadata_csum,^flex_bg,^mmp,^orphan_file,^huge_file,^dir_nlink,^extra_isize \
  "$LOOP"
MOUNT=$(mktemp -d /tmp/windows-blender-volume.XXXXXX)
mount -t ext4 "$LOOP" "$MOUNT"

echo "=== staging Wine 11.0 wayland-gui + GL overlay ==="
tar -xzf "$WINE_PACKAGE" -C "$MOUNT"
for module in win32u.so winewayland.so opengl32.so; do
    cp -L "$OVERLAY/x86_64-unix/$module" \
        "$MOUNT/system/wine/11.0/lib/wine/x86_64-unix/$module"
    chmod 0755 "$MOUNT/system/wine/11.0/lib/wine/x86_64-unix/$module"
done
# Materialize the 16 package symlinks (bin/wineboot -> wine, etc.) as regular
# files, matching the way the existing OS Wine images were staged.
while IFS= read -r -d '' link; do
    target=$(readlink -f "$link")
    [ -f "$target" ] || die "unresolved package symlink: $link -> $target"
    temporary="$link.staging-copy"
    cp --preserve=mode "$target" "$temporary"
    rm -f "$link"
    mv "$temporary" "$link"
done < <(find "$MOUNT/system/wine/11.0" -type l -print0)
[ "$(find "$MOUNT/system/wine/11.0" -type l | wc -l)" = 0 ] || die "Wine tree still has symlinks"

echo "=== staging glibc Mesa/EGL runtime ==="
mkdir -p "$MOUNT/wine-runtime/gl" "$MOUNT/wine-runtime/lib"
cp -a "$GL_RUNTIME_LIB/." "$MOUNT/wine-runtime/gl/"
cat > "$MOUNT/wine-runtime/egl_vendor.json" <<'EOF'
{
    "file_format_version" : "1.0.0",
    "ICD" : {
        "library_path" : "/data/wine-runtime/gl/libEGL_mesa.so.0"
    }
}
EOF
for dso in "$WINE_GUI_RUNTIME"/gui-*; do
    [ -f "$dso" ] || continue
    name=$(basename "$dso")
    cp -L "$dso" "$MOUNT/wine-runtime/lib/${name#gui-}"
    chmod 0644 "$MOUNT/wine-runtime/lib/${name#gui-}"
done
[ -f "$MOUNT/wine-runtime/gl/libEGL_mesa.so.0" ] || die "gl runtime lacks libEGL_mesa"
[ -f "$MOUNT/wine-runtime/gl/libwayland-egl.so.1" ] || die "gl runtime lacks libwayland-egl"
[ -f "$MOUNT/wine-runtime/lib/libwayland-client.so.0" ] || die "Wine GUI closure lacks libwayland-client"

echo "=== staging fonts and probes ==="
mkdir -p "$MOUNT/share/fonts/dejavu" "$MOUNT/system/fontconfig"
cp -L "$FONTS"/DejaVu*.ttf "$MOUNT/share/fonts/dejavu/"
[ -f "$FONTS/DejaVu-LICENSE.txt" ] && cp -L "$FONTS/DejaVu-LICENSE.txt" "$MOUNT/share/fonts/dejavu/"
cp "$FONTCONFIG" "$MOUNT/system/fontconfig/fonts.conf"
mkdir -p "$MOUNT/tests"
for probe in wine-gl-x86_64.exe wine-gl-i386.exe wine-gui-x86_64.exe; do
    cp "$PROBES/$probe" "$MOUNT/tests/"
    chmod 0755 "$MOUNT/tests/$probe"
done
cp "$REPO/tests/blender_bg_probe.py" "$MOUNT/tests/blender_bg_probe.py"
chmod 0644 "$MOUNT/tests/blender_bg_probe.py"
cp "$LAUNCHERS/wine-gl-launcher.elf" "$MOUNT/tests/"
cp "$LAUNCHERS/wine-blender-launcher.elf" "$MOUNT/tests/"
chmod 0755 "$MOUNT/tests/"*.elf
mkdir -p "$MOUNT/users"
for dir in users/w3 users/w3/wineprefixes users/w3/wineprefixes/wblender \
           users/w3/tmp users/w3/run users/w3/fontcache; do
    mkdir -p "$MOUNT/$dir"
    chmod 0755 "$MOUNT/$dir"
done
chmod 0700 "$MOUNT/users/w3/wineprefixes/wblender" "$MOUNT/users/w3/tmp" \
           "$MOUNT/users/w3/run" "$MOUNT/users/w3/fontcache"

echo "=== downloading and extracting Windows Blender 5.2.6 ==="
mkdir -p "$MOUNT/.staging"
ARCHIVE_LOCAL="$MOUNT/.staging/blender-5.2.6-windows-x64.zip"
if [ -n "$ARCHIVE_CACHE" ] && [ -f "$ARCHIVE_CACHE" ]; then
    cp -- "$ARCHIVE_CACHE" "$ARCHIVE_LOCAL"
else
    curl -fL --retry 3 --output "$ARCHIVE_LOCAL" "$BLENDER_URL"
fi
ACTUAL_SHA=$(sha256sum "$ARCHIVE_LOCAL" | awk '{print $1}')
[ "$ACTUAL_SHA" = "$(printf '%s' "$BLENDER_SHA256" | tr 'A-F' 'a-f')" ] || \
    die "Windows Blender SHA-256 mismatch: got $ACTUAL_SHA"
ARCHIVE_BYTES=$(stat -c %s "$ARCHIVE_LOCAL")
echo "Windows Blender archive: $ARCHIVE_BYTES bytes sha256=$ACTUAL_SHA"
python3 - "$ARCHIVE_LOCAL" "$MOUNT/.staging/extract" <<'PY'
import os
import sys
import zipfile
archive, destination = sys.argv[1], sys.argv[2]
os.makedirs(destination, exist_ok=True)
with zipfile.ZipFile(archive) as zf:
    zf.extractall(destination)
PY
[ -d "$MOUNT/.staging/extract" ] || die "Blender extraction failed"
BLENDER_DIR=$(find "$MOUNT/.staging/extract" -maxdepth 3 -type f -name blender.exe -printf '%h\n' | head -n 1)
[ -n "$BLENDER_DIR" ] || die "blender.exe not found in Windows Blender archive"
mv "$BLENDER_DIR" "$MOUNT/blender-win"
[ -f "$MOUNT/blender-win/blender.exe" ] || die "blender-win/blender.exe missing"
echo "Blender tree: $(du -sm "$MOUNT/blender-win" | awk '{print $1}') MiB"

if [ "$KEEP_ARCHIVE" = 1 ]; then
    mkdir -p "$MOUNT/archives"
    mv "$ARCHIVE_LOCAL" "$MOUNT/archives/blender-5.2.6-windows-x64.zip"
fi
rm -rf "$MOUNT/.staging"

echo "=== writing manifest ==="
WINE_SHA=$(sha256sum "$WINE_PACKAGE" | awk '{print $1}')
OVERLAY_WIN32U=$(sha256sum "$OVERLAY/x86_64-unix/win32u.so" | awk '{print $1}')
OVERLAY_WAYLAND=$(sha256sum "$OVERLAY/x86_64-unix/winewayland.so" | awk '{print $1}')
OVERLAY_OPENGL=$(sha256sum "$OVERLAY/x86_64-unix/opengl32.so" | awk '{print $1}')
LAUNCHER_GL=$(sha256sum "$LAUNCHERS/wine-gl-launcher.elf" | awk '{print $1}')
LAUNCHER_BLENDER=$(sha256sum "$LAUNCHERS/wine-blender-launcher.elf" | awk '{print $1}')
{
    echo "Windows Blender 5.2.6 + Wine 11.0 OS data volume"
    echo "staged-utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "status: host-staged-not-os-verified"
    echo "partition: OS_DATA GPT ext4, ${PARTITION_MIB} MiB, 1024-byte blocks"
    echo "wine-package: $(basename "$WINE_PACKAGE") sha256=$WINE_SHA"
    echo "wine-root: /data/system/wine/11.0"
    echo "overlay-win32u-sha256: $OVERLAY_WIN32U"
    echo "overlay-winewayland-sha256: $OVERLAY_WAYLAND"
    echo "overlay-opengl32-sha256: $OVERLAY_OPENGL"
    echo "blender-url: $BLENDER_URL"
    echo "blender-archive-bytes: $ARCHIVE_BYTES"
    echo "blender-archive-sha256: $ACTUAL_SHA"
    echo "blender-root: /data/blender-win"
    echo "gl-runtime: /data/wine-runtime/gl (source: $GL_RUNTIME_LIB)"
    echo "wine-runtime: /data/wine-runtime/lib"
    echo "egl-vendor: /data/wine-runtime/egl_vendor.json"
    echo "gl-launcher-sha256: $LAUNCHER_GL"
    echo "blender-launcher-sha256: $LAUNCHER_BLENDER"
    echo "tests: /data/tests/wine-gl-x86_64.exe, wine-gl-i386.exe, wine-gui-x86_64.exe, blender_bg_probe.py"
    echo "launchers: /data/tests/wine-gl-launcher.elf, /data/tests/wine-blender-launcher.elf"
    echo "archive-retained: $KEEP_ARCHIVE"
} > "$MOUNT/MANIFEST-WINDOWS-BLENDER.txt"

sync
df -h "$MOUNT" | tail -1
echo "staged image: $IMAGE"
echo "partition mounted at: $MOUNT (about to unmount)"
