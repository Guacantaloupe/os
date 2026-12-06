#!/usr/bin/env python3
"""Package one exact x86-64 i915 .ko and stage its bounded driver manifest."""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
STAGE_DIR = ROOT / "build/i915-linux-compat-x86_64"
MODULE_TAG = "driver:i915-linux-compat-x86_64"
MANIFEST_TAG = "manifest:driver:i915-linux-compat-x86_64"
FIRMWARE_SPEC_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,126}\Z")
MAX_MODULE_BYTES = 64 * 1024 * 1024
MAX_FIRMWARE_BYTES = 16 * 1024 * 1024
MAX_MMIO_GRANTS = 6
MAX_MMIO_GRANT_PAGES = 4096
UINT64_MAX = (1 << 64) - 1
I915_FIRMWARE_ID_MIN = 0x49000000
I915_FIRMWARE_ID_MAX = 0x49FFFFFF
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_SECTION = struct.Struct("<IIQQQQIIQQ")
SHT_NULL = 0
SHT_PROGBITS = 1
SHT_STRTAB = 3
MAX_SECTIONS = 1024
PCI_MODALIAS_RE = re.compile(
    r"^pci:v(?P<vendor>(?:[0-9a-f]{8}|\*))"
    r"d(?P<device>(?:[0-9a-f]{8}|\*))"
    r"sv(?P<subvendor>(?:[0-9a-f]{8}|\*))"
    r"sd(?P<subdevice>(?:[0-9a-f]{8}|\*))"
    r"bc(?P<base_class>(?:[0-9a-f]{2}|\*))"
    r"sc(?P<sub_class>(?:[0-9a-f]{2}|\*))"
    r"i(?P<interface>(?:[0-9a-f]{2}\*?|\*))$",
    re.IGNORECASE,
)


def integer(value: str) -> int:
    try:
        return int(value, 0)
    except ValueError as error:
        raise argparse.ArgumentTypeError(f"invalid integer {value!r}") from error


def resolve_file(path: Path, label: str) -> Path:
    try:
        resolved = path.resolve(strict=True)
    except OSError as error:
        raise RuntimeError(f"{label} does not exist: {path}: {error}") from error
    if not resolved.is_file():
        raise RuntimeError(f"{label} must be a regular file: {resolved}")
    return resolved


def checked_span(data: bytes, offset: int, size: int, label: str) -> bytes:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise RuntimeError(f"{label} lies outside the i915 module")
    return data[offset:offset + size]


def inspect_i915_module(data: bytes, vendor_id: int,
                        device_id: int) -> tuple[bool, frozenset[str]]:
    """Return the PCI alias match and firmware names from one module snapshot."""
    if len(data) < ELF_HEADER.size or len(data) > MAX_MODULE_BYTES:
        raise RuntimeError("i915 module must be between 64 bytes and 64 MiB")
    (ident, elf_type, machine, version, _entry, program_offset,
     section_offset, _flags, header_size, program_entry_size, program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or ident[4] != 2 or ident[5] != 1 or
            ident[6] != 1 or elf_type != 1 or machine != 62 or version != 1 or
            program_offset != 0 or program_entry_size != 0 or program_count != 0 or
            header_size != ELF_HEADER.size or section_entry_size != ELF_SECTION.size):
        raise RuntimeError("expected little-endian ELF64 x86-64 i915 ET_REL module")
    if not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count:
        raise RuntimeError("i915 module section table exceeds packaging limits")
    section_table = checked_span(
        data, section_offset, section_count * ELF_SECTION.size,
        "i915 module section table")
    sections = [ELF_SECTION.unpack_from(section_table, index * ELF_SECTION.size)
                for index in range(section_count)]
    if sections[0][1] != SHT_NULL:
        raise RuntimeError("i915 module section zero is not SHT_NULL")
    names_header = sections[names_index]
    if names_header[1] != SHT_STRTAB:
        raise RuntimeError("i915 module section-name table is not a string table")
    names_data = checked_span(data, names_header[4], names_header[5],
                              "i915 module section-name table")

    modinfo: list[bytes] = []
    for index, section in enumerate(sections):
        name_offset, section_type, _flags, _address, offset, size = section[:6]
        if name_offset >= len(names_data):
            raise RuntimeError(f"i915 module section {index} has an invalid name")
        name_end = names_data.find(b"\0", name_offset)
        if name_end < 0:
            raise RuntimeError(f"i915 module section {index} name is unterminated")
        name = names_data[name_offset:name_end]
        if name == b".modinfo":
            if section_type != SHT_PROGBITS:
                raise RuntimeError("i915 module .modinfo is not PROGBITS")
            modinfo.append(checked_span(data, offset, size, "i915 .modinfo"))
    if len(modinfo) != 1 or (modinfo[0] and not modinfo[0].endswith(b"\0")):
        raise RuntimeError("i915 module must contain one well-formed .modinfo section")

    target = {
        "vendor": f"{vendor_id:08x}",
        "device": f"{device_id:08x}",
        "base_class": "03",
        "sub_class": "00",
        "interface": "00",
    }
    aliases: list[str] = []
    declared_firmware: set[str] = set()
    for field in modinfo[0].split(b"\0"):
        if not field:
            continue
        key, separator, value = field.partition(b"=")
        if not separator:
            continue
        if key == b"firmware":
            if not value:
                raise RuntimeError("i915 module declares an empty firmware name")
            try:
                declared_firmware.add(value.decode("ascii"))
            except UnicodeDecodeError as error:
                raise RuntimeError(
                    "i915 module contains a non-ASCII firmware declaration") from error
            continue
        if key != b"alias":
            continue
        try:
            aliases.append(value.decode("ascii").lower())
        except UnicodeDecodeError as error:
            raise RuntimeError("i915 module contains a non-ASCII alias") from error
    for alias in aliases:
        match = PCI_MODALIAS_RE.fullmatch(alias)
        if match and all(fnmatch.fnmatchcase(target[field], match[field])
                         for field in target):
            return True, frozenset(declared_firmware)
    return False, frozenset(declared_firmware)


def parse_firmware(specification: str, expected_handle: int
                   ) -> tuple[str, int, int, Path, bytes]:
    name, separator, fields = specification.partition("=")
    parts = fields.split(":", 2)
    if (not separator or len(parts) != 3 or
            not FIRMWARE_SPEC_RE.fullmatch(name) or name.startswith("/") or
            "//" in name or "\\" in name or
            any(part in ("", ".", "..") for part in name.split("/"))):
        raise RuntimeError(
            "firmware must use NAME=ID:CAPABILITY_SLOT:FILE with a normalized Linux firmware name")
    try:
        firmware_id = int(parts[0], 0)
        handle = int(parts[1], 0)
    except ValueError as error:
        raise RuntimeError("firmware ID and capability slot must be integers") from error
    if not 0 <= firmware_id <= 0xFFFFFFFF:
        raise RuntimeError("firmware ID must fit in 32 bits")
    if handle != expected_handle:
        raise RuntimeError(
            f"firmware {name!r} must use capability slot {expected_handle} "
            "to match its manifest resource index")
    payload_path = resolve_file(Path(parts[2]), f"firmware {name!r}")
    try:
        with payload_path.open("rb") as payload_file:
            payload = payload_file.read(MAX_FIRMWARE_BYTES + 1)
    except OSError as error:
        raise RuntimeError(f"cannot read firmware {name!r}: {error}") from error
    if not 1 <= len(payload) <= MAX_FIRMWARE_BYTES:
        raise RuntimeError("firmware payloads must contain 1 through 16777216 bytes")
    return name, firmware_id, handle, payload_path, payload


def parse_extra_mmio_grants(specifications: list[str]
                            ) -> list[tuple[int, int, int, int, int]]:
    """Parse additional (handle, BAR, offset pages, base, pages) grants."""
    grants: list[tuple[int, int, int, int, int]] = []
    for specification in specifications:
        fields = specification.split(":")
        if len(fields) not in (4, 5):
            raise RuntimeError(
                "--mmio-grant values must use HANDLE:BAR_INDEX:BASE:PAGES "
                "or HANDLE:BAR_INDEX:OFFSET_PAGES:BASE:PAGES form")
        try:
            if len(fields) == 4:
                handle, bar_index, base, pages = (
                    int(field, 0) for field in fields)
                offset_pages = 0
            else:
                handle, bar_index, offset_pages, base, pages = (
                    int(field, 0) for field in fields)
        except ValueError as error:
            raise RuntimeError(
                "--mmio-grant fields must be integers") from error
        if not 0 <= bar_index < 6:
            raise RuntimeError("grant BAR index must be in 0..5")
        if offset_pages < 0 or offset_pages > UINT64_MAX // 4096 or \
                offset_pages > UINT64_MAX - pages:
            raise RuntimeError("grant BAR-relative offset overflows")
        if base < 0 or base & 0xFFF:
            raise RuntimeError("grant BAR physical base must be page-aligned")
        if not 1 <= pages <= MAX_MMIO_GRANT_PAGES:
            raise RuntimeError("grant BAR size must be in 1..4096 pages")
        if base > UINT64_MAX - pages * 4096:
            raise RuntimeError("grant BAR physical range overflows")
        grants.append((handle, bar_index, offset_pages, base, pages))
    if len(grants) > MAX_MMIO_GRANTS - 1:
        raise RuntimeError(
            "at most five additional MMIO grants are supported (six total)")
    return grants


def run(command: list[str], cwd: Path = ROOT) -> None:
    subprocess.run(command, cwd=cwd, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path, help="exact x86-64 i915.ko")
    parser.add_argument("module_symvers", type=Path,
                        help="Module.symvers from the same target kernel build")
    parser.add_argument("--kernel-btf", required=True, type=Path,
                        help="vmlinux containing BTF from the same target kernel build")
    parser.add_argument("--kernel-config", required=True, type=Path,
                        help="exact target kernel .config")
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="audited exported-symbol allowlist for this profile")
    parser.add_argument("--vermagic", required=True,
                        help="exact target-kernel vermagic")
    parser.add_argument("--profile-id", required=True,
                        help="ABI profile ID (decimal or 0x-prefixed)")
    parser.add_argument("--driver-id", required=True, type=integer,
                        help="unique manifest ID")
    parser.add_argument("--module-image-max", required=True, type=integer,
                        help="exact guest module image allocation limit in bytes")
    parser.add_argument("--page-offset-base", required=True, type=integer,
                        help="exact target x86-64 direct-map base")
    parser.add_argument("--vmemmap-base", required=True, type=integer,
                        help="exact target x86-64 vmemmap base")
    parser.add_argument("--struct-page-size", required=True, type=integer,
                        help="exact target sizeof(struct page)")
    parser.add_argument("--struct-page-flags-offset", required=True, type=integer)
    parser.add_argument("--struct-page-mapcount-offset", required=True, type=integer)
    parser.add_argument("--struct-page-refcount-offset", required=True, type=integer)
    parser.add_argument("--pci-bus", required=True, type=integer)
    parser.add_argument("--pci-device", required=True, type=integer)
    parser.add_argument("--pci-function", required=True, type=integer)
    parser.add_argument("--pci-vendor-id", required=True, type=integer)
    parser.add_argument("--pci-device-id", required=True, type=integer)
    parser.add_argument("--bar-index", required=True, type=integer)
    parser.add_argument("--bar-physical-base", required=True, type=integer,
                        help=("exact page-aligned absolute physical base of "
                              "the granted BAR range at --bar-offset-pages"))
    parser.add_argument("--bar-pages", required=True, type=integer,
                        help="granted BAR range size in 4096-byte pages")
    parser.add_argument("--bar-offset-pages", type=integer, default=0,
                        help=("BAR-relative page offset of the primary grant; "
                              "default 0 preserves full-BAR-at-offset-zero "
                              "profiles"))
    parser.add_argument("--mmio-grant", action="append", default=[],
                        metavar="HANDLE:BAR_INDEX:[OFFSET_PAGES:]BASE:PAGES",
                        help=("additional BAR subrange grant using an explicit "
                              "manifest capability handle, BAR index, optional "
                              "BAR-relative page offset, absolute base, and "
                              "page count; may be repeated up to five times"))
    parser.add_argument("--pci-irq-line", type=integer,
                        help=("exact PCI legacy interrupt line (1..15); "
                              "must be paired with --linux-irq-number"))
    parser.add_argument("--linux-irq-number", type=integer,
                        help="exact Linux-visible IRQ number for request_irq")
    parser.add_argument("--no-legacy-irq", action="store_true",
                        help=("emit an irq_optional manifest slot instead of an "
                              "INTx capability; MSI/MSI-X allocation remains "
                              "bound to the exact PCI device"))
    parser.add_argument("--dma-address-bits", required=True, type=integer,
                        help="exact device DMA address width (32..48)")
    parser.add_argument("--dma-broker-pages", required=True, type=integer,
                        help="exact memory-broker page quota for DMA/guest memory")
    parser.add_argument("--firmware", action="append", required=True,
                        metavar="NAME=ID:SLOT:FILE",
                        help="one exact firmware image; repeat for each image")
    parser.add_argument("--clang", help="explicit clang executable (otherwise existing packager lookup)")
    parser.add_argument("--linker", help="explicit ld.lld executable (otherwise existing packager lookup)")
    args = parser.parse_args()

    try:
        if args.no_legacy_irq:
            if args.pci_irq_line is not None or args.linux_irq_number is not None:
                raise RuntimeError(
                    "--no-legacy-irq cannot be combined with --pci-irq-line "
                    "or --linux-irq-number")
            legacy_irq = False
        elif (args.pci_irq_line is None) != (args.linux_irq_number is None):
            raise RuntimeError(
                "--pci-irq-line and --linux-irq-number must be used together")
        else:
            legacy_irq = args.pci_irq_line is not None
        module = resolve_file(args.module, "i915.ko")
        symvers = resolve_file(args.module_symvers, "Module.symvers")
        btf = resolve_file(args.kernel_btf, "target vmlinux BTF")
        kernel_config = resolve_file(args.kernel_config, "target kernel .config")
        allowlist = resolve_file(args.allowlist, "symbol allowlist")
        if not args.vermagic.strip() or not args.profile_id.strip():
            raise RuntimeError("vermagic and profile ID must be explicit nonempty values")
        try:
            profile_id = int(args.profile_id, 0)
        except ValueError as error:
            raise RuntimeError("profile ID must be decimal or 0x-prefixed") from error
        if not 0 <= profile_id <= 0xFFFFFFFFFFFFFFFF:
            raise RuntimeError("profile ID must fit in 64 bits")
        if not 1 <= args.driver_id <= 0xFFFFFFFF:
            raise RuntimeError("driver ID must be a nonzero 32-bit module ID")
        if args.pci_vendor_id != 0x8086 or not 0 < args.pci_device_id < 0xFFFF:
            raise RuntimeError("i915 packaging requires exact Intel vendor ID 0x8086 and a valid device ID")
        try:
            with module.open("rb") as module_file:
                module_bytes = module_file.read(MAX_MODULE_BYTES + 1)
        except OSError as error:
            raise RuntimeError(f"cannot read i915 module: {error}") from error
        if len(module_bytes) > MAX_MODULE_BYTES:
            raise RuntimeError("i915 module must be between 64 bytes and 64 MiB")
        module_matches, declared_firmware = inspect_i915_module(
            module_bytes, args.pci_vendor_id, args.pci_device_id)
        if not module_matches:
            raise RuntimeError(
                f"i915 .ko has no PCI alias for Intel display device "
                f"{args.pci_vendor_id:04x}:{args.pci_device_id:04x} "
                "(class 030000)")
        if not 0 <= args.pci_bus <= 255 or not 0 <= args.pci_device < 32:
            raise RuntimeError("PCI bus/device are outside their valid ranges")
        if args.pci_function != 0:
            raise RuntimeError("i915 only binds PCI function 0")
        if not 0 <= args.bar_index < 6:
            raise RuntimeError("BAR index must be in 0..5")
        if args.bar_physical_base < 0 or args.bar_physical_base & 0xFFF:
            raise RuntimeError("BAR grant base must be page-aligned")
        if not 1 <= args.bar_pages <= MAX_MMIO_GRANT_PAGES:
            raise RuntimeError("BAR grant size must be in 1..4096 pages")
        if args.bar_offset_pages < 0 or \
                args.bar_offset_pages > UINT64_MAX // 4096 or \
                args.bar_offset_pages > UINT64_MAX - args.bar_pages:
            raise RuntimeError("BAR grant offset overflows")
        if args.bar_physical_base > UINT64_MAX - args.bar_pages * 4096:
            raise RuntimeError("BAR grant physical range overflows")
        if legacy_irq:
            if not 1 <= args.pci_irq_line < 16:
                raise RuntimeError("PCI IRQ line must be explicitly in 1..15")
            if not 0 <= args.linux_irq_number <= 0x7FFFFFFF:
                raise RuntimeError(
                    "Linux IRQ number must fit a nonnegative signed int")
        if not 32 <= args.dma_address_bits <= 48:
            raise RuntimeError("DMA address width must be in 32..48")
        if not 1 <= args.dma_broker_pages <= 32768:
            raise RuntimeError("DMA Memory Broker quota must be in 1..32768 pages")
        if not 65536 <= args.module_image_max <= 32 * 1024 * 1024 or \
                args.module_image_max % 4096:
            raise RuntimeError("module image limit must be page-aligned and in 64 KiB..32 MiB")
        page_fields = (
            args.struct_page_flags_offset,
            args.struct_page_mapcount_offset,
            args.struct_page_refcount_offset,
        )
        if args.struct_page_size <= 0 or args.struct_page_size > 4096 or \
                any(offset < 0 or offset + 4 > args.struct_page_size or offset & 3
                    for offset in page_fields):
            raise RuntimeError("struct page size/field offsets are not a valid exact 32-bit layout")
        if args.page_offset_base < 0 or args.vmemmap_base < 0 or \
                args.page_offset_base >= 1 << 64 or args.vmemmap_base >= 1 << 64:
            raise RuntimeError("target page-offset and vmemmap bases must fit in 64 bits")

        if len(args.firmware) > 16:
            raise RuntimeError("at most 16 firmware mappings are supported")
        firmware = [
            parse_firmware(specification, 6 + index)
            for index, specification in enumerate(args.firmware)
        ]
        names = [item[0] for item in firmware]
        ids = [item[1] for item in firmware]
        if len(set(names)) != len(names) or len(set(ids)) != len(ids):
            raise RuntimeError("firmware names and opaque IDs must be unique")
        if any(not I915_FIRMWARE_ID_MIN <= firmware_id <= I915_FIRMWARE_ID_MAX
               for firmware_id in ids):
            raise RuntimeError(
                "i915 firmware IDs must use the globally reserved 0x49xxxxxx range")
        if sum(len(item[4]) for item in firmware) > MAX_FIRMWARE_BYTES:
            raise RuntimeError("combined firmware payloads may not exceed 16 MiB")
        if not declared_firmware:
            raise RuntimeError(
                "i915 .ko declares no firmware= entries; refusing to bind "
                "unverifiable firmware names")
        # MODULE_FIRMWARE() emits firmware= fields into .modinfo. A name the
        # module never declares cannot be requested by this .ko at runtime.
        undeclared = sorted(set(names) - declared_firmware)
        if undeclared:
            preview = ", ".join(repr(name) for name in undeclared[:4])
            if len(undeclared) > 4:
                preview += f", and {len(undeclared) - 4} more"
            raise RuntimeError(
                "i915 .ko does not declare firmware name(s) "
                f"{preview}; refusing an unreachable firmware binding")

        extra_grants = parse_extra_mmio_grants(args.mmio_grant)
        extra_grants.sort(key=lambda grant: grant[0])
        mmio_grants = [(1, args.bar_index, args.bar_offset_pages,
                        args.bar_physical_base, args.bar_pages)]
        mmio_grants.extend(extra_grants)
        if len(mmio_grants) > MAX_MMIO_GRANTS:
            raise RuntimeError("at most six MMIO BAR grants are supported")
        grant_handles: set[int] = set()
        grant_ranges: list[tuple[int, int]] = []
        grant_bar_ranges: list[tuple[int, int, int]] = []
        grant_bar_offsets: set[tuple[int, int]] = set()
        grant_bar_bases: dict[int, int] = {}
        first_extra_slot = 6 + len(firmware)
        for index, (handle, bar_index, offset_pages, base, pages) in enumerate(
                mmio_grants):
            expected_handle = 1 if index == 0 else first_extra_slot + index - 1
            if handle != expected_handle:
                if index == 0:
                    raise RuntimeError(
                        "the primary BAR grant must use capability slot 1")
                raise RuntimeError(
                    "additional MMIO grant handles must be the consecutive "
                    f"firmware-following slots starting at {first_extra_slot}")
            if not 0 <= handle < 32:
                raise RuntimeError("MMIO grant capability handle must be in 0..31")
            if handle in grant_handles:
                raise RuntimeError(
                    "MMIO grant capability handles must be unique; aliasing "
                    "is not allowed")
            if (bar_index, offset_pages) in grant_bar_offsets:
                raise RuntimeError(
                    "duplicate BAR grants are not allowed; use one grant per "
                    "BAR subrange")
            end_pages = offset_pages + pages
            if any(other_bar == bar_index and
                   offset_pages < other_end and other_start < end_pages
                   for other_bar, other_start, other_end in grant_bar_ranges):
                raise RuntimeError("MMIO grants for one BAR must not overlap")
            offset_bytes = offset_pages * 4096
            if base < offset_bytes:
                raise RuntimeError(
                    "MMIO absolute base is below its BAR-relative offset")
            bar_base = base - offset_bytes
            if bar_index in grant_bar_bases and \
                    grant_bar_bases[bar_index] != bar_base:
                raise RuntimeError(
                    "MMIO grants for one BAR must share the same absolute BAR base")
            grant_bar_bases[bar_index] = bar_base
            size = pages * 4096
            end = base + size
            if any(base < other_end and other_base < end
                   for other_base, other_end in grant_ranges):
                raise RuntimeError(
                    "MMIO grant physical ranges must not overlap or repeat")
            grant_handles.add(handle)
            grant_bar_offsets.add((bar_index, offset_pages))
            grant_bar_ranges.append((bar_index, offset_pages, end_pages))
            grant_ranges.append((base, end))

        module_image_size = len(module_bytes)
        if not ELF_HEADER.size <= module_image_size <= MAX_MODULE_BYTES:
            raise RuntimeError("i915 module must be between 64 bytes and 64 MiB")
        module_image_sha256 = hashlib.sha256(module_bytes).hexdigest()
        module_image_file = (
            f"driver-module-{args.driver_id:08x}-{module_image_sha256}.ko")
        module_image_tag = (
            f"driver-module:{args.driver_id:08x}:{module_image_sha256}")

        if STAGE_DIR.exists():
            raise RuntimeError(
                f"refusing to overwrite existing staging directory {STAGE_DIR}; "
                "review/remove it before packaging a new profile")
        STAGE_DIR.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".i915-package-",
                                         dir=STAGE_DIR.parent) as temporary:
            stage = Path(temporary)
            runner = stage / "i915-linux-compat.elf"
            binary_manifest = stage / "i915-linux-compat.manifest"
            manifest_config = stage / "i915-linux-compat.manifest.json"
            staged_module = stage / module_image_file
            staged_module.write_bytes(module_bytes)

            firmware_rows = []
            for name, firmware_id, handle, source_path, payload in firmware:
                digest = hashlib.sha256(payload).hexdigest()
                staged_name = f"firmware-{firmware_id:08x}-{digest}.bin"
                (stage / staged_name).write_bytes(payload)
                firmware_rows.append({
                    "name": name,
                    "id": firmware_id,
                    "slot": handle,
                    "file": staged_name,
                    "size": len(payload),
                    "sha256": digest,
                })

            audit_command = [
                sys.executable,
                str(ROOT / "scripts/audit-linux-driver-module.py"),
                str(staged_module), "--module-symvers", str(symvers),
                "--allowlist", str(allowlist), "--vermagic", args.vermagic,
                "--module-image-max", str(args.module_image_max),
            ]
            run(audit_command)

            package_command = [
                sys.executable,
                str(ROOT / "scripts/package-linux-driver-compat.py"),
                str(staged_module), str(symvers),
                "--allowlist", str(allowlist),
                "--kernel-btf", str(btf),
                "--kernel-config", str(kernel_config),
                "--vermagic", args.vermagic,
                "--profile-id", args.profile_id,
                "--target-isa", "x86_64",
                "--module-image-max", str(args.module_image_max),
                "--module-image-cap-handle", "5",
                "--page-offset-base", hex(args.page_offset_base),
                "--vmemmap-base", hex(args.vmemmap_base),
                "--struct-page-size", str(args.struct_page_size),
                "--struct-page-flags-offset", str(args.struct_page_flags_offset),
                "--struct-page-mapcount-offset", str(args.struct_page_mapcount_offset),
                "--struct-page-refcount-offset", str(args.struct_page_refcount_offset),
                "--dma-device-cap-handle", "0",
                "--dma-broker-cap-handle", "3",
                "--dma-address-bits", str(args.dma_address_bits),
                *(["--irq-cap-handle", "2",
                   "--linux-irq-number", str(args.linux_irq_number)]
                  if legacy_irq else []),
                "--service-endpoint-cap-handle", "4",
                "--mmio-device-cap-handle", "0",
                "--guest-memory-broker-cap-handle", "3",
                "--output", str(runner),
            ]
            if len(mmio_grants) == 1 and mmio_grants[0][2] == 0:
                handle, _bar_index, _offset, base, pages = mmio_grants[0]
                package_command.extend((
                    "--mmio-cap-handle", str(handle),
                    "--mmio-physical-base", hex(base),
                    "--mmio-pages", str(pages),
                ))
            else:
                for handle, bar_index, offset_pages, base, pages in mmio_grants:
                    package_command.extend((
                        "--mmio-grant",
                        f"{handle}:{bar_index}:{offset_pages}:0x{base:X}:{pages}",
                    ))
            if args.clang:
                package_command.extend(("--clang", args.clang))
            if args.linker:
                package_command.extend(("--linker", args.linker))
            for name, _firmware_id, handle, _source_path, payload in firmware:
                package_command.extend((
                    "--firmware-map", f"{name}={handle}:{len(payload)}"))
            run(package_command)

            resources = [
                # Bind the capability by hardware identity rather than BDF.
                # Bus numbers can change between boots; the kernel's unique
                # PCI matcher must revalidate Intel vendor/device/class before
                # it grants MMIO or DMA authority.
                {"type": "pci_match", "rights": ["read", "write", "dma"],
                 "arg0": args.pci_vendor_id, "arg1": args.pci_device_id,
                 "arg2": 0x030000},
                {"type": "mmio_bar", "rights": ["read", "write"],
                 "parent_resource": 0, "arg0": args.bar_index,
                 "arg1": args.bar_offset_pages, "arg2": args.bar_pages},
                ({"type": "irq", "rights": ["write"],
                  "parent_resource": 0, "arg0": args.pci_irq_line}
                 if legacy_irq else
                 {"type": "irq_optional", "rights": []}),
                {"type": "mem_broker", "rights": ["write"],
                 "arg0": args.dma_broker_pages},
                {"type": "endpoint_private", "rights": ["read", "write"],
                 "arg0": 1, "arg1": 3},
                {"type": "driver_module_image", "rights": ["read"],
                 "module_id": args.driver_id, "size": module_image_size,
                 "sha256": module_image_sha256, "file": module_image_file},
            ]
            for _name, firmware_id, _handle, _source_path, payload in firmware:
                resources.append({
                    "type": "firmware_blob", "rights": ["read"],
                    "firmware_id": firmware_id, "size_bytes": len(payload),
                })
            for _handle, bar_index, offset_pages, _base, pages in mmio_grants[1:]:
                resources.append({
                    "type": "mmio_bar", "rights": ["read", "write"],
                    "parent_resource": 0, "arg0": bar_index,
                    "arg1": offset_pages, "arg2": pages,
                })
            config = {
                "id": args.driver_id,
                "name": "i915-linux-compat",
                "image_module": MODULE_TAG,
                "entry": 4194304,
                "user_stack": 2147483648,
                "resources": resources,
            }
            manifest_config.write_text(
                json.dumps(config, indent=2) + "\n", encoding="utf-8")
            run([
                "node", str(ROOT / "scripts/make-driver-manifest.js"),
                str(manifest_config), str(binary_manifest),
            ])

            runner_sha256 = hashlib.sha256(runner.read_bytes()).hexdigest()
            manifest_sha256 = hashlib.sha256(
                binary_manifest.read_bytes()).hexdigest()
            irq_staging = {
                "mode": "legacy_intx" if legacy_irq else "optional",
                "cap_slot": 2,
            }
            if legacy_irq:
                irq_staging.update({
                    "pci_irq_line": args.pci_irq_line,
                    "linux_irq_number": args.linux_irq_number,
                })
            staging = {
                "schema": "os-i915-linux-driver-staging-v3",
                "driver_id": args.driver_id,
                "driver_name": "i915-linux-compat",
                "module_tag": MODULE_TAG,
                "manifest_tag": MANIFEST_TAG,
                "runner_file": "i915-linux-compat.elf",
                "manifest_file": "i915-linux-compat.manifest",
                "irq": irq_staging,
                "module_image": {
                    "module_id": args.driver_id,
                    "size": module_image_size,
                    "sha256": module_image_sha256,
                    "file": module_image_file,
                },
                "module_image_tag": module_image_tag,
                "input_module_sha256": module_image_sha256,
                "runner_sha256": runner_sha256,
                "manifest_sha256": manifest_sha256,
                "pci": {
                    "bus": args.pci_bus, "device": args.pci_device,
                    "function": args.pci_function,
                    "vendor_id": args.pci_vendor_id,
                    "device_id": args.pci_device_id,
                },
                "mmio_grants": [
                    {
                        "slot": handle,
                        "bar_index": bar_index,
                        "bar_offset_pages": offset_pages,
                        "physical_base": base,
                        "pages": pages,
                    }
                    for handle, bar_index, offset_pages, base, pages in mmio_grants
                ],
                "firmware": firmware_rows,
            }
            (stage / "staging.json").write_text(
                json.dumps(staging, indent=2) + "\n", encoding="utf-8")

            os.replace(stage, STAGE_DIR)

        print(f"Staged i915 runner, manifest, and firmware bundle under {STAGE_DIR}")
        print("The x86-64 build script will include this bundle as Limine modules.")
        print("This package only makes the supplied module boot-loadable; it does not prove device initialization, display output, or 3D acceleration.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
