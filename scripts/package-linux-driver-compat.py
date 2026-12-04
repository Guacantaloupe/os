#!/usr/bin/env python3
"""Build one isolated user-mode DBT runner with an embedded Linux .ko."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
MAX_MODULE_BYTES = 16 * 1024 * 1024


def tool_path(explicit: str | None, name: str) -> str:
    if explicit:
        return explicit
    llvm = os.environ.get("LLVM")
    if llvm:
        for candidate in (Path(llvm) / f"{name}.exe", Path(llvm) / name):
            if candidate.is_file():
                return str(candidate)
    windows_llvm = Path(r"C:\Program Files\LLVM\bin") / f"{name}.exe"
    if windows_llvm.is_file():
        return str(windows_llvm)
    found = shutil.which(name)
    if found:
        return found
    raise RuntimeError(f"cannot find {name}; pass its path or set LLVM")


def run(command: list[str], cwd: Path) -> None:
    subprocess.run(command, cwd=cwd, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(
        description=("Build a per-driver Ring 3 runner for an x86-64 Linux "
                     "ET_REL module using the OS DBT/SFI runtime."))
    parser.add_argument("module", type=Path, help="original x86-64 Linux .ko")
    parser.add_argument("module_symvers", type=Path,
                        help="Module.symvers for the exact target kernel")
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="symbols allowed in the target ABI profile")
    parser.add_argument("--system-map", type=Path,
                        help="exact target kernel System.map for per-CPU layout")
    parser.add_argument("--percpu-allowlist", type=Path,
                        help="audited exported per-CPU data imports")
    parser.add_argument("--page-offset-base", type=lambda value: int(value, 0),
                        default=0xFFFF888000000000,
                        help="target x86-64 guest direct-map base")
    parser.add_argument("--vmemmap-base", type=lambda value: int(value, 0),
                        default=0xFFFFEA0000000000,
                        help="target x86-64 guest vmemmap base")
    parser.add_argument("--struct-page-size", type=lambda value: int(value, 0),
                        default=0,
                        help=("exact target sizeof(struct page); zero "
                              "disables page and SG DMA"))
    parser.add_argument("--struct-page-flags-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page.flags offset")
    parser.add_argument("--struct-page-mapcount-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page._mapcount offset")
    parser.add_argument("--struct-page-refcount-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page._refcount offset")
    parser.add_argument("--kernel-config", type=Path,
                        help=("exact target kernel .config; required for "
                              "scatterlist imports and vmemmap page DMA"))
    parser.add_argument("--vermagic", required=True,
                        help="exact vermagic string from the target kernel")
    parser.add_argument("--profile-id", required=True,
                        help="stable profile ID, decimal or 0x-prefixed")
    parser.add_argument("--target-isa", required=True,
                        choices=("x86_64", "aarch64"),
                        help="ISA of the OS that will host the runner")
    parser.add_argument("--native-dbt-broker-cap", type=lambda value: int(value, 0),
                        help=("opt in to x86-64 native DBT blocks using this "
                              "Memory Broker capability handle (0..31)"))
    parser.add_argument("--irq-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest-installed IRQ capability handle for "
                              "the driver's single supported Linux IRQ"))
    parser.add_argument("--linux-irq-number", type=lambda value: int(value, 0),
                        help=("Linux-visible IRQ number passed to request_irq; "
                              "must be paired with --irq-cap-handle"))
    parser.add_argument("--service-endpoint-cap-handle",
                        type=lambda value: int(value, 0),
                        help=("manifest resource slot for the driver's private "
                              "orderly-stop service endpoint (0..31)"))
    parser.add_argument("--dma-device-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest PCI_DEVICE slot carrying CAP_DMA for "
                              "the driver's coherent DMA allocations (0..31)"))
    parser.add_argument("--dma-broker-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest Memory Broker slot used to allocate "
                              "coherent DMA pages (0..31)"))
    parser.add_argument("--dma-address-bits", type=lambda value: int(value, 0),
                        help=("maximum coherent DMA address width, 32..48; "
                              "defaults to Linux's 32-bit coherent mask"))
    parser.add_argument("--semaphore-count-offset",
                        type=lambda value: int(value, 0),
                        help=("byte offset of struct semaphore.count in the "
                              "exact target kernel profile; derived from that "
                              "kernel's headers/BTF"))
    parser.add_argument("--spinlock-layout",
                        choices=("x86-qspinlock-v1",),
                        help=("enable the audited x86-64 guest qspinlock "
                              "layout profile after verifying the exact "
                              "target kernel headers/configuration"))
    parser.add_argument("--rwlock-layout",
                        choices=("x86-qrwlock-v1",),
                        help=("enable the audited x86-64 guest qrwlock "
                              "layout profile after verifying the exact "
                              "target kernel headers/configuration"))
    parser.add_argument("--mmio-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest-installed MMIO capability handle; "
                              "mapping remains inside its assigned pages"))
    parser.add_argument("--mmio-physical-base", type=lambda value: int(value, 0),
                        help=("page-aligned physical base assigned to that "
                              "manifest MMIO capability"))
    parser.add_argument("--mmio-pages", type=lambda value: int(value, 0),
                        help="page count assigned to the manifest MMIO capability")
    parser.add_argument("--mmio-device-cap-handle",
                        type=lambda value: int(value, 0),
                        help=("manifest PCI_DEVICE slot with read/write "
                              "access for PCI BAR mapping and enable shims "
                              "(0..31)"))
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--shim-source", type=Path,
                        help="optional C file implementing audited extra shims")
    parser.add_argument("--clang")
    parser.add_argument("--linker")
    arguments = parser.parse_args()

    try:
        module_path = arguments.module.resolve(strict=True)
        symvers_path = arguments.module_symvers.resolve(strict=True)
        allowlist_path = arguments.allowlist.resolve(strict=True)
        system_map_path = (arguments.system_map.resolve(strict=True)
                           if arguments.system_map else None)
        percpu_allowlist_path = (
            arguments.percpu_allowlist.resolve(strict=True)
            if arguments.percpu_allowlist else None)
        if percpu_allowlist_path and not system_map_path:
            raise RuntimeError("--percpu-allowlist requires --system-map")
        shim_path = (arguments.shim_source.resolve(strict=True)
                     if arguments.shim_source else None)
        output_path = arguments.output.resolve()
        output_path.parent.mkdir(parents=True, exist_ok=True)
        module_size = module_path.stat().st_size
        if module_size < 64 or module_size > MAX_MODULE_BYTES:
            raise RuntimeError("module size must be between 64 bytes and 16 MiB")
        if not arguments.vermagic or "modversions" not in arguments.vermagic.split(" "):
            raise RuntimeError("vermagic must exactly match a modversions kernel")
        if (arguments.irq_cap_handle is None) != (
                arguments.linux_irq_number is None):
            raise RuntimeError(
                "--irq-cap-handle and --linux-irq-number must be used together")
        if arguments.irq_cap_handle is not None:
            if not 0 <= arguments.irq_cap_handle < 32:
                raise RuntimeError("IRQ capability handle must be in 0..31")
            if not 0 <= arguments.linux_irq_number <= 0x7FFFFFFF:
                raise RuntimeError(
                    "Linux IRQ number must fit a nonnegative signed int")
            if arguments.native_dbt_broker_cap == arguments.irq_cap_handle:
                raise RuntimeError(
                    "native DBT broker and IRQ capability handles must differ")
        mmio_values = (arguments.mmio_cap_handle,
                       arguments.mmio_physical_base, arguments.mmio_pages)
        if any(value is not None for value in mmio_values) and not all(
                value is not None for value in mmio_values):
            raise RuntimeError(
                "--mmio-cap-handle, --mmio-physical-base, and --mmio-pages "
                "must be used together")
        if arguments.mmio_cap_handle is not None:
            if not 0 <= arguments.mmio_cap_handle < 32:
                raise RuntimeError("MMIO capability handle must be in 0..31")
            if arguments.mmio_physical_base < 0 or \
                    arguments.mmio_physical_base & 0xFFF:
                raise RuntimeError("MMIO physical base must be page-aligned")
            if not 1 <= arguments.mmio_pages <= 4096:
                raise RuntimeError("MMIO capability must cover 1..4096 pages")
            mmio_bytes = arguments.mmio_pages * 4096
            if arguments.mmio_physical_base > (1 << 64) - mmio_bytes:
                raise RuntimeError("MMIO capability physical range overflows")
            if arguments.mmio_cap_handle in (
                    arguments.irq_cap_handle,
                    arguments.native_dbt_broker_cap):
                raise RuntimeError(
                    "MMIO capability handle must differ from IRQ and native "
                    "DBT broker handles")
        if arguments.mmio_device_cap_handle is not None:
            if arguments.mmio_cap_handle is None:
                raise RuntimeError(
                    "--mmio-device-cap-handle requires an MMIO capability profile")
            if arguments.target_isa != "x86_64":
                raise RuntimeError(
                    "PCI BAR-backed iomap currently requires the x86_64 "
                    "PCI Device-info path")
            if not 0 <= arguments.mmio_device_cap_handle < 32:
                raise RuntimeError(
                    "MMIO Device capability handle must be in 0..31")
            if arguments.mmio_device_cap_handle in (
                    arguments.irq_cap_handle,
                    arguments.mmio_cap_handle,
                    arguments.native_dbt_broker_cap,
                    arguments.service_endpoint_cap_handle,
                    arguments.dma_broker_cap_handle):
                raise RuntimeError(
                    "MMIO Device capability handle must differ from IRQ, "
                    "MMIO, service endpoint, native DBT broker, and DMA "
                    "Memory Broker handles")
        dma_values = (arguments.dma_device_cap_handle,
                      arguments.dma_broker_cap_handle)
        if any(value is not None for value in dma_values) and not all(
                value is not None for value in dma_values):
            raise RuntimeError(
                "--dma-device-cap-handle and --dma-broker-cap-handle must be "
                "used together")
        if arguments.dma_device_cap_handle is not None:
            if arguments.target_isa != "x86_64":
                raise RuntimeError(
                    "coherent driver DMA is available only on the x86_64 "
                    "VT-d host path")
            if not 0 <= arguments.dma_device_cap_handle < 32 or not \
                    0 <= arguments.dma_broker_cap_handle < 32:
                raise RuntimeError("DMA capability handles must be in 0..31")
            if arguments.dma_device_cap_handle == \
                    arguments.dma_broker_cap_handle:
                raise RuntimeError(
                    "DMA Device and Memory Broker capability handles must differ")
            if arguments.dma_device_cap_handle in (
                    arguments.irq_cap_handle,
                    arguments.mmio_cap_handle,
                    arguments.native_dbt_broker_cap,
                    arguments.service_endpoint_cap_handle):
                raise RuntimeError(
                    "DMA Device capability handle must be distinct from IRQ, "
                    "MMIO, service endpoint, and native DBT broker handles")
            if arguments.dma_broker_cap_handle in (
                    arguments.irq_cap_handle,
                    arguments.mmio_cap_handle,
                    arguments.service_endpoint_cap_handle):
                raise RuntimeError(
                    "DMA Memory Broker handle must be distinct from IRQ, "
                    "MMIO, and service endpoint handles")
            if arguments.dma_address_bits is None:
                arguments.dma_address_bits = 32
            if not 32 <= arguments.dma_address_bits <= 48:
                raise RuntimeError("DMA address width must be in 32..48")
        elif arguments.dma_address_bits is not None:
            raise RuntimeError("--dma-address-bits requires DMA capability handles")
        if arguments.native_dbt_broker_cap is not None:
            if arguments.target_isa != "x86_64":
                raise RuntimeError("native DBT execution currently requires an x86_64 host")
            if not 0 <= arguments.native_dbt_broker_cap < 32:
                raise RuntimeError("native DBT broker capability handle must be in 0..31")
        if arguments.service_endpoint_cap_handle is not None:
            if not 0 <= arguments.service_endpoint_cap_handle < 32:
                raise RuntimeError(
                    "service endpoint capability handle must be in 0..31")
            other_handles = (
                arguments.irq_cap_handle,
                arguments.native_dbt_broker_cap,
                arguments.mmio_cap_handle,
            )
            if arguments.service_endpoint_cap_handle in other_handles:
                raise RuntimeError(
                    "service endpoint capability handle must differ from IRQ, "
                    "MMIO, and native DBT broker handles")
        if arguments.semaphore_count_offset is not None and (
                not 0 <= arguments.semaphore_count_offset <= 4092 or
                arguments.semaphore_count_offset & 3):
            raise RuntimeError(
                "semaphore count offset must be 4-byte aligned and in 0..4092")
        with module_path.open("rb") as module_file:
            elf_header = module_file.read(64)
        if (elf_header[:4] != b"\x7fELF" or elf_header[4] != 2 or
                elf_header[5] != 1 or elf_header[6] != 1 or
                int.from_bytes(elf_header[16:18], "little") != 1 or
                int.from_bytes(elf_header[18:20], "little") != 62 or
                int.from_bytes(elf_header[20:24], "little") != 1):
            raise RuntimeError("module must be little-endian ELF64 x86-64 ET_REL")

        clang = tool_path(arguments.clang, "clang")
        linker = tool_path(arguments.linker, "ld.lld")
        target, linker_script = (
            ("x86_64-unknown-none", "kernel/user/user.ld")
            if arguments.target_isa == "x86_64" else
            ("aarch64-unknown-none", "kernel/user/user_aarch64.ld")
        )

        with tempfile.TemporaryDirectory(prefix="os-driver-compat-") as name:
            work = Path(name)
            embedded_module = work / "driver_module.bin"
            shutil.copyfile(module_path, embedded_module)
            profile_header = work / "generated_linux_driver_profile.h"
            profile_command = [
                sys.executable,
                str(ROOT / "scripts/linux_module_symvers_to_header.py"),
                str(symvers_path),
                "--output", str(profile_header),
                "--vermagic", arguments.vermagic,
                "--profile-id", arguments.profile_id,
                "--allowlist", str(allowlist_path),
                "--page-offset-base", hex(arguments.page_offset_base),
                "--vmemmap-base", hex(arguments.vmemmap_base),
                "--struct-page-size", str(arguments.struct_page_size),
            ]
            page_field_offsets = (
                arguments.struct_page_flags_offset,
                arguments.struct_page_mapcount_offset,
                arguments.struct_page_refcount_offset,
            )
            if any(value is not None for value in page_field_offsets):
                if any(value is None for value in page_field_offsets):
                    raise RuntimeError(
                        "all three --struct-page-*-offset options are required")
                profile_command.extend((
                    "--struct-page-flags-offset",
                    str(arguments.struct_page_flags_offset),
                    "--struct-page-mapcount-offset",
                    str(arguments.struct_page_mapcount_offset),
                    "--struct-page-refcount-offset",
                    str(arguments.struct_page_refcount_offset),
                ))
            if arguments.kernel_config:
                profile_command.extend(("--kernel-config",
                                        str(arguments.kernel_config)))
            if system_map_path:
                profile_command.extend(("--system-map", str(system_map_path)))
            if percpu_allowlist_path:
                profile_command.extend(("--percpu-allowlist",
                                        str(percpu_allowlist_path)))
            run(profile_command, ROOT)
            generated_defines = []
            if arguments.rwlock_layout is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1 1U")
            if arguments.spinlock_layout is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1 1U")
            if arguments.semaphore_count_offset is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET "
                    f"{arguments.semaphore_count_offset}U")
            if arguments.service_endpoint_cap_handle is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_SERVICE_ENDPOINT_CAP_HANDLE "
                    f"{arguments.service_endpoint_cap_handle}U")
            if arguments.native_dbt_broker_cap is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_NATIVE_DBT_BROKER_CAP "
                    f"{arguments.native_dbt_broker_cap}ULL")
            if arguments.irq_cap_handle is not None:
                generated_defines.extend((
                    "#define OS_LINUX_DRIVER_IRQ_CAP_HANDLE "
                    f"{arguments.irq_cap_handle}U",
                    "#define OS_LINUX_DRIVER_IRQ_NUMBER "
                    f"{arguments.linux_irq_number}U",
                ))
            if arguments.mmio_cap_handle is not None:
                generated_defines.extend((
                    "#define OS_LINUX_DRIVER_MMIO_CAP_HANDLE "
                    f"{arguments.mmio_cap_handle}U",
                    "#define OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE "
                    f"0x{arguments.mmio_physical_base:X}ULL",
                    "#define OS_LINUX_DRIVER_MMIO_PAGES "
                    f"{arguments.mmio_pages}U",
                ))
            if arguments.mmio_device_cap_handle is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE "
                    f"{arguments.mmio_device_cap_handle}U")
            if arguments.dma_device_cap_handle is not None:
                generated_defines.extend((
                    "#define OS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE "
                    f"{arguments.dma_device_cap_handle}U",
                    "#define OS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE "
                    f"{arguments.dma_broker_cap_handle}U",
                    "#define OS_LINUX_DRIVER_DMA_ADDRESS_BITS "
                    f"{arguments.dma_address_bits}U",
                ))
            if generated_defines:
                header = profile_header.read_text(encoding="utf-8")
                guard_end = "#endif /* GENERATED_OS_LINUX_KERNEL_SYMBOLS_H */"
                if header.count(guard_end) != 1:
                    raise RuntimeError("generated Linux profile header has an unexpected guard")
                profile_header.write_text(
                    header.replace(
                        guard_end,
                        "\n".join(generated_defines) + "\n" + guard_end,
                    ),
                    encoding="utf-8",
                    newline="\n",
                )

            section_type = "@progbits" if arguments.target_isa == "x86_64" \
                else "%progbits"
            module_assembly = work / "embedded_module.S"
            module_assembly.write_text(
                ".section .rodata.driver_compat_module,\"a\","
                f"{section_type}\n"
                ".balign 16\n"
                ".globl driver_compat_embedded_module_start\n"
                "driver_compat_embedded_module_start:\n"
                '.incbin "driver_module.bin"\n'
                ".globl driver_compat_embedded_module_end\n"
                "driver_compat_embedded_module_end:\n",
                encoding="ascii",
                newline="\n",
            )

            flags = [
                f"--target={target}", "-std=c11", "-O2", "-Wall", "-Wextra",
                "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-pic",
                "-mcmodel=small", "-nostdlib",
                f"-I{ROOT / 'kernel/include'}",
                f"-I{ROOT / 'kernel/user'}",
                f"-I{ROOT / 'kernel/src'}",
                f"-I{work}", "-c",
            ]
            if arguments.target_isa == "x86_64":
                flags.extend(("-mno-red-zone", "-mno-mmx", "-mno-avx"))

            sources = [
                ROOT / "kernel/user/driver_compat_linux_runner.c",
                ROOT / "kernel/user/driver_compat_dbt.c",
                ROOT / "kernel/user/driver_compat_code_cache.c",
                ROOT / "kernel/user/driver_compat_elf64_loader.c",
                ROOT / "kernel/user/driver_compat_linux_shims.c",
                ROOT / "kernel/src/string.c",
            ]
            if shim_path:
                sources.append(shim_path)
            sources.append(module_assembly)

            objects: list[Path] = []
            for index, source in enumerate(sources):
                object_path = work / f"compat_{index}.o"
                compile_flags = ([f"--target={target}", "-c"]
                                 if source.suffix == ".S" else flags)
                if (source.suffix != ".S" and
                        arguments.semaphore_count_offset is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_SEMAPHORE_COUNT_OFFSET="
                        f"{arguments.semaphore_count_offset}U",
                    ]
                if (source.suffix != ".S" and
                        arguments.spinlock_layout is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_SPINLOCK_X86_QSPINLOCK_V1=1U",
                    ]
                if (source.suffix != ".S" and
                        arguments.rwlock_layout is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_RWLOCK_X86_QRWLOCK_V1=1U",
                    ]
                if (source.name == "driver_compat_linux_shims.c" and
                        arguments.dma_device_cap_handle is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_DMA_DEVICE_CAP_HANDLE="
                        f"{arguments.dma_device_cap_handle}U",
                        "-DOS_LINUX_DRIVER_DMA_BROKER_CAP_HANDLE="
                        f"{arguments.dma_broker_cap_handle}U",
                        "-DOS_LINUX_DRIVER_DMA_ADDRESS_BITS="
                        f"{arguments.dma_address_bits}U",
                    ]
                if (source.name == "driver_compat_linux_shims.c" and
                        arguments.mmio_device_cap_handle is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE="
                        f"{arguments.mmio_device_cap_handle}U",
                        "-DOS_LINUX_DRIVER_MMIO_CAP_HANDLE="
                        f"{arguments.mmio_cap_handle}U",
                        "-DOS_LINUX_DRIVER_MMIO_PHYSICAL_BASE="
                        f"0x{arguments.mmio_physical_base:X}ULL",
                        "-DOS_LINUX_DRIVER_MMIO_PAGES="
                        f"{arguments.mmio_pages}U",
                    ]
                run([clang, *compile_flags, "-o", str(object_path),
                     str(source)], work if source == module_assembly else ROOT)
                objects.append(object_path)

            run([
                linker, "-T", str(ROOT / linker_script),
                "-o", str(output_path), *(str(path) for path in objects),
            ], ROOT)
        print(f"Built per-driver Ring 3 DBT runner: {output_path}")
        print("The .ko remains embedded read-only; the guest runs through the "
              "Linux ABI profile and fails closed on unsupported imports or instructions.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
