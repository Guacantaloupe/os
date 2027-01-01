#!/usr/bin/env bash
# Build a standalone OS /data image for VS Code (and optionally osu!lazer).
#
# The image is independent of /root/blender-data-gpt.img and of the Krita/VLC
# data tree.  It carries:
#   /data/vscode/app            official VS Code 1.151.1 tar.gz tree
#   /data/linux-runtime          Ubuntu 24.04 system DSO closure, Mesa stack,
#                                fonts, locale, XKB, MIME, CA store, licenses
#   /data/users/vscode           writable HOME/XDG/user-data/extensions tree
#   /data/osu/app (optional)     extracted osu!lazer AppImage tree
#   /data/users/osu (optional)
#
# The runtime DSOs are copied from the host's installed Ubuntu 24.04 packages;
# the Mesa/Wayland subset is copied read-only from the existing Blender data
# image with debugfs.  No source image is written.  The script uses the
# no-copy GPT creator plus mke2fs on the loop offset so it does not duplicate a
# 2.5 GiB seed while C: has little free space.
#
# This script runs in the WSL host (root) and must not start QEMU.
set -euo pipefail

REPO=$(cd "$(dirname "$0")/.." && pwd)
IMAGE=/root/linux-apps-data-gpt.img
SIZE_MIB=2560
VSCODE_TREE=
VSCODE_ARCHIVE=/mnt/c/Users/scree/Downloads/code-stable-x64-1797643138.tar.gz
OSU_TREE=
MESA_IMAGE=/root/blender-data-gpt.img
WITH_OSU=1
SKIP_MESA=0

usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-apps-image.sh [options]
  --image PATH           output GPT image (default /root/linux-apps-data-gpt.img)
  --size-mib N           ext4 partition size in MiB (default 2560)
  --vscode-tree PATH     already-extracted VSCode-linux-x64 directory
  --vscode-archive PATH  official code-stable-x64-1797643138.tar.gz
  --osu-tree PATH        already-extracted osu AppImage squashfs-root
  --no-osu               omit osu!lazer
  --mesa-image PATH      read-only Blender data image with /blender/lib Mesa
  --no-mesa              omit the Mesa/EGL/GBM subset
  --help
EOF
}

die() { echo "stage-linux-apps-image: $*" >&2; exit 1; }
note() { echo "stage-linux-apps-image: $*"; }

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image) IMAGE=$2; shift 2 ;;
        --size-mib) SIZE_MIB=$2; shift 2 ;;
        --vscode-tree) VSCODE_TREE=$2; shift 2 ;;
        --vscode-archive) VSCODE_ARCHIVE=$2; shift 2 ;;
        --osu-tree) OSU_TREE=$2; shift 2 ;;
        --no-osu) WITH_OSU=0; shift ;;
        --mesa-image) MESA_IMAGE=$2; shift 2 ;;
        --no-mesa) SKIP_MESA=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ "$(id -u)" = 0 ] || die "must run as root in the WSL host"
for tool in python3 mke2fs dumpe2fs losetup mount umount debugfs sha256sum dpkg-query \
            dpkg apt-cache ldconfig ldd readlink find cp tar sync awk sed grep \
            printf mkdir chmod; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ -e "$IMAGE" ] && die "refusing to overwrite existing image: $IMAGE"
[ "$SIZE_MIB" -ge 2048 ] && [ "$SIZE_MIB" -le 4096 ] || die "size must be 2048..4096 MiB"

TMPROOT=
MESA_LOOP=
LOOP=
MOUNT=
cleanup() {
    set +e
    [ -n "$MOUNT" ] && mountpoint -q "$MOUNT" && umount "$MOUNT"
    [ -n "$MOUNT" ] && rmdir "$MOUNT" 2>/dev/null
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null
    [ -n "$MESA_LOOP" ] && losetup -d "$MESA_LOOP" 2>/dev/null
    [ -n "$TMPROOT" ] && rm -rf "$TMPROOT"
}
trap cleanup EXIT

if [ -z "$VSCODE_TREE" ]; then
    [ -f "$VSCODE_ARCHIVE" ] || die "VS Code archive not found: $VSCODE_ARCHIVE"
    TMPROOT=$(mktemp -d /root/linux-apps-stage.XXXXXX)
    note "extracting VS Code archive"
    tar xzf "$VSCODE_ARCHIVE" -C "$TMPROOT"
    VSCODE_TREE="$TMPROOT/VSCode-linux-x64"
fi
[ -x "$VSCODE_TREE/code" ] || die "not a VS Code tree: $VSCODE_TREE/code"
[ -f "$VSCODE_TREE/resources/app/out/cli.js" ] || \
    die "not a VS Code tree: resources/app/out/cli.js"
if [ "$WITH_OSU" = 1 ] && [ -z "$OSU_TREE" ]; then
    APPIMAGE=/mnt/c/Users/scree/Downloads/osu.AppImage
    [ -f "$APPIMAGE" ] || die "osu AppImage not found: $APPIMAGE"
    TMPROOT=${TMPROOT:-$(mktemp -d /root/linux-apps-stage.XXXXXX)}
    note "extracting osu AppImage (no FUSE)"
    (cd "$TMPROOT" && "$APPIMAGE" --appimage-extract >/dev/null)
    OSU_TREE="$TMPROOT/squashfs-root"
fi
if [ "$WITH_OSU" = 1 ]; then
    [ -x "$OSU_TREE/usr/bin/osu!" ] || die "not an extracted osu AppImage tree: $OSU_TREE"
fi

[ -f "$VSCODE_TREE/code" ] || die "VS Code executable missing"
note "creating empty GPT image ($SIZE_MIB MiB partition)"
python3 "$REPO/scripts/make-empty-os-data-gpt-image.py" \
    --output "$IMAGE" --partition-mib "$SIZE_MIB"
PARTITION_BYTES=$((SIZE_MIB * 1024 * 1024))
# --sizelimit is essential: without it the loop device extends over the
# backup GPT, mke2fs creates one extra 1 KiB block beyond the GPT partition,
# and lwext4's post-recovery free-block scan walks past the partition.
LOOP=$(losetup -f --show -o 1048576 --sizelimit "$PARTITION_BYTES" "$IMAGE")
# Match the filesystem features of the known-good 4 GiB OS data images:
# has_journal dir_index filetype extent sparse_super large_file.
mke2fs -q -t ext4 -b 1024 -I 256 -N 262144 \
    -O ^metadata_csum,^64bit,^flex_bg,^huge_file,^dir_nlink,^extra_isize,^metadata_csum_seed,^orphan_file,^ext_attr,^resize_inode \
    -F "$LOOP"
FS_BLOCKS=$(dumpe2fs -h "$LOOP" 2>/dev/null | \
    awk -F: '/Block count:/{gsub(/ /,"",$2); print $2; exit}')
[ "$FS_BLOCKS" = "$((SIZE_MIB * 1024))" ] || \
    die "ext4 block count $FS_BLOCKS does not match the GPT partition ($((SIZE_MIB * 1024)) blocks)"
MOUNT=$(mktemp -d /root/linux-apps-mount.XXXXXX)
mount -t ext4 "$LOOP" "$MOUNT"
note "mounted fresh image at $MOUNT"

DATA="$MOUNT"
mkdir -p "$DATA/vscode/app" "$DATA/linux-runtime/lib" \
    "$DATA/linux-runtime/licenses" "$DATA/linux-runtime/fonts" \
    "$DATA/linux-runtime/locale" "$DATA/linux-runtime/share/xkb" \
    "$DATA/linux-runtime/share/mime" "$DATA/linux-runtime/etc/ssl/certs" \
    "$DATA/users/vscode/work" "$DATA/users/vscode/config" \
    "$DATA/users/vscode/cache" "$DATA/users/vscode/share" \
    "$DATA/users/vscode/data" "$DATA/users/vscode/extensions" \
    "$DATA/users/vscode/run" "$DATA/users/vscode/tmp"

note "copying VS Code tree"
cp -a "$VSCODE_TREE/." "$DATA/vscode/app/"
chmod 0755 "$DATA/vscode/app/code"
# The OS has no setuid/user model; the sandbox helper is never used
# (--no-sandbox is required).  Do not carry a misleading setuid bit.
chmod 0755 "$DATA/vscode/app/chrome-sandbox" 2>/dev/null || true

RUNTIME_LIB="$DATA/linux-runtime/lib"
PKG_TMP=$(mktemp /tmp/linux-apps-pkgs.XXXXXX)
FILE_TMP=$(mktemp /tmp/linux-apps-files.XXXXXX)
LINK_TMP=$(mktemp /tmp/linux-apps-links.XXXXXX)
declare -A SEEN=()

record_pkg() {
    local real pkg
    real=$(readlink -f "$1" 2>/dev/null || echo "$1")
    pkg=$(dpkg -S "$real" 2>/dev/null | head -1 | \
        sed -E 's/: .*//; s/:[a-z0-9_]+$//')
    if [ -n "$pkg" ]; then printf '%s\n' "$pkg" >> "$PKG_TMP"; fi
}

copy_host_lib() {
    local src=$1 base real hash
    base=$(basename "$src")
    [ -n "${SEEN[$base]:-}" ] && return 0
    [ -f "$src" ] || return 1
    real=$(readlink -f "$src")
    cp -L "$real" "$RUNTIME_LIB/$base"
    SEEN[$base]=1
    record_pkg "$real"
    hash=$(sha256sum "$real" | awk '{print $1}')
    printf '%s  %s\n' "$hash" "/data/linux-runtime/lib/$base" >> "$FILE_TMP"
    return 0
}

# DSOs provided by the OS glibc boot modules / loader; never shadow them.
CORE_SKIP='^(libc\.so\.6|libm\.so\.6|libdl\.so\.2|libpthread\.so\.0|librt\.so\.1|libresolv\.so\.2|libgcc_s\.so\.1|ld-linux-x86-64\.so\.2)$'

note "collecting VS Code ldd closure"
while IFS= read -r line; do
    path=$(printf '%s\n' "$line" | awk '$2=="=>" && $3 ~ /^\// {print $3}')
    [ -n "$path" ] || continue
    case "$path" in
        "$VSCODE_TREE"/*) continue ;;
    esac
    base=$(basename "$path")
    [[ "$base" =~ $CORE_SKIP ]] && continue
    copy_host_lib "$path" || note "warning: ldd path unavailable: $path"
done < <(cd "$VSCODE_TREE" && LD_LIBRARY_PATH=. ldd ./code 2>/dev/null)

# libstdc++ is needed by Mesa / osu and not by the VS Code Electron closure.
copy_host_lib /usr/lib/x86_64-linux-gnu/libstdc++.so.6 || die "libstdc++ missing on host"
if [ "$WITH_OSU" = 1 ]; then
    for lib in libicuuc.so.74 libicui18n.so.74 libicudata.so.74 \
               libssl.so.3 libcrypto.so.3; do
        copy_host_lib "/usr/lib/x86_64-linux-gnu/$lib" || \
            die "required osu system library missing on host: $lib"
    done
fi

# NSS loads several modules with dlopen; include the complete libnss3/libnspr4
# library set, not just the NEEDED subset.
note "copying NSS/GTK/GdkPixbuf runtimes"
while IFS= read -r path; do
    [ -f "$path" ] || continue
    base=$(basename "$path")
    [[ "$base" =~ $CORE_SKIP ]] && continue
    copy_host_lib "$path" || true
done < <(dpkg -L libnss3 libnspr4 2>/dev/null | grep -E '^/usr/lib/.*\.so(\.|$)' || true)

for dir in gtk-3.0 gdk-pixbuf-2.0 gio; do
    if [ -d "/usr/lib/x86_64-linux-gnu/$dir" ]; then
        cp -a "/usr/lib/x86_64-linux-gnu/$dir" "$RUNTIME_LIB/"
    fi
done

# Copy every dlopen module named by the GTK/GdkPixbuf/GIO caches.  The SVG
# loader is not in libgdk-pixbuf-2.0-0; it comes from librsvg2-common and is
# needed by the Adwaita icon theme.
copy_runtime_file() {
    local src=$1 rel dest path base real
    [ -f "$src" ] || return 1
    rel=${src#/usr/lib/x86_64-linux-gnu/}
    dest="$RUNTIME_LIB/$rel"
    mkdir -p "$(dirname "$dest")"
    cp -L "$src" "$dest"
    real=$(readlink -f "$src")
    record_pkg "$real"
    printf '%s  %s\n' "$(sha256sum "$real" | awk '{print $1}')" \
        "/data/linux-runtime/lib/$rel" >> "$FILE_TMP"
    while IFS= read -r line; do
        path=$(printf '%s\n' "$line" | awk '$2=="=>" && $3 ~ /^\// {print $3}')
        [ -n "$path" ] || continue
        case "$path" in
            /usr/lib/x86_64-linux-gnu/*) copy_host_lib "$path" || true ;;
        esac
    done < <(ldd "$src" 2>/dev/null)
}

for cache in /usr/lib/x86_64-linux-gnu/gdk-pixbuf-2.0/2.10.0/loaders.cache \
             /usr/lib/x86_64-linux-gnu/gtk-3.0/3.0.0/immodules.cache \
             /usr/lib/x86_64-linux-gnu/gio/modules/giomodule.cache; do
    [ -f "$cache" ] || continue
    while IFS= read -r module; do
        copy_runtime_file "$module" || true
    done < <(grep -o '"/usr/lib/[^"]*\.so"' "$cache" | tr -d '"' | sort -u)
done
for cache in $(find "$RUNTIME_LIB/gtk-3.0" "$RUNTIME_LIB/gdk-pixbuf-2.0" \
                    "$RUNTIME_LIB/gio" -type f -name '*.cache' 2>/dev/null); do
    sed -i 's#/usr/lib/x86_64-linux-gnu#/data/linux-runtime/lib#g' "$cache"
done

note "copying fonts, locale, XKB, MIME, CA store"
cp -a /usr/share/fonts/truetype/dejavu "$DATA/linux-runtime/fonts/dejavu"
cat > "$DATA/linux-runtime/fonts/fonts.conf" <<'EOF'
<?xml version="1.0"?>
<fontconfig>
  <dir>/data/linux-runtime/fonts/dejavu</dir>
  <cachedir>/data/users/vscode/cache/fontconfig</cachedir>
  <cachedir>/data/users/osu/cache/fontconfig</cachedir>
</fontconfig>
EOF
cp -a /usr/lib/locale/C.utf8 "$DATA/linux-runtime/locale/C.utf8"
cp -a /usr/share/X11/xkb/. "$DATA/linux-runtime/share/xkb/"
cp -a /usr/share/mime/. "$DATA/linux-runtime/share/mime/"
mkdir -p "$DATA/linux-runtime/etc/ssl/certs" "$DATA/linux-runtime/share/ca-certificates"
cp -a /etc/ssl/certs/ca-certificates.crt "$DATA/linux-runtime/etc/ssl/certs/"
cp -a /usr/share/ca-certificates/mozilla "$DATA/linux-runtime/share/ca-certificates/mozilla"

printf '%s\n' fonts-dejavu-core xkb-data shared-mime-info ca-certificates libc-bin >> "$PKG_TMP"
locale_pkg=$(dpkg -S /usr/lib/locale/C.utf8 2>/dev/null | head -1 | sed 's/: .*//' || true)
[ -n "$locale_pkg" ] && printf '%s\n' "$locale_pkg" >> "$PKG_TMP"

if [ "$SKIP_MESA" = 0 ]; then
    [ -f "$MESA_IMAGE" ] || die "Mesa source image not found: $MESA_IMAGE"
    note "copying Mesa/EGL/GBM/Wayland subset from $MESA_IMAGE (read-only)"
    MESA_LOOP=$(losetup -f --show -r -o 1048576 "$MESA_IMAGE")
    MESA_DIR="$DATA/linux-runtime/mesa"
    mkdir -p "$MESA_DIR/dri" "$MESA_DIR/gbm"
    for file in libEGL_mesa.so.0 libgallium-26.3.1.so libgbm.so.1 \
                libEGL.so.1 libGL.so.1 libGLX.so.0 libGLdispatch.so.0 \
                libOpenGL.so.0 libGLESv1_CM.so.1 libGLESv2.so.2 \
                libwayland-client.so.0 libwayland-egl.so.1 \
                libwayland-cursor.so.0 libdrm.so.2 libxkbcommon.so.0; do
        debugfs -R "dump /blender/lib/$file $MESA_DIR/$file" "$MESA_LOOP" \
            >/dev/null 2>&1 || die "Mesa source image lacks /blender/lib/$file"
        chmod 0644 "$MESA_DIR/$file"
        printf '%s  %s\n' "$(sha256sum "$MESA_DIR/$file" | awk '{print $1}')" \
            "/data/linux-runtime/mesa/$file" >> "$FILE_TMP"
    done
    debugfs -R "dump /blender/lib/dri/virtio_gpu_dri.so $MESA_DIR/dri/virtio_gpu_dri.so" \
        "$MESA_LOOP" >/dev/null 2>&1 || die "Mesa source image lacks virtio_gpu_dri.so"
    debugfs -R "dump /blender/lib/gbm/dri_gbm.so $MESA_DIR/gbm/dri_gbm.so" \
        "$MESA_LOOP" >/dev/null 2>&1 || die "Mesa source image lacks dri_gbm.so"
    chmod 0644 "$MESA_DIR/dri/virtio_gpu_dri.so" "$MESA_DIR/gbm/dri_gbm.so"
    cat > "$MESA_DIR/egl_vendor.json" <<'EOF'
{
    "file_format_version" : "1.0.0",
    "ICD" : {
        "library_path" : "/data/linux-runtime/mesa/libEGL_mesa.so.0"
    }
}
EOF
    for license in third_party/mesa-26.3.1/docs/license.rst \
                   third_party/libglvnd-1.7.0/README.md \
                   third_party/libdrm-2.4.133/README.rst; do
        if [ -f "$REPO/$license" ]; then
            cp "$REPO/$license" "$DATA/linux-runtime/licenses/$(echo "$license" | tr '/' '_')"
        fi
    done
fi

if [ "$WITH_OSU" = 1 ]; then
    note "copying osu!lazer tree"
    mkdir -p "$DATA/osu/app" "$DATA/users/osu/config" "$DATA/users/osu/cache" \
        "$DATA/users/osu/share" "$DATA/users/osu/run" "$DATA/users/osu/tmp"
    cp -a "$OSU_TREE/." "$DATA/osu/app/"
    chmod 0755 "$DATA/osu/app/usr/bin/osu!" 2>/dev/null || true
    cat > "$DATA/osu/alsa.conf" <<'EOF'
# Minimal ALSA fallback for osu!lazer/BASS: no sound card or audio server in
# the OS.  The default PCM is ALSA's built-in null device, so BASS can open a
# playback stream and the game runs silently.  This is not audio playback.
pcm.!default { type null }
ctl.!default { type null }
EOF
    cat > "$DATA/osu/README.integration" <<'EOF'
osu!lazer 2026.1231.0-lazer official AppImage, extracted (no FUSE).
Tree: /data/osu/app (AppImage --appimage-extract output, ~316 MiB)
Runtime: /data/linux-runtime (Ubuntu 24.04 DSO closure, Mesa, ICU, OpenSSL, fonts)

Host validation (not an OS result):
- AppImage SHA-256 101d7fcf15445be403300664c9e5b27d298581ad2f4cd923999445363734e0da
- ELF x86-64, self-contained .NET 10 runtime, SDL2/SDL3, BASS and FFmpeg
  libraries are bundled; no missing ldd entries on Ubuntu 24.04.
- Extracted tree launched on WSLg (host Mesa, no /dev/dri) and reached
  MainMenu; runtime log says "Running osu 2026.1231.0.0 on .NET 10.0.12".
- MIDI enumeration logs a nonfatal unversioned libasound lookup failure; the
  launcher adds /data/linux-runtime/lib/libasound.so for that DllImport.
- No OS run yet.

Planned launcher environment:
  HOME=/data/users/osu
  DOTNET_ROOT=/data/osu/app/usr/bin
  LD_LIBRARY_PATH=/data/linux-runtime/mesa:/data/linux-runtime/lib:/data/osu/app/usr/bin
  WAYLAND_DISPLAY=/os-wayland-0 SDL_VIDEODRIVER=wayland SDL_AUDIODRIVER=dummy
  ALSA_CONFIG_PATH=/data/osu/alsa.conf
  EGL_PLATFORM=wayland, Mesa EGL vendor, XKB, fontconfig, GSETTINGS_SCHEMA_DIR,
  SSL_CERT_FILE as used by the VS Code launcher.
No audio hardware is emulated by the null ALSA default.  Network is not
required for local gameplay but the app attempts online requests; the OS
currently has no Linux network grant/CA configuration for it.
EOF
fi

# lwext4 has no symlink support.  Materialize relative/absolute file links that
# point inside the assembled tree and drop the rest (e.g. osu .DirIcon).
while IFS= read -r -d '' link; do
    target=$(readlink "$link" || true)
    case "$target" in
        /*) mapped="$MOUNT$target" ;;
        *) mapped="$(dirname "$link")/$target" ;;
    esac
    if [ -f "$mapped" ]; then
        cp -L "$mapped" "$link.tmp"
        rm "$link"
        mv "$link.tmp" "$link"
    else
        rm -f "$link"
    fi
done < <(find "$MOUNT" -type l -print0)

mkdir -p "$DATA/linux-runtime/share/glib-2.0/schemas"
cp -a /usr/share/glib-2.0/schemas/. "$DATA/linux-runtime/share/glib-2.0/schemas/" 2>/dev/null || true
for icon_theme in Adwaita hicolor; do
    if [ -d "/usr/share/icons/$icon_theme" ]; then
        mkdir -p "$DATA/linux-runtime/share/icons"
        cp -a "/usr/share/icons/$icon_theme" "$DATA/linux-runtime/share/icons/"
    fi
done
if [ -f /usr/share/icons/default/index.theme ]; then
    mkdir -p "$DATA/linux-runtime/share/icons/default"
    cp -L /usr/share/icons/default/index.theme \
        "$DATA/linux-runtime/share/icons/default/index.theme"
fi
printf '%s\n' adwaita-icon-theme hicolor-icon-theme gsettings-desktop-schemas >> "$PKG_TMP"

if [ -f "$RUNTIME_LIB/libasound.so.2" ] && [ ! -e "$RUNTIME_LIB/libasound.so" ]; then
    cp -L "$RUNTIME_LIB/libasound.so.2" "$RUNTIME_LIB/libasound.so"
    printf '%s  %s\n' "$(sha256sum "$RUNTIME_LIB/libasound.so" | awk '{print $1}')" \
        "/data/linux-runtime/lib/libasound.so" >> "$FILE_TMP"
fi

printf 'VS Code 1.151.1 on the OS Linux/Wayland stack\n' \
    > "$DATA/users/vscode/work/hello.txt"
printf 'This file is opened by the VS Code GUI probe.\n' \
    >> "$DATA/users/vscode/work/hello.txt"
cat > "$DATA/vscode/README.integration" <<'EOF'
VS Code 1.151.1 official Linux x64 archive for the OS Linux app gate.

Layout:
  app/            extracted code-stable-x64-1797643138.tar.gz tree
  ../linux-runtime  Ubuntu 24.04 DSO closure, Mesa/EGL, fonts, XKB, MIME, CA
  ../users/vscode   HOME, XDG, --user-data-dir and extensions dir

The binary is started by the static linux:smoke launcher with:
  --no-sandbox --disable-dev-shm-usage --ozone-platform=wayland
  --user-data-dir=/data/users/vscode/data --extensions-dir=/data/users/vscode/extensions
and, by default, --disable-gpu (software).  --no-sandbox is mandatory because
the OS lacks seccomp, user namespaces, setuid semantics and a UID model.
No RPM/DEB installation or package manager is used.
EOF

LICENSE_DIR="$DATA/linux-runtime/licenses"
{
    echo "# Linux app runtime lock for VS Code 1.151.1 (and osu!lazer when present)"
    echo "# host: $(. /etc/os-release 2>/dev/null; printf '%s' "${PRETTY_NAME:-Ubuntu 24.04}")"
    echo "# VS Code archive: $(sha256sum "$VSCODE_ARCHIVE" 2>/dev/null | awk '{print $1}')"
    echo "# VS Code executable: $(sha256sum "$VSCODE_TREE/code" | awk '{print $1}')"
    if [ "$WITH_OSU" = 1 ]; then
        echo "# osu AppImage: $(sha256sum /mnt/c/Users/scree/Downloads/osu.AppImage 2>/dev/null | awk '{print $1}')"
        echo "# osu executable: $(sha256sum "$OSU_TREE/usr/bin/osu!" | awk '{print $1}')"
    fi
    echo "#"
    echo "# format: package version arch deb_sha256 filename"
    sort -u "$PKG_TMP" | while IFS= read -r pkg; do
        [ -n "$pkg" ] || continue
        version=$(dpkg-query -W -f='${Version}' "$pkg" 2>/dev/null || true)
        arch=$(dpkg-query -W -f='${Architecture}' "$pkg" 2>/dev/null || true)
        [ -n "$version" ] || continue
        info=$(apt-cache show "$pkg=$version" 2>/dev/null | \
            awk -F': ' '$1=="SHA256"{s=$2} $1=="Filename"{f=$2} END{print s " " f}')
        sha=${info%% *}
        filename=${info#* }
        [ -n "$sha" ] && [ "$sha" != "$info" ] || { sha=-; filename=-; }
        printf '%s %s %s %s %s\n' "$pkg" "$version" "$arch" "$sha" "$filename"
        if [ -f "/usr/share/doc/$pkg/copyright" ]; then
            cp "/usr/share/doc/$pkg/copyright" \
                "$LICENSE_DIR/$(printf '%s' "$pkg" | tr '/:' '__').copyright"
        fi
    done
    echo "#"
    echo "# format: sha256 path"
    sort -k2 "$FILE_TMP"
    if [ "$WITH_OSU" = 1 ]; then
        echo "#"
        echo "# osu AppImage extracted tree is under /data/osu/app (316 MiB)."
    fi
} > "$DATA/linux-runtime/runtime-lock.txt"

rm -f "$PKG_TMP" "$FILE_TMP" "$LINK_TMP"
chmod 0755 "$DATA/users/vscode/run" "$DATA/users/osu/run" 2>/dev/null || true
sync
AVAIL_KIB=$(df -k --output=avail "$MOUNT" | tail -1 | tr -d ' ')
TREE_KIB=$(du -sk "$DATA" | awk '{print $1}')
umount "$MOUNT"
rmdir "$MOUNT"
MOUNT=
losetup -d "$LOOP"
LOOP=
if [ -n "$MESA_LOOP" ]; then losetup -d "$MESA_LOOP"; MESA_LOOP=; fi
note "image written: $IMAGE (tree $TREE_KIB KiB, free in filesystem $AVAIL_KIB KiB)"
note "image sha256: $(sha256sum "$IMAGE" | awk '{print $1}')"
note "image bytes: $(stat -c '%s' "$IMAGE")"
note "lock file: /data/linux-runtime/runtime-lock.txt"
