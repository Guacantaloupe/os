#!/usr/bin/env bash
# Build the glibc runtime closure for the B3 Blender headless GPU proof.
#
# Run inside the Ubuntu 24.04 / glibc 2.39 WSL builder. The output is merged
# into the Blender data image under /data/blender/lib:
#   * the host Mesa EGL/gallium stack is used as a glibc-compatible Mesa for
#     Blender; MESA_LOADER_DRIVER_OVERRIDE=virtio_gpu selects the virgl DRI
#     driver, which talks to the OS DRM render node;
#   * X11 and other direct Blender system DSOs are included to satisfy the
#     direct DT_NEEDED set (the headless EGL path does not open an X display);
#   * glibc loader/libc baseline DSOs are intentionally not copied; they come
#     from the OS glibc runtime boot modules.
#
# This is a host-runtime bridge for B3 bring-up. Replacing the host Mesa DSOs
# with a glibc-linked OS Mesa build is still required for a complete OS stack.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/stage-linux-blender-runtime.sh \
  --blender-root /path/to/blender-5.2.6-linux-x64 \
  --output /path/to/blender-runtime/rootfs
EOF
}

die() {
    echo "linux-blender-runtime: $*" >&2
    exit 1
}

BLENDER_ROOT=
OUTPUT=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --blender-root) [ "$#" -ge 2 ] || die "missing value for --blender-root"; BLENDER_ROOT=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$BLENDER_ROOT" ] || die "--blender-root is required"
[ -n "$OUTPUT" ] || die "--output is required"
[ -d "$BLENDER_ROOT/lib" ] || die "Blender lib directory not found: $BLENDER_ROOT/lib"
[ -f "$BLENDER_ROOT/lib/libblender_cpu_check.so" ] || \
    die "not an official Blender tree: $BLENDER_ROOT"
for tool in readelf ldconfig ldd awk sed find sort basename cp rm mkdir; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done

GLIBC_VERSION=$(getconf GNU_LIBC_VERSION 2>/dev/null || true)
[ "$GLIBC_VERSION" = "glibc 2.39" ] || \
    die "this closure must be computed on the glibc 2.39 baseline (found '$GLIBC_VERSION')"

rm -rf "$OUTPUT"
mkdir -p "$OUTPUT/lib/dri"
OUTPUT=$(cd "$OUTPUT" && pwd)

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

# Names already supplied by the official Blender lib/ directory win over a
# host copy, matching Blender's RUNPATH=$ORIGIN/lib search order.
declare -A BUNDLED=()
while IFS= read -r name; do
    [ -n "$name" ] || continue
    BUNDLED[$name]=1
done < <(find "$BLENDER_ROOT/lib" -maxdepth 1 \( -type f -o -type l \) -printf '%f\n')

SEEDS=(
    /usr/lib/x86_64-linux-gnu/libEGL.so.1
    /usr/lib/x86_64-linux-gnu/libGL.so.1
    /usr/lib/x86_64-linux-gnu/libGLX.so.0
    /usr/lib/x86_64-linux-gnu/libGLdispatch.so.0
    /usr/lib/x86_64-linux-gnu/libEGL_mesa.so.0
    /usr/lib/x86_64-linux-gnu/libstdc++.so.6
    /usr/lib/x86_64-linux-gnu/libutil.so.1
    /usr/lib/x86_64-linux-gnu/libuuid.so.1
    /usr/lib/x86_64-linux-gnu/libSM.so.6
    /usr/lib/x86_64-linux-gnu/libICE.so.6
    /usr/lib/x86_64-linux-gnu/libX11.so.6
    /usr/lib/x86_64-linux-gnu/libXext.so.6
    /usr/lib/x86_64-linux-gnu/libXrender.so.1
    /usr/lib/x86_64-linux-gnu/libXfixes.so.3
    /usr/lib/x86_64-linux-gnu/libXi.so.6
    /usr/lib/x86_64-linux-gnu/libxkbcommon.so.0
)
DRI_DRIVER=/usr/lib/x86_64-linux-gnu/dri/virtio_gpu_dri.so
for seed in "${SEEDS[@]}" "$DRI_DRIVER"; do
    [ -f "$seed" ] || die "required host library not found: $seed"
done

declare -A SEEN=()
QUEUE=()
for seed in "${SEEDS[@]}"; do QUEUE+=("$seed"); done

enqueue_dependencies() {
    local path=$1 dep
    while IFS= read -r dep; do
        [ -n "$dep" ] || continue
        QUEUE+=("$dep")
    done < <(ldd "$path" 2>/dev/null | sed -n 's/.*=> \(\/.*\) (0x[0-9a-f]*)$/\1/p')
}

while [ "${#QUEUE[@]}" -gt 0 ]; do
    path=${QUEUE[0]}
    QUEUE=("${QUEUE[@]:1}")
    [ -f "$path" ] || die "resolved dependency is missing: $path"
    name=$(basename "$path")
    if [ -n "${BASELINE_SET[$name]:-}" ]; then
        continue
    fi
    if [ -n "${BUNDLED[$name]:-}" ]; then
        continue
    fi
    if [ -n "${SEEN[$name]:-}" ]; then
        continue
    fi
    SEEN[$name]=1
    cp -L "$path" "$OUTPUT/lib/$name"
    enqueue_dependencies "$path"
done

cp -L "$DRI_DRIVER" "$OUTPUT/lib/dri/virtio_gpu_dri.so"
enqueue_dependencies "$OUTPUT/lib/dri/virtio_gpu_dri.so"
while [ "${#QUEUE[@]}" -gt 0 ]; do
    path=${QUEUE[0]}
    QUEUE=("${QUEUE[@]:1}")
    [ -f "$path" ] || die "DRI dependency is missing: $path"
    name=$(basename "$path")
    if [ -n "${BASELINE_SET[$name]:-}" ]; then continue; fi
    if [ -n "${BUNDLED[$name]:-}" ]; then continue; fi
    if [ -n "${SEEN[$name]:-}" ]; then continue; fi
    SEEN[$name]=1
    cp -L "$path" "$OUTPUT/lib/$name"
    enqueue_dependencies "$path"
done

cat > "$OUTPUT/egl_vendor.json" <<'EOF'
{
    "file_format_version" : "1.0.0",
    "ICD" : {
        "library_path" : "/data/blender/lib/libEGL_mesa.so.0"
    }
}
EOF

printf 'linux-blender-runtime: staged %d external DSOs + virtio_gpu_dri.so\n' "${#SEEN[@]}"
for required in libEGL.so.1 libEGL_mesa.so.0 libgallium-25.2.8-0ubuntu0.24.04.5.so \
                libLLVM.so.20.1 libGL.so.1 libstdc++.so.6 dri/virtio_gpu_dri.so; do
    [ -f "$OUTPUT/lib/$required" ] || die "closure is missing $required"
    printf '  %s\n' "$required"
done
printf '  egl_vendor.json\n'
