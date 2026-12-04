#!/usr/bin/env bash
set -uo pipefail
cd "$(dirname "$0")/.."

QEMU="${QEMU:-/c/Program Files/qemu/qemu-system-aarch64.exe}"
OVMF="${OVMF:-C:/Program Files/qemu/share/edk2-aarch64-code.fd}"
TIMEOUT="${TIMEOUT:-30}"
LOG="${LOG:-/tmp/serial-aarch64.log}"

timeout "$TIMEOUT" "$QEMU" \
    -machine virt,gic-version=2,iommu=smmuv3 -cpu cortex-a72 -m 512 -smp 1 \
    -drive if=pflash,format=raw,readonly=on,file="$OVMF" \
    -drive format=raw,file=fat:rw:esp_aarch64 \
    -serial stdio -display none -no-reboot >"$LOG" 2>&1
cat "$LOG"
