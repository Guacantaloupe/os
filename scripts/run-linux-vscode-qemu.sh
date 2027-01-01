#!/usr/bin/env bash
# Start the VS Code-on-OS QEMU run.  This script does NOT stage images and must
# only be run when the shared QEMU/data-image queue is free.  Use
# wayland-only-vscode-version-esp for the headless --version gate and
# wayland-only-vscode-gui-esp for the GUI gate.
#
# Usage (from the WSL host):
#   nohup bash scripts/run-linux-vscode-qemu.sh version >/tmp/vscode-version-qemu.out 2>&1 &
#   nohup bash scripts/run-linux-vscode-qemu.sh gui     >/tmp/vscode-gui-qemu.out 2>&1 &
#
# Environment overrides:
#   VSCODE_QEMU_MEMORY_MIB=4096  VSCODE_QEMU_SMP=8  VSCODE_QEMU_ACCEL=tcg,thread=multi,tb-size=1024
#   VSCODE_QEMU_CPU=Westmere     VSCODE_QEMU_ALLOW_BUSY=1 (explicit override)
set -eu

MODE=${1:-gui}
case "$MODE" in
    version|gui) ;;
    *) echo "usage: $0 version|gui" >&2; exit 2 ;;
esac

REPO=/mnt/c/Users/scree/Desktop/os
ESP=$REPO/build/wayland-only-vscode-${MODE}-esp
IMAGE=/root/linux-apps-data-gpt.img
LOG=$REPO/build/qemu-wsl-vscode-${MODE}.log
ERR=$REPO/build/qemu-wsl-vscode-${MODE}.err
QMP=/tmp/os-vscode-${MODE}-qmp.sock
VARS=/tmp/os-ovmf-vscode-${MODE}-vars.fd
DEBUG=/root/qemu-vscode-${MODE}-debug.log

[ -f "$ESP/kernel.elf" ] || { echo "missing ESP: $ESP" >&2; exit 1; }
[ -f "$ESP/linux-smoke.elf" ] || { echo "missing launcher: $ESP/linux-smoke.elf" >&2; exit 1; }
[ -f "$ESP/os-wayland-compositor.elf" ] || { echo "missing compositor in $ESP" >&2; exit 1; }
[ -f "$IMAGE" ] || { echo "missing data image: $IMAGE" >&2; exit 1; }

if [ "${VSCODE_QEMU_ALLOW_BUSY:-0}" != 1 ]; then
    if pgrep -af qemu-system-x86_64 >/tmp/vscode-qemu-busy.txt 2>/dev/null; then
        echo "refusing to start: another qemu-system-x86_64 is running:" >&2
        cat /tmp/vscode-qemu-busy.txt >&2
        exit 2
    fi
fi
if grep -qF "$IMAGE" /proc/mounts 2>/dev/null; then
    echo "refusing to start: data image is mounted: $IMAGE" >&2
    exit 2
fi
for fd in /proc/[0-9]*/fd/*; do
    target=$(readlink "$fd" 2>/dev/null) || continue
    [ "$target" = "$IMAGE" ] && {
        echo "refusing to start: a process has the data image open: $IMAGE" >&2
        exit 2
    }
done

cp /usr/share/OVMF/OVMF_VARS_4M.fd "$VARS"
export GALLIUM_DRIVER="${GALLIUM_DRIVER:-d3d12}"
rm -f "$QMP" "$LOG" "$ERR"
{
    echo "mode=$MODE"
    echo "esp=$ESP"
    echo "image=$IMAGE"
    echo "qmp=$QMP"
    echo "serial=$LOG"
    echo "memory_mib=${VSCODE_QEMU_MEMORY_MIB:-4096}"
    echo "smp=${VSCODE_QEMU_SMP:-8}"
    echo "accel=${VSCODE_QEMU_ACCEL:-tcg,thread=multi,tb-size=1024}"
    echo "cpu=${VSCODE_QEMU_CPU:-Westmere}"
    echo "allowed_busy=${VSCODE_QEMU_ALLOW_BUSY:-0}"
    echo "started=$(date -Ins)"
} > "$REPO/build/vscode-qemu-${MODE}.header"
cat "$REPO/build/vscode-qemu-${MODE}.header"
exec qemu-system-x86_64 \
  -machine q35 \
  -cpu "${VSCODE_QEMU_CPU:-Westmere}" \
  -m "${VSCODE_QEMU_MEMORY_MIB:-4096}" \
  -smp "${VSCODE_QEMU_SMP:-8}" \
  -accel "${VSCODE_QEMU_ACCEL:-tcg,thread=multi,tb-size=1024}" \
  -device intel-iommu \
  -device pcie-root-port,id=rp1,chassis=1,slot=1 \
  -device pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1 \
  -netdev user,id=net0 -device e1000e,netdev=net0,bus=rp1 \
  -device ich9-ahci,id=ahci2,bus=rp2 \
  -drive if=none,id=ahci-disk,format=raw,file="$IMAGE" \
  -device ide-hd,drive=ahci-disk,bus=ahci2.0 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file="$VARS" \
  -drive format=raw,file=fat:rw:"$ESP" \
  -serial "file:$LOG" -serial null \
  -qmp unix:"$QMP",server=on,wait=off \
  -d guest_errors,cpu_reset -D "$DEBUG" \
  -no-reboot -no-shutdown \
  -display gtk,gl=on \
  -device pcie-root-port,id=rp3,chassis=3,slot=3 \
  -device virtio-gpu-gl-pci,bus=rp3,iommu_platform=on,vectors=0 \
  2>"$ERR"
