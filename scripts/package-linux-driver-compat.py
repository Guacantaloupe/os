#!/usr/bin/env python3
"""Build one isolated user-mode DBT runner with an embedded or external .ko."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import linux_module_group_profile
import linux_weak_absence_manifest
import linux_netdev_layout_profile


ROOT = Path(__file__).resolve().parent.parent
MAX_MODULE_BYTES = 64 * 1024 * 1024
MAX_EMBEDDED_MODULE_BYTES = 16 * 1024 * 1024
MAX_RUNNER_ELF_BYTES = 16 * 1024 * 1024
DEFAULT_MODULE_IMAGE_MAX = 64 * 1024
MAX_MODULE_IMAGE_MAX = 32 * 1024 * 1024
MAX_FIRMWARE_MAPS = 16
MAX_FIRMWARE_BYTES = 64 * 1024 * 1024
MAX_MMIO_GRANTS = 6
MAX_MMIO_GRANT_PAGES = 4096
UINT64_MAX = (1 << 64) - 1
PAGE_SIZE = 4096
MAX_RUNNER_SYSTEM_PAGES = 32768
RUNNER_CODE_MAX = 64 * 1024
RUNNER_DATA_MAX = 64 * 1024
RUNNER_HEAP_SIZE = 2 * 1024 * 1024
RUNNER_STACK_SIZE = 64 * 1024
FIRMWARE_NAME_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,126}\Z")
FENTRY_NO_CONSUMER_CONFIG = {
    "CONFIG_FTRACE=y",
    "CONFIG_FUNCTION_TRACER=y",
    "CONFIG_DYNAMIC_FTRACE=y",
    "CONFIG_FTRACE_MCOUNT_RECORD=y",
    "CONFIG_FTRACE_MCOUNT_USE_CC=y",
    "CONFIG_CALL_DEPTH_TRACKING=y",
}
def validate_fentry_no_consumer_config(path: Path) -> None:
    try:
        lines = set(path.read_text(encoding="ascii").splitlines())
    except OSError as error:
        raise RuntimeError(f"cannot read target kernel config {path}: {error}") from error
    except UnicodeDecodeError as error:
        raise RuntimeError(f"target kernel config {path} is not ASCII") from error
    missing = sorted(FENTRY_NO_CONSUMER_CONFIG - lines)
    if missing:
        raise RuntimeError(
            "no-consumer __fentry__ mapping requires exact kernel config "
            "options: " + ", ".join(missing))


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


def runner_mapping_page_footprint(
        module_image_max: int,
        firmware_maps: list[tuple[str, int, int]],
        module_image_bytes: int = 0) -> int:
    """Estimate mapped DBT memory, external module, and firmware pages.

    Keep this layout in sync with runner_map_guest_memory() and
    runner_map_firmware_blobs() in driver_compat_linux_runner.c.
    """
    firmware_total_bytes = sum(size for _, _, size in firmware_maps)
    firmware_heap_extra = firmware_total_bytes + PAGE_SIZE * len(firmware_maps)
    heap_size = RUNNER_HEAP_SIZE + firmware_heap_extra
    if not firmware_maps and module_image_max <= DEFAULT_MODULE_IMAGE_MAX:
        guest_pages = 0
    elif module_image_max > RUNNER_CODE_MAX:
        guest_image_bytes = max(
            module_image_max, RUNNER_CODE_MAX + RUNNER_DATA_MAX)
        guest_storage_bytes = (
            guest_image_bytes + heap_size + RUNNER_STACK_SIZE + 15)
        code_scratch_offset = (guest_storage_bytes + PAGE_SIZE - 1) & \
            ~(PAGE_SIZE - 1)
        data_scratch_offset = code_scratch_offset + module_image_max
        boundary_offset = (data_scratch_offset + module_image_max +
                           PAGE_SIZE - 1) & ~(PAGE_SIZE - 1)
        boundary_bytes = (module_image_max + 7) // 8
        required_bytes = boundary_offset + boundary_bytes
        guest_pages = (required_bytes + PAGE_SIZE - 1) // PAGE_SIZE
    else:
        guest_storage_bytes = (
            RUNNER_CODE_MAX + RUNNER_DATA_MAX + heap_size +
            RUNNER_STACK_SIZE + 15)
        guest_pages = (guest_storage_bytes + PAGE_SIZE - 1) // PAGE_SIZE
    firmware_pages = sum(
        (size + PAGE_SIZE - 1) // PAGE_SIZE
        for _, _, size in firmware_maps)
    module_pages = (module_image_bytes + PAGE_SIZE - 1) // PAGE_SIZE
    return guest_pages + firmware_pages + module_pages


def group_mapping_page_footprint(
        modules: list[dict], max_image_max: int,
        firmware_maps: list[tuple[str, int, int]],
        bundle_bytes: int) -> int:
    """Estimate the group runner's guest storage and shared scratch pages.

    Keep this layout in sync with group_allocate_guest_memory() in
    driver_compat_linux_group.c.
    """
    firmware_total_bytes = sum(size for _, _, size in firmware_maps)
    firmware_heap_extra = firmware_total_bytes + PAGE_SIZE * len(firmware_maps)
    heap_size = RUNNER_HEAP_SIZE + firmware_heap_extra
    total = (bundle_bytes + PAGE_SIZE - 1) // PAGE_SIZE
    for module in modules:
        image_max = int(module["image_max"])
        storage_image = max(image_max, RUNNER_CODE_MAX + RUNNER_DATA_MAX)
        storage_bytes = storage_image + heap_size + RUNNER_STACK_SIZE + 15
        boundary_bytes = (image_max + 7) // 8
        total += (storage_bytes + PAGE_SIZE - 1) // PAGE_SIZE
        total += (boundary_bytes + PAGE_SIZE - 1) // PAGE_SIZE
    total += (max_image_max * 2 + PAGE_SIZE - 1) // PAGE_SIZE
    total += sum((size + PAGE_SIZE - 1) // PAGE_SIZE
                 for _, _, size in firmware_maps)
    return total


def parse_mmio_grants(arguments: argparse.Namespace
                      ) -> list[tuple[int, int | None, int, int, int]]:
    """Return validated (handle, BAR, offset pages, base, pages) grants.

    The legacy single triplet remains accepted unchanged and becomes a direct
    physical-only grant. Repeated ``--mmio-grant`` entries accept
    ``HANDLE:BASE:PAGES``, ``HANDLE:BAR_INDEX:BASE:PAGES`` (legacy offset zero),
    or ``HANDLE:BAR_INDEX:OFFSET_PAGES:BASE:PAGES`` for a BAR subrange. Mixing
    the legacy triplet with repeated grants is rejected so there is one
    unambiguous grant list.
    """
    legacy = (arguments.mmio_cap_handle, arguments.mmio_physical_base,
              arguments.mmio_pages)
    legacy_used = any(value is not None for value in legacy)
    if legacy_used and not all(value is not None for value in legacy):
        raise RuntimeError(
            "--mmio-cap-handle, --mmio-physical-base, and --mmio-pages "
            "must be used together")
    if legacy_used and arguments.mmio_grant:
        raise RuntimeError(
            "--mmio-grant cannot be combined with the legacy "
            "--mmio-cap-handle/--mmio-physical-base/--mmio-pages form")
    grants: list[tuple[int, int | None, int, int, int]] = []
    if legacy_used:
        grants.append((legacy[0], None, 0, legacy[1], legacy[2]))
    for specification in arguments.mmio_grant:
        fields = specification.split(":")
        if len(fields) not in (3, 4, 5):
            raise RuntimeError(
                "--mmio-grant values must use HANDLE:BASE:PAGES, "
                "HANDLE:BAR_INDEX:BASE:PAGES, or "
                "HANDLE:BAR_INDEX:OFFSET_PAGES:BASE:PAGES form")
        try:
            if len(fields) == 3:
                handle, base, pages = (int(field, 0) for field in fields)
                bar_index, offset_pages = None, 0
            elif len(fields) == 4:
                handle, bar_index, base, pages = (
                    int(field, 0) for field in fields)
                offset_pages = 0
            else:
                handle, bar_index, offset_pages, base, pages = (
                    int(field, 0) for field in fields)
        except ValueError as error:
            raise RuntimeError(
                "--mmio-grant fields must be integers") from error
        grants.append((handle, bar_index, offset_pages, base, pages))
    if len(grants) > MAX_MMIO_GRANTS:
        raise RuntimeError("at most six MMIO BAR grants are supported")
    handles: set[int] = set()
    physical_ranges: list[tuple[int, int]] = []
    bar_ranges: list[tuple[int, int, int]] = []
    bar_offsets: set[tuple[int, int]] = set()
    bar_bases: dict[int, int] = {}
    for handle, bar_index, offset_pages, base, pages in grants:
        if not 0 <= handle < 32:
            raise RuntimeError("MMIO capability handle must be in 0..31")
        if base < 0 or base & (PAGE_SIZE - 1):
            raise RuntimeError("MMIO physical base must be page-aligned")
        if not 1 <= pages <= MAX_MMIO_GRANT_PAGES:
            raise RuntimeError("MMIO capability must cover 1..4096 pages")
        if bar_index is not None:
            if not 0 <= bar_index < 6:
                raise RuntimeError("MMIO grant BAR index must be in 0..5")
            if offset_pages < 0 or \
                    offset_pages > UINT64_MAX // PAGE_SIZE or \
                    offset_pages > UINT64_MAX - pages:
                raise RuntimeError("MMIO grant BAR-relative offset overflows")
            if (bar_index, offset_pages) in bar_offsets:
                raise RuntimeError(
                    "duplicate BAR grants are not allowed; use one grant per "
                    "BAR subrange")
            end_pages = offset_pages + pages
            if any(other_bar == bar_index and
                   offset_pages < other_end and other_start < end_pages
                   for other_bar, other_start, other_end in bar_ranges):
                raise RuntimeError(
                    "MMIO grants for one BAR must not overlap")
            offset_bytes = offset_pages * PAGE_SIZE
            if base < offset_bytes:
                raise RuntimeError(
                    "MMIO absolute base is below its BAR-relative offset")
            bar_base = base - offset_bytes
            if bar_index in bar_bases and bar_bases[bar_index] != bar_base:
                raise RuntimeError(
                    "MMIO grants for one BAR must share the same absolute BAR base")
            bar_bases[bar_index] = bar_base
            bar_offsets.add((bar_index, offset_pages))
            bar_ranges.append((bar_index, offset_pages, end_pages))
        size = pages * PAGE_SIZE
        if base > UINT64_MAX - size:
            raise RuntimeError("MMIO capability physical range overflows")
        if handle in handles:
            raise RuntimeError(
                "MMIO capability handles must be unique; aliasing is not allowed")
        end = base + size
        if any(base < other_end and other_base < end
               for other_base, other_end in physical_ranges):
            raise RuntimeError(
                "MMIO capability physical ranges must not overlap or repeat")
        handles.add(handle)
        physical_ranges.append((base, end))
    return grants


def main() -> int:
    parser = argparse.ArgumentParser(
        description=("Build a per-driver Ring 3 runner for an x86-64 Linux "
                     "ET_REL module using the OS DBT/SFI runtime."))
    parser.add_argument("module", nargs="?", type=Path,
                        help="original x86-64 Linux .ko")
    parser.add_argument("module_symvers", nargs="?", type=Path,
                        help="Module.symvers for the exact target kernel")
    parser.add_argument("--group-profile", type=Path,
                        help=("rejected: Linux .ko module groups are disabled "
                              "until a shared guest address space and "
                              "ownership-scoped accounting exist"))
    parser.add_argument("--group-bundle-output", type=Path,
                        help=("rejected: Linux .ko module-group bundles are "
                              "disabled"))
    parser.add_argument("--module-image-max", type=lambda value: int(value, 0),
                        default=DEFAULT_MODULE_IMAGE_MAX, metavar="BYTES",
                        help=("maximum combined relocated code/data image "
                              "size in bytes (64 KiB by default; up to 32 "
                              "MiB with an explicit guest Memory Broker)"))
    parser.add_argument("--module-image-cap-handle",
                        type=lambda value: int(value, 0),
                        help=("read-only manifest capability containing the "
                              "external .ko image (0..31); omits embedded module data"))
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="symbols allowed in the target ABI profile")
    parser.add_argument("--weak-absence-manifest", type=Path,
                        help=("optional proof manifest for genuinely absent "
                              "weak imports; bound to this .ko and full "
                              "Module.symvers"))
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
    parser.add_argument("--fentry-no-consumer", action="store_true",
                        help=("compile the explicit no-ftrace-consumer "
                              "__fentry__ guest RET profile; requires the "
                              "exact target .config"))
    parser.add_argument("--pci-layout-json", type=Path,
                        help=("exact Linux PCI structure offsets from the "
                              "target kernel BTF"))
    parser.add_argument("--kernel-btf", type=Path,
                        help=("exact target vmlinux/BTF file; automatically "
                              "extracts PCI/work_struct layouts, and verifies "
                              "an optional --pci-layout-json"))
    parser.add_argument("--netdev-layout-json", type=Path,
                        help=("pinned compiled netdev/UAPI layout profile; "
                              "required for ethtool link-mode conversion imports"))
    parser.add_argument("--generic-headers-package", type=Path,
                        help="exact generic Linux headers .deb bound by the netdev profile")
    parser.add_argument("--common-headers-package", type=Path,
                        help="exact common Linux headers .deb bound by the netdev profile")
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
    parser.add_argument("--test-auto-stop-after-ticks", type=int,
                        help=("test-only: request the runner's orderly unload "
                              "this many kernel clock ticks after init"))
    parser.add_argument("--dma-device-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest PCI_DEVICE slot carrying CAP_DMA for "
                              "the driver's coherent DMA allocations (0..31)"))
    parser.add_argument("--dma-broker-cap-handle", type=lambda value: int(value, 0),
                        help=("manifest Memory Broker slot used to allocate "
                              "coherent DMA pages (0..31)"))
    parser.add_argument("--guest-memory-broker-cap-handle",
                        type=lambda value: int(value, 0),
                        help=("manifest Memory Broker slot used to allocate "
                              "external DBT guest memory for firmware requests"))
    parser.add_argument("--dma-address-bits", type=lambda value: int(value, 0),
                        help=("maximum coherent DMA address width, 32..48; "
                              "defaults to Linux's 32-bit coherent mask"))
    parser.add_argument("--dma-tx-pool-pages", type=lambda value: int(value, 0),
                        help=("optional fixed-page TO_DEVICE bounce pool "
                              "(1..64 pages); lets a driver's RX mappings "
                              "consume the capability table without starving TX"))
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
    parser.add_argument("--mmio-grant", action="append", default=[],
                        metavar="HANDLE:[BAR_INDEX:[OFFSET_PAGES:]]BASE:PAGES",
                        help=("explicit manifest MMIO capability handle and "
                              "physical range; optional BAR index and "
                              "BAR-relative page offset select a subrange "
                              "grant. May be repeated up to six disjoint "
                              "grants"))
    parser.add_argument("--mmio-device-cap-handle",
                        type=lambda value: int(value, 0),
                        help=("manifest PCI_DEVICE slot with read/write "
                              "access for PCI BAR mapping and enable shims "
                              "(0..31)"))
    parser.add_argument("--firmware-map", action="append", default=[],
                        metavar="NAME=HANDLE:SIZE",
                        help=("bind one exact Linux firmware name to a "
                              "read-only manifest resource capability and "
                              "exact payload size; may be repeated"))
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--shim-source", type=Path,
                        help="optional C file implementing audited extra shims")
    parser.add_argument("--clang")
    parser.add_argument("--linker")
    arguments = parser.parse_args()

    try:
        # Fail closed: the current group design gives each member a separate
        # external guest-memory region and shares one guest-address-keyed runner
        # context.  Cross-member pointers and ownership are therefore unsafe.
        # Keep the group code below only as a future design reference.
        if (arguments.group_profile is not None or
                arguments.group_bundle_output is not None):
            raise RuntimeError(
                "Linux .ko module groups are disabled: the shared guest "
                "address space, per-member ownership, and guest-memory "
                "accounting are not implemented; package a single .ko instead")
        group_mode = False
        if (group_mode and arguments.module_symvers is None and
                arguments.module is not None):
            arguments.module_symvers = arguments.module
            arguments.module = None
        if arguments.module_symvers is None:
            raise RuntimeError("Module.symvers path is required")
        symvers_path = arguments.module_symvers.resolve(strict=True)
        kernel_config_path = (arguments.kernel_config.resolve(strict=True)
                              if arguments.kernel_config else None)
        if arguments.fentry_no_consumer:
            if kernel_config_path is None:
                raise RuntimeError("--fentry-no-consumer requires --kernel-config")
            validate_fentry_no_consumer_config(kernel_config_path)
        group_header = None
        group_modules: list[dict] = []
        module_path = None
        module_bytes = None
        if group_mode:
            if arguments.module is not None:
                raise RuntimeError(
                    "--group-profile cannot be combined with a positional .ko")
            profile_path = arguments.group_profile.resolve(strict=True)
            (_group_document, group_modules, _group_exports,
             module_bytes, _group_ranges, group_header) = (
                 linux_module_group_profile.prepare(profile_path))
            module_size = len(module_bytes)
            arguments.module_image_max = max(
                int(module["image_max"]) for module in group_modules)
        else:
            if arguments.module is None:
                raise RuntimeError("a positional .ko is required without "
                                   "--group-profile")
            module_path = arguments.module.resolve(strict=True)
            module_size = module_path.stat().st_size
        allowlist_path = arguments.allowlist.resolve(strict=True)
        system_map_path = (arguments.system_map.resolve(strict=True)
                           if arguments.system_map else None)
        percpu_allowlist_path = (
            arguments.percpu_allowlist.resolve(strict=True)
            if arguments.percpu_allowlist else None)
        pci_layout_path = (arguments.pci_layout_json.resolve(strict=True)
                           if arguments.pci_layout_json else None)
        netdev_layout_path = (
            arguments.netdev_layout_json.resolve(strict=True)
            if arguments.netdev_layout_json else None)
        generic_headers_package_path = (
            arguments.generic_headers_package.resolve(strict=True)
            if arguments.generic_headers_package else None)
        common_headers_package_path = (
            arguments.common_headers_package.resolve(strict=True)
            if arguments.common_headers_package else None)
        if ((generic_headers_package_path is None) !=
                (common_headers_package_path is None)):
            raise RuntimeError(
                "--generic-headers-package and --common-headers-package "
                "must be supplied together")
        if (netdev_layout_path is None and
                generic_headers_package_path is not None):
            raise RuntimeError(
                "headers package options require --netdev-layout-json")
        kernel_btf_path = (arguments.kernel_btf.resolve(strict=True)
                           if arguments.kernel_btf else None)
        if pci_layout_path is not None and kernel_btf_path is None:
            raise RuntimeError("--pci-layout-json requires --kernel-btf")
        ethtool_mask_nbits = 0
        netdev_layout_document = None
        ethtool_import_names = (
            b"ethtool_convert_legacy_u32_to_link_mode",
            b"ethtool_convert_link_mode_to_legacy_u32",
        )
        module_data = module_path.read_bytes() if module_path else b""
        symvers_data = symvers_path.read_bytes()
        weak_absence_document = {
            "schema": "os.linux-weak-absence.v1",
            "module_sha256": "00" * 32,
            "module_symvers_sha256": "00" * 32,
            "absent_weak_symbols": [],
        }
        if module_path is not None:
            weak_imports, all_target_exports = (
                linux_weak_absence_manifest._parse_inputs(
                    module_data, symvers_data))
            weak_absence_document = linux_weak_absence_manifest.create_manifest(
                module_data, symvers_data, weak_imports, all_target_exports)
        if arguments.weak_absence_manifest is not None:
            if module_path is None:
                raise RuntimeError(
                    "--weak-absence-manifest requires a single original .ko")
            weak_absence_path = arguments.weak_absence_manifest.resolve(
                strict=True)
            try:
                supplied_absence_document = json.loads(
                    weak_absence_path.read_text(encoding="utf-8"))
                linux_weak_absence_manifest.verify_manifest(
                    supplied_absence_document, module_data, symvers_data)
            except (OSError, json.JSONDecodeError, ValueError) as error:
                raise RuntimeError(
                    f"weak import absence manifest rejected: {error}") from error
            if supplied_absence_document != weak_absence_document:
                raise RuntimeError(
                    "weak import absence manifest differs from generated evidence")
        has_ethtool_import = any(name in module_data
                                 for name in ethtool_import_names)
        if has_ethtool_import and netdev_layout_path is None:
            raise RuntimeError(
                "ethtool link-mode imports require --netdev-layout-json")
        if netdev_layout_path is not None:
            if module_path is None:
                raise RuntimeError(
                    "--netdev-layout-json requires a single original .ko")
            if (generic_headers_package_path is None or
                    common_headers_package_path is None):
                raise RuntimeError(
                    "--netdev-layout-json requires --generic-headers-package "
                    "and --common-headers-package")
            try:
                netdev_layout_document = \
                    linux_netdev_layout_profile.validate_profile(
                        netdev_layout_path, module_path, symvers_path,
                        kernel_config_path, arguments.vermagic,
                        generic_headers_package_path,
                        common_headers_package_path)
            except ValueError as error:
                raise RuntimeError(
                    f"invalid pinned netdev layout profile: {error}") from error
            ethtool_mask_nbits = netdev_layout_document["layout"][
                "ethtool_link_mode_mask_nbits"]
        if percpu_allowlist_path and not system_map_path:
            raise RuntimeError("--percpu-allowlist requires --system-map")
        shim_path = (arguments.shim_source.resolve(strict=True)
                     if arguments.shim_source else None)
        output_path = arguments.output.resolve()
        output_path.parent.mkdir(parents=True, exist_ok=True)
        if not (DEFAULT_MODULE_IMAGE_MAX <= arguments.module_image_max <=
                MAX_MODULE_IMAGE_MAX):
            raise RuntimeError(
                "--module-image-max must be between 64 KiB and 32 MiB")
        if arguments.module_image_max % 4096:
            raise RuntimeError(
                "--module-image-max must be a multiple of 4096 bytes")
        if group_mode and arguments.guest_memory_broker_cap_handle is None:
            raise RuntimeError(
                "--group-profile requires an explicit "
                "--guest-memory-broker-cap-handle for per-module guest storage")
        if (arguments.module_image_max > DEFAULT_MODULE_IMAGE_MAX and
                arguments.guest_memory_broker_cap_handle is None):
            raise RuntimeError(
                "--module-image-max above 64 KiB requires an explicit "
                "--guest-memory-broker-cap-handle")
        if module_size < 64 or module_size > MAX_MODULE_BYTES:
            raise RuntimeError("module size must be between 64 bytes and 64 MiB")
        mmio_grants = parse_mmio_grants(arguments)
        mmio_handles = {
            handle for handle, _bar, _offset, _base, _pages in mmio_grants
        }
        if arguments.module_image_cap_handle is not None and not (
                0 <= arguments.module_image_cap_handle < 32):
            raise RuntimeError("module image capability handle must be in 0..31")
        if arguments.module_image_cap_handle is not None and \
                (arguments.module_image_cap_handle in mmio_handles or
                 arguments.module_image_cap_handle in (
                    arguments.irq_cap_handle,
                    arguments.native_dbt_broker_cap,
                    arguments.service_endpoint_cap_handle,
                    arguments.mmio_device_cap_handle,
                    arguments.dma_device_cap_handle,
                    arguments.dma_broker_cap_handle,
                    arguments.guest_memory_broker_cap_handle,
                 )):
            raise RuntimeError(
                "module image capability must differ from all other runner resources")
        if (arguments.module_image_cap_handle is None and
                module_size > MAX_EMBEDDED_MODULE_BYTES):
            raise RuntimeError(
                "modules above 16 MiB require --module-image-cap-handle")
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
        for handle in mmio_handles:
            if handle in (arguments.irq_cap_handle,
                          arguments.native_dbt_broker_cap):
                raise RuntimeError(
                    "MMIO capability handles must differ from IRQ and native "
                    "DBT broker handles")
        if arguments.mmio_device_cap_handle is not None:
            if not mmio_grants:
                raise RuntimeError(
                    "--mmio-device-cap-handle requires an MMIO capability profile")
            if arguments.target_isa != "x86_64":
                raise RuntimeError(
                    "PCI BAR-backed iomap currently requires the x86_64 "
                    "PCI Device-info path")
            if not 0 <= arguments.mmio_device_cap_handle < 32:
                raise RuntimeError(
                    "MMIO Device capability handle must be in 0..31")
            if arguments.mmio_device_cap_handle in mmio_handles or \
                    arguments.mmio_device_cap_handle in (
                        arguments.irq_cap_handle,
                        arguments.native_dbt_broker_cap,
                        arguments.service_endpoint_cap_handle,
                        arguments.dma_broker_cap_handle):
                raise RuntimeError(
                    "MMIO Device capability handle must differ from IRQ, "
                    "every MMIO grant, service endpoint, native DBT broker, "
                    "and DMA Memory Broker handles")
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
            if arguments.dma_device_cap_handle in mmio_handles or \
                    arguments.dma_device_cap_handle in (
                        arguments.irq_cap_handle,
                        arguments.native_dbt_broker_cap,
                        arguments.service_endpoint_cap_handle):
                raise RuntimeError(
                    "DMA Device capability handle must be distinct from IRQ, "
                    "every MMIO grant, service endpoint, and native DBT broker "
                    "handles")
            if arguments.dma_broker_cap_handle in mmio_handles or \
                    arguments.dma_broker_cap_handle in (
                        arguments.irq_cap_handle,
                        arguments.service_endpoint_cap_handle):
                raise RuntimeError(
                    "DMA Memory Broker handle must be distinct from IRQ, "
                    "every MMIO grant, and service endpoint handles")
            if arguments.dma_address_bits is None:
                arguments.dma_address_bits = 32
            if not 32 <= arguments.dma_address_bits <= 48:
                raise RuntimeError("DMA address width must be in 32..48")
        elif arguments.dma_address_bits is not None:
            raise RuntimeError("--dma-address-bits requires DMA capability handles")
        if arguments.dma_tx_pool_pages is not None:
            if arguments.dma_device_cap_handle is None:
                raise RuntimeError(
                    "--dma-tx-pool-pages requires DMA capability handles")
            if not 1 <= arguments.dma_tx_pool_pages <= 64:
                raise RuntimeError("DMA TX pool pages must be in 1..64")
        if arguments.native_dbt_broker_cap is not None:
            if arguments.target_isa != "x86_64":
                raise RuntimeError("native DBT execution currently requires an x86_64 host")
            if not 0 <= arguments.native_dbt_broker_cap < 32:
                raise RuntimeError("native DBT broker capability handle must be in 0..31")
        if arguments.service_endpoint_cap_handle is not None:
            if not 0 <= arguments.service_endpoint_cap_handle < 32:
                raise RuntimeError(
                    "service endpoint capability handle must be in 0..31")
            if arguments.service_endpoint_cap_handle in mmio_handles or \
                    arguments.service_endpoint_cap_handle in (
                        arguments.irq_cap_handle,
                        arguments.native_dbt_broker_cap):
                raise RuntimeError(
                    "service endpoint capability handle must differ from IRQ, "
                    "every MMIO grant, and native DBT broker handles")
        if len(arguments.firmware_map) > MAX_FIRMWARE_MAPS:
            raise RuntimeError("at most 16 firmware mappings are supported")
        firmware_maps: list[tuple[str, int, int]] = []
        firmware_names: set[str] = set()
        firmware_handles: set[int] = set()
        firmware_total_bytes = 0
        reserved_handles = {
            value for value in (
                arguments.irq_cap_handle,
                arguments.native_dbt_broker_cap,
                arguments.service_endpoint_cap_handle,
                arguments.mmio_device_cap_handle,
                arguments.module_image_cap_handle,
                arguments.dma_device_cap_handle,
                arguments.dma_broker_cap_handle,
            ) if value is not None
        } | mmio_handles
        for specification in arguments.firmware_map:
            name, separator, fields = specification.partition("=")
            handle_text, colon, size_text = fields.partition(":")
            if not separator or not colon or not FIRMWARE_NAME_PATTERN.fullmatch(name):
                raise RuntimeError(
                    "firmware mappings must use safe names in NAME=HANDLE:SIZE form")
            if name.startswith("/") or "//" in name or "\\" in name or \
                    any(part in ("", ".", "..") for part in name.split("/")):
                raise RuntimeError("firmware names must be normalized relative paths")
            try:
                handle = int(handle_text, 0)
                size = int(size_text, 0)
            except ValueError as error:
                raise RuntimeError(
                    "firmware capability handles and sizes must be integers") from error
            if not 0 <= handle < 32:
                raise RuntimeError("firmware capability handle must be in 0..31")
            if not 1 <= size <= MAX_FIRMWARE_BYTES:
                raise RuntimeError("firmware payload size must be in 1..64 MiB")
            if name in firmware_names or handle in firmware_handles:
                raise RuntimeError(
                    "firmware names and capability handles must be unique")
            if handle in reserved_handles:
                raise RuntimeError(
                    "firmware capability handle must differ from other runner resources")
            firmware_names.add(name)
            firmware_handles.add(handle)
            firmware_total_bytes += size
            firmware_maps.append((name, handle, size))
        if firmware_total_bytes > MAX_FIRMWARE_BYTES:
            raise RuntimeError("combined firmware payloads may not exceed 64 MiB")
        module_image_bytes = (
            module_size if arguments.module_image_cap_handle is not None else 0)
        if group_mode:
            runner_pages = group_mapping_page_footprint(
                group_modules, arguments.module_image_max, firmware_maps,
                module_image_bytes)
        else:
            runner_pages = runner_mapping_page_footprint(
                arguments.module_image_max, firmware_maps,
                module_image_bytes)
        if runner_pages > MAX_RUNNER_SYSTEM_PAGES:
            raise RuntimeError(
                f"runner profile needs at least {runner_pages} mapped pages "
                f"for its DBT image, external module, and firmware, exceeding the current "
                f"{MAX_RUNNER_SYSTEM_PAGES}-page MemoryObject system budget; "
                "reduce --module-image-max or firmware payload sizes")
        guest_memory_broker = (
            arguments.guest_memory_broker_cap_handle if group_mode else None)
        if group_mode:
            # Every group member owns a private guest storage range and the
            # group shares one code/data scratch range.
            if guest_memory_broker is None:
                raise RuntimeError(
                    "module-group profiles require a guest Memory Broker")
        elif firmware_maps:
            guest_memory_broker = (
                arguments.guest_memory_broker_cap_handle
                if arguments.guest_memory_broker_cap_handle is not None else
                arguments.dma_broker_cap_handle
                if arguments.dma_broker_cap_handle is not None else
                arguments.native_dbt_broker_cap
            )
            if guest_memory_broker is None:
                raise RuntimeError(
                    "firmware mappings require a manifest Memory Broker; "
                    "pass --guest-memory-broker-cap-handle or configure the "
                    "DMA/native DBT broker")
        elif arguments.module_image_max > DEFAULT_MODULE_IMAGE_MAX:
            # Large module images must use the explicitly selected broker;
            # DMA/native brokers are not implicit substitutes for this path.
            guest_memory_broker = arguments.guest_memory_broker_cap_handle
        elif arguments.guest_memory_broker_cap_handle is not None:
            raise RuntimeError(
                "--guest-memory-broker-cap-handle requires --firmware-map "
                "or --module-image-max above 64 KiB")
        if guest_memory_broker is not None:
            if not 0 <= guest_memory_broker < 32:
                raise RuntimeError(
                    "guest Memory Broker capability handle must be in 0..31")
            if guest_memory_broker in firmware_handles:
                raise RuntimeError(
                    "guest Memory Broker handle must differ from firmware handles")
            if guest_memory_broker in mmio_handles:
                raise RuntimeError(
                    "guest Memory Broker handle must not name an MMIO grant")
            for other_handle in (
                arguments.irq_cap_handle,
                arguments.service_endpoint_cap_handle,
                arguments.mmio_device_cap_handle,
                arguments.dma_device_cap_handle,
                arguments.module_image_cap_handle,
            ):
                if guest_memory_broker == other_handle:
                    raise RuntimeError(
                        "guest Memory Broker handle must not name an IRQ, "
                        "endpoint, MMIO, or device capability")
        if arguments.semaphore_count_offset is not None and (
                not 0 <= arguments.semaphore_count_offset <= 4092 or
                arguments.semaphore_count_offset & 3):
            raise RuntimeError(
                "semaphore count offset must be 4-byte aligned and in 0..4092")
        if not group_mode:
            assert module_path is not None
            with module_path.open("rb") as module_file:
                elf_header = module_file.read(64)
            if (elf_header[:4] != b"\x7fELF" or elf_header[4] != 2 or
                    elf_header[5] != 1 or elf_header[6] != 1 or
                    int.from_bytes(elf_header[16:18], "little") != 1 or
                    int.from_bytes(elf_header[18:20], "little") != 62 or
                    int.from_bytes(elf_header[20:24], "little") != 1):
                raise RuntimeError(
                    "module must be little-endian ELF64 x86-64 ET_REL")

        clang = tool_path(arguments.clang, "clang")
        linker = tool_path(arguments.linker, "ld.lld")
        target, linker_script = (
            ("x86_64-unknown-none", "kernel/user/user.ld")
            if arguments.target_isa == "x86_64" else
            ("aarch64-unknown-none", "kernel/user/user_aarch64.ld")
        )

        with tempfile.TemporaryDirectory(prefix="os-driver-compat-") as name:
            work = Path(name)
            if arguments.module_image_cap_handle is None:
                embedded_module = work / "driver_module.bin"
                if group_mode:
                    embedded_module.write_bytes(module_bytes or b"")
                else:
                    assert module_path is not None
                    shutil.copyfile(module_path, embedded_module)
            if group_mode:
                assert group_header is not None
                (work / "generated_linux_driver_group.h").write_text(
                    group_header, encoding="utf-8", newline="\n")
                if arguments.group_bundle_output is not None:
                    bundle_output = arguments.group_bundle_output.resolve()
                    if bundle_output == output_path:
                        raise RuntimeError(
                            "--group-bundle-output must differ from --output")
                    bundle_output.parent.mkdir(parents=True, exist_ok=True)
                    bundle_output.write_bytes(module_bytes or b"")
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
            if netdev_layout_path is not None:
                profile_command.extend((
                    "--netdev-layout-json", str(netdev_layout_path),
                    "--target-module", str(module_path),
                    "--generic-headers-package",
                    str(generic_headers_package_path),
                    "--common-headers-package",
                    str(common_headers_package_path),
                ))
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
            if kernel_config_path:
                profile_command.extend(("--kernel-config",
                                        str(kernel_config_path)))
            if kernel_btf_path:
                profile_command.extend(("--kernel-btf", str(kernel_btf_path)))
                if pci_layout_path:
                    profile_command.extend(("--pci-layout-json",
                                            str(pci_layout_path)))
            if system_map_path:
                profile_command.extend(("--system-map", str(system_map_path)))
            if percpu_allowlist_path:
                profile_command.extend(("--percpu-allowlist",
                                        str(percpu_allowlist_path)))
            run(profile_command, ROOT)
            profile_header_text = profile_header.read_text(encoding="utf-8")
            expected_mask_define = (
                "#define OS_LINUX_ETHTOOL_LINK_MODE_MASK_NBITS "
                f"{ethtool_mask_nbits}U")
            if profile_header_text.count(expected_mask_define) != 1:
                raise RuntimeError(
                    "generated Linux profile did not retain the validated "
                    "ethtool mask width")
            generated_defines = []
            generated_defines.extend(
                linux_weak_absence_manifest.render_profile_defines(
                    weak_absence_document))
            if netdev_layout_document is not None:
                skb_layout = netdev_layout_document["layout"]["struct sk_buff"]
                skb_fields = skb_layout["fields"]
                shared_layout = netdev_layout_document["layout"][
                    "struct skb_shared_info"]
                shared_fields = shared_layout["fields"]
                skb_frag_layout = netdev_layout_document["layout"][
                    "typedef skb_frag_t"]
                skb_frag_fields = skb_frag_layout["fields"]
                pinned_skb_values = {
                    "SKB_SIZE": skb_layout["size"],
                    "SKB_NEXT_OFFSET": skb_fields["next"],
                    "SKB_DEV_OFFSET": skb_fields["dev"],
                    "SKB_SK_OFFSET": skb_fields["sk"],
                    "SKB_PROTOCOL_OFFSET": skb_fields["protocol"],
                    "SKB_MAC_HEADER_OFFSET": skb_fields["mac_header"],
                    "SKB_PKT_TYPE_OFFSET": skb_fields["pkt_type"],
                    "SKB_LEN_OFFSET": skb_fields["len"],
                    "SKB_DATA_LEN_OFFSET": skb_fields["data_len"],
                    "SKB_TRUESIZE_OFFSET": skb_fields["truesize"],
                    "SKB_TAIL_OFFSET": skb_fields["tail"],
                    "SKB_END_OFFSET": skb_fields["end"],
                    "SKB_HEAD_OFFSET": skb_fields["head"],
                    "SKB_DATA_OFFSET": skb_fields["data"],
                    "SKB_USERS_OFFSET": skb_fields["users"],
                    "SKB_DESTRUCTOR_OFFSET": skb_fields["destructor"],
                    "SKB_REFDST_OFFSET": skb_fields["_skb_refdst"],
                    "SKB_NFCT_OFFSET": skb_fields["_nfct"],
                    "SKB_ACTIVE_EXTENSIONS_OFFSET": skb_fields[
                        "active_extensions"],
                    "SKB_CLONED_FLAGS_OFFSET": skb_fields[
                        "__cloned_offset"],
                    "SKB_SHARED_INFO_SIZE": shared_layout["size"],
                    "SKB_SHARED_INFO_FLAGS_OFFSET": shared_fields["flags"],
                    "SKB_SHARED_INFO_NR_FRAGS_OFFSET": shared_fields[
                        "nr_frags"],
                    "SKB_SHARED_INFO_FRAG_LIST_OFFSET": shared_fields[
                        "frag_list"],
                    "SKB_SHARED_INFO_DATAREF_OFFSET": shared_fields[
                        "dataref"],
                    "SKB_SHARED_INFO_DESTRUCTOR_ARG_OFFSET": shared_fields[
                        "destructor_arg"],
                    "SKB_SHARED_INFO_FRAGS_OFFSET": shared_fields["frags"],
                    "SKB_FRAG_SIZE": skb_frag_layout["size"],
                    "SKB_FRAG_PAGE_OFFSET": skb_frag_fields["bv_page"],
                    "SKB_FRAG_LEN_OFFSET": skb_frag_fields["bv_len"],
                    "SKB_FRAG_OFFSET_OFFSET": skb_frag_fields["bv_offset"],
                    "MAX_SKB_FRAGS": netdev_layout_document["layout"][
                        "max_skb_frags"],
                    "SKB_NAPI_ID_OFFSET": skb_fields["napi_id"],
                    "NAPI_SIZE": netdev_layout_document["layout"][
                        "struct napi_struct"]["size"],
                    "NAPI_DEV_OFFSET": netdev_layout_document["layout"][
                        "struct napi_struct"]["fields"]["dev"],
                    "NAPI_POLL_LIST_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"]["poll_list"],
                    "NAPI_STATE_OFFSET": netdev_layout_document["layout"][
                        "struct napi_struct"]["fields"]["state"],
                    "NAPI_DEFER_HARD_IRQS_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"][
                            "defer_hard_irqs_count"],
                    "NAPI_GRO_BITMASK_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"][
                            "gro_bitmask"],
                    "NAPI_LIST_OWNER_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"][
                            "list_owner"],
                    "NAPI_RX_LIST_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"]["rx_list"],
                    "NAPI_RX_COUNT_OFFSET": netdev_layout_document[
                        "layout"]["struct napi_struct"]["fields"]["rx_count"],
                    "NAPI_SKB_OFFSET": netdev_layout_document["layout"][
                        "struct napi_struct"]["fields"]["skb"],
                    "NAPI_NAPI_ID_OFFSET": netdev_layout_document["layout"][
                        "struct napi_struct"]["fields"]["napi_id"],
                    "GRO_MAX_HEAD": netdev_layout_document["layout"][
                        "gro_max_head"],
                    "NAPI_STATE_SCHED_MASK": netdev_layout_document[
                        "layout"]["napi_complete_semantics"][
                            "state_sched_mask"],
                    "NAPI_STATE_MISSED_MASK": netdev_layout_document[
                        "layout"]["napi_complete_semantics"][
                            "state_missed_mask"],
                    "NAPI_STATE_EARLY_RETURN_MASK": netdev_layout_document[
                        "layout"]["napi_complete_semantics"][
                            "state_early_return_mask"],
                    "NAPI_STATE_CLEAR_MASK": netdev_layout_document[
                        "layout"]["napi_complete_semantics"][
                            "state_clear_mask"],
                    "NET_DEVICE_SIZE": netdev_layout_document["layout"][
                        "struct net_device"]["size"],
                    "NET_DEVICE_STATE_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"][
                            "struct net_device"]["fields"]["state"],
                    "NET_DEVICE_CARRIER_DOWN_COUNT_OFFSET":
                        netdev_layout_document["layout"][
                            "allocation_registration"]["struct net_device"][
                                "fields"]["carrier_down_count"],
                    "NET_DEVICE_CARRIER_UP_COUNT_OFFSET":
                        netdev_layout_document["layout"][
                            "allocation_registration"]["struct net_device"][
                                "fields"]["carrier_up_count"],
                    "NET_DEVICE_DEV_OFFSET": netdev_layout_document[
                        "layout"]["struct net_device"]["fields"]["dev"],
                    "NET_DEVICE_PHYDEV_OFFSET": netdev_layout_document[
                        "layout"]["struct net_device"]["fields"]["phydev"],
                    "NET_DEVICE_DEV_ADDR_OFFSET": netdev_layout_document[
                        "layout"]["struct net_device"]["fields"]["dev_addr"],
                    "NET_DEVICE_DEV_ADDR_SHADOW_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"]["struct net_device"][
                            "fields"]["dev_addr_shadow"],
                    "NET_DEVICE_DEV_ADDRS_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"]["struct net_device"][
                            "fields"]["dev_addrs"],
                    "NETDEV_HW_ADDR_SIZE": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"]["size"],
                    "NETDEV_HW_ADDR_NODE_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["node"],
                    "NETDEV_HW_ADDR_LIST_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["list"],
                    "NETDEV_HW_ADDR_ADDR_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["addr"],
                    "NETDEV_HW_ADDR_ADDR_SIZE": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["addr_size"],
                    "NETDEV_HW_ADDR_TYPE_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["type"],
                    "NETDEV_HW_ADDR_REFCOUNT_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"]["struct netdev_hw_addr"][
                            "fields"]["refcount"],
                    "NETDEV_HW_ADDR_LIST_SIZE": netdev_layout_document["layout"][
                        "allocation_registration"]["struct netdev_hw_addr_list"]["size"],
                    "NETDEV_HW_ADDR_LIST_COUNT_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"]["struct netdev_hw_addr_list"][
                            "fields"]["count"],
                    "NETDEV_HW_ADDR_LIST_TREE_OFFSET": netdev_layout_document[
                        "layout"]["allocation_registration"]["struct netdev_hw_addr_list"][
                            "fields"]["tree"],
                    "RB_NODE_SIZE": netdev_layout_document["layout"][
                        "allocation_registration"]["struct rb_node"]["size"],
                    "RB_NODE_PARENT_COLOR_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct rb_node"]["fields"][
                            "parent_color"],
                    "RB_NODE_RIGHT_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct rb_node"]["fields"]["right"],
                    "RB_NODE_LEFT_OFFSET": netdev_layout_document["layout"][
                        "allocation_registration"]["struct rb_node"]["fields"]["left"],
                    "NET_DEVICE_BROADCAST_OFFSET": netdev_layout_document[
                        "layout"]["struct net_device"]["fields"]["broadcast"],
                    "NET_DEVICE_ADDR_LEN_OFFSET": netdev_layout_document[
                        "layout"]["struct net_device"]["fields"]["addr_len"],
                    "NET_DEVICE_NAPI_DEFER_HARD_IRQS_OFFSET":
                        netdev_layout_document["layout"][
                            "allocation_registration"]["struct net_device"][
                                "fields"]["napi_defer_hard_irqs"],
                    "NET_DEVICE_GRO_FLUSH_TIMEOUT_OFFSET":
                        netdev_layout_document["layout"][
                            "allocation_registration"]["struct net_device"][
                                "fields"]["gro_flush_timeout"],
                    "NET_SKB_PAD": netdev_layout_document["layout"][
                        "skb_allocation_constants"]["net_skb_pad"],
                    "NET_IP_ALIGN": netdev_layout_document["layout"][
                        "skb_allocation_constants"]["net_ip_align"],
                    "L1_CACHE_BYTES": netdev_layout_document["layout"][
                        "skb_allocation_constants"]["l1_cache_bytes"],
                }
                generated_defines.extend(
                    f"#define OS_LINUX_DRIVER_{name} {value}U"
                    for name, value in pinned_skb_values.items())
                dql_layout = netdev_layout_document["layout"]["dql"]
                dql_fields = dql_layout["fields"]
                generated_defines.extend(
                    f"#define OS_LINUX_DRIVER_DQL_{name} {value}U"
                    for name, value in {
                        "SIZE": dql_layout["size"],
                        "NUM_QUEUED_OFFSET": dql_fields["num_queued"],
                        "ADJ_LIMIT_OFFSET": dql_fields["adj_limit"],
                        "LAST_OBJ_CNT_OFFSET": dql_fields["last_obj_cnt"],
                        "LIMIT_OFFSET": dql_fields["limit"],
                        "NUM_COMPLETED_OFFSET": dql_fields["num_completed"],
                        "PREV_OVLIMIT_OFFSET": dql_fields["prev_ovlimit"],
                        "PREV_NUM_QUEUED_OFFSET": dql_fields["prev_num_queued"],
                        "PREV_LAST_OBJ_CNT_OFFSET": dql_fields["prev_last_obj_cnt"],
                        "LOWEST_SLACK_OFFSET": dql_fields["lowest_slack"],
                        "SLACK_START_TIME_OFFSET": dql_fields["slack_start_time"],
                        "MAX_LIMIT_OFFSET": dql_fields["max_limit"],
                        "MIN_LIMIT_OFFSET": dql_fields["min_limit"],
                        "SLACK_HOLD_TIME_OFFSET": dql_fields["slack_hold_time"],
                    }.items())
                qdisc_layout = netdev_layout_document["layout"]["qdisc"]
                queue_layout = netdev_layout_document["layout"][
                    "struct netdev_queue"]
                generated_defines.extend(
                    f"#define OS_LINUX_DRIVER_QDISC_{name} {value}U"
                    for name, value in {
                        "SIZE": qdisc_layout["size"],
                        "STATE_OFFSET": qdisc_layout["state_offset"],
                        "NEXT_SCHED_OFFSET": qdisc_layout[
                            "next_sched_offset"],
                        "DEQUEUE_OFFSET": qdisc_layout["dequeue_offset"],
                        "SCHEDULED_BIT": qdisc_layout["scheduled_bit"],
                        "XMIT_STOPPED_MASK": qdisc_layout[
                            "xmit_stopped_mask"],
                        "NETDEV_QUEUE_SIZE": queue_layout["size"],
                        "NETDEV_QUEUE_STATE_OFFSET": queue_layout[
                            "fields"]["state"],
                        "NETDEV_QUEUE_QDISC_OFFSET": queue_layout[
                            "fields"]["qdisc"],
                    }.items())
            if arguments.fentry_no_consumer:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_FENTRY_NO_CONSUMER 1U")
            if guest_memory_broker is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_GUEST_MEMORY_BROKER_CAP_HANDLE "
                    f"{guest_memory_broker}U")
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
            if arguments.test_auto_stop_after_ticks is not None:
                if not 1 <= arguments.test_auto_stop_after_ticks <= 60000:
                    raise RuntimeError(
                        "--test-auto-stop-after-ticks must be between 1 and 60000")
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_TEST_AUTO_STOP_AFTER_TICKS "
                    f"{arguments.test_auto_stop_after_ticks}U")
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
            if mmio_grants:
                grant_entries = []
                for handle, bar_index, offset_pages, base, pages in mmio_grants:
                    bar_text = ("0xffffffffU" if bar_index is None
                                else f"{bar_index}U")
                    grant_entries.append(
                        f"{{0x{base:X}ULL,{handle}U,{pages}U,"
                        f"{bar_text},{offset_pages}ULL}}")
                grant_initializers = "{" + ",".join(grant_entries) + "}"
                generated_defines.extend((
                    "#define OS_LINUX_DRIVER_MMIO_GRANT_COUNT "
                    f"{len(mmio_grants)}U",
                    "#define OS_LINUX_DRIVER_MMIO_GRANT_INITIALIZERS "
                    f"{grant_initializers}",
                ))
                if len(mmio_grants) == 1:
                    handle, _bar, _offset, base, pages = mmio_grants[0]
                    generated_defines.extend((
                        "#define OS_LINUX_DRIVER_MMIO_CAP_HANDLE "
                        f"{handle}U",
                        "#define OS_LINUX_DRIVER_MMIO_PHYSICAL_BASE "
                        f"0x{base:X}ULL",
                        "#define OS_LINUX_DRIVER_MMIO_PAGES "
                        f"{pages}U",
                    ))
            if arguments.mmio_device_cap_handle is not None:
                generated_defines.append(
                    "#define OS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE "
                    f"{arguments.mmio_device_cap_handle}U")
            if firmware_maps:
                generated_defines.extend((
                    "#define OS_LINUX_DRIVER_FIRMWARE_MAP_COUNT "
                    f"{len(firmware_maps)}U",
                    "#define OS_LINUX_DRIVER_FIRMWARE_MAP_INITIALIZERS " +
                    "{" + ",".join(
                        "{\"%s\",%uU,%uU,%uULL,0ULL,0U,0U}" %
                        (name, len(name), handle, size)
                        for name, handle, size in firmware_maps
                    ) + "}",
                ))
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

            module_assembly = work / "embedded_module.S"
            if arguments.module_image_cap_handle is None:
                section_type = "@progbits" if arguments.target_isa == "x86_64" \
                    else "%progbits"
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
                f"-DOS_LINUX_DRIVER_MODULE_IMAGE_MAX="
                f"{arguments.module_image_max}U",
            ]
            if arguments.fentry_no_consumer:
                flags.append("-DOS_LINUX_DRIVER_FENTRY_NO_CONSUMER=1U")
            if group_mode:
                # Unreachable while the early group rejection above is in place.
                # Retained for the future implementation; the group header guard
                # currently rejects this define at compile time.
                flags.append("-DOS_LINUX_DRIVER_GROUP=1")
            if arguments.module_image_cap_handle is not None:
                flags.append(
                    "-DOS_LINUX_DRIVER_MODULE_IMAGE_CAP_HANDLE="
                    f"{arguments.module_image_cap_handle}U")
                flags.append(
                    "-DOS_LINUX_DRIVER_MODULE_IMAGE_SIZE="
                    f"{module_size}ULL")
            if arguments.target_isa == "x86_64":
                flags.extend(("-mno-red-zone", "-mno-mmx", "-mno-avx"))
            if firmware_maps:
                guest_heap_extra = firmware_total_bytes + 4096 * len(firmware_maps)
                flags.append(
                    "-DOS_LINUX_DRIVER_GUEST_HEAP_EXTRA="
                    f"{guest_heap_extra}U")

            sources = [
                ROOT / "kernel/user/driver_compat_linux_runner.c",
                ROOT / "kernel/user/driver_compat_linux_netdev_bridge.c",
                ROOT / "kernel/user/driver_compat_dbt.c",
                ROOT / "kernel/user/driver_compat_code_cache.c",
                ROOT / "kernel/user/driver_compat_elf64_loader.c",
                ROOT / "kernel/user/driver_compat_linux_shims.c",
                ROOT / "kernel/user/driver_compat_linux_weak_absence.c",
                ROOT / "kernel/user/driver_compat_sha256.c",
                ROOT / "kernel/src/string.c",
            ]
            if group_mode:
                sources.append(ROOT / "kernel/user/driver_compat_linux_group.c")
            if shim_path:
                sources.append(shim_path)
            if arguments.module_image_cap_handle is None:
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
                if (source.name == "driver_compat_linux_runner.c" and
                        arguments.dma_tx_pool_pages is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_DMA_TX_POOL_PAGES="
                        f"{arguments.dma_tx_pool_pages}U",
                    ]
                if (source.name == "driver_compat_linux_shims.c" and
                        arguments.mmio_device_cap_handle is not None):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_MMIO_DEVICE_CAP_HANDLE="
                        f"{arguments.mmio_device_cap_handle}U",
                        "-DOS_LINUX_DRIVER_MMIO_PROFILE_ENABLE=1U",
                    ]
                if (source.name == "driver_compat_linux_shims.c" and
                        firmware_maps):
                    compile_flags = [
                        *compile_flags,
                        "-DOS_LINUX_DRIVER_FIRMWARE_ENABLE=1U",
                    ]
                run([clang, *compile_flags, "-o", str(object_path),
                     str(source)], work if source == module_assembly else ROOT)
                objects.append(object_path)

            run([
                linker, "-T", str(ROOT / linker_script),
                "-o", str(output_path), *(str(path) for path in objects),
            ], ROOT)
        if output_path.stat().st_size > MAX_RUNNER_ELF_BYTES:
            raise RuntimeError(
                "runner ELF exceeds the OS 16 MiB user-image limit; "
                "use --module-image-cap-handle to keep the .ko outside the runner")
        print(f"Built per-driver Ring 3 DBT runner: {output_path}")
        if arguments.module_image_cap_handle is None:
            print("The .ko remains embedded read-only; the guest runs through the "
                  "Linux ABI profile and fails closed on unsupported imports or instructions.")
        else:
            print("The .ko is supplied through the explicitly assigned read-only "
                  "module-image capability; it is not embedded in the runner ELF.")
        if firmware_maps:
            print("Mapped firmware is limited to the explicitly named, "
                  "read-only manifest capabilities in this runner profile.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
