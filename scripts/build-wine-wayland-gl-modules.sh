#!/usr/bin/env bash
# Build only the Unix modules that change when Wine 11.0's Wayland driver gains
# OpenGL/EGL support.
#
# The existing wayland-gui package was configured with --without-opengl. In
# Wine 11.0 that compile-time switch removes EGL from the Wayland driver
# (HAVE_LIBWAYLAND_EGL gates wl_egl_window_* in dlls/winewayland.drv/opengl.c)
# and removes SONAME_LIBEGL from win32u.so. The PE opengl32.dll already exists
# in the package and does not need a different build.
#
# This is a focused overlay builder, not a replacement for the full package
# build. It produces x86_64-unix/win32u.so, winewayland.so and opengl32.so that
# can be overlaid onto the pinned wayland-gui tree for host validation. The
# full-profile build is scripts/build-wine-wow64.sh --profile wayland-gui-gl.
#
# Run inside the pinned glibc 2.39 x86_64 builder with clang >= 19 (the pinned
# build used clang 20.1.2), lld-link, llvm-dlltool, make, flex, bison, perl,
# pkg-config, wayland-scanner, libwayland-dev (wayland-egl.h), libegl-dev and
# the wayland-gui font/wayland development packages.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-wine-wayland-gl-modules.sh \
  --source-archive wine-11.0.tar.xz \
  --sha256 <expected sha256> \
  --configure-args-file configure-wayland-gui-gl.args \
  --output <output directory> \
  [--jobs N] [--keep-unstripped]

The archive is verified and extracted under <output>/work, configured with the
given arguments, and only dlls/win32u/win32u.so, dlls/winewayland.drv/winewayland.so
and dlls/opengl32/opengl32.so are built and stripped into <output>/x86_64-unix.
EOF
}

die() {
    echo "wine-gl-modules: $*" >&2
    exit 1
}

need() {
    command -v "$1" >/dev/null 2>&1 || die "required tool not found: $1"
}

ARCHIVE=
EXPECTED_SHA256=
ARGS_FILE=
OUTPUT=
JOBS=
KEEP_UNSTRIPPED=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --source-archive) [ "$#" -ge 2 ] || die "missing value for --source-archive"; ARCHIVE=$2; shift 2 ;;
        --sha256) [ "$#" -ge 2 ] || die "missing value for --sha256"; EXPECTED_SHA256=$2; shift 2 ;;
        --configure-args-file) [ "$#" -ge 2 ] || die "missing value for --configure-args-file"; ARGS_FILE=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        --jobs) [ "$#" -ge 2 ] || die "missing value for --jobs"; JOBS=$2; shift 2 ;;
        --keep-unstripped) KEEP_UNSTRIPPED=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$ARCHIVE" ] || die "--source-archive is required"
[ -n "$EXPECTED_SHA256" ] || die "--sha256 is required"
[ -n "$ARGS_FILE" ] || die "--configure-args-file is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$ARCHIVE" ] || die "source archive not found: $ARCHIVE"
[ -f "$ARGS_FILE" ] || die "configure arguments file not found: $ARGS_FILE"
[ "$(uname -m)" = "x86_64" ] || die "this build must run on x86_64"
GLIBC_VERSION=$(getconf GNU_LIBC_VERSION 2>/dev/null || true)
[ "$GLIBC_VERSION" = "glibc 2.39" ] || \
    die "this build must match the G3 glibc 2.39 baseline (found '$GLIBC_VERSION')"

for tool in make clang clang++ lld-link llvm-dlltool llvm-strip flex bison perl \
            pkg-config python3 tar xz sha256sum readelf grep sed awk nm; do
    need "$tool"
done
CLANG_VERSION=$(clang -dumpversion 2>/dev/null || echo 0)
CLANG_MAJOR=${CLANG_VERSION%%.*}
case "$CLANG_MAJOR" in
    ''|*[!0-9]*) die "could not determine the clang major version" ;;
esac
[ "$CLANG_MAJOR" -ge 19 ] || die "clang $CLANG_VERSION is too old; use the pinned clang 20.1.2"

mkdir -p "$OUTPUT"
OUTPUT=$(cd "$OUTPUT" && pwd)
[ -n "$OUTPUT" ] && [ "$OUTPUT" != "/" ] || die "refusing unsafe output path"
WORK="$OUTPUT/work"
BUILD="$WORK/build"
STAGE="$OUTPUT/x86_64-unix"
mkdir -p "$WORK" "$STAGE"

ACTUAL_SHA256=$(sha256sum "$ARCHIVE" | awk '{print tolower($1)}')
EXPECTED_SHA256=$(printf '%s' "$EXPECTED_SHA256" | tr 'A-F' 'a-f')
[ "$ACTUAL_SHA256" = "$EXPECTED_SHA256" ] || \
    die "source SHA-256 mismatch: got $ACTUAL_SHA256, expected $EXPECTED_SHA256"

BASE=$(basename "$ARCHIVE" .tar.xz)
[ -n "$BASE" ] || die "could not derive source basename"
SRC="$WORK/$BASE"
rm -rf -- "$SRC" "$BUILD"
mkdir -p "$BUILD"
tar -xf "$ARCHIVE" -C "$WORK"
[ -f "$SRC/configure" ] || die "archive did not extract to $SRC"

args=()
while IFS= read -r line; do
    case "$line" in
        ''|'#'*) continue ;;
    esac
    args+=("$line")
done < "$ARGS_FILE"
[ "${#args[@]}" -gt 0 ] || die "no configure arguments in $ARGS_FILE"

export CC=${CC:-clang}
export CXX=${CXX:-clang++}
cd "$BUILD"
"$SRC/configure" "${args[@]}" > "$OUTPUT/configure.log" 2>&1 || {
    tail -n 60 "$OUTPUT/configure.log" >&2
    die "configure failed"
}

# These three Unix modules carry the EGL change. The PE modules and the rest of
# the Wine tree are reused from the pinned wayland-gui package by the overlay.
make -j"${JOBS:-4}" \
    dlls/win32u/win32u.so \
    dlls/winewayland.drv/winewayland.so \
    dlls/opengl32/opengl32.so > "$OUTPUT/make.log" 2>&1 || {
    tail -n 60 "$OUTPUT/make.log" >&2
    die "targeted Wine build failed"
}

win32u="$BUILD/dlls/win32u/win32u.so"
wayland="$BUILD/dlls/winewayland.drv/winewayland.so"
opengl="$BUILD/dlls/opengl32/opengl32.so"
for artifact in "$win32u" "$wayland" "$opengl"; do
    [ -f "$artifact" ] || die "target did not produce $artifact"
done
readelf -d "$wayland" | grep 'libwayland-egl\.so' >/dev/null || \
    die "winewayland.so was built without Wayland EGL support"
grep -a -q 'libEGL\.so\.1' "$win32u" || \
    die "win32u.so was built without SONAME_LIBEGL"
nm -D "$wayland" 2>/dev/null | grep 'wl_egl_window_create' >/dev/null || \
    die "winewayland.so does not reference wl_egl_window_create"

for pair in "win32u.so:$win32u" "winewayland.so:$wayland" "opengl32.so:$opengl"; do
    name=${pair%%:*}
    source=${pair#*:}
    if [ "$KEEP_UNSTRIPPED" -eq 1 ]; then
        cp -L "$source" "$STAGE/$name"
    else
        llvm-strip --strip-unneeded "$source" -o "$STAGE/$name"
    fi
    chmod 0644 "$STAGE/$name"
done

{
    echo "Wine 11.0 wayland-gui-gl Unix module overlay"
    echo "status: built-and-host-tested-not-os-verified"
    echo "source-archive-sha256: $ACTUAL_SHA256"
    echo "configure-arguments:"
    printf '  %s\n' "${args[@]}"
    echo "glibc: $GLIBC_VERSION"
    echo "clang: $(clang --version | sed -n 1p)"
    echo "unstripped: $KEEP_UNSTRIPPED"
    echo "module-sha256:"
    (cd "$STAGE" && sha256sum win32u.so winewayland.so opengl32.so)
    echo "winewayland-needed:"
    readelf -d "$STAGE/winewayland.so" | sed -n 's/.*Shared library: \[\(.*\)\]/  \1/p'
} > "$OUTPUT/overlay-manifest.txt"

echo "Built GL overlay modules in $STAGE"
echo "Manifest: $OUTPUT/overlay-manifest.txt"
