#!/usr/bin/env bash
# Fetch and assemble the pinned VLC 3.0.20 runtime for the OS /data/vlc tree.
#
# Official VideoLAN does not publish a Linux AppImage (no linux/ directory in
# the release tree).  This script uses the official Ubuntu 24.04 (noble)
# archive packages for vlc 3.0.20-3build6, pins every .deb by SHA-256 in
# scripts/linux-vlc-runtime.lock, and adds the extra host DSOs that the base
# VLC tree resolves through ldd (scripts/linux-vlc-runtime-dsos.txt).
#
# Run as root in the Ubuntu 24.04 / glibc 2.39 WSL builder:
#   scripts/fetch-linux-vlc-runtime.sh [--work DIR] [--output DIR] [--shim FILE]
#
# The result is a host-side tree.  It is NOT copied into the shared data image
# here: scripts/stage-linux-vlc-image.sh performs that merge, with an image
# backup and free-space check, when the image is not in use.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/fetch-linux-vlc-runtime.sh [options]
  --work DIR      Download/extraction work directory (default /root/vlc-3.0.20)
  --output DIR    Assembled runtime directory (default WORK/runtime)
  --shim FILE     Use a prebuilt libvlc-nonroot.so (default: build/vlc-launcher
                  copy if present, otherwise compile tests/linux_vlc_nonroot_shim.c)
  -h, --help      Show this help
EOF
}

die() { echo "fetch-linux-vlc-runtime: $*" >&2; exit 1; }

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
REPO_ROOT=$(cd "$SCRIPT_DIR/.." && pwd)
LOCK="$SCRIPT_DIR/linux-vlc-runtime.lock"
DSOS="$SCRIPT_DIR/linux-vlc-runtime-dsos.txt"
WORK=/root/vlc-3.0.20
OUTPUT=
SHIM=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --work) [ "$#" -ge 2 ] || die "missing value for --work"; WORK=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        --shim) [ "$#" -ge 2 ] || die "missing value for --shim"; SHIM=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -f "$LOCK" ] || die "lock file not found: $LOCK"
[ -f "$DSOS" ] || die "extra DSO list not found: $DSOS"
for tool in apt-get dpkg-deb sha256sum stat find cp rm mkdir cat awk readlink \
            getconf du wc dirname cut; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done

GLIBC=$(getconf GNU_LIBC_VERSION 2>/dev/null || true)
[ "$GLIBC" = "glibc 2.39" ] || \
    die "this runtime must be assembled on the glibc 2.39 baseline (found '$GLIBC')"
if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    [ "${ID:-}" = "ubuntu" ] && [ "${VERSION_CODENAME:-}" = "noble" ] || \
        die "the pinned packages target Ubuntu 24.04 noble (found ${PRETTY_NAME:-unknown})"
fi

WORK=$(mkdir -p "$WORK" && cd "$WORK" && pwd)
[ -n "$OUTPUT" ] || OUTPUT="$WORK/runtime"
mkdir -p "$WORK/debs" "$WORK/debs-extras"

echo "VLC runtime work directory: $WORK"
echo "Verifying 197 pinned .deb packages (117 base + 80 extra) ..."

downloaded=0
cached=0
while read -r sha size file pin group; do
    case "$sha" in ''|\#*) continue ;; esac
    case "$group" in
        base) dir="$WORK/debs" ;;
        extra) dir="$WORK/debs-extras" ;;
        *) die "unknown package group '$group'" ;;
    esac
    deb="$dir/$file"
    if [ ! -f "$deb" ]; then
        echo "downloading $pin"
        (cd "$dir" && apt-get download "$pin") || die "apt-get download failed for $pin"
        downloaded=$((downloaded + 1))
    else
        cached=$((cached + 1))
    fi
    [ -f "$deb" ] || die "expected package was not produced: $deb"
    actual_sha=$(sha256sum "$deb" | cut -d' ' -f1)
    actual_size=$(stat -c %s "$deb")
    [ "$actual_sha" = "$sha" ] || die "SHA-256 mismatch for $file: $actual_sha"
    [ "$actual_size" = "$size" ] || die "size mismatch for $file: $actual_size"
done < "$LOCK"
echo "downloaded=$downloaded cached=$cached"

echo "Extracting packages ..."
rm -rf "$WORK/rootfs" "$WORK/rootfs-extras"
mkdir -p "$WORK/rootfs" "$WORK/rootfs-extras"
while read -r sha size file pin group; do
    case "$sha" in ''|\#*) continue ;; esac
    case "$group" in
        base) out="$WORK/rootfs" ;;
        extra) out="$WORK/rootfs-extras" ;;
        *) die "unknown package group '$group'" ;;
    esac
    dpkg-deb -x "$WORK/$( [ "$group" = base ] && echo debs || echo debs-extras )/$file" "$out"
done < "$LOCK"

echo "Assembling $OUTPUT ..."
case "$OUTPUT" in
    /|/root|/data|/usr|/etc) die "refusing unsafe --output path: $OUTPUT" ;;
esac
rm -rf "$OUTPUT"
mkdir -p "$OUTPUT"
cp -a "$WORK/rootfs/." "$OUTPUT/"
# Documentation and desktop-build extras are not needed by the runtime.
rm -rf "$OUTPUT/usr/share/doc" "$OUTPUT/usr/share/lintian" \
       "$OUTPUT/usr/share/bug" "$OUTPUT/usr/share/apport" \
       "$OUTPUT/usr/share/man" "$OUTPUT/usr/share/zsh"

# QtWayland is staged as a Qt *client* QPA subset for the VLC Qt interface.
# The package also ships QtWayland compositor integration plugins, which need
# libQt5WaylandCompositor + QtQml/QtQuick; VLC does not use them.  Keep the
# client platform plugins (wayland/wayland-egl), client shell/graphics
# integration plugins and the libbradient decoration plugin, and prune only the
# server-side and optional XComposite/Vulkan integrations whose libraries are
# not part of the VLC-plus-Blender runtime.
QT_PLUGINS="$OUTPUT/usr/lib/x86_64-linux-gnu/qt5/plugins"
rm -rf "$QT_PLUGINS/wayland-graphics-integration-server"
rm -f "$QT_PLUGINS/platforms/libqwayland-xcomposite-egl.so" \
      "$QT_PLUGINS/platforms/libqwayland-xcomposite-glx.so"
rm -f "$QT_PLUGINS/wayland-graphics-integration-client/libxcomposite-egl.so" \
      "$QT_PLUGINS/wayland-graphics-integration-client/libxcomposite-glx.so" \
      "$QT_PLUGINS/wayland-graphics-integration-client/libvulkan-server.so"

while read -r soname dir pkg; do
    [ -n "$soname" ] || continue
    if [ "$dir" = "." ]; then
        src="$WORK/rootfs-extras/usr/lib/x86_64-linux-gnu/$soname"
    else
        src="$WORK/rootfs-extras/usr/lib/x86_64-linux-gnu/$dir/$soname"
    fi
    [ -e "$src" ] || die "extra DSO source is missing: $src (from $pkg)"
    target="$OUTPUT/usr/lib/x86_64-linux-gnu/$dir/$soname"
    mkdir -p "$(dirname "$target")"
    cp -L "$src" "$target"
done < "$DSOS"

if [ -n "$SHIM" ]; then
    [ -f "$SHIM" ] || die "shim not found: $SHIM"
    cp -f "$SHIM" "$OUTPUT/libvlc-nonroot.so"
elif [ -f "$REPO_ROOT/build/vlc-launcher/libvlc-nonroot.so" ]; then
    cp -f "$REPO_ROOT/build/vlc-launcher/libvlc-nonroot.so" "$OUTPUT/libvlc-nonroot.so"
else
    command -v gcc >/dev/null 2>&1 || \
        die "no prebuilt shim and gcc is unavailable; run scripts/build-linux-vlc-launcher.ps1 first"
    gcc -shared -fPIC -fno-stack-protector -O2 -nostdlib \
        -o "$OUTPUT/libvlc-nonroot.so" "$REPO_ROOT/tests/linux_vlc_nonroot_shim.c"
fi
[ -f "$OUTPUT/libvlc-nonroot.so" ] || die "the uid shim is missing from the runtime"
SHIM_SHA=$(sha256sum "$OUTPUT/libvlc-nonroot.so" | cut -d' ' -f1)

for f in \
    usr/bin/vlc \
    usr/lib/x86_64-linux-gnu/libvlc.so.5 \
    usr/lib/x86_64-linux-gnu/libvlccore.so.9 \
    usr/lib/x86_64-linux-gnu/vlc/plugins/video_output/libgl_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/video_output/libegl_wl_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/video_output/libwl_shm_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/audio_output/libadummy_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/demux/libwav_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/codec/libavcodec_plugin.so \
    usr/lib/x86_64-linux-gnu/vlc/plugins/gui/libqt_plugin.so \
    usr/lib/x86_64-linux-gnu/libQt5WaylandClient.so.5 \
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-generic.so \
    usr/lib/x86_64-linux-gnu/qt5/plugins/platforms/libqwayland-egl.so \
    usr/share/vlc/lua; do
    [ -e "$OUTPUT/$f" ] || die "runtime is missing $f"
done
while read -r soname dir pkg; do
    target="$OUTPUT/usr/lib/x86_64-linux-gnu/$dir/$soname"
    [ -e "$target" ] || die "runtime is missing extra DSO $soname"
done < "$DSOS"

cat > "$OUTPUT/README.integration" <<EOF
VLC 3.0.20 (Ubuntu 24.04 noble, vlc 3.0.20-3build6) runtime for the OS /data image.
Provenance: official Ubuntu archive packages, pinned by SHA-256 in
scripts/linux-vlc-runtime.lock (117 base packages + 80 extra DSO packages).
The QtWayland QPA client subset is qtwayland5 5.15.13-1 plus
libqt5waylandclient5 5.15.13-1; its server/compositor and XComposite/Vulkan
integrations are intentionally pruned.
Official VideoLAN Linux AppImage: none published; the sampled 3.0.x release
directories (3.0.7-3.0.24, except the failed 3.0.9 fetch) have no linux/ or
AppImage entry.
glibc baseline (not included): libc6 2.39-0ubuntu8.14 and the boot-module DSOs.
Shared runtime DSOs expected from /data/blender/lib: libwayland-client/egl/cursor,
libEGL/libGL/libGLX/libGLdispatch, libdrm, libX11/xcb, libxkbcommon, libglib-2.0,
libfreetype, libasound, libstdc++, libresolv/libgcc_s, and the rest of that tree.
Launcher library path: /data/vlc/usr/lib/x86_64-linux-gnu,
/data/vlc/usr/lib/x86_64-linux-gnu/vlc,
/data/vlc/usr/lib/x86_64-linux-gnu/pulseaudio, /data/vlc/usr/lib, /data/blender/lib.
Plugins: VLC_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/vlc/plugins,
VLC_DATA_PATH=/data/vlc/usr/share/vlc.
Temporary UID workaround: /data/vlc/libvlc-nonroot.so (LD_PRELOAD) reports uid 1000.
The OS hardcodes getuid()=0 and has no setuid; VLC refuses euid 0 unless built
with ALLOW_RUN_AS_ROOT. Remove the shim when the OS gains a uid model or VLC is
rebuilt with ALLOW_RUN_AS_ROOT. It is not a security boundary.
Qt5 Wayland GUI client subset included: qtwayland5 5.15.13-1 (client QPA
plugins wayland/wayland-egl, client shell/graphics integration and the
libbradient decoration) and libqt5waylandclient5 5.15.13-1.  The GUI launcher sets
QT_PLUGIN_PATH=/data/vlc/usr/lib/x86_64-linux-gnu/qt5/plugins,
QT_QPA_PLATFORM=wayland, WAYLAND_DISPLAY=/os-wayland-0 and XDG_RUNTIME_DIR
under /data/users/vlc/run.  Wayland client/EGL/XKB and GL libraries are the
existing /data/blender/lib shared closure; the compositor/QtQuick/QML server
side of qtwayland5 is not staged because VLC uses QtWayland only as a client.
Shim SHA-256: $SHIM_SHA
EOF

symlink_count=$(find "$OUTPUT" -type l | wc -l)
file_count=$(find "$OUTPUT" -type f | wc -l)
bytes=$(du -sb "$OUTPUT" | cut -f1)
printf 'Assembled VLC runtime: %s\n' "$OUTPUT"
printf '  files=%s symlinks=%s size=%s bytes (~%s MiB)\n' \
    "$file_count" "$symlink_count" "$bytes" "$((bytes / 1048576))"
printf '  shim SHA-256: %s\n' "$SHIM_SHA"
printf '  the lwext4 /data filesystem is file/directory-only; the image staging\n'
printf '  script materializes symlinks as regular files during the merge.\n'
