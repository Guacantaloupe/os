#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

LLVM="${LLVM:-/c/Program Files/LLVM/bin}"
CLANG="$LLVM/clang.exe"
LD="$LLVM/ld.lld.exe"

CFLAGS=(
    --target=x86_64-unknown-none
    -std=c11 -O2 -g -Wall -Wextra -Wno-missing-braces
    -ffreestanding -fstack-protector-strong -fno-pic
    -mcmodel=kernel -mno-red-zone
    -mno-mmx -mno-sse -mno-sse2 -mno-avx -msoft-float -mgeneral-regs-only
    -nostdlib -c
)

rm -rf build esp
mkdir -p build/user esp/EFI/BOOT
node scripts/make-driver-manifest.js config/driver-uart.json \
    build/driver-uart.manifest
node scripts/make-driver-manifest.js config/driver-ahci-dma-test.json \
    build/driver-ahci-dma-test.manifest

# Root task (ring-3 program), loaded as an independent Limine module.
"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -g -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small -mno-red-zone \
    -mno-mmx -mno-avx -nostdlib -c \
    -o build/user/user.o kernel/user/user.c
"$LD" -T kernel/user/user.ld -o build/user/user.elf build/user/user.o
"$LLVM/llvm-objcopy.exe" -O binary build/user/user.elf build/user/user.bin

"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -g -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small -mno-red-zone \
    -mno-mmx -mno-avx -nostdlib -c \
    -o build/user/driver.o kernel/user/driver.c
"$LD" -T kernel/user/user.ld -o build/user/driver.elf build/user/driver.o
"$LLVM/llvm-objcopy.exe" -O binary build/user/driver.elf build/user/driver.bin

"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -g -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small -mno-red-zone \
    -mno-mmx -mno-avx -nostdlib -c \
    -o build/user/ahci_dma_test.o kernel/user/ahci_dma_test.c
"$LD" -T kernel/user/user.ld -o build/user/ahci-dma-test.elf build/user/ahci_dma_test.o
"$LLVM/llvm-objcopy.exe" -O binary build/user/ahci-dma-test.elf build/user/ahci-dma-test.bin

"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -g -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small -mno-red-zone \
    -mno-mmx -mno-avx -nostdlib -c \
    -o build/user/supervisor.o kernel/user/supervisor.c
"$LD" -T kernel/user/user.ld -o build/user/supervisor.elf build/user/supervisor.o
"$LLVM/llvm-objcopy.exe" -O binary build/user/supervisor.elf build/user/supervisor.bin

"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -g -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small -mno-red-zone \
    -mno-mmx -mno-avx -nostdlib -c \
    -o build/user/linux-smoke.o kernel/user/linux_smoke.c
"$LD" -T kernel/user/user.ld -o build/user/linux-smoke.elf \
    build/user/linux-smoke.o

python scripts/osapp_package.py pack examples/osapp-hello \
    --output build/osapp-hello.osapp.zip
python scripts/generate-osapp-catalog.py \
    --package build/osapp-hello.osapp.zip \
    --output kernel/include/abi/os_app_catalog_generated.h
python scripts/osapp_package.py build build/osapp-hello.osapp.zip \
    --target-isa x86_64 --clang "$CLANG" --linker "$LD" \
    --output build/user/osapp-hello.elf

shopt -s nullglob
# Keep architecture-specific entry points and assembly out of the wrong image.
for src in kernel/src/main.c kernel/src/rng.c kernel/src/stack_guard.c \
           kernel/src/string.c kernel/src/kprintf.c \
           kernel/src/smp.c kernel/src/mm/*.c kernel/src/sched/*.c \
           kernel/src/storage/*.c \
           kernel/src/syscall/*.c kernel/src/obj/*.c kernel/src/iommu/*.c \
           kernel/src/drivers/*.c kernel/src/arch/x86_64/*.c \
           kernel/src/arch/x86_64/*.S; do
    # SMMUv3 is an AArch64-only unit; this x86 image uses VT-d instead.
    [[ "$src" == kernel/src/iommu/smmuv3.c ]] && continue
    obj="build/$(echo "$src" | sed 's|kernel/src/||; s|/|_|g; s|\.[cS]$|.o|')"
    if [[ "$src" == kernel/src/arch/x86_64/context.S ]]; then
        asm_flags=()
        for flag in "${CFLAGS[@]}"; do
            case "$flag" in
                -mno-sse|-mno-sse2|-msoft-float|-mgeneral-regs-only) ;;
                *) asm_flags+=("$flag") ;;
            esac
        done
        "$CLANG" "${asm_flags[@]}" -msse2 -o "$obj" "$src"
    else
        if [[ "$src" == kernel/src/arch/x86_64/acpica_osl.c || \
              "$src" == kernel/src/arch/x86_64/acpica_init.c ]]; then
            "$CLANG" "${CFLAGS[@]}" -DACPI_OS_OS -DACPI_MACHINE_WIDTH=64 \
                -Ithird_party/acpica/upstream/source/include -o "$obj" "$src"
        else
            "$CLANG" "${CFLAGS[@]}" -o "$obj" "$src"
        fi
    fi
done

# Keep the complete, freestanding libfdt available for future x86 userland and
# firmware consumers. The x86 kernel currently does not need to pull its code.
mkdir -p build/libfdt
libfdt_objects=()
LIBFDT_CFLAGS=(
    --target=x86_64-unknown-none -std=c11 -O2 -Wall -Wextra
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small
    -mno-mmx -mno-avx -nostdlib -c
)
for src in third_party/libfdt/*.c; do
    obj="build/libfdt/$(basename "$src" .c).o"
    "$CLANG" "${LIBFDT_CFLAGS[@]}" -DLIBFDT_FREESTANDING \
        -Ithird_party/libfdt -o "$obj" "$src"
    libfdt_objects+=("$obj")
done
"$LLVM/llvm-ar.exe" rcs build/libfdt.a "${libfdt_objects[@]}"

# Build the pinned FatFs core as a separate library; the kernel's current
# block-device and VFS adapters are compiled through the source loop above.
mkdir -p build/fatfs
"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small \
    -mno-mmx -mno-avx -nostdlib -c \
    -Ithird_party/fatfs/port/include -Ithird_party/fatfs/include \
    -o build/fatfs/ff.o third_party/fatfs/ff.c
"$CLANG" --target=x86_64-unknown-none -std=c11 -O2 -Wall -Wextra \
    -ffreestanding -fno-stack-protector -fno-pic -mcmodel=small \
    -mno-mmx -mno-avx -nostdlib -c \
    -Ithird_party/fatfs/port/include -Ithird_party/fatfs/include \
    -o build/fatfs/ffunicode.o third_party/fatfs/ffunicode.c
"$LLVM/llvm-ar.exe" rcs build/fatfs.a build/fatfs/ff.o build/fatfs/ffunicode.o

powershell.exe -NoProfile -ExecutionPolicy Bypass \
    -File scripts/build-acpica.ps1
lwip_archive=$(powershell.exe -NoProfile -ExecutionPolicy Bypass \
    -File scripts/build-lwip.ps1 -Arch x86_64 | tail -n 1 | tr -d '\r')
lwext4_archive=$(powershell.exe -NoProfile -ExecutionPolicy Bypass \
    -File scripts/build-lwext4.ps1 -Arch x86_64 | tail -n 1 | tr -d '\r')

"$LD" -T kernel/linker.ld -o esp/kernel.elf build/*.o build/libfdt.a \
    build/fatfs.a "$lwip_archive" "$lwext4_archive" build/acpica.a

cp bootloader/BOOTX64.EFI esp/EFI/BOOT/
cp bootloader/limine.conf esp/limine.conf
cp build/user/user.elf esp/root.elf
cp build/user/supervisor.elf esp/supervisor.elf
cp build/user/linux-smoke.elf esp/linux-smoke.elf
cp build/user/osapp-hello.elf esp/osapp-hello.elf
cp build/user/driver.elf esp/driver-uart.bin
cp build/driver-uart.manifest esp/driver-uart.manifest
cp build/user/ahci-dma-test.elf esp/driver-ahci-dma-test.bin
cp build/driver-ahci-dma-test.manifest esp/driver-ahci-dma-test.manifest
node scripts/make-limine-config.js bootloader/limine.conf esp esp/limine.conf

echo "esp/ assembled:"
find esp -type f | sed 's/^/  /'
