#!/usr/bin/env bash
# Boot the kernel in QEMU (headless, serial on stdio). Kills QEMU after TIMEOUT s.
set -uo pipefail
cd "$(dirname "$0")/.."

QEMU="/c/Program Files/qemu/qemu-system-x86_64.exe"
OVMF="C:/Program Files/qemu/share/edk2-x86_64-code.fd"
TIMEOUT="${TIMEOUT:-30}"
LOG="${LOG:-/tmp/serial.log}"

timeout "$TIMEOUT" "$QEMU" \
    -machine q35 -m 512 -smp "${SMP:-4}" \
    -device intel-iommu \
    -device pcie-root-port,id=rp1,chassis=1,slot=1 \
    -device pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1 \
    -netdev user,id=net0 \
    -device e1000e,netdev=net0,bus=rp1 \
    -device ich9-ahci,id=ahci2,bus=rp2 \
    -drive if=none,id=ahci-disk,format=raw,file=build/ext2-demo.img \
    -device ide-hd,drive=ahci-disk,bus=ahci2.0 \
    -drive if=pflash,format=raw,readonly=on,file="$OVMF" \
    -drive format=raw,file=fat:rw:esp \
    -serial stdio -serial null -display none -no-reboot \
    >"$LOG" 2>&1

cat "$LOG"
