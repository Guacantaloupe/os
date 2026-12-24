#!/usr/bin/env python3
"""Build one isolated Ring 3 DBT runner for an external AMD64 Native .sys."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
PAGE_SIZE = 4096
MAX_INPUT_BYTES = 64 * 1024 * 1024
MAX_IMAGE_SIZE = 64 * 1024 * 1024
MAX_BROKER_PAGES = 32768
MAX_OBJECT_PAGES = 4096
MAX_CAP_HANDLES = 32
GUEST_HEAP_BYTES = 2 * 1024 * 1024
GUEST_STACK_BYTES = 64 * 1024
GUEST_HOSTCALL_THUNK_MAX_BYTES = 256 * 7
GUEST_IMAGE_ALIGNMENT_BYTES = 15
USER_ELF_MAX_BYTES = 16 * 1024 * 1024
NT_KERNEL_PROFILES = {
    "10.0.26100.9974": {
        "profile_macro":
            "DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2",
        "version": (10, 0, 26100, 9974),
    },
}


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


def inspect_native_driver(path: Path) -> tuple[int, int]:
    size = path.stat().st_size
    if size < 0x100 or size > MAX_INPUT_BYTES:
        raise RuntimeError(".sys file must be between 256 bytes and 64 MiB")
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise RuntimeError("input is not a PE image")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset > len(data) - 24 or data[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise RuntimeError("input has an invalid PE header")
    machine, section_count, _, _, _, optional_size, characteristics = \
        struct.unpack_from("<HHIIIHH", data, pe_offset + 4)
    optional_offset = pe_offset + 24
    if machine != 0x8664 or not 0 < section_count <= 96:
        raise RuntimeError("driver must be an AMD64 PE with 1 to 96 sections")
    if optional_size < 70 or optional_offset > len(data) - optional_size:
        raise RuntimeError("driver has a truncated PE32+ optional header")
    if struct.unpack_from("<H", data, optional_offset)[0] != 0x20B:
        raise RuntimeError("driver must use the PE32+ optional-header format")
    if not (characteristics & 0x0002):
        raise RuntimeError("input must be a PE executable image")
    image_size = struct.unpack_from("<I", data, optional_offset + 56)[0]
    subsystem = struct.unpack_from("<H", data, optional_offset + 68)[0]
    if subsystem != 1:
        raise RuntimeError("input must use the Windows Native subsystem")
    if image_size < PAGE_SIZE or image_size > MAX_IMAGE_SIZE:
        raise RuntimeError("SizeOfImage exceeds the DBT guest image limit")
    return size, image_size


def utf16_service_name(value: str) -> tuple[list[int], bytes]:
    if not value or any(ord(char) < 0x20 or char in "\\/\0" for char in value):
        raise RuntimeError("service name must be nonempty and contain no path/control characters")
    try:
        encoded = value.encode("utf-16le", errors="strict")
    except UnicodeEncodeError as error:
        raise RuntimeError("service name contains an invalid Unicode scalar") from error
    units = list(struct.unpack("<" + "H" * (len(encoded) // 2), encoded))
    if len(units) > 255:
        raise RuntimeError("service name must be at most 255 UTF-16 code units")
    return units, encoded


def parse_unsigned(value: str, field: str, maximum: int) -> int:
    try:
        parsed = int(value, 0)
    except ValueError as error:
        raise RuntimeError(f"{field} must be an integer") from error
    if parsed < 0 or parsed > maximum:
        raise RuntimeError(f"{field} is out of range")
    return parsed


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while chunk := source.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def inspect_runner_elf(path: Path, expected_machine: int) -> int:
    data = path.read_bytes()
    if len(data) > USER_ELF_MAX_BYTES or len(data) < 64 or data[:4] != b"\x7fELF":
        raise RuntimeError("runner ELF is invalid or exceeds the OS 16 MiB image-file limit")
    if data[4:7] != b"\x02\x01\x01":
        raise RuntimeError("runner must be little-endian ELF64")
    elf_type, machine = struct.unpack_from("<HH", data, 16)
    phoff = struct.unpack_from("<Q", data, 32)[0]
    ehsize, phentsize, phnum = struct.unpack_from("<HHH", data, 52)
    if (elf_type != 2 or machine != expected_machine or ehsize != 64 or
            phentsize < 56 or not phnum or phnum > 64 or
            phoff > len(data) or phnum > (len(data) - phoff) // phentsize):
        raise RuntimeError("runner ELF header or program-header table is invalid")
    total_memory = 0
    load_count = 0
    for index in range(phnum):
        offset = phoff + index * phentsize
        p_type = struct.unpack_from("<I", data, offset)[0]
        if p_type != 1:  # PT_LOAD
            continue
        p_offset, _, _, p_filesz, p_memsz = struct.unpack_from(
            "<QQQQQ", data, offset + 8)
        if p_filesz > p_memsz or p_offset > len(data) or p_filesz > len(data) - p_offset:
            raise RuntimeError("runner ELF has an invalid load segment")
        if p_memsz > USER_ELF_MAX_BYTES or total_memory > USER_ELF_MAX_BYTES - p_memsz:
            raise RuntimeError("runner ELF loadable memory exceeds the OS 16 MiB limit")
        total_memory += p_memsz
        load_count += 1
    if not load_count:
        raise RuntimeError("runner ELF has no loadable segments")
    return total_memory


def main() -> int:
    parser = argparse.ArgumentParser(
        description=("Build a per-driver Ring 3 runner for an original AMD64 "
                     "Native-subsystem Windows .sys using the OS DBT/SFI runtime."))
    parser.add_argument("driver", type=Path, help="original AMD64 Native PE .sys")
    parser.add_argument("--target-isa", required=True,
                        choices=("x86_64", "aarch64"),
                        help="ISA of the OS hosting the x86-64 guest")
    parser.add_argument("--target-nt-version", required=True,
                        choices=tuple(NT_KERNEL_PROFILES),
                        help="exact NT ABI personality implemented by the guest")
    parser.add_argument("--native-dbt", action="store_true",
                        help=("opt in to x86-64 native DBT blocks; requires "
                              "a x86_64 target and a Memory Broker capability"))
    parser.add_argument("--trace-storahci", action="store_true",
                        help="include verbose StorAHCI guest state diagnostics")
    parser.add_argument("--trace-stornvme", action="store_true",
                        help="include pinned StorNVMe guest state diagnostics")
    parser.add_argument("--probe-opaque-storport-features", action="store_true",
                        help="experimental: retain two observed undocumented "
                             "StorNVMe feature bits without enabling operations")
    parser.add_argument("--probe-storport-msix-routes", action="store_true",
                        help="test multiple MSI-X routes before miniport initialization")
    parser.add_argument("--service-name", required=True,
                        help="Windows service name passed to DriverEntry")
    parser.add_argument("--driver-id", required=True,
                        help="unique manifest ID, decimal or 0x-prefixed")
    parser.add_argument("--driver-name", required=True,
                        help="manifest name (at most 31 UTF-8 bytes)")
    parser.add_argument("--pci-bus", type=lambda value: int(value, 0),
                        help="assigned PCI bus for read-only config access (and optional MMIO)")
    parser.add_argument("--pci-device", type=lambda value: int(value, 0),
                        help="assigned PCI device number (0..31)")
    parser.add_argument("--pci-function", type=lambda value: int(value, 0),
                        help="assigned PCI function number (0..7)")
    parser.add_argument("--mmio-bar", type=lambda value: int(value, 0),
                        help="memory BAR index (0..5) delegated to the guest")
    parser.add_argument("--mmio-offset-pages", type=lambda value: int(value, 0),
                        help="page offset within the selected BAR")
    parser.add_argument("--mmio-pages", type=lambda value: int(value, 0),
                        help="number of pages delegated from the selected BAR")
    parser.add_argument("--dma-pages", type=lambda value: int(value, 0),
                        help=("opt in to one Storport uncached common buffer and "
                              "reserve 1..512 broker pages for coherent DMA"))
    parser.add_argument("--dma-address-bits", type=lambda value: int(value, 0),
                        default=32,
                        help="maximum IOVA width for the common buffer (32..48; default 32)")
    parser.add_argument("--block-device-id", type=lambda value: int(value, 0),
                        help=("optionally grant authority to register an "
                              "endpoint-backed block device (ID 2..15); requires "
                              "PCI/MMIO assignment and --dma-pages"))
    parser.add_argument("--module-tag",
                        help="Limine module tag; defaults from driver ID")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--manifest-output", required=True, type=Path)
    parser.add_argument("--clang")
    parser.add_argument("--linker")
    arguments = parser.parse_args()

    try:
        driver_path = arguments.driver.resolve(strict=True)
        output_path = arguments.output.resolve()
        manifest_output = arguments.manifest_output.resolve()
        config_path = manifest_output.with_name(manifest_output.name + ".json")
        staging_path = output_path.with_name(output_path.stem + ".staging.json")
        if len({output_path, manifest_output, config_path, staging_path}) != 4:
            raise RuntimeError(
                "runner, manifest, manifest-config, and staging paths must be distinct")
        driver_bytes, image_size = inspect_native_driver(driver_path)
        service_units, _ = utf16_service_name(arguments.service_name)
        pci_arguments = (
            arguments.pci_bus, arguments.pci_device, arguments.pci_function,
        )
        has_pci = any(value is not None for value in pci_arguments)
        if has_pci and not all(value is not None for value in pci_arguments):
            raise RuntimeError("--pci-bus, --pci-device, and --pci-function must be supplied together")
        mmio_arguments = (
            arguments.mmio_bar, arguments.mmio_offset_pages,
            arguments.mmio_pages,
        )
        has_mmio = any(value is not None for value in mmio_arguments)
        has_dma = arguments.dma_pages is not None
        dma_pages = arguments.dma_pages if has_dma else 0
        has_block = arguments.block_device_id is not None
        if has_block and not 2 <= arguments.block_device_id < 16:
            raise RuntimeError("--block-device-id must be in 2..15")
        if has_block and not has_dma:
            raise RuntimeError(
                "Storport block I/O requires --dma-pages")
        if has_block and dma_pages < 2:
            raise RuntimeError(
                "Storport block I/O needs at least two DMA pages for common "
                "buffer and capacity probing")
        if has_mmio and not all(value is not None for value in mmio_arguments):
            raise RuntimeError(
                "--mmio-bar, --mmio-offset-pages, and --mmio-pages "
                "must be supplied together")
        if has_mmio and not has_pci:
            raise RuntimeError("MMIO requires an assigned PCI BDF")
        if has_dma and not has_pci:
            raise RuntimeError("Storport DMA requires an assigned PCI BDF")
        if has_dma and not has_mmio:
            raise RuntimeError(
                "Storport DMA currently requires the runner's single delegated MMIO BAR")
        if has_dma and not 1 <= dma_pages <= 512:
            raise RuntimeError("--dma-pages must be in 1..512")
        if not has_dma and arguments.dma_address_bits != 32:
            raise RuntimeError("--dma-address-bits requires --dma-pages")
        if not 32 <= arguments.dma_address_bits <= 48:
            raise RuntimeError("--dma-address-bits must be in 32..48")
        if has_pci:
            if arguments.target_isa != "x86_64":
                raise RuntimeError(
                    "Windows PCI device capabilities currently require the x86_64 "
                    "device manager")
            if arguments.target_nt_version != "10.0.26100.9974":
                raise RuntimeError(
                    "StorPortGetBusData and MmMapIoSpace are only registered in "
                    "the NT_IO_DEVICE profile")
            if not 0 <= arguments.pci_bus <= 255:
                raise RuntimeError("PCI bus must be in 0..255")
            if not 0 <= arguments.pci_device < 32:
                raise RuntimeError("PCI device must be in 0..31")
            if not 0 <= arguments.pci_function < 8:
                raise RuntimeError("PCI function must be in 0..7")
        if has_mmio:
            if not 0 <= arguments.mmio_bar < 6:
                raise RuntimeError("MMIO BAR index must be in 0..5")
            if not 0 <= arguments.mmio_offset_pages <= 0xFFFFFFFF:
                raise RuntimeError("MMIO BAR page offset is out of range")
            if not 1 <= arguments.mmio_pages <= 4096:
                raise RuntimeError("MMIO mapping must cover 1..4096 pages")
        if arguments.native_dbt and arguments.target_isa != "x86_64":
            raise RuntimeError("native DBT execution currently requires an x86_64 host")
        if arguments.probe_storport_msix_routes and not has_mmio:
            raise RuntimeError("MSI-X route probing requires a delegated PCI device")
        nt_profile = NT_KERNEL_PROFILES[arguments.target_nt_version]
        nt_major, nt_minor, nt_build, nt_revision = nt_profile["version"]
        driver_id = parse_unsigned(arguments.driver_id, "driver ID", 0xFFFFFFFF)
        if not arguments.driver_name or len(arguments.driver_name.encode("utf-8")) >= 32:
            raise RuntimeError("driver name must be shorter than 32 UTF-8 bytes")
        module_tag = arguments.module_tag or f"driver:windows-compat-{driver_id:x}"
        if (len(module_tag.encode("utf-8")) >= 64 or
                not re.fullmatch(r"driver:[A-Za-z0-9._-]{1,56}", module_tag)):
            raise RuntimeError(
                "module tag must be driver:<1..56 ASCII letters, digits, dot, "
                "underscore, or hyphen>")
        module_image_sha256 = sha256_file(driver_path)
        module_image_file = (
            f"driver-module-{driver_id:08x}-{module_image_sha256}.sys")
        module_image_tag = (
            f"driver-module:{driver_id:08x}:{module_image_sha256}")
        module_image_path = output_path.with_name(module_image_file)
        if module_image_path in {output_path, manifest_output, config_path,
                                 staging_path}:
            raise RuntimeError("driver module image path conflicts with another output")

        guest_storage_capacity = (
            image_size + GUEST_HOSTCALL_THUNK_MAX_BYTES +
            GUEST_HEAP_BYTES + GUEST_STACK_BYTES + 32 +
            GUEST_IMAGE_ALIGNMENT_BYTES)
        guest_boundary_capacity = math.ceil(
            (image_size + GUEST_HOSTCALL_THUNK_MAX_BYTES) / 8)
        if guest_boundary_capacity > (64 * 1024 * 1024 + 7) // 8:
            raise RuntimeError("Windows guest boundary bitmap exceeds the mapped-image limit")
        guest_pages = math.ceil(guest_storage_capacity / PAGE_SIZE)
        native_dbt_pages = 16 if arguments.native_dbt else 0
        broker_pages = guest_pages + native_dbt_pages + dma_pages
        memory_object_count = math.ceil(guest_pages / MAX_OBJECT_PAGES)
        if broker_pages > MAX_BROKER_PAGES:
            raise RuntimeError("guest memory and native DBT cache exceed the manifest broker quota")
        # Manifest resources, the manager's address-space cap, guest
        # MemoryObjects, and one in-flight IPC buffer cap share one table.
        module_image_cap_handle = (
            2 + (1 if has_pci else 0) + (1 if has_mmio else 0) +
            (1 if has_block else 0))
        manifest_resource_count = module_image_cap_handle + 1
        if (manifest_resource_count + 2 + memory_object_count +
                (1 if arguments.native_dbt else 0) +
                (1 if has_dma else 0) +
                (2 if has_pci else 0) > MAX_CAP_HANDLES):
            raise RuntimeError("manifest resources leave too few capability slots for guest memory, DBT cache, and device IRQ routing")

        clang = tool_path(arguments.clang, "clang")
        linker = tool_path(arguments.linker, "ld.lld")
        node = tool_path(None, "node")
        target, linker_script = (
            ("x86_64-unknown-none", "kernel/user/user.ld")
            if arguments.target_isa == "x86_64" else
            ("aarch64-unknown-none", "kernel/user/user_aarch64.ld")
        )

        output_path.parent.mkdir(parents=True, exist_ok=True)
        manifest_output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="os-windows-driver-compat-") as name:
            work = Path(name)
            unit_initializer = ", ".join(f"0x{unit:04X}U" for unit in service_units)
            generated_header = work / "generated_windows_driver_profile.h"
            generated_header.write_text(
                "#ifndef OS_GENERATED_WINDOWS_DRIVER_PROFILE_H\n"
                "#define OS_GENERATED_WINDOWS_DRIVER_PROFILE_H\n"
                "#define OS_WINDOWS_DRIVER_SHIM_PROFILE_ID "
                f"{nt_profile['profile_macro']}\n"
                f"#define OS_WINDOWS_DRIVER_TARGET_NT_MAJOR {nt_major}U\n"
                f"#define OS_WINDOWS_DRIVER_TARGET_NT_MINOR {nt_minor}U\n"
                f"#define OS_WINDOWS_DRIVER_TARGET_NT_BUILD {nt_build}U\n"
                f"#define OS_WINDOWS_DRIVER_TARGET_NT_REVISION {nt_revision}U\n"
                f"#define OS_WINDOWS_DRIVER_MODULE_MAX_BYTES {driver_bytes}ULL\n"
                f"#define OS_WINDOWS_DRIVER_MODULE_IMAGE_CAP_HANDLE {module_image_cap_handle}U\n"
                f"#define OS_WINDOWS_DRIVER_MODULE_IMAGE_SIZE {driver_bytes}ULL\n"
                f"#define OS_WINDOWS_DRIVER_GUEST_STORAGE_CAPACITY {guest_storage_capacity}U\n"
                f"#define OS_WINDOWS_DRIVER_BOUNDARY_STORAGE_CAPACITY {guest_boundary_capacity}U\n"
                f"#define OS_WINDOWS_DRIVER_GUEST_PAGE_COUNT {guest_pages}U\n"
                f"#define OS_WINDOWS_DRIVER_GUEST_MEMOBJ_COUNT {memory_object_count}U\n"
                "#define OS_WINDOWS_DRIVER_MEMORY_BROKER_CAP 0U\n"
                f"#define OS_WINDOWS_DRIVER_DMA_BROKER_CAP {0 if has_dma else 'UINT32_MAX'}\n"
                f"#define OS_WINDOWS_DRIVER_DMA_MAX_PAGES {dma_pages}U\n"
                f"#define OS_WINDOWS_DRIVER_DMA_ADDRESS_BITS {arguments.dma_address_bits}U\n"
                f"#define OS_WINDOWS_DRIVER_NATIVE_DBT {1 if arguments.native_dbt else 0}U\n"
                "#define OS_WINDOWS_DRIVER_ENDPOINT_CAP 1U\n"
                f"#define OS_WINDOWS_DRIVER_BLOCK_AUTHORITY_CAP "
                f"{(2 + int(has_pci) + int(has_mmio)) if has_block else 'UINT32_MAX'}\n"
                f"#define OS_WINDOWS_DRIVER_PCI_DEVICE_CAP {2 if has_pci else 'UINT32_MAX'}\n"
                f"#define OS_WINDOWS_DRIVER_MMIO_CAP {3 if has_mmio else 'UINT32_MAX'}\n"
                f"#define OS_WINDOWS_DRIVER_MMIO_BAR_INDEX {arguments.mmio_bar if has_mmio else 'UINT32_MAX'}\n"
                f"#define OS_WINDOWS_DRIVER_MMIO_BAR_OFFSET_PAGES {arguments.mmio_offset_pages if has_mmio else 0}U\n"
                f"#define OS_WINDOWS_DRIVER_MMIO_PAGES {arguments.mmio_pages if has_mmio else 0}U\n"
                f"#define OS_WINDOWS_DRIVER_SERVICE_NAME_CHARS {len(service_units)}U\n"
                f"#define OS_WINDOWS_DRIVER_SERVICE_NAME_UTF16 {{{unit_initializer}}}\n"
                "#endif\n",
                encoding="ascii",
                newline="\n",
            )

            flags = [
                f"--target={target}", "-std=c11", "-O2", "-Wall", "-Wextra",
                "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                "-fno-pic", "-mcmodel=small", "-nostdlib",
                f"-I{ROOT / 'kernel/include'}",
                f"-I{ROOT / 'kernel/user'}",
                f"-I{ROOT / 'kernel/src'}",
                f"-I{work}", "-c",
            ]
            if arguments.trace_storahci:
                flags.append("-DOS_STORAHCI_VERBOSE_TRACE=1")
            if arguments.trace_stornvme:
                flags.append("-DOS_STORNVME_VERBOSE_TRACE=1")
            if arguments.probe_opaque_storport_features:
                flags.append("-DOS_STORPORT_PROBE_OPAQUE_FEATURES=1")
            if arguments.probe_storport_msix_routes:
                flags.append("-DOS_STORPORT_PROBE_MSIX_ROUTES=1")
            if arguments.target_isa == "x86_64":
                flags.extend(("-mno-red-zone", "-mno-mmx", "-mno-avx"))

            sources = [
                ROOT / "kernel/user/driver_compat_windows_runner.c",
                ROOT / "kernel/user/driver_compat_dbt.c",
                ROOT / "kernel/user/driver_compat_code_cache.c",
                ROOT / "kernel/user/driver_compat_windows_pe.c",
                ROOT / "kernel/user/driver_compat_windows_shims.c",
                ROOT / "kernel/user/driver_compat_windows_module.c",
                ROOT / "kernel/src/arch/x86_64/pe_format.c",
                ROOT / "kernel/src/string.c",
            ]
            objects: list[Path] = []
            for index, source in enumerate(sources):
                object_path = work / f"compat_{index}.o"
                run([clang, *flags, "-o", str(object_path), str(source)], ROOT)
                objects.append(object_path)
            run([linker, "-T", str(ROOT / linker_script), "-o",
                 str(output_path), *(str(path) for path in objects)], ROOT)

        expected_machine = 62 if arguments.target_isa == "x86_64" else 183
        try:
            runner_memory_bytes = inspect_runner_elf(output_path, expected_machine)
        except RuntimeError:
            output_path.unlink(missing_ok=True)
            raise

        resources = [
            {"type": "mem_broker", "rights": ["write"],
             "arg0": broker_pages},
            {"type": "endpoint_private", "rights": ["read", "write"],
             # ORDERLY_STOP plus GROUP_EXIT_NOTIFY. The latter lets the
             # runner issue CLEANUP/CLOSE for a dead application's sessions.
             "arg0": 1, "arg1": 3},
        ]
        if has_pci:
            resources.append(
                {"type": "pci_device",
                 "rights": (["read", "write", "dma"] if has_dma else
                            ["read", "write"] if has_mmio else ["read"]),
                 "arg0": arguments.pci_bus,
                 "arg1": arguments.pci_device,
                 "arg2": arguments.pci_function},
            )
        if has_mmio:
            resources.append(
                {"type": "mmio_bar", "rights": ["read", "write"],
                 "parent_resource": 2,
                 "arg0": arguments.mmio_bar,
                 "arg1": arguments.mmio_offset_pages,
                 "arg2": arguments.mmio_pages},
            )
        if has_block:
            resources.append(
                {"type": "block_snapshot", "rights": ["write"],
                 "arg0": arguments.block_device_id},
            )
        resources.append(
            {"type": "driver_module_image", "rights": ["read"],
             "module_id": driver_id,
             "size": driver_bytes,
             "sha256": module_image_sha256,
             "file": module_image_file},
        )
        module_image_source = os.path.relpath(
            module_image_path, config_path.parent).replace(os.sep, "/")
        manifest = {
            "id": driver_id,
            "name": arguments.driver_name,
            "image_module": module_tag,
            "module_image_tag": module_image_tag,
            "module_image_source": module_image_source,
            "entry": 4194304,
            "user_stack": 2147483648,
            "resources": resources,
        }
        if driver_path != module_image_path:
            shutil.copyfile(driver_path, module_image_path)
        config_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
                               encoding="utf-8")
        command = [node, str(ROOT / "scripts/make-driver-manifest.js")]
        if arguments.target_isa == "aarch64":
            command.extend(("--arch", "aarch64"))
        command.extend((str(config_path), str(manifest_output)))
        run(command, ROOT)
        staging = {
            "schema": "os-windows-native-driver-staging-v1",
            "target_isa": arguments.target_isa,
            "driver_id": driver_id,
            "driver_name": arguments.driver_name,
            "module_tag": module_tag,
            "manifest_tag": f"manifest:{module_tag}",
            "runner_file": os.path.relpath(
                output_path, staging_path.parent).replace(os.sep, "/"),
            "manifest_file": os.path.relpath(
                manifest_output, staging_path.parent).replace(os.sep, "/"),
            "manifest_config_file": os.path.relpath(
                config_path, staging_path.parent).replace(os.sep, "/"),
            "module_image": {
                "module_id": driver_id,
                "size": driver_bytes,
                "sha256": module_image_sha256,
                "file": module_image_file,
            },
            "module_image_tag": module_image_tag,
            "module_image_source": os.path.relpath(
                module_image_path, staging_path.parent).replace(os.sep, "/"),
            "runner_sha256": sha256_file(output_path),
            "manifest_sha256": sha256_file(manifest_output),
            "manifest_config_sha256": sha256_file(config_path),
        }
        staging_path.write_text(
            json.dumps(staging, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8")
        print(f"Built Windows NT ABI guest: {arguments.target_nt_version}")
        print(f"Built per-driver Windows DBT runner: {output_path}")
        print(f"Built bounded driver manifest: {manifest_output}")
        print(f"Staged external .sys module image: {module_image_path}")
        print(f"Staging metadata: {staging_path}")
        print(f"Runner loadable memory: {runner_memory_bytes} bytes")
        if arguments.native_dbt:
            print("Reserved 16 Memory Broker pages and one capability slot for the DBT code cache.")
        if has_dma:
            print(f"Reserved {dma_pages} Memory Broker pages, one capability slot, "
                  f"and up to {arguments.dma_address_bits}-bit IOVAs for Storport coherent DMA.")
        if has_block:
            print(f"Granted endpoint-backed block registration authority for device ID "
                  f"{arguments.block_device_id}; Storport requests use a single-SRB, "
                  "single-SG block path when startup capacity probing succeeds.")
        print("Guest code runs in Ring 3 with RW/NX guest memory. Only registered NT "
              "base, pool, serialized single-vCPU spinlock/IRQL, named/unnamed "
              "guest-local device objects (no global NT namespace), and profile-bound "
              "Storport PCI/BAR/stall imports are available; the endpoint handles "
              "bounded synchronous discovery/open/close/buffered-control RPC inside "
              "the guest.")
        if has_pci:
            if has_mmio:
                print("One manifest-authorized PCI device capability is available "
                      "for scoped configuration access and MMIO setup.")
            elif has_dma:
                print("One manifest-authorized PCI device capability is available "
                      "for scoped config reads and IOMMU-backed coherent DMA.")
            else:
                print("One manifest-authorized PCI device capability is available "
                      "for read-only configuration access.")
        if has_mmio:
            print("One manifest-authorized PCI BAR range is available through "
                  "MmMapIoSpace/MmUnmapIoSpace and the bounded "
                  "StorPortGetDeviceBase/StorPortFreeDeviceBase pair; other "
                  "device resources remain unavailable.")
        elif not has_pci:
            print("No hardware capability is delegated; MMIO, DMA and interrupts "
                  "are unavailable. PnP may use a synthetic guest PDO with no "
                  "hardware resources.")
        else:
            print("PCI configuration reads are available for the assigned function; "
                  "MMIO, DMA and interrupts are unavailable.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())

