#!/usr/bin/env bash
# Host-only (WSL2/Linux) smoke for the Wine 11.0 Wayland/EGL OpenGL path.
#
# This is NOT an OS result. It extracts a Wine package to /system/wine/11.0,
# optionally overlays the GL-enabled Unix modules, starts Weston headless, runs
# wineboot --init in a fresh prefix and runs the Win32 WGL/OpenGL probe. The
# probe must write wine-gl-test.marker with "wine opengl test PASS".
#
# A full wayland-gui-gl package can be used without --overlay. The host-validated
# 2026-12-29 result used the pinned wayland-gui package plus the overlay in
# build/wine-wayland-gl-overlay.
#
# WARNING: this removes and replaces /system/wine/11.0 and the chosen prefix on
# the machine where it runs. Run it in a disposable builder, not on the OS.

set -uo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/test-wine-wayland-gl-host.sh \
  --package <wine-11.0-wow64-wayland-gui[-gl].tar.gz> \
  --probe <wine-gl-x86_64.exe> \
  --output <log file> \
  [--overlay <directory containing x86_64-unix/win32u.so, winewayland.so, opengl32.so>] \
  [--prefix <Wine prefix>] [--timeout <seconds>]

Run inside an x86-64 Linux host with Weston installed. Results are host-only.
EOF
}

die() {
    echo "wine-wayland-gl-host: $*" >&2
    exit 1
}

PACKAGE=
PROBE=
OUTPUT=
OVERLAY=
PREFIX=/root/wine-wayland-gl-prefix
RUN_TIMEOUT=180

while [ "$#" -gt 0 ]; do
    case "$1" in
        --package) [ "$#" -ge 2 ] || die "missing value for --package"; PACKAGE=$2; shift 2 ;;
        --probe) [ "$#" -ge 2 ] || die "missing value for --probe"; PROBE=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || die "missing value for --output"; OUTPUT=$2; shift 2 ;;
        --overlay) [ "$#" -ge 2 ] || die "missing value for --overlay"; OVERLAY=$2; shift 2 ;;
        --prefix) [ "$#" -ge 2 ] || die "missing value for --prefix"; PREFIX=$2; shift 2 ;;
        --timeout) [ "$#" -ge 2 ] || die "missing value for --timeout"; RUN_TIMEOUT=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -f "$PACKAGE" ] || die "package not found: $PACKAGE"
[ -f "$PROBE" ] || die "probe not found: $PROBE"
[ -n "$OUTPUT" ] || die "--output is required"
for tool in tar weston timeout sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || die "required tool not found: $tool"
done
if [ -n "$OVERLAY" ]; then
    for module in win32u.so winewayland.so opengl32.so; do
        [ -f "$OVERLAY/x86_64-unix/$module" ] || die "overlay module missing: $OVERLAY/x86_64-unix/$module"
    done
fi

mkdir -p "$(dirname "$OUTPUT")"
exec > >(tee "$OUTPUT") 2>&1
echo "host wine wayland GL smoke start $(date -u +%Y-%m-%dT%H:%M:%SZ)"

WESTON_PID=
cleanup() {
    [ -n "$WESTON_PID" ] && kill "$WESTON_PID" 2>/dev/null
    wait "$WESTON_PID" 2>/dev/null
}
trap cleanup EXIT

rm -rf /system/wine/11.0
tar -xzf "$PACKAGE" -C /
echo "wine version: $(/system/wine/11.0/bin/wine --version 2>/dev/null || echo unavailable)"
if [ -n "$OVERLAY" ]; then
    echo "--- overlay GL modules ---"
    for module in win32u.so winewayland.so opengl32.so; do
        cp "$OVERLAY/x86_64-unix/$module" "/system/wine/11.0/lib/wine/x86_64-unix/$module"
        sha256sum "/system/wine/11.0/lib/wine/x86_64-unix/$module"
    done
fi

export XDG_RUNTIME_DIR
XDG_RUNTIME_DIR=$(mktemp -d /tmp/wine-gl-xdg.XXXXXX)
chmod 700 "$XDG_RUNTIME_DIR"
SOCKET=wine-gl-wayland
weston --backend=headless --socket="$SOCKET" --width=800 --height=600 \
    --idle-time=0 --no-config > "${XDG_RUNTIME_DIR}/weston.log" 2>&1 &
WESTON_PID=$!
sleep 3
if ! kill -0 "$WESTON_PID" 2>/dev/null; then
    echo "weston did not stay running"
    tail -n 60 "${XDG_RUNTIME_DIR}/weston.log"
    exit 3
fi

export WAYLAND_DISPLAY="$SOCKET"
unset DISPLAY
export WINEARCH=wow64
export WINEPREFIX="$PREFIX"
export WINESERVER=/system/wine/11.0/bin/wineserver
export WINEDLLPATH=/system/wine/11.0/lib/wine
export WINEDEBUG=-all
export WINEDLLOVERRIDES=mscoree,mshtml=
rm -rf "$PREFIX"
echo "--- wineboot ---"
timeout "$RUN_TIMEOUT" /system/wine/11.0/bin/wineboot --init
WINEBOOT_RC=$?
echo "wineboot_rc=$WINEBOOT_RC"

mkdir -p /root/wine-wayland-gl-tests
cp "$PROBE" /root/wine-wayland-gl-tests/
cd /root/wine-wayland-gl-tests
rm -f wine-gl-test.marker wine-gl-test.failed
echo "--- WGL/OpenGL probe ---"
timeout "$RUN_TIMEOUT" /system/wine/11.0/bin/wine "$(basename "$PROBE")"
PROBE_RC=$?
echo "probe_rc=$PROBE_RC"
RESULT=1
if [ -f wine-gl-test.marker ] && grep -q '^wine opengl test PASS$' wine-gl-test.marker; then
    echo "marker:"
    cat wine-gl-test.marker
    RESULT=0
else
    echo "marker missing or not PASS"
    [ -f wine-gl-test.failed ] && { echo "failed:"; cat wine-gl-test.failed; }
fi
/system/wine/11.0/bin/wineserver -k || true
echo "host wine wayland GL smoke done $(date -u +%Y-%m-%dT%H:%M:%SZ)"
exit "$RESULT"
