#!/usr/bin/env bash
# Build Wine 11.0 in the new-WoW64 configuration on a Linux x86_64 G3 builder.
#
# This script is intended to run inside an x86_64 Linux environment whose
# glibc matches the frozen G3 runtime (Ubuntu 24.04 noble, glibc 2.39), with
# LLVM/clang Windows targets, make, flex, bison and the profile's development
# packages available. It builds the 64-bit Unix host plus x86_64-windows and
# i386-windows PE modules; it never builds i386-unix or 32-bit Unix libraries.
#
# It does not accept or copy an unpacked SteamSetup payload. This is a Wine
# build/packaging helper, not a compatibility proof.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/build-wine-wow64.sh \
  --source-archive wine-11.0.tar.xz \
  --sha256 <expected sha256> \
  --configure-args-file configure-console-only.args \
  --profile console-only \
  --output <output directory> \
  [--jobs N]

The configure arguments file contains one argument per line. Blank lines
and lines beginning with '#' are ignored. The script verifies the source
hash, extracts into <output>/work, configures in-tree, builds, installs into
a DESTDIR, verifies the new-WoW64 module layout, and packages the staged
/system/wine directory tree.
EOF
}

die() {
    echo "wine-build: $*" >&2
    exit 1
}

need() {
    command -v "$1" >/dev/null 2>&1 || die "required tool not found: $1"
}

ARCHIVE=
EXPECTED_SHA256=
ARGS_FILE=
PROFILE=
OUTPUT=
JOBS=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --source-archive) [ "$#" -ge 2 ] || die "missing value for --source-archive"; ARCHIVE=$2; shift 2 ;;
        --sha256) [ "$#" -ge 2 ] || die "missing value for --sha256"; EXPECTED_SHA256=$2; shift 2 ;;
        --configure-args-file) [ "$#" -ge 2 ] || die "missing value for --configure-args-file"; ARGS_FILE=$2; shift 2 ;;
        --profile) [ "$#" -ge 2 ] || die "missing value for --profile"; PROFILE=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        --jobs) [ "$#" -ge 2 ] || die "missing value for --jobs"; JOBS=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$ARCHIVE" ] || die "--source-archive is required"
[ -n "$EXPECTED_SHA256" ] || die "--sha256 is required"
[ -n "$ARGS_FILE" ] || die "--configure-args-file is required"
[ -n "$PROFILE" ] || die "--profile is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -f "$ARCHIVE" ] || die "source archive not found: $ARCHIVE"
[ -f "$ARGS_FILE" ] || die "configure arguments file not found: $ARGS_FILE"
case "$PROFILE" in
    console-only|xwayland-gui|wayland-gui|wayland-gui-gl) ;;
    *) die "unsupported profile: $PROFILE" ;;
esac

[ "$(uname -m)" = "x86_64" ] || die "this profile must be built on x86_64"
GLIBC_VERSION=$(getconf GNU_LIBC_VERSION 2>/dev/null || true)
[ "$GLIBC_VERSION" = "glibc 2.39" ] || \
    die "this build must match the G3 glibc 2.39 baseline (found '$GLIBC_VERSION'); use an Ubuntu 24.04 noble builder/container"

for tool in make clang clang++ lld-link llvm-dlltool llvm-strip flex bison perl \
            pkg-config python3 tar xz sha256sum readelf find sort gzip; do
    need "$tool"
done

# clang 18.1.3 is known to crash while compiling Wine 11.0's
# dlls/msvcirt/x86_64-windows/msvcirt.o (frontend exit 139). The successful
# pinned build used clang 20.1.2; refuse the broken 18.x path up front.
CLANG_VERSION=$(clang -dumpversion 2>/dev/null || echo 0)
CLANG_MAJOR=${CLANG_VERSION%%.*}
case "$CLANG_MAJOR" in
    ''|*[!0-9]*) die "could not determine the clang major version" ;;
esac
if [ "$CLANG_MAJOR" -lt 19 ]; then
    die "clang $CLANG_VERSION is too old for the pinned Wine 11.0 build; use clang 20.1.2 (the isolated builder pins clang-20/lld-20/llvm-20)"
fi
LIBC6_PACKAGE=$(dpkg-query -W -f='${Version}' libc6 2>/dev/null || true)

# Fail early if clang lacks the Windows targets that Wine's PE build needs.
PROBE_DIR=$(mktemp -d)
trap 'rm -rf "$PROBE_DIR"' EXIT
printf 'int wine_pe_target_probe;\n' > "$PROBE_DIR/probe.c"
for target in i686-windows x86_64-windows; do
    clang --target="$target" -c "$PROBE_DIR/probe.c" -o "$PROBE_DIR/$target.obj" >/dev/null 2>&1 || \
        die "clang cannot compile for target $target"
done

mkdir -p "$OUTPUT"
OUTPUT=$(cd "$OUTPUT" && pwd)
[ -n "$OUTPUT" ] && [ "$OUTPUT" != "/" ] || die "refusing unsafe output path"
WORK="$OUTPUT/work"
STAGE="$WORK/stage"
LOGS="$WORK/logs"
mkdir -p "$WORK" "$LOGS"

ACTUAL_SHA256=$(sha256sum "$ARCHIVE" | awk '{print tolower($1)}')
EXPECTED_SHA256=$(printf '%s' "$EXPECTED_SHA256" | tr 'A-F' 'a-f')
[ "$ACTUAL_SHA256" = "$EXPECTED_SHA256" ] || \
    die "source SHA-256 mismatch: got $ACTUAL_SHA256, expected $EXPECTED_SHA256"

BASE=$(basename "$ARCHIVE" .tar.xz)
# Guard against a source basename containing a slash (impossible after
# basename) or an empty value; both would make the rm -rf target unsafe.
[ -n "$BASE" ] || die "could not derive extracted source directory name"
SRC="$WORK/$BASE"
rm -rf -- "$SRC" "$STAGE"
mkdir -p "$STAGE"
tar -xf "$ARCHIVE" -C "$WORK"
[ -d "$SRC" ] || die "archive did not extract to $SRC"
[ -f "$SRC/configure" ] || die "Wine configure script not found in $SRC"

args=()
while IFS= read -r line || [ -n "$line" ]; do
    line=${line%$'\r'}
    [ -z "$line" ] && continue
    case "$line" in
        \#*) continue ;;
    esac
    args+=("$line")
done < "$ARGS_FILE"
[ "${#args[@]}" -gt 0 ] || die "no configure arguments were read from $ARGS_FILE"

export CC="${CC:-clang}"
export CXX="${CXX:-clang++}"
# The runtime package does not need compiler debug information. Omitting -g
# keeps the WSL/builder disk image small; the configure arguments are still
# recorded verbatim in the build manifest.
export CFLAGS="${CFLAGS:--O2}"
export CXXFLAGS="${CXXFLAGS:--O2}"
export CROSSCFLAGS="${CROSSCFLAGS:--O2}"

{
    echo "Wine $BASE configure"
    echo "Host: $(uname -srm)"
    echo "glibc: $GLIBC_VERSION"
    echo "libc6-package: ${LIBC6_PACKAGE:-unknown}"
    echo "clang: $(clang --version 2>/dev/null | head -n 1)"
    echo "CC=$CC CXX=$CXX"
    echo "CFLAGS=$CFLAGS CXXFLAGS=$CXXFLAGS CROSSCFLAGS=$CROSSCFLAGS"
    printf 'configure argument: %s\n' "${args[@]}"
} > "$LOGS/configure-command.txt"

cd "$SRC"
echo "Configuring Wine $BASE (new WoW64: --enable-archs=i386,x86_64)."
if ! ./configure "${args[@]}" > "$LOGS/configure.log" 2>&1; then
    tail -n 100 "$LOGS/configure.log" >&2
    die "configure failed"
fi
[ -f Makefile ] || die "configure did not create a Makefile"

PE_LINE=$(grep -E '^PE_ARCHS[[:space:]]*=' Makefile | head -n 1 || true)
for arch in i386 x86_64; do
    case " $PE_LINE " in
        *" $arch "*) ;;
        *) die "configure did not enable PE architecture $arch ($PE_LINE)" ;;
    esac
done

JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}
echo "Building Wine with $JOBS job(s)."
if ! make -j"$JOBS" > "$LOGS/build.log" 2>&1; then
    tail -n 120 "$LOGS/build.log" >&2
    die "make failed"
fi
if ! make install DESTDIR="$STAGE" > "$LOGS/install.log" 2>&1; then
    tail -n 120 "$LOGS/install.log" >&2
    die "make install failed"
fi

PREFIX=$(printf '%s\n' "${args[@]}" | sed -n 's/^--prefix=//p' | head -n 1)
[ -n "$PREFIX" ] || die "configure arguments must include --prefix="
PREFIX=${PREFIX%/}
STAGE_PREFIX="$STAGE$PREFIX"
[ -d "$STAGE_PREFIX" ] || die "installed prefix not found: $STAGE_PREFIX"

for required in \
    bin/wine \
    bin/wineserver \
    lib/wine/x86_64-unix \
    lib/wine/x86_64-windows \
    lib/wine/i386-windows; do
    [ -e "$STAGE_PREFIX/$required" ] || die "new-WoW64 install is missing $required"
done
[ ! -d "$STAGE_PREFIX/lib/wine/i386-unix" ] || \
    die "unexpected i386-unix directory: this is not a new-WoW64-only build"

if [ "$PROFILE" = "xwayland-gui" ]; then
    find "$STAGE_PREFIX/lib/wine" -type f -name 'winex11.so' -print -quit | grep -q . || \
        die "xwayland-gui profile was requested but winex11.so was not built"
fi
case "$PROFILE" in
    wayland-gui|wayland-gui-gl)
        wayland_so=$(find "$STAGE_PREFIX/lib/wine" -type f -name 'winewayland.so' -print -quit)
        [ -n "$wayland_so" ] || die "$PROFILE profile was requested but winewayland.so was not built"
        find "$STAGE_PREFIX/lib/wine" -type f -name 'winex11.so' -print -quit | grep -q . && \
            die "$PROFILE profile unexpectedly built winex11.so; review the configure profile"
        if [ "$PROFILE" = "wayland-gui-gl" ]; then
            # With --with-opengl the Wayland driver must link the Wayland-EGL
            # window glue (HAVE_LIBWAYLAND_EGL is configure-gated), and the Unix
            # win32u must carry the dlopen'd EGL soname that opengl32 uses.
            readelf -d "$wayland_so" | grep 'libwayland-egl.so' >/dev/null || \
                die "wayland-gui-gl profile did not build Wayland EGL support into winewayland.so"
            win32u_so=$(find "$STAGE_PREFIX/lib/wine" -type f -name 'win32u.so' -print -quit)
            [ -n "$win32u_so" ] || die "wayland-gui-gl profile did not build win32u.so"
            grep -a -q 'libEGL\.so' "$win32u_so" || \
                die "wayland-gui-gl win32u.so does not reference libEGL.so; OpenGL was not enabled"
            [ "$(find "$STAGE_PREFIX/lib/wine" -type f -path '*-windows/opengl32.dll' -print -quit)" ] || \
                die "wayland-gui-gl profile did not build opengl32.dll"
        fi
        ;;
esac

# Record the ELF dependency closure. The package verification step must
# compare this list against the actual G3 root filesystem; do not infer
# missing runtime libraries from an absent entry here.
: > "$LOGS/elf-needed.txt"
while IFS= read -r -d '' file; do
    if readelf -h "$file" >/dev/null 2>&1; then
        {
            echo "== ${file#$STAGE_PREFIX/}"
            readelf -d "$file" 2>/dev/null | grep '(NEEDED)' || true
        } >> "$LOGS/elf-needed.txt"
    fi
done < <(find "$STAGE_PREFIX" -type f -print0)

PACKAGE="$OUTPUT/wine-11.0-wow64-$PROFILE.tar.gz"
echo "Packaging $PACKAGE (extract at / to materialize /system/wine/11.0)."
tar --sort=name --mtime='UTC 2026-01-13' --owner=0 --group=0 --numeric-owner \
    -C "$STAGE" -cf - "${PREFIX#/}" | gzip -n > "$PACKAGE"
PACKAGE_SHA256=$(sha256sum "$PACKAGE" | awk '{print $1}')

MANIFEST="$OUTPUT/build-manifest-$PROFILE.txt"
{
    echo "Wine 11.0 new-WoW64 build artifact"
    echo "status: built-and-staged-not-runtime-verified"
    echo "built-utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "profile: $PROFILE"
    echo "host: $(uname -srm)"
    echo "glibc: $GLIBC_VERSION"
    echo "libc6-package: ${LIBC6_PACKAGE:-unknown}"
    echo "clang: $(clang --version 2>/dev/null | head -n 1)"
    echo "lld-link: $(lld-link --version 2>/dev/null | head -n 1)"
    echo "source-archive-sha256: $ACTUAL_SHA256"
    echo "cc: $CC $($CC --version 2>/dev/null | head -n 1)"
    echo "cflags: CFLAGS=$CFLAGS CXXFLAGS=$CXXFLAGS CROSSCFLAGS=$CROSSCFLAGS"
    echo "configure-arguments:"
    printf '  %s\n' "${args[@]}"
    echo "installed-prefix: $STAGE_PREFIX"
    echo "module-directories:"
    find "$STAGE_PREFIX/lib/wine" -mindepth 1 -maxdepth 1 -type d -printf '  %f\n' | sort
    echo "staged-files-sha256:"
    find "$STAGE_PREFIX" -type f -print0 | sort -z | xargs -0 sha256sum | \
        sed "s#$STAGE_PREFIX/##"
    echo "package: $(basename "$PACKAGE")"
    echo "package-sha256: $PACKAGE_SHA256"
} > "$MANIFEST"

echo "Wine build completed: $MANIFEST"
echo "Package: $PACKAGE"
echo "Package SHA-256: $PACKAGE_SHA256"
echo "This is not a Wine runtime or SteamSetup acceptance result."
