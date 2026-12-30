#!/usr/bin/env bash
# Supervised OS run of the diagnostic Windows Blender launcher.
#
# This starts exactly one QEMU instance, waits for a WINE_BLENDER_MIN/BG/GUI
# serial marker, captures serial/QMP/QEMU/GPU logs and terminates QEMU. It is a
# host helper; it is not run automatically by any build step. Run only when no
# other QEMU is active.
#
# The ESP must be a WSL/host-build Limine ESP whose linux:smoke module is the
# Blender diagnostic launcher. /root/virgl-ubo is used by default for the
# alternate host virglrenderer (UBO fix); pass --stock-virgl to use the system
# library. The original WGL-probe runner and ESP are unchanged.

set -euo pipefail

# Match the working WSL host-GL setup used by the Linux Blender/Krita runs.
# Without this, Mesa's Gtk EGL display can fail before the guest Wine probe
# gets a usable GL context.
export GALLIUM_DRIVER="${GALLIUM_DRIVER:-d3d12}"

usage() {
    cat <<'EOF'
Usage: scripts/run-windows-blender-exe-qemu.sh \
  --esp <ESP directory> --image <data image> \
  [--timeout seconds] [--display gtk|none|egl-headless] \
  [--stock-virgl] [--smp N] [--mem MiB]
EOF
}

die() { echo "run-windows-blender-exe-qemu: $*" >&2; exit 1; }

ESP=
IMAGE=
TIMEOUT=1800
DISPLAY_MODE=gtk
ALT_VIRGL=1
SMP=8
MEM=4096

while [ "$#" -gt 0 ]; do
    case "$1" in
        --esp) [ "$#" -ge 2 ] || die "missing --esp"; ESP=$2; shift 2 ;;
        --image) [ "$#" -ge 2 ] || die "missing --image"; IMAGE=$2; shift 2 ;;
        --timeout) [ "$#" -ge 2 ] || die "missing --timeout"; TIMEOUT=$2; shift 2 ;;
        --display) [ "$#" -ge 2 ] || die "missing --display"; DISPLAY_MODE=$2; shift 2 ;;
        --stock-virgl) ALT_VIRGL=0; shift ;;
        --smp) [ "$#" -ge 2 ] || die "missing --smp"; SMP=$2; shift 2 ;;
        --mem) [ "$#" -ge 2 ] || die "missing --mem"; MEM=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help)" ;;
    esac
done

[ -n "$ESP" ] || die "--esp is required"
[ -n "$IMAGE" ] || die "--image is required"
[ -f "$ESP/linux-smoke.elf" ] || die "ESP missing linux-smoke.elf: $ESP"
[ -f "$ESP/limine.conf" ] || die "ESP missing limine.conf: $ESP"
[ -f "$IMAGE" ] || die "image not found: $IMAGE"
case "$DISPLAY_MODE" in
    gtk) DISPLAY_ARG=gtk,gl=on ;;
    none) DISPLAY_ARG=none ;;
    egl-headless) DISPLAY_ARG=egl-headless ;;
    *) die "bad --display: $DISPLAY_MODE" ;;
esac

if pgrep -f 'qemu-system-x86_64' >/dev/null 2>&1; then
    die "another qemu-system-x86_64 is already running; refusing to start a second QEMU"
fi

# Make the ESP path usable inside WSL.
ESP_REAL=$(readlink -f "$ESP")
IMAGE_REAL=$(readlink -f "$IMAGE")
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
OUT=${OUT:-/mnt/c/Users/scree/Desktop/os/build/windows-blender-exe-qemu-$STAMP}
mkdir -p "$OUT"
SERIAL="$OUT/serial.log"
QEMU_LOG="$OUT/qemu.log"
QEMU_ERR="$OUT/qemu.stderr.log"
QMP_INFO="$OUT/qmp-info.json"
MAPS="$OUT/virgl-host-maps.txt"
MAPS_LATE="$OUT/virgl-host-maps-after-gpu.txt"
DEBUG_LOG="$OUT/qemu-debug.log"
QMP=/tmp/os-wblender-exe-qmp-$STAMP.sock
VARS=/tmp/os-ovmf-wblender-exe-$STAMP-vars.fd
ALT_DIR=/tmp/wblender-exe-virgl-$STAMP
rm -f "$SERIAL" "$QMP" "$QEMU_LOG" "$QEMU_ERR" "$QMP_INFO" "$MAPS" "$MAPS_LATE"
cp /usr/share/OVMF/OVMF_VARS_4M.fd "$VARS"

if [ "$ALT_VIRGL" = 1 ] && [ -f /root/virgl-ubo/lib/x86_64-linux-gnu/libvirglrenderer.so.1.8.8 ]; then
    mkdir -p "$ALT_DIR"
    ln -sf /root/virgl-ubo/lib/x86_64-linux-gnu/libvirglrenderer.so.1.8.8 \
        "$ALT_DIR/libvirglrenderer.so.1"
    export LD_LIBRARY_PATH="$ALT_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    echo "host virglrenderer: alternate /root/virgl-ubo"
else
    echo "host virglrenderer: system"
fi

QPID=
cleanup() {
    if [ -n "$QPID" ] && kill -0 "$QPID" 2>/dev/null; then
        kill "$QPID" 2>/dev/null || true
        sleep 1
        kill -9 "$QPID" 2>/dev/null || true
    fi
    wait "$QPID" 2>/dev/null || true
    rm -f "$QMP" "$VARS"
    rm -rf "$ALT_DIR"
}
trap cleanup EXIT

echo "output directory: $OUT"
echo "starting QEMU display=$DISPLAY_MODE smp=$SMP mem=$MEM"
qemu-system-x86_64 -machine q35 -cpu Westmere -m "$MEM" -smp "$SMP" \
  -accel tcg,thread=multi,tb-size=1024 \
  -device intel-iommu \
  -device pcie-root-port,id=rp1,chassis=1,slot=1 \
  -device pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1 \
  -netdev user,id=net0 -device e1000e,netdev=net0,bus=rp1 \
  -device ich9-ahci,id=ahci2,bus=rp2 \
  -drive if=none,id=ahci-disk,format=raw,file="$IMAGE_REAL" \
  -device ide-hd,drive=ahci-disk,bus=ahci2.0 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file="$VARS" \
  -drive format=raw,file=fat:rw:"$ESP_REAL" \
  -serial file:"$SERIAL" -serial null \
  -qmp unix:"$QMP",server=on,wait=off \
  -d guest_errors,cpu_reset -D "$DEBUG_LOG" \
  -no-reboot -no-shutdown -display "$DISPLAY_ARG" \
  -device pcie-root-port,id=rp3,chassis=3,slot=3 \
  -device virtio-gpu-gl-pci,bus=rp3,iommu_platform=on,vectors=0 \
  >"$QEMU_LOG" 2>"$QEMU_ERR" &
QPID=$!
echo "qemu pid: $QPID"

for _ in $(seq 1 100); do
    [ -S "$QMP" ] && break
    kill -0 "$QPID" 2>/dev/null || break
    sleep 0.2
done
if kill -0 "$QPID" 2>/dev/null; then
    grep -E 'virglrenderer|libgbm' "/proc/$QPID/maps" 2>/dev/null | head -20 > "$MAPS" || true
fi
if [ -S "$QMP" ]; then
    python3 - "$QMP" "$QMP_INFO" <<'PY' || true
import json
import socket
import sys

sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.connect(sys.argv[1])
sock.settimeout(3)
stream = sock.makefile("rw")
stream.readline()  # QMP greeting
stream.write('{"execute":"qmp_capabilities"}\n')
stream.flush()
while True:
    line = stream.readline()
    if not line:
        raise SystemExit(1)
    message = json.loads(line)
    if "return" in message or "error" in message:
        break
results = {}
for command in ("query-status", "query-version", "query-pci", "query-cpus-fast", "query-block"):
    stream.write(json.dumps({"execute": command, "id": command}) + "\n")
    stream.flush()
    while True:
        line = stream.readline()
        if not line:
            raise SystemExit(1)
        message = json.loads(line)
        if message.get("id") == command:
            results[command] = message
            break
with open(sys.argv[2], "w", encoding="utf-8") as output:
    json.dump(results, output, indent=2)
PY
fi

RESULT=TIMEOUT
END=$((SECONDS + TIMEOUT))
while [ "$SECONDS" -lt "$END" ]; do
    if ! kill -0 "$QPID" 2>/dev/null; then
        RESULT=QEMU_EXITED
        break
    fi
    if [ -f "$SERIAL" ]; then
        if grep -aq 'linux-wine-blender: WINE_BLENDER_MIN PASS' "$SERIAL" ||
            grep -aq 'linux-wine-blender: WINE_BLENDER_BG PASS' "$SERIAL" ||
            grep -aq 'linux-wine-blender: WINE_BLENDER_GUI PASS' "$SERIAL"; then
            RESULT=PASS
            break
        fi
        if grep -aq 'linux-wine-blender: WINE_BLENDER_MIN FAILED' "$SERIAL" ||
            grep -aq 'linux-wine-blender: WINE_BLENDER_BG FAILED' "$SERIAL" ||
            grep -aq 'linux-wine-blender: WINE_BLENDER_GUI FAILED' "$SERIAL" ||
            grep -aq 'linux-wine-blender: WINE_BLENDER_MODE INVALID' "$SERIAL"; then
            RESULT=FAILED
            break
        fi
        if [ ! -s "$MAPS_LATE" ] &&
            grep -aq 'linux-wine-blender: running Windows Blender' "$SERIAL"; then
            grep -E 'virglrenderer|libgbm' "/proc/$QPID/maps" 2>/dev/null \
                > "$MAPS_LATE" || true
        fi
    fi
    sleep 5
done

if [ -f "$SERIAL" ]; then
    grep -a -E 'linux-wine-blender:|WINE_BLENDER|BLENDER_GUI|BLENDER_GPU|WAYLAND|wine|GL_RENDERER|GL_VERSION|CONTEXT|marker|segmentation|panic|fault' \
        "$SERIAL" | tail -80 > "$OUT/serial-summary.txt" || true
fi

sleep 2
kill "$QPID" 2>/dev/null || true
for _ in $(seq 1 20); do
    kill -0 "$QPID" 2>/dev/null || break
    sleep 0.5
done
kill -9 "$QPID" 2>/dev/null || true
wait "$QPID" 2>/dev/null || true
QPID=

echo "result: $RESULT"
if [ -f "$OUT/serial-summary.txt" ]; then
    echo "--- serial summary ---"
    cat "$OUT/serial-summary.txt"
else
    echo "no serial output"
fi
echo "--- host virgl map ---"
cat "$MAPS" 2>/dev/null || true
if [ -f "$MAPS_LATE" ]; then
    echo "--- host virgl map after GPU init ---"
    cat "$MAPS_LATE"
fi
exit 0

