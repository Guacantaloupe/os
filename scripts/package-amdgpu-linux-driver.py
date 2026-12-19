#!/usr/bin/env python3
"""Package one exact external AMD amdgpu.ko under the x86-64 Linux DBT ABI."""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parent.parent
PROFILE_PATH = ROOT / "config/amdgpu-navi31-linux-profile.json"
STAGE_DIR = ROOT / "build/amdgpu-linux-compat-x86_64"
MODULE_TAG = "driver:amdgpu-linux-compat-x86_64"
MANIFEST_TAG = "manifest:driver:amdgpu-linux-compat-x86_64"
MAX_MODULE_BYTES = 64 * 1024 * 1024
MAX_FIRMWARE_BYTES = 64 * 1024 * 1024
MAX_SECTIONS = 1024
UINT64_MAX = (1 << 64) - 1
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_SECTION = struct.Struct("<IIQQQQIIQQ")
SHT_NULL = 0
SHT_PROGBITS = 1
SHT_STRTAB = 3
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
FIRMWARE_NAME_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,126}\Z")
UPSTREAM_REVISION_RE = re.compile(r"[0-9a-fA-F]{7,40}\Z")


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
        raise RuntimeError(f"{label} lies outside the module image")
    return data[offset:offset + size]


def load_profile() -> tuple[dict, bytes]:
    try:
        profile_bytes = PROFILE_PATH.read_bytes()
        profile = json.loads(profile_bytes)
    except (OSError, json.JSONDecodeError) as error:
        raise RuntimeError(f"cannot load checked-in AMD profile: {error}") from error
    expected = {
        "schema": "os-amdgpu-linux-profile-v1",
        "profile_id": "amdgpu-navi31-1002-744c-v1",
        "upstream": "https://github.com/ROCm/amdgpu",
        "pci": {
            "vendor_id": "0x1002",
            "device_id": "0x744c",
            "class_code": "0x030000",
        },
        "rmmio_bar_index": 5,
        "firmware_id_range": ["0x4a000000", "0x4affffff"],
        "max_firmware_images": 16,
        "max_firmware_bytes": 67108864,
        "max_mmio_grants": 6,
        "max_mmio_grant_pages": 4096,
        "dma_address_bits": [32, 48],
        "dma_broker_pages": [1, 32768],
        "max_msi_vectors": 8,
    }
    if profile != expected:
        raise RuntimeError(
            "checked-in Navi31 profile changed; update the wrapper and its "
            "resource audit together before packaging")
    return profile, profile_bytes


def inspect_module(data: bytes, vendor_id: int, device_id: int,
                   class_code: int) -> dict:
    """Read one bounded ELF .ko snapshot and validate modinfo identity."""
    if len(data) < ELF_HEADER.size or len(data) > MAX_MODULE_BYTES:
        raise RuntimeError("amdgpu.ko must be between 64 bytes and 64 MiB")
    (ident, elf_type, machine, version, _entry, program_offset,
     section_offset, _flags, header_size, program_entry_size, program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or ident[4] != 2 or ident[5] != 1 or
            ident[6] != 1 or elf_type != 1 or machine != 62 or version != 1 or
            program_offset != 0 or program_entry_size != 0 or program_count != 0 or
            header_size != ELF_HEADER.size or section_entry_size != ELF_SECTION.size):
        raise RuntimeError("expected little-endian ELF64 x86-64 amdgpu ET_REL module")
    if not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count:
        raise RuntimeError("amdgpu.ko section table exceeds packaging limits")
    table = checked_span(data, section_offset,
                         section_count * ELF_SECTION.size,
                         "module section table")
    sections = [ELF_SECTION.unpack_from(table, index * ELF_SECTION.size)
                for index in range(section_count)]
    if sections[0][1] != SHT_NULL:
        raise RuntimeError("module section zero is not SHT_NULL")
    names_header = sections[names_index]
    if names_header[1] != SHT_STRTAB:
        raise RuntimeError("module section-name table is not a string table")
    names_data = checked_span(data, names_header[4], names_header[5],
                              "module section-name table")

    modinfo_sections = []
    for index, section in enumerate(sections):
        name_offset, section_type, _flags, _addr, offset, size = section[:6]
        if name_offset >= len(names_data):
            raise RuntimeError(f"module section {index} has an invalid name")
        name_end = names_data.find(b"\0", name_offset)
        if name_end < 0:
            raise RuntimeError(f"module section {index} name is unterminated")
        if names_data[name_offset:name_end] == b".modinfo":
            if section_type != SHT_PROGBITS:
                raise RuntimeError("module .modinfo is not PROGBITS")
            modinfo_sections.append(checked_span(data, offset, size, ".modinfo"))
    if len(modinfo_sections) != 1 or not modinfo_sections[0].endswith(b"\0"):
        raise RuntimeError("amdgpu.ko must contain one NUL-terminated .modinfo section")

    aliases: list[str] = []
    vermagic_values: list[str] = []
    versions: list[str] = []
    firmware_names: list[str] = []
    for field in modinfo_sections[0].split(b"\0"):
        if not field:
            continue
        key, separator, value = field.partition(b"=")
        if not separator:
            continue
        if key not in (b"alias", b"vermagic", b"version", b"firmware"):
            continue
        try:
            decoded = value.decode("ascii")
        except UnicodeDecodeError as error:
            raise RuntimeError(
                f"module .modinfo {key.decode('ascii')} is not ASCII") from error
        if key == b"alias":
            aliases.append(decoded.lower())
        elif key == b"vermagic":
            vermagic_values.append(decoded)
        elif key == b"version":
            versions.append(decoded)
        else:
            if (not FIRMWARE_NAME_RE.fullmatch(decoded) or decoded.startswith("/") or
                    "//" in decoded or "\\" in decoded or
                    any(part in ("", ".", "..") for part in decoded.split("/"))):
                raise RuntimeError(
                    f"module declares an unsafe firmware name: {decoded!r}")
            firmware_names.append(decoded)
    if len(vermagic_values) != 1 or not vermagic_values[0]:
        raise RuntimeError("amdgpu.ko must contain exactly one nonempty vermagic field")
    if len(versions) > 1:
        raise RuntimeError("amdgpu.ko contains duplicate MODULE_VERSION fields")

    target = {
        "vendor": f"{vendor_id:08x}",
        "device": f"{device_id:08x}",
        "base_class": f"{(class_code >> 16) & 0xff:02x}",
        "sub_class": f"{(class_code >> 8) & 0xff:02x}",
        "interface": f"{class_code & 0xff:02x}",
    }
    matching_aliases = []
    for alias in aliases:
        match = PCI_MODALIAS_RE.fullmatch(alias)
        if not match:
            continue
        # PCI manifest matching cannot constrain subsystem vendor/device.
        # Reject a module alias that is narrower than the granted ABI.
        if match["subvendor"] not in ("*", "********") or \
                match["subdevice"] not in ("*", "********"):
            continue
        if all(fnmatch.fnmatchcase(target[field], match[field])
               for field in target):
            matching_aliases.append(alias)
    if not matching_aliases:
        raise RuntimeError(
            f"amdgpu.ko has no subsystem-unrestricted PCI alias matching "
            f"{vendor_id:04x}:{device_id:04x} class {class_code:06x}")
    if not firmware_names:
        raise RuntimeError(
            "amdgpu.ko declares no firmware= entries; refusing an "
            "unverifiable firmware profile")
    if len(set(firmware_names)) != len(firmware_names):
        raise RuntimeError("amdgpu.ko has duplicate firmware= declarations")
    return {
        "vermagic": vermagic_values[0],
        "module_version": versions[0] if versions else None,
        "matching_pci_aliases": sorted(set(matching_aliases)),
        "firmware_names": sorted(firmware_names),
    }


def parse_firmware(specification: str, id_min: int, id_max: int
                   ) -> tuple[str, int, Path, bytes]:
    name, separator, fields = specification.partition("=")
    id_text, id_separator, file_text = fields.partition(":")
    if (not separator or not id_separator or
            not FIRMWARE_NAME_RE.fullmatch(name) or name.startswith("/") or
            "//" in name or "\\" in name or
            any(part in ("", ".", "..") for part in name.split("/")) or
            not file_text):
        raise RuntimeError("firmware must use NAME=AMD_FIRMWARE_ID:FILE")
    try:
        firmware_id = int(id_text, 0)
    except ValueError as error:
        raise RuntimeError("firmware ID must be an integer") from error
    if not id_min <= firmware_id <= id_max:
        raise RuntimeError(
            f"AMD firmware IDs must be within 0x{id_min:08x}..0x{id_max:08x}")
    path = resolve_file(Path(file_text), f"firmware {name!r}")
    with path.open("rb") as payload_file:
        payload = payload_file.read(MAX_FIRMWARE_BYTES + 1)
    if not 1 <= len(payload) <= MAX_FIRMWARE_BYTES:
        raise RuntimeError(f"firmware {name!r} must contain 1..64 MiB")
    return name, firmware_id, path, payload


def parse_extra_grants(specifications: list[str]
                       ) -> list[tuple[int, int, int, int, int]]:
    grants = []
    for specification in specifications:
        fields = specification.split(":")
        if len(fields) not in (4, 5):
            raise RuntimeError(
                "--mmio-grant must use HANDLE:BAR:BASE:PAGES or "
                "HANDLE:BAR:OFFSET_PAGES:BASE:PAGES")
        try:
            if len(fields) == 4:
                handle, bar, base, pages = (int(field, 0) for field in fields)
                offset_pages = 0
            else:
                handle, bar, offset_pages, base, pages = (
                    int(field, 0) for field in fields)
        except ValueError as error:
            raise RuntimeError("--mmio-grant fields must be integers") from error
        grants.append((handle, bar, offset_pages, base, pages))
    return grants


def validate_grants(profile: dict, primary: tuple[int, int, int],
                    extras: list[tuple[int, int, int, int, int]],
                    firmware_count: int
                    ) -> list[tuple[int, int, int, int, int]]:
    primary_base, primary_pages, primary_offset = primary
    grants = [(1, profile["rmmio_bar_index"], primary_offset,
               primary_base, primary_pages)]
    extras = sorted(extras, key=lambda grant: grant[0])
    first_extra_slot = 6 + firmware_count
    for index, grant in enumerate(extras):
        expected_slot = first_extra_slot + index
        if grant[0] != expected_slot:
            raise RuntimeError(
                f"additional MMIO grants must use consecutive slots starting "
                f"at {first_extra_slot}; expected slot {expected_slot}")
    grants.extend(extras)
    if len(grants) > profile["max_mmio_grants"]:
        raise RuntimeError("at most six total MMIO BAR grants are supported")

    handles: set[int] = set()
    physical_ranges: list[tuple[int, int]] = []
    bar_ranges: list[tuple[int, int, int]] = []
    bar_bases: dict[int, int] = {}
    for handle, bar, offset_pages, base, pages in grants:
        if not 0 <= handle < 32 or handle in handles:
            raise RuntimeError("MMIO capability handles must be unique and in 0..31")
        if not 0 <= bar < 6:
            raise RuntimeError("MMIO BAR index must be in 0..5")
        if offset_pages < 0 or offset_pages > UINT64_MAX // 4096:
            raise RuntimeError("BAR-relative offset is outside the 64-bit range")
        if base < 0 or base & 0xFFF:
            raise RuntimeError("MMIO absolute range base must be page-aligned")
        if not 1 <= pages <= profile["max_mmio_grant_pages"]:
            raise RuntimeError("each MMIO grant must cover 1..4096 pages")
        if offset_pages > UINT64_MAX - pages:
            raise RuntimeError("BAR-relative page range overflows")
        if base > UINT64_MAX - pages * 4096:
            raise RuntimeError("MMIO physical range overflows")
        end_pages = offset_pages + pages
        if any(other_bar == bar and offset_pages < other_end and
               other_start < end_pages
               for other_bar, other_start, other_end in bar_ranges):
            raise RuntimeError("MMIO ranges on one BAR must not overlap")
        bar_offset_bytes = offset_pages * 4096
        if base < bar_offset_bytes:
            raise RuntimeError("MMIO absolute base is below its BAR-relative offset")
        bar_base = base - bar_offset_bytes
        if bar in bar_bases and bar_bases[bar] != bar_base:
            raise RuntimeError("ranges on one BAR must share an absolute BAR base")
        bar_bases[bar] = bar_base
        size = pages * 4096
        end = base + size
        if any(base < other_end and other_base < end
               for other_base, other_end in physical_ranges):
            raise RuntimeError("MMIO physical ranges must not overlap")
        handles.add(handle)
        bar_ranges.append((bar, offset_pages, end_pages))
        physical_ranges.append((base, end))
    return grants


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def assert_unused_driver_id(driver_id: int) -> None:
    for config_path in (ROOT / "config").glob("driver-*.json"):
        try:
            config = json.loads(config_path.read_text(encoding="utf-8"))
            value = config["id"]
            configured_id = int(value, 0) if isinstance(value, str) else int(value)
        except (OSError, json.JSONDecodeError, KeyError, TypeError, ValueError) as error:
            raise RuntimeError(
                f"cannot audit existing driver ID in {config_path}: {error}") from error
        if configured_id == driver_id:
            raise RuntimeError(
                f"driver ID {driver_id} is already assigned in {config_path.name}")

    staged_descriptors = (
        ROOT / "build/i915-linux-compat-x86_64/staging.json",
        ROOT / "build/nvidia-linux-compat-x86_64/staging.json",
        ROOT / "build/amdgpu-linux-compat-x86_64/staging.json",
    )
    for descriptor_path in staged_descriptors:
        if not descriptor_path.is_file():
            continue
        try:
            descriptor = json.loads(descriptor_path.read_text(encoding="utf-8"))
            value = descriptor["driver_id"]
            staged_id = int(value, 0) if isinstance(value, str) else int(value)
        except (OSError, json.JSONDecodeError, KeyError, TypeError, ValueError) as error:
            raise RuntimeError(
                f"cannot audit staged driver ID in {descriptor_path}: {error}") from error
        if staged_id == driver_id:
            raise RuntimeError(
                f"driver ID {driver_id} is already assigned in "
                f"{descriptor_path.parent.name}")

    lease_config = ROOT / "build/amd-gpu-lease-x86_64/amd-gpu-lease.json"
    if lease_config.is_file():
        try:
            value = json.loads(lease_config.read_text(encoding="utf-8"))["id"]
            lease_id = int(value, 0) if isinstance(value, str) else int(value)
        except (OSError, json.JSONDecodeError, KeyError, TypeError, ValueError) as error:
            raise RuntimeError(f"cannot audit AMD lease manifest ID: {error}") from error
        if lease_id == driver_id:
            raise RuntimeError(
                f"driver ID {driver_id} is already assigned to the AMD lease manifest")


def snapshot_input(source: Path, destination: Path, label: str) -> tuple[Path, dict]:
    resolved = resolve_file(source, label)
    shutil.copyfile(resolved, destination)
    return destination, {
        "source_basename": resolved.name,
        "size_bytes": destination.stat().st_size,
        "sha256": sha256_file(destination),
    }


def run(command: list[str]) -> None:
    subprocess.run(command, cwd=ROOT, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path, help="external x86-64 amdgpu.ko")
    parser.add_argument("module_symvers", type=Path,
                        help="Module.symvers from the exact target Linux build")
    parser.add_argument("--kernel-btf", required=True, type=Path,
                        help="vmlinux with BTF from the same target Linux build")
    parser.add_argument("--kernel-config", required=True, type=Path,
                        help=".config from the same target Linux build")
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="audited exported-symbol allowlist for this profile")
    parser.add_argument("--vermagic", required=True,
                        help="exact vermagic from the target Linux build")
    parser.add_argument("--upstream-revision", required=True,
                        help="claimed ROCm/amdgpu source commit (7..40 hex digits)")
    parser.add_argument("--abi-profile-id", required=True,
                        help="exact Linux ABI profile ID, decimal or 0x-prefixed")
    parser.add_argument("--driver-id", required=True, type=integer,
                        help="unique nonzero driver/manifest ID")
    parser.add_argument("--module-image-max", required=True, type=integer,
                        help="maximum relocated module image in bytes (64 KiB..32 MiB)")
    parser.add_argument("--page-offset-base", required=True, type=integer)
    parser.add_argument("--vmemmap-base", required=True, type=integer)
    parser.add_argument("--struct-page-size", required=True, type=integer)
    parser.add_argument("--struct-page-flags-offset", required=True, type=integer)
    parser.add_argument("--struct-page-mapcount-offset", required=True, type=integer)
    parser.add_argument("--struct-page-refcount-offset", required=True, type=integer)
    parser.add_argument("--pci-bus", required=True, type=integer)
    parser.add_argument("--pci-device", required=True, type=integer)
    parser.add_argument("--pci-function", required=True, type=integer)
    parser.add_argument("--bar-physical-base", required=True, type=integer,
                        help="absolute base of the granted Navi31 BAR5 subrange")
    parser.add_argument("--bar-pages", required=True, type=integer,
                        help="BAR5 grant size in 4096-byte pages")
    parser.add_argument("--bar-offset-pages", type=integer, default=0,
                        help="BAR5-relative grant offset in pages (default 0)")
    parser.add_argument("--mmio-grant", action="append", default=[],
                        metavar="HANDLE:BAR:OFFSET_PAGES:BASE:PAGES",
                        help="additional explicit BAR subrange grant; max five")
    parser.add_argument("--pci-irq-line", type=integer,
                        help="exact legacy IRQ line (1..15), paired with Linux IRQ")
    parser.add_argument("--linux-irq-number", type=integer,
                        help="exact Linux IRQ number for the legacy resource")
    parser.add_argument("--no-legacy-irq", action="store_true",
                        help="use the fixed irq_optional slot and device-scoped MSI/MSI-X")
    parser.add_argument("--dma-address-bits", required=True, type=integer,
                        help="DMA address width, bounded by the host ABI to 32..48")
    parser.add_argument("--dma-broker-pages", required=True, type=integer,
                        help="DMA/guest Memory Broker quota in pages")
    parser.add_argument("--firmware", action="append", required=True,
                        metavar="NAME=AMD_FIRMWARE_ID:FILE",
                        help="one exact .modinfo firmware name and external file; repeat")
    parser.add_argument("--clang", help="optional clang executable")
    parser.add_argument("--linker", help="optional ld.lld executable")
    args = parser.parse_args()

    try:
        profile, profile_bytes = load_profile()
        pci = profile["pci"]
        vendor_id = int(pci["vendor_id"], 0)
        device_id = int(pci["device_id"], 0)
        class_code = int(pci["class_code"], 0)
        firmware_id_min, firmware_id_max = (
            int(value, 0) for value in profile["firmware_id_range"])
        if not UPSTREAM_REVISION_RE.fullmatch(args.upstream_revision):
            raise RuntimeError("--upstream-revision must be a 7..40 digit git commit")
        try:
            abi_profile_id = int(args.abi_profile_id, 0)
        except ValueError as error:
            raise RuntimeError("ABI profile ID must be decimal or 0x-prefixed") from error
        if not 0 <= abi_profile_id <= UINT64_MAX:
            raise RuntimeError("ABI profile ID must fit in 64 bits")
        if not 1 <= args.driver_id <= 0xFFFFFFFF:
            raise RuntimeError("driver ID must be a nonzero 32-bit value")
        assert_unused_driver_id(args.driver_id)
        if not 0 <= args.pci_bus <= 255 or not 0 <= args.pci_device < 32 or \
                not 0 <= args.pci_function < 8:
            raise RuntimeError("PCI BDF is outside bus/device/function ranges")
        if not (profile["dma_address_bits"][0] <= args.dma_address_bits <=
                profile["dma_address_bits"][1]):
            raise RuntimeError("DMA address width is outside this host ABI's 32..48-bit limit")
        if not (profile["dma_broker_pages"][0] <= args.dma_broker_pages <=
                profile["dma_broker_pages"][1]):
            raise RuntimeError("DMA broker quota must be in 1..32768 pages")
        if not 65536 <= args.module_image_max <= 32 * 1024 * 1024 or \
                args.module_image_max % 4096:
            raise RuntimeError("module image limit must be page-aligned and in 64 KiB..32 MiB")
        if not args.vermagic.strip() or "modversions" not in args.vermagic.split(" "):
            raise RuntimeError("vermagic must be exact and include modversions")
        if args.no_legacy_irq:
            if args.pci_irq_line is not None or args.linux_irq_number is not None:
                raise RuntimeError(
                    "--no-legacy-irq cannot be combined with legacy IRQ arguments")
            legacy_irq = False
        elif (args.pci_irq_line is None) != (args.linux_irq_number is None):
            raise RuntimeError("legacy IRQ line and Linux IRQ number must be paired")
        elif args.pci_irq_line is None:
            raise RuntimeError(
                "select an explicit IRQ policy: pass the legacy IRQ pair or --no-legacy-irq")
        else:
            legacy_irq = True

        module_path = resolve_file(args.module, "amdgpu.ko")
        if module_path.name.lower() != "amdgpu.ko":
            raise RuntimeError("the supplied module file must be named amdgpu.ko")
        with module_path.open("rb") as module_source:
            module_bytes = module_source.read(MAX_MODULE_BYTES + 1)
        metadata = inspect_module(module_bytes, vendor_id, device_id, class_code)
        if metadata["vermagic"] != args.vermagic:
            raise RuntimeError(
                "amdgpu.ko vermagic does not exactly match --vermagic")
        if len(metadata["firmware_names"]) > profile["max_firmware_images"]:
            raise RuntimeError(
                f"amdgpu.ko declares {len(metadata['firmware_names'])} firmware "
                "names, but the current runner ABI can bind at most 16")
        symvers_path = resolve_file(args.module_symvers, "Module.symvers")
        btf_path = resolve_file(args.kernel_btf, "target vmlinux BTF")
        config_path = resolve_file(args.kernel_config, "target kernel .config")
        allowlist_path = resolve_file(args.allowlist, "symbol allowlist")

        if len(args.firmware) > profile["max_firmware_images"]:
            raise RuntimeError("at most 16 exact firmware images fit the runner ABI")
        firmware_by_name = {}
        firmware_ids = set()
        firmware_total = 0
        for specification in args.firmware:
            name, firmware_id, source_path, payload = parse_firmware(
                specification, firmware_id_min, firmware_id_max)
            if name in firmware_by_name or firmware_id in firmware_ids:
                raise RuntimeError("firmware names and IDs must be unique")
            firmware_ids.add(firmware_id)
            firmware_total += len(payload)
            if firmware_total > profile["max_firmware_bytes"]:
                raise RuntimeError("combined AMD firmware exceeds the 64 MiB runner limit")
            firmware_by_name[name] = (firmware_id, source_path, payload)
        declared_names = set(metadata["firmware_names"])
        supplied_names = set(firmware_by_name)
        missing = sorted(declared_names - supplied_names)
        undeclared = sorted(supplied_names - declared_names)
        if missing or undeclared:
            details = []
            if missing:
                details.append("missing files for modinfo names: " + ", ".join(missing[:8]))
            if undeclared:
                details.append("files not declared by this .ko: " + ", ".join(undeclared[:8]))
            raise RuntimeError("firmware inventory mismatch; " + "; ".join(details))

        extras = parse_extra_grants(args.mmio_grant)
        primary = (args.bar_physical_base, args.bar_pages, args.bar_offset_pages)
        grants = validate_grants(profile, primary, extras, len(firmware_by_name))
        if legacy_irq:
            if not 1 <= args.pci_irq_line < 16:
                raise RuntimeError("legacy PCI IRQ line must be in 1..15")
            if not 0 <= args.linux_irq_number <= 0x7FFFFFFF:
                raise RuntimeError("Linux IRQ number must fit a nonnegative signed int")

        if STAGE_DIR.exists():
            raise RuntimeError(
                f"refusing to overwrite existing AMD staging directory {STAGE_DIR}; "
                "review/remove it before packaging another profile")
        STAGE_DIR.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".amdgpu-package-",
                                         dir=STAGE_DIR.parent) as temporary:
            stage = Path(temporary)
            input_snapshot_dir = stage / ".inputs"
            input_snapshot_dir.mkdir()
            snapshots = {}
            tool_symvers, snapshots["module_symvers"] = snapshot_input(
                symvers_path, input_snapshot_dir / "Module.symvers", "Module.symvers")
            tool_btf, snapshots["vmlinux_btf"] = snapshot_input(
                btf_path, input_snapshot_dir / "vmlinux", "target vmlinux BTF")
            tool_config, snapshots["kernel_config"] = snapshot_input(
                config_path, input_snapshot_dir / ".config", "target kernel .config")
            tool_allowlist, snapshots["symbol_allowlist"] = snapshot_input(
                allowlist_path, input_snapshot_dir / "allowlist.txt", "symbol allowlist")

            module_sha256 = hashlib.sha256(module_bytes).hexdigest()
            module_file = f"driver-module-{args.driver_id:08x}-{module_sha256}.ko"
            module_image_tag = f"driver-module:{args.driver_id:08x}:{module_sha256}"
            staged_module = stage / module_file
            staged_module.write_bytes(module_bytes)

            firmware_rows = []
            firmware_handles = {}
            for index, name in enumerate(sorted(firmware_by_name)):
                firmware_id, source_path, payload = firmware_by_name[name]
                digest = hashlib.sha256(payload).hexdigest()
                staged_name = f"firmware-{firmware_id:08x}-{digest}.bin"
                (stage / staged_name).write_bytes(payload)
                slot = 6 + index
                firmware_handles[name] = slot
                firmware_rows.append({
                    "name": name,
                    "id": firmware_id,
                    "slot": slot,
                    "file": staged_name,
                    "size": len(payload),
                    "sha256": digest,
                })

            audit_command = [
                sys.executable,
                str(ROOT / "scripts/audit-linux-driver-module.py"),
                str(staged_module), "--module-symvers", str(tool_symvers),
                "--allowlist", str(tool_allowlist), "--vermagic", args.vermagic,
                "--module-image-max", str(args.module_image_max),
            ]
            run(audit_command)

            runner = stage / "amdgpu-linux-compat.elf"
            package_command = [
                sys.executable,
                str(ROOT / "scripts/package-linux-driver-compat.py"),
                str(staged_module), str(tool_symvers),
                "--allowlist", str(tool_allowlist),
                "--kernel-btf", str(tool_btf),
                "--kernel-config", str(tool_config),
                "--vermagic", args.vermagic,
                "--profile-id", str(abi_profile_id),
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
                "--service-endpoint-cap-handle", "4",
                "--mmio-device-cap-handle", "0",
                "--guest-memory-broker-cap-handle", "3",
                "--output", str(runner),
            ]
            if legacy_irq:
                package_command.extend((
                    "--irq-cap-handle", "2",
                    "--linux-irq-number", str(args.linux_irq_number),
                ))
            for handle, bar, offset_pages, base, pages in grants:
                package_command.extend((
                    "--mmio-grant",
                    f"{handle}:{bar}:{offset_pages}:0x{base:X}:{pages}",
                ))
            for name, slot in firmware_handles.items():
                payload = firmware_by_name[name][2]
                package_command.extend((
                    "--firmware-map", f"{name}={slot}:{len(payload)}"))
            if args.clang:
                package_command.extend(("--clang", args.clang))
            if args.linker:
                package_command.extend(("--linker", args.linker))
            run(package_command)

            irq_resource = (
                {"type": "irq", "rights": ["write"],
                 "parent_resource": 0, "arg0": args.pci_irq_line}
                if legacy_irq else
                {"type": "irq_optional", "rights": []}
            )
            resources = [
                {"type": "pci_match", "rights": ["read", "write", "dma"],
                 "arg0": vendor_id, "arg1": device_id, "arg2": class_code},
                {"type": "mmio_bar", "rights": ["read", "write"],
                 "parent_resource": 0, "arg0": profile["rmmio_bar_index"],
                 "arg1": args.bar_offset_pages, "arg2": args.bar_pages},
                irq_resource,
                {"type": "mem_broker", "rights": ["write"],
                 "arg0": args.dma_broker_pages},
                {"type": "endpoint_private", "rights": ["read", "write"],
                 "arg0": 1, "arg1": 3},
                {"type": "driver_module_image", "rights": ["read"],
                 "module_id": args.driver_id, "size": len(module_bytes),
                 "sha256": module_sha256, "file": module_file},
            ]
            for row in firmware_rows:
                resources.append({
                    "type": "firmware_blob", "rights": ["read"],
                    "firmware_id": row["id"], "size_bytes": row["size"],
                })
            for _handle, bar, offset_pages, _base, pages in grants[1:]:
                resources.append({
                    "type": "mmio_bar", "rights": ["read", "write"],
                    "parent_resource": 0, "arg0": bar,
                    "arg1": offset_pages, "arg2": pages,
                })
            manifest_config = stage / "amdgpu-linux-compat.manifest.json"
            binary_manifest = stage / "amdgpu-linux-compat.manifest"
            config = {
                "id": args.driver_id,
                "name": "amdgpu-linux-compat",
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

            profile_copy = stage / "amdgpu-navi31-linux-profile.json"
            profile_copy.write_bytes(profile_bytes)
            irq_record = {
                "mode": "legacy_intx" if legacy_irq else "optional_msi_msi_x",
                "cap_slot": 2,
                "max_msi_vectors": profile["max_msi_vectors"],
            }
            if legacy_irq:
                irq_record.update({
                    "pci_irq_line": args.pci_irq_line,
                    "linux_irq_number": args.linux_irq_number,
                })
            staging = {
                "schema": "os-amdgpu-linux-driver-staging-v1",
                "profile": profile["profile_id"],
                "upstream": {
                    "repository": profile["upstream"],
                    "revision_claimed_by_caller": args.upstream_revision.lower(),
                },
                "driver_id": args.driver_id,
                "driver_name": "amdgpu-linux-compat",
                "module_tag": MODULE_TAG,
                "manifest_tag": MANIFEST_TAG,
                "runner_file": runner.name,
                "manifest_file": binary_manifest.name,
                "profile_file": profile_copy.name,
                "profile_sha256": hashlib.sha256(profile_bytes).hexdigest(),
                "abi_profile_id": abi_profile_id,
                "vermagic": args.vermagic,
                "module_version": metadata["module_version"],
                "module_image": {
                    "module_id": args.driver_id,
                    "size": len(module_bytes),
                    "sha256": module_sha256,
                    "file": module_file,
                },
                "module_image_tag": module_image_tag,
                "input_module_sha256": module_sha256,
                "runner_sha256": sha256_file(runner),
                "manifest_sha256": sha256_file(binary_manifest),
                "profile_inputs": snapshots,
                "module_pci_aliases": metadata["matching_pci_aliases"],
                "declared_firmware_names": metadata["firmware_names"],
                "pci": {
                    "bus": args.pci_bus,
                    "device": args.pci_device,
                    "function": args.pci_function,
                    "vendor_id": vendor_id,
                    "device_id": device_id,
                    "class_code": class_code,
                },
                "mmio_grants": [
                    {"slot": handle, "bar_index": bar,
                     "bar_offset_pages": offset_pages,
                     "physical_base": base, "pages": pages}
                    for handle, bar, offset_pages, base, pages in grants
                ],
                "dma": {
                    "address_bits": args.dma_address_bits,
                    "broker_pages": args.dma_broker_pages,
                    "device_cap_slot": 0,
                    "broker_cap_slot": 3,
                },
                "irq": irq_record,
                "firmware": firmware_rows,
            }
            (stage / "staging.json").write_text(
                json.dumps(staging, indent=2) + "\n", encoding="utf-8")
            shutil.rmtree(input_snapshot_dir)
            os.replace(stage, STAGE_DIR)

        print(f"Staged AMD Navi31 DBT package under {STAGE_DIR}")
        print("This stages the supplied .ko and declared firmware only; it does not prove GPU initialization or acceleration.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
