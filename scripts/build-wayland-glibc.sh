#!/usr/bin/env bash
# Build the vendored Wayland 1.26.0 client libraries and wayland-protocols
# 1.49 for the glibc Blender GUI runtime.
#
# This installs headers, pkg-config data, wayland-scanner and libraries into a
# WSL-local prefix (needed by glibc Mesa's Wayland platform) and writes the
# runtime libwayland-client/egl/cursor libraries to an output directory.
#
# Prerequisites in the WSL Ubuntu 24.04 builder:
#   apt-get install ninja-build pkg-config libffi-dev libexpat1-dev
#   a Python venv with Meson >= 1.5; pass its meson with --meson
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-wayland-glibc.sh \
  --wayland-source DIR --protocols-source DIR \
  --prefix DIR --output DIR [--meson PATH]
  --wayland-source    Vendored wayland-1.26.0 source.
  --protocols-source  Vendored wayland-protocols-1.49 source.
  --prefix            WSL-local install prefix for headers/pkg-config/scanner.
  --output            Runtime root written with lib/libwayland-client/egl/cursor.
  --meson             Meson executable (default: meson in PATH).
EOF
}
die() { echo "build-wayland-glibc: $*" >&2; exit 1; }
WAYLAND_SRC=
PROTOCOLS_SRC=
PREFIX=
OUTPUT=
MESON=$(command -v meson || true)
while [ "$#" -gt 0 ]; do
    case "$1" in
        --wayland-source) [ "$#" -ge 2 ] || die "missing --wayland-source"; WAYLAND_SRC=$2; shift 2 ;;
        --protocols-source) [ "$#" -ge 2 ] || die "missing --protocols-source"; PROTOCOLS_SRC=$2; shift 2 ;;
        --prefix) [ "$#" -ge 2 ] || die "missing --prefix"; PREFIX=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing --output"; OUTPUT=$2; shift 2 ;;
        --meson) [ "$#" -ge 2 ] || die "missing --meson"; MESON=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done
[ -n "$WAYLAND_SRC" ] || die "--wayland-source is required"
[ -n "$PROTOCOLS_SRC" ] || die "--protocols-source is required"
[ -n "$PREFIX" ] || die "--prefix is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$WAYLAND_SRC/meson.build" ] || die "not a Wayland source tree: $WAYLAND_SRC"
[ -f "$PROTOCOLS_SRC/meson.build" ] || die "not a wayland-protocols source tree: $PROTOCOLS_SRC"
[ -n "$MESON" ] && [ -x "$MESON" ] || die "Meson not found; pass --meson"
[ "$PREFIX" != "/" ] || die "refusing to use / as --prefix"
[ "$OUTPUT" != "/" ] || die "refusing to use / as --output"

MESON_DIR=$(CDPATH= cd -- "$(dirname -- "$MESON")" && pwd)
WAYLAND_BUILD="$PREFIX.wayland-build"
PROTOCOLS_BUILD="$PREFIX.protocols-build"
rm -rf "$PREFIX" "$WAYLAND_BUILD" "$PROTOCOLS_BUILD"
export PATH="$MESON_DIR:$PATH"
"$MESON" setup "$WAYLAND_BUILD" "$WAYLAND_SRC" --prefix="$PREFIX" \
  -Dlibraries=true -Dscanner=true -Dtests=false -Ddocumentation=false \
  -Ddtd_validation=false
"$MESON" install -C "$WAYLAND_BUILD"

export PATH="$PREFIX/bin:$MESON_DIR:$PATH"
export PKG_CONFIG_PATH="$PREFIX/lib/x86_64-linux-gnu/pkgconfig:$PREFIX/share/pkgconfig"
"$MESON" setup "$PROTOCOLS_BUILD" "$PROTOCOLS_SRC" --prefix="$PREFIX" \
  -Dtests=false
"$MESON" install -C "$PROTOCOLS_BUILD"

LIBDIR="$PREFIX/lib/x86_64-linux-gnu"
rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib"
for lib in libwayland-client.so.0 libwayland-egl.so.1 libwayland-cursor.so.0; do
    [ -e "$LIBDIR/$lib" ] || die "missing Wayland build output: $lib"
    cp -L "$LIBDIR/$lib" "$OUTPUT/lib/$lib"
done
echo "build-wayland-glibc: wrote $OUTPUT"
