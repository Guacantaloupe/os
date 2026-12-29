#!/usr/bin/env bash
# Build the exact external DSO closure for the Wine 11.0 wayland-gui runtime.
#
# Run inside the pinned glibc 2.39 x86_64 builder after Wine has been installed
# to a stage tree. The script walks Wine's ELF files, recursively resolves every
# DT_NEEDED soname that is not provided by Wine itself or the already-staged
# glibc baseline, and copies the resolved DSOs as gui-<soname>. The OS boot
# runner turns each gui-<soname> into Limine module lib:<soname>; the kernel
# module VFS is flat, so names must be exact sonames.
#
# X11/XCB DSOs are recorded as an error for this profile: wayland-gui must not
# silently grow an X11 dependency.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-wine-wayland-runtime.sh \
  --wine-root /path/to/stage/system/wine/11.0 \
  --output /path/to/wine-gui-runtime \
  [--fonts-output /path/to/wine-gui-runtime/fonts]
EOF
}

die() {
    echo "wine-wayland-runtime: $*" >&2
    exit 1
}

WINE_ROOT=
OUTPUT=
FONTS_OUTPUT=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --wine-root) [ "$#" -ge 2 ] || die "missing value for --wine-root"; WINE_ROOT=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        --fonts-output) [ "$#" -ge 2 ] || die "missing value for --fonts-output"; FONTS_OUTPUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$WINE_ROOT" ] || die "--wine-root is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -d "$WINE_ROOT/lib/wine/x86_64-unix" ] || die "Wine x86_64-unix stage tree not found: $WINE_ROOT"
[ -f "$WINE_ROOT/lib/wine/x86_64-unix/winewayland.so" ] || \
    die "winewayland.so is missing: this is not a wayland-gui Wine tree"
for tool in readelf ldconfig dpkg-query sha256sum awk sed find sort realpath; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done

GLIBC_VERSION=$(getconf GNU_LIBC_VERSION 2>/dev/null || true)
[ "$GLIBC_VERSION" = "glibc 2.39" ] || \
    die "this closure must be computed on the glibc 2.39 G3 baseline (found '$GLIBC_VERSION')"
LIBC6_PACKAGE=$(dpkg-query -W -f='${Version}' libc6 2>/dev/null || true)
[ "$LIBC6_PACKAGE" = "2.39-0ubuntu8.14" ] || \
    die "builder libc6 mismatch: got '$LIBC6_PACKAGE', expected 2.39-0ubuntu8.14"

mkdir -p "$OUTPUT"
OUTPUT=$(cd "$OUTPUT" && pwd)
[ "$OUTPUT" != "/" ] || die "refusing unsafe output path"
rm -f "$OUTPUT"/gui-*.so*

# DSOs already provided by build/wine-wow64/os-glibc-runtime and loaded from the
# kernel's lib:<soname> namespace. Do not duplicate or silently replace them.
BASELINE=(
    ld-linux-x86-64.so.2
    libc.so.6
    libm.so.6
    libdl.so.2
    libpthread.so.0
    librt.so.1
    libresolv.so.2
    libgcc_s.so.1
)

declare -A BASELINE_SET=()
for soname in "${BASELINE[@]}"; do BASELINE_SET[$soname]=1; done

# Wine's own Unix modules are loaded by its loader from the Wine tree, not /lib.
declare -A WINE_INTERNAL=()
while IFS= read -r -d '' file; do
    WINE_INTERNAL[$(basename "$file")]=1
done < <(find "$WINE_ROOT/lib/wine" -type f \( -path '*-unix/*' -o -path '*-windows/*' \) -print0)

declare -A SEEN=()
declare -A LDCACHE=()
while IFS= read -r line; do
    name=${line%% *}
    path=${line##* }
    [ -n "$name" ] || continue
    [ -n "${LDCACHE[$name]:-}" ] || LDCACHE[$name]=$path
done < <(ldconfig -p | sed -n 's/^[[:space:]]*\([^ ]*\) .* => \(.*\)$/\1 \2/p')

resolve_soname() {
    local soname=$1
    if [ -n "${LDCACHE[$soname]:-}" ] && [ -f "${LDCACHE[$soname]}" ]; then
        printf '%s\n' "${LDCACHE[$soname]}"
        return 0
    fi
    local candidate
    for candidate in "/lib/x86_64-linux-gnu/$soname" "/usr/lib/x86_64-linux-gnu/$soname" \
                     "/lib64/$soname" "/lib/$soname" "/usr/lib/$soname"; do
        if [ -f "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

enqueue_needed() {
    local path=$1 soname
    while IFS= read -r soname; do
        [ -n "$soname" ] || continue
        QUEUE+=("$soname")
    done < <(readelf -d "$path" 2>/dev/null | sed -n 's/.*(NEEDED).*Shared library: \[\(.*\)\]/\1/p')
}

QUEUE=()
# Wine loads FreeType and fontconfig with dlopen(), so they are not DT_NEEDED
# entries of any Wine ELF. Seed the queue with the sonames compiled into the
# wayland-gui Window driver; the closure below then pulls in all of their
# transitive DT_NEEDED libraries.
QUEUE+=(libfontconfig.so.1 libfreetype.so.6)
while IFS= read -r -d '' file; do
    if readelf -h "$file" >/dev/null 2>&1; then
        enqueue_needed "$file"
    fi
done < <(find "$WINE_ROOT" -type f -print0)

MISSING=()
X11_SEEN=()
MANIFEST_ROWS=()
while [ "${#QUEUE[@]}" -gt 0 ]; do
    soname=${QUEUE[0]}
    QUEUE=("${QUEUE[@]:1}")
    [ -n "${SEEN[$soname]:-}" ] && continue
    SEEN[$soname]=1
    [ "$soname" = "linux-vdso.so.1" ] && continue
    [ -n "${BASELINE_SET[$soname]:-}" ] && continue
    [ -n "${WINE_INTERNAL[$soname]:-}" ] && continue
    if [[ "$soname" != [A-Za-z0-9._+-]* ]] || [[ "$soname" == *[^A-Za-z0-9._+-]* ]]; then
        die "unexpected DT_NEEDED soname: $soname"
    fi
    if [[ "$soname" == libX11.so.* || "$soname" == libXext.so.* || "$soname" == libxcb.so.* || \
          "$soname" == libXau.so.* || "$soname" == libXdmcp.so.* || "$soname" == libXrender.so.* || \
          "$soname" == libXfixes.so.* || "$soname" == libXrandr.so.* || "$soname" == libXcursor.so.* || \
          "$soname" == libXinerama.so.* || "$soname" == libXi.so.* || "$soname" == libXcomposite.so.* ]]; then
        X11_SEEN+=("$soname")
    fi
    if ! resolved=$(resolve_soname "$soname"); then
        MISSING+=("$soname")
        continue
    fi
    cp -L -- "$resolved" "$OUTPUT/gui-$soname"
    chmod 0644 "$OUTPUT/gui-$soname"
    enqueue_needed "$resolved"
    canonical=$(realpath "$resolved")
    package=$(dpkg-query -S "$canonical" 2>/dev/null | head -n 1 | sed 's/: .*//')
    staged_path="$OUTPUT/gui-$soname"
    # Report the materialized file, not the builder symlink's link-text length.
    MANIFEST_ROWS+=("$soname|$resolved|$package|$(sha256sum "$staged_path" | awk '{print $1}')|$(stat -c %s "$staged_path")")
done

[ "${#MISSING[@]}" -eq 0 ] || die "unresolved DT_NEEDED libraries: ${MISSING[*]}"
[ "${#X11_SEEN[@]}" -eq 0 ] || die "wayland-gui closure unexpectedly requires X11/XCB libraries: ${X11_SEEN[*]}"

FONT_ROWS=()
if [ -n "$FONTS_OUTPUT" ]; then
    [ -d /usr/share/fonts/truetype/dejavu ] || \
        die "fonts-dejavu-core is not installed in the builder"
    mkdir -p "$FONTS_OUTPUT"
    rm -f "$FONTS_OUTPUT"/*.ttf
    while IFS= read -r font; do
        cp -L -- "$font" "$FONTS_OUTPUT/"
        FONT_ROWS+=("$(basename "$font")|$(sha256sum "$font" | awk '{print $1}')|$(stat -c %s "$font")")
    done < <(find /usr/share/fonts/truetype/dejavu -maxdepth 1 -type f -name '*.ttf' | sort)
    if [ -f /usr/share/doc/fonts-dejavu-core/copyright ]; then
        cp -L -- /usr/share/doc/fonts-dejavu-core/copyright "$FONTS_OUTPUT/DejaVu-LICENSE.txt"
    fi
    [ "${#FONT_ROWS[@]}" -gt 0 ] || die "no DejaVu fonts were staged"
fi

MANIFEST="$OUTPUT/wine-gui-runtime.manifest.txt"
# OpenGL is a dlopen dependency of win32u.so, not a DT_NEEDED edge, so it does
# not appear in the closure above. Record it and require the launch-time
# environment to provide the glibc Mesa libEGL/vendor instead of silently
# copying a builder libEGL into the OS module namespace.
OPENGL_DLOPEN=none
if [ -f "$WINE_ROOT/lib/wine/x86_64-unix/win32u.so" ] && \
   grep -a -q 'libEGL\.so\.1' "$WINE_ROOT/lib/wine/x86_64-unix/win32u.so"; then
    OPENGL_DLOPEN=libEGL.so.1
fi
{
    echo "Wine 11.0 wayland-gui runtime closure"
    echo "status: staged-not-yet-os-verified"
    echo "wine-root: $WINE_ROOT"
    echo "host: $(uname -srm)"
    echo "glibc: $GLIBC_VERSION"
    echo "libc6-package: $LIBC6_PACKAGE"
    echo "wayland-driver-sha256: $(sha256sum "$WINE_ROOT/lib/wine/x86_64-unix/winewayland.so" | awk '{print $1}')"
    echo "baseline-glibc-modules: ${BASELINE[*]}"
    echo "explicit-dlopen-roots: libfontconfig.so.1 libfreetype.so.6"
    echo "opengl-dlopen-root: $OPENGL_DLOPEN"
    echo "opengl-note: libEGL is a dlopen root and is deliberately not part of this DT_NEEDED closure; a Wine OpenGL launch must expose the glibc Mesa libEGL plus its EGL vendor/JSON (as the Linux Blender launcher does) through the process environment"
    echo "external-dso-count: ${#MANIFEST_ROWS[@]}"
    echo "external-dso-row-format: soname|builder-source-path|dpkg-package|sha256|bytes"
    if [ "${#MANIFEST_ROWS[@]}" -gt 0 ]; then
        printf '%s\n' "${MANIFEST_ROWS[@]}" | sort
    fi
    if [ -n "$FONTS_OUTPUT" ]; then
        echo "fonts-output: $FONTS_OUTPUT"
        echo "font-row-format: filename|sha256|bytes"
        printf '%s\n' "${FONT_ROWS[@]}"
    fi
    echo "x11-dso-count: ${#X11_SEEN[@]}"
} > "$MANIFEST"

echo "Staged ${#MANIFEST_ROWS[@]} external DSOs as gui-<soname> in $OUTPUT"
echo "Manifest: $MANIFEST"
