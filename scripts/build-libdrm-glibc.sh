#!/usr/bin/env bash
# Build the vendored libdrm 2.4.133 source as a glibc x86-64 runtime.
#
# This replaces the host libdrm shared libraries used by the glibc Mesa
# 26.3.1 virgl runtime.  The compiler and glibc are the Ubuntu 24.04 WSL
# glibc 2.39 environment, not a self-hosted OS build.
#
# Prerequisites in the WSL Ubuntu 24.04 builder:
#   apt-get install ninja-build libpciaccess-dev libudev-dev patchelf
#   Python venv with Meson and ninja; pass --meson from that venv
#
# Example:
#   bash scripts/build-libdrm-glibc.sh \
#     --source third_party/libdrm-2.4.133 \
#     --build-dir /root/libdrm-2.4.133-build \
#     --output build/libdrm-glibc-runtime \
#     --meson /root/mesa-venv/bin/meson
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-libdrm-glibc.sh --source DIR --build-dir DIR --output DIR [--meson PATH]
  --source     Vendored libdrm 2.4.133 source tree.
  --build-dir  WSL-local Meson build directory (removed and recreated).
  --output     Runtime root written with lib/libdrm*.so.*.
  --meson      Meson executable (default: meson in PATH).
EOF
}
die() { echo "build-libdrm-glibc: $*" >&2; exit 1; }
SOURCE=
BUILD=
OUTPUT=
MESON=$(command -v meson || true)
while [ "$#" -gt 0 ]; do
    case "$1" in
        --source) [ "$#" -ge 2 ] || die "missing --source"; SOURCE=$2; shift 2 ;;
        --build-dir) [ "$#" -ge 2 ] || die "missing --build-dir"; BUILD=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing --output"; OUTPUT=$2; shift 2 ;;
        --meson) [ "$#" -ge 2 ] || die "missing --meson"; MESON=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$SOURCE" ] || die "--source is required"
[ -n "$BUILD" ] || die "--build-dir is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$SOURCE/meson.build" ] || die "not a libdrm source tree: $SOURCE"
[ -n "$MESON" ] && [ -x "$MESON" ] || die "Meson not found; pass --meson"
for tool in ninja readelf patchelf; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
[ "$BUILD" != "/" ] || die "refusing to use / as --build-dir"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"

MESON_VERSION=$("$MESON" --version)
echo "build-libdrm-glibc: Meson $MESON_VERSION"
MESON_DIR=$(CDPATH= cd -- "$(dirname -- "$MESON")" && pwd)
export PATH="$MESON_DIR:$PATH"

rm -rf "$BUILD"
"$MESON" setup "$BUILD" "$SOURCE" \
  -Dbuildtype=release -Dstrip=true \
  -Dtests=false -Dman-pages=disabled -Dvalgrind=disabled
ninja -C "$BUILD" -j"${NINJA_JOBS:-4}"

rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib"
count=0
while IFS= read -r path; do
    [ -n "$path" ] || continue
    name=$(basename "$path")
    case "$name" in
        libdrm*.so.*) ;;
        *) continue ;;
    esac
    cp -L "$path" "$OUTPUT/lib/$name"
    count=$((count + 1))
done < <(find "$BUILD" -maxdepth 3 -type l -name 'libdrm*.so.*' -print | sort)
if [ "$count" -eq 0 ]; then
    while IFS= read -r path; do
        [ -n "$path" ] || continue
        name=$(basename "$path")
        cp -L "$path" "$OUTPUT/lib/$name"
        count=$((count + 1))
    done < <(find "$BUILD" -maxdepth 3 -type f -name 'libdrm.so.*' -print | sort)
fi
[ "$count" -gt 0 ] || die "no libdrm shared libraries found in $BUILD"
[ -f "$OUTPUT/lib/libdrm.so.2" ] || die "libdrm.so.2 was not produced"
for f in "$OUTPUT"/lib/libdrm*.so.*; do
    patchelf --set-rpath '$ORIGIN' "$f"
done

{
    echo 'glibc libdrm 2.4.133 runtime'
    for f in "$OUTPUT"/lib/*.so.*; do
        echo "$(basename "$f"): $(sha256sum "$f" | awk '{print $1}')"
    done
    echo "Built from: $SOURCE"
    echo "Meson: $MESON_VERSION"
} > "$OUTPUT/manifest.txt"
echo "build-libdrm-glibc: wrote $OUTPUT ($count libraries)"
