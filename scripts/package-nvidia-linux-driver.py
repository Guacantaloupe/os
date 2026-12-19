#!/usr/bin/env python3
"""Package one exact x86-64 NVIDIA .ko/GSP profile for the isolated runner."""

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

import linux_module_group_profile


ROOT = Path(__file__).resolve().parent.parent
STAGE_DIR = ROOT / "build/nvidia-linux-compat-x86_64"
MODULE_TAG = "driver:nvidia-linux-compat-x86_64"
MANIFEST_TAG = "manifest:driver:nvidia-linux-compat-x86_64"
FIRMWARE_SPEC_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,126}\Z")
MAX_MODULE_BYTES = 64 * 1024 * 1024
MAX_FIRMWARE_BYTES = 64 * 1024 * 1024
MAX_MMIO_GRANTS = 6
MAX_MMIO_GRANT_PAGES = 4096
UINT64_MAX = (1 << 64) - 1
GSP_FWVERSION_SECTION = b".fwversion"
MAX_GSP_FWVERSION_BYTES = 64
MAX_ADA_BOOT_ASSET_BYTES = 64 * 1024 * 1024
NVIDIA_FLCN_BLOCK_ALIGNMENT = 256
NVIDIA_NVFW_BIN_HEADER = struct.Struct("<6I")
NVIDIA_NVFW_HS_HEADER = struct.Struct("<9I")
NVIDIA_AD102_SIGNATURE_BYTES = 384
MAX_ADA_BOOTER_SIGNATURES = 15
MAX_ADA_BOOTER_APPS = 16
ADA_GSP_FIRMWARE_BASENAME = "gsp_ga10x"
ADA_UCODES_FIRMWARE_BASENAME = "ucodes_ga10x"
NONCANONICAL_ADA_GSP_FIRMWARE_BASENAME = "gsp_ad10x"
NVIDIA_AD107_PROFILE_PATH = ROOT / "config/nvidia-ad107-gsp-620.85.02.json"
NVIDIA_AD107_PROFILE_SCHEMA = "os-nvidia-ad107-gsp-profile-v1"
NVIDIA_AD107_PROFILE_ROLES = (
    "gsp",
    "ucodes",
    "gsp_bootloader",
    "booter_load",
    "booter_unload",
)
NVIDIA_AD107_BOOTER_ROLES = ("booter_load", "booter_unload")
NVIDIA_AD107_BOOTER_METADATA_KEYS = (
    "fuse_version",
    "engine_id",
    "ucode_id",
    "signature_count",
    "app_count",
    "patch_location",
    "os_data_offset",
    "os_data_size",
)
NVIDIA_FIRMWARE_ID_MIN = 0x4E000000
NVIDIA_FIRMWARE_ID_MAX = 0x4EFFFFFF
NVIDIA_RELEASE_RE = re.compile(r"[0-9]+\.[0-9]+(?:\.[0-9]+){0,2}\Z")
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_SECTION = struct.Struct("<IIQQQQIIQQ")
SHT_NULL = 0
SHT_PROGBITS = 1
SHT_STRTAB = 3
SHT_NOBITS = 8
SHF_COMPRESSED = 0x800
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


def read_bounded_file(path: Path, label: str, maximum_bytes: int
                      ) -> tuple[Path, bytes]:
    """Read at most maximum_bytes + 1 before rejecting oversized input."""
    if maximum_bytes < 1:
        raise RuntimeError(f"{label} has an invalid byte limit")
    resolved = resolve_file(path, label)
    try:
        with resolved.open("rb") as stream:
            data = stream.read(maximum_bytes + 1)
    except OSError as error:
        raise RuntimeError(f"cannot read {label}: {error}") from error
    if len(data) > maximum_bytes:
        raise RuntimeError(f"{label} exceeds the {maximum_bytes}-byte limit")
    return resolved, data


def load_ada_device_ids() -> frozenset[int]:
    path = ROOT / "config/nvidia-ada-pci-device-ids.json"
    try:
        table = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise RuntimeError(f"cannot read the NVIDIA Ada PCI ID table {path}: {error}") from error
    if (not isinstance(table, dict) or
            table.get("schema") != "os-nvidia-ada-pci-device-ids-v1" or
            table.get("source") != "https://github.com/NVIDIA/open-gpu-kernel-modules" or
            table.get("source_release") != "620.85.02" or
            not isinstance(table.get("device_ids"), list)):
        raise RuntimeError("NVIDIA Ada PCI ID table has an unsupported schema")
    device_ids: list[int] = []
    for value in table["device_ids"]:
        if not isinstance(value, str) or not re.fullmatch(r"0x[0-9a-f]{4}", value):
            raise RuntimeError("NVIDIA Ada PCI ID table contains a malformed device ID")
        device_ids.append(int(value, 16))
    if (not device_ids or len(set(device_ids)) != len(device_ids) or
            any(device_id == 0 for device_id in device_ids)):
        raise RuntimeError("NVIDIA Ada PCI ID table contains an empty, duplicate, or zero ID")
    return frozenset(device_ids)


def load_ad107_gsp_profile() -> dict[str, object]:
    """Load the exact 10de:28a0 / AD107 620.85.02 asset-identity profile."""
    try:
        profile = json.loads(NVIDIA_AD107_PROFILE_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise RuntimeError(
            f"cannot read the NVIDIA AD107 profile {NVIDIA_AD107_PROFILE_PATH}: {error}") from error
    if not isinstance(profile, dict) or profile.get("schema") != NVIDIA_AD107_PROFILE_SCHEMA:
        raise RuntimeError("NVIDIA AD107 profile has an unsupported schema")
    if profile.get("release") != "620.85.02":
        raise RuntimeError("NVIDIA AD107 profile must pin release 620.85.02")
    target = profile.get("target")
    if (not isinstance(target, dict) or
            target.get("vendor_id") != "0x10de" or
            target.get("device_id") != "0x28a0" or
            target.get("architecture") != "AD107" or
            target.get("chip_id") != "0x197"):
        raise RuntimeError("NVIDIA AD107 profile target is not 10de:28a0 / AD107 / chip 0x197")
    upstream = profile.get("upstream")
    if (not isinstance(upstream, dict) or
            upstream.get("repository") != "NVIDIA/open-gpu-kernel-modules" or
            upstream.get("tag") != "620.85.02" or
            not isinstance(upstream.get("commit"), str) or
            not re.fullmatch(r"[0-9a-f]{40}", upstream["commit"]) or
            upstream.get("extractor") != "nouveau/extract-firmware-nouveau.py" or
            upstream.get("ad107_alias") != "nvidia/ad107 -> ad102"):
        raise RuntimeError("NVIDIA AD107 profile upstream-alias evidence is incomplete")
    assets = profile.get("assets")
    if not isinstance(assets, dict):
        raise RuntimeError("NVIDIA AD107 profile has no asset table")
    expected_sources = {
        "gsp": "nvidia/ga102/gsp/gsp-620.85.02.bin",
        "ucodes": "nvidia/ga102/gsp/ucodes-620.85.02.bin",
        "gsp_bootloader": "nvidia/ad102/gsp/bootloader-620.85.02.bin",
        "booter_load": "nvidia/ad102/gsp/booter_load-620.85.02.bin",
        "booter_unload": "nvidia/ad102/gsp/booter_unload-620.85.02.bin",
    }
    for role in NVIDIA_AD107_PROFILE_ROLES:
        spec = assets.get(role)
        if (not isinstance(spec, dict) or
                spec.get("source_file") != expected_sources[role] or
                not isinstance(spec.get("size_bytes"), int) or
                isinstance(spec["size_bytes"], bool) or
                not 1 <= spec["size_bytes"] <= MAX_FIRMWARE_BYTES or
                not isinstance(spec.get("sha256"), str) or
                not re.fullmatch(r"[0-9a-f]{64}", spec["sha256"])):
            raise RuntimeError(f"NVIDIA AD107 profile asset {role} is malformed")
    booter_metadata = profile.get("booter_metadata")
    if not isinstance(booter_metadata, dict):
        raise RuntimeError("NVIDIA AD107 profile has no booter metadata table")
    for role in NVIDIA_AD107_BOOTER_ROLES:
        metadata = booter_metadata.get(role)
        if not isinstance(metadata, dict):
            raise RuntimeError(f"NVIDIA AD107 profile booter metadata {role} is missing")
        for key in NVIDIA_AD107_BOOTER_METADATA_KEYS:
            value = metadata.get(key)
            if (not isinstance(value, int) or isinstance(value, bool) or value < 0):
                raise RuntimeError(
                    f"NVIDIA AD107 profile booter metadata {role}.{key} is malformed")
        if (not metadata["engine_id"] or
                not 1 <= metadata["ucode_id"] <= 16 or
                metadata["app_count"] != 1 or
                (metadata["signature_count"] > 1 and
                 metadata["fuse_version"] >= metadata["signature_count"]) or
                metadata["os_data_size"] < 4 or
                metadata["patch_location"] < metadata["os_data_offset"] or
                metadata["patch_location"] - metadata["os_data_offset"] >
                    metadata["os_data_size"] - 4):
            raise RuntimeError(
                f"NVIDIA AD107 profile booter metadata {role} violates the source-backed layout")
    readiness = profile.get("boot_readiness")
    if (not isinstance(readiness, dict) or
            readiness.get("gsp_boot_ready") is not False or
            not isinstance(readiness.get("reason"), str) or
            not readiness["reason"]):
        raise RuntimeError(
            "NVIDIA AD107 profile must not claim GSP boot readiness in this tree")
    return profile


def validate_ad107_profile_asset(profile: dict[str, object], role: str,
                                 data: bytes, label: str, release: str) -> None:
    if release != profile.get("release"):
        raise RuntimeError(
            f"{label} release {release} has no pinned AD107-compatible asset profile")
    assets = profile.get("assets")
    if not isinstance(assets, dict) or role not in assets:
        raise RuntimeError(f"NVIDIA AD107 profile has no {role} asset")
    spec = assets[role]
    if (len(data) != spec["size_bytes"] or
            hashlib.sha256(data).hexdigest() != spec["sha256"]):
        raise RuntimeError(
            f"{label} is not the exact {profile['release']} AD107-profile {role} asset")


def validate_ad107_gsp_pair(firmware: bytes, ucodes: bytes | None,
                            release: str) -> dict[str, object]:
    profile = load_ad107_gsp_profile()
    validate_ad107_profile_asset(profile, "gsp", firmware, "GSP firmware", release)
    matched: dict[str, object] = {}
    for role, data, label in (("gsp", firmware, "GSP firmware"),
                              ("ucodes", ucodes, "paired UCODES input")):
        if data is None:
            continue
        validate_ad107_profile_asset(profile, role, data, label, release)
        matched[role] = profile["assets"][role]["sha256"]
    upstream = profile["upstream"]
    readiness = profile["boot_readiness"]
    return {
        "schema": "os-nvidia-ad107-gsp-profile-match-v1",
        "release": profile["release"],
        "target_pci": profile["target"],
        "upstream_alias": upstream["ad107_alias"],
        "upstream_alias_source": (
            f"{upstream['extractor']}:"
            f"{upstream['ad107_alias_source_line']} and WHENCE line "
            f"{upstream['ad107_alias_whence_line']}"),
        "exact_asset_sha256": matched,
        "booter_metadata": profile["booter_metadata"],
        "gsp_boot_ready": False,
        "gsp_boot_ready_reason": readiness["reason"],
    }


def checked_span(data: bytes, offset: int, size: int, label: str) -> bytes:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise RuntimeError(f"{label} lies outside its backing image")
    return data[offset:offset + size]


def validate_ada_gsp_firmware_elf(data: bytes, expected_release: str
                                  ) -> tuple[int, int, str]:
    """Validate the ELF sections and release metadata consumed by Ada GSP startup."""
    if len(data) < ELF_HEADER.size or len(data) > MAX_FIRMWARE_BYTES:
        raise RuntimeError("Ada GSP firmware is too small or too large to be ELF64")
    (ident, _elf_type, _machine, version, _entry, _program_offset,
     section_offset, _flags, header_size, _program_entry_size, _program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or ident[4] != 2 or ident[5] != 1 or
            ident[6] != 1 or version != 1 or header_size != ELF_HEADER.size or
            section_entry_size != ELF_SECTION.size or
            section_offset < ELF_HEADER.size or section_offset & 7):
        raise RuntimeError("Ada GSP firmware must be a little-endian ELF64 image")
    if not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count:
        raise RuntimeError("Ada GSP ELF section table exceeds validation limits")
    table_size = section_count * ELF_SECTION.size
    if section_offset > len(data) or table_size > len(data) - section_offset:
        raise RuntimeError("Ada GSP ELF section table range overflows")
    section_table = checked_span(
        data, section_offset, table_size, "Ada GSP ELF section table")
    sections = [ELF_SECTION.unpack_from(section_table,
                                       index * ELF_SECTION.size)
                for index in range(section_count)]
    if sections[0][1] != SHT_NULL:
        raise RuntimeError("Ada GSP ELF section zero is not SHT_NULL")
    names_header = sections[names_index]
    if names_header[1] != SHT_STRTAB:
        raise RuntimeError("Ada GSP ELF section-name table is not a string table")
    names_data = checked_span(
        data, names_header[4], names_header[5],
        "Ada GSP ELF section-name table")
    if not names_data or names_data[0] != 0:
        raise RuntimeError("Ada GSP ELF section-name table is malformed")

    required_sections: dict[bytes, list[tuple[int, int]]] = {
        b".fwimage": [],
        b".fwsignature_ad10x": [],
    }
    fwversion_sections: list[tuple[int, int, int, int]] = []
    for index, section in enumerate(sections):
        name_offset, section_type, section_flags, _address, offset, size = section[:6]
        if name_offset >= len(names_data):
            raise RuntimeError(f"Ada GSP ELF section {index} has an invalid name")
        name_end = names_data.find(b"\0", name_offset)
        if name_end < 0:
            raise RuntimeError(f"Ada GSP ELF section {index} name is unterminated")
        name = names_data[name_offset:name_end]
        if section_type == SHT_NOBITS:
            # NOBITS has no file-backed contents, but NVIDIA's section lookup
            # still validates every header's offset/size against the container.
            if (offset > len(data) or size > len(data) - offset):
                raise RuntimeError(
                    f"Ada GSP ELF section {index} lies outside its backing image")
        else:
            checked_span(data, offset, size, f"Ada GSP ELF section {index}")
        if name == GSP_FWVERSION_SECTION:
            fwversion_sections.append((section_type, section_flags, offset, size))
        if name not in required_sections:
            continue
        if (section_type != SHT_PROGBITS or not size or
                section_flags & SHF_COMPRESSED):
            raise RuntimeError(
                f"Ada GSP ELF {name.decode('ascii')} section is empty, compressed, or not PROGBITS")
        required_sections[name].append((offset, size))

    for name, spans in required_sections.items():
        if len(spans) != 1:
            raise RuntimeError(
                f"Ada GSP ELF must contain exactly one {name.decode('ascii')} section")
    # NVIDIA's _kgspFwContainerVerifyVersion() requires one NUL-terminated
    # .fwversion section of exactly strlen(NV_VERSION_STRING) + 1 bytes, with
    # 0 < size < 64.  This packager additionally rejects duplicate sections
    # instead of silently accepting whichever section the loader selects.
    if not fwversion_sections:
        raise RuntimeError("Ada GSP ELF is missing the required .fwversion section")
    if len(fwversion_sections) != 1:
        raise RuntimeError("Ada GSP ELF contains duplicate .fwversion sections")
    (fwversion_type, fwversion_flags, fwversion_offset,
     fwversion_size) = fwversion_sections[0]
    if (fwversion_type == SHT_NOBITS or not fwversion_size or
            fwversion_size >= MAX_GSP_FWVERSION_BYTES or
            fwversion_flags & SHF_COMPRESSED):
        raise RuntimeError(
            "Ada GSP ELF .fwversion must be a nonempty, uncompressed, file-backed "
            f"section smaller than {MAX_GSP_FWVERSION_BYTES} bytes")
    fwversion_data = checked_span(
        data, fwversion_offset, fwversion_size,
        "Ada GSP ELF .fwversion section")
    try:
        expected_version = expected_release.encode("ascii") + b"\0"
    except UnicodeEncodeError as error:
        raise RuntimeError("NVIDIA release must be ASCII") from error
    if fwversion_size != len(expected_version):
        raise RuntimeError(
            "Ada GSP ELF .fwversion must be exactly the --nvidia-release string "
            f"plus one NUL ({len(expected_version)} bytes), found {fwversion_size} bytes")
    if fwversion_data[-1] != 0:
        raise RuntimeError("Ada GSP ELF .fwversion is not NUL-terminated")
    if b"\0" in fwversion_data[:-1]:
        raise RuntimeError("Ada GSP ELF .fwversion contains an embedded NUL")
    if fwversion_data != expected_version:
        raise RuntimeError(
            "Ada GSP ELF .fwversion release does not match --nvidia-release: "
            f"{fwversion_data[:-1]!r} != {expected_release!r}")

    names_offset, names_size = names_header[4], names_header[5]
    names_end = names_offset + names_size
    fwimage_offset, fwimage_size = required_sections[b".fwimage"][0]
    signature_offset, signature_size = required_sections[b".fwsignature_ad10x"][0]
    fwimage_end = fwimage_offset + fwimage_size
    signature_end = signature_offset + signature_size
    fwversion_end = fwversion_offset + fwversion_size
    payload_sections = (
        (".fwimage", fwimage_offset, fwimage_end),
        (".fwsignature_ad10x", signature_offset, signature_end),
        (".fwversion", fwversion_offset, fwversion_end),
    )
    for section_index, (section_name, payload_offset, payload_end) in enumerate(
            payload_sections):
        if payload_offset < ELF_HEADER.size:
            raise RuntimeError(
                f"Ada GSP ELF {section_name} section overlaps the ELF header")
        for other_name, other_offset, other_end in \
                payload_sections[section_index + 1:]:
            if payload_offset < other_end and other_offset < payload_end:
                raise RuntimeError(
                    f"Ada GSP ELF {section_name} and {other_name} sections overlap")
    table_end = section_offset + table_size
    for section_name, payload_offset, payload_end in payload_sections:
        if ((payload_offset < table_end and section_offset < payload_end) or
                (payload_offset < names_end and names_offset < payload_end)):
            raise RuntimeError(
                f"Ada GSP ELF {section_name} section overlaps ELF metadata")
    return fwimage_size, signature_size, expected_release


def describe_ada_gsp_sections(data: bytes) -> dict[str, dict[str, object]]:
    """Return offsets, sizes, and hashes after the GSP ELF validator succeeds."""
    if len(data) < ELF_HEADER.size or len(data) > MAX_FIRMWARE_BYTES:
        raise RuntimeError("Ada GSP firmware is outside the bounded ELF size")
    (ident, _elf_type, _machine, _version, _entry, _program_offset,
     section_offset, _flags, _header_size, _program_entry_size, _program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or section_entry_size != ELF_SECTION.size or
            not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count):
        raise RuntimeError("Ada GSP ELF section summary received an invalid header")
    table_size = section_count * ELF_SECTION.size
    section_table = checked_span(data, section_offset, table_size,
                                 "Ada GSP ELF section table")
    sections = [ELF_SECTION.unpack_from(section_table, index * ELF_SECTION.size)
                for index in range(section_count)]
    names_header = sections[names_index]
    names_data = checked_span(data, names_header[4], names_header[5],
                              "Ada GSP ELF section-name table")
    wanted = {b".fwimage", b".fwsignature_ad10x", b".fwversion"}
    found: dict[bytes, dict[str, object]] = {}
    for section in sections:
        name_offset, _section_type, _section_flags, _address, offset, size = section[:6]
        if name_offset >= len(names_data):
            raise RuntimeError("Ada GSP ELF section summary has an invalid name")
        name_end = names_data.find(b"\0", name_offset)
        if name_end < 0:
            raise RuntimeError("Ada GSP ELF section summary has an unterminated name")
        name = names_data[name_offset:name_end]
        if name not in wanted:
            continue
        section_data = checked_span(data, offset, size,
                                    f"Ada GSP ELF {name.decode('ascii')} section")
        if name in found:
            raise RuntimeError(f"Ada GSP ELF contains duplicate {name.decode('ascii')} sections")
        found[name] = {
            "offset_bytes": offset,
            "size_bytes": size,
            "sha256": hashlib.sha256(section_data).hexdigest(),
        }
    if found.keys() != wanted:
        raise RuntimeError("Ada GSP ELF section summary is incomplete")
    return {name.decode("ascii"): value for name, value in found.items()}


def _validate_nvidia_bin_header(data: bytes, label: str
                                ) -> tuple[int, int, int, int, int, int]:
    if len(data) < NVIDIA_NVFW_BIN_HEADER.size or len(data) > MAX_ADA_BOOT_ASSET_BYTES:
        raise RuntimeError(f"{label} is outside the bounded NVIDIA firmware size")
    magic, version, padded_size, header_offset, payload_offset, payload_size = \
        NVIDIA_NVFW_BIN_HEADER.unpack_from(data)
    actual_padded_size = ((len(data) + NVIDIA_FLCN_BLOCK_ALIGNMENT - 1) //
                          NVIDIA_FLCN_BLOCK_ALIGNMENT) * NVIDIA_FLCN_BLOCK_ALIGNMENT
    if (magic != 0x10DE or version != 1 or padded_size != actual_padded_size or
            header_offset < NVIDIA_NVFW_BIN_HEADER.size or
            payload_offset < header_offset or
            payload_offset > len(data) or payload_size != len(data) - payload_offset):
        raise RuntimeError(f"{label} has an unsupported or inconsistent nvfw_bin_hdr")
    return magic, version, padded_size, header_offset, payload_offset, payload_size


def _require_disjoint_file_spans(spans: list[tuple[str, int, int]], label: str) -> None:
    ordered = sorted((start, end, name) for name, start, end in spans if end > start)
    for previous, current in zip(ordered, ordered[1:]):
        if current[0] < previous[1]:
            raise RuntimeError(
                f"{label} file sections {previous[2]} and {current[2]} overlap")


def _firmware_section(data: bytes, offset: int, size: int, label: str,
                      alignment: int | None = None) -> dict[str, object]:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise RuntimeError(f"{label} lies outside its firmware image")
    if alignment is not None and offset % alignment:
        raise RuntimeError(f"{label} offset is not {alignment}-byte aligned")
    contents = checked_span(data, offset, size, label)
    return {
        "offset_bytes": offset,
        "size_bytes": size,
        "sha256": hashlib.sha256(contents).hexdigest(),
    }


def validate_ada_bootloader(data: bytes) -> dict[str, object]:
    """Validate an AD102-family bootloader.bin emitted by NVIDIA's Nouveau extractor."""
    label = "Ada AD102 GSP bootloader"
    _, _, padded_size, descriptor_offset, image_offset, image_size = \
        _validate_nvidia_bin_header(data, label)
    if descriptor_offset != NVIDIA_NVFW_BIN_HEADER.size or image_offset - descriptor_offset != 84:
        raise RuntimeError(f"{label} must use the 84-byte AD102 RM_RISCV_UCODE_DESC")
    descriptor = checked_span(data, descriptor_offset, 84, f"{label} descriptor")
    image = checked_span(data, image_offset, image_size, f"{label} image")
    if not image or image_offset + image_size != len(data):
        raise RuntimeError(f"{label} image must end at the file boundary")
    # NVIDIA extends RM_RISCV_UCODE_DESC from 76 bytes to 84 bytes on
    # GA102/AD102. Nouveau intentionally consumes the stable first 14 dwords
    # and ignores version-specific trailing fields, so unpack from the prefix.
    fields = struct.unpack_from("<14I", descriptor)
    (desc_version, bootloader_offset, bootloader_size,
     bootloader_param_offset, bootloader_param_size,
     riscv_elf_offset, riscv_elf_size, app_version,
     manifest_offset, manifest_size, monitor_data_offset,
     monitor_data_size, monitor_code_offset, monitor_code_size) = fields
    if desc_version < 4:
        raise RuntimeError(f"{label} descriptor version {desc_version} is unsupported")

    sections = {
        "bootloader": (bootloader_offset, bootloader_size, None),
        "bootloader_params": (bootloader_param_offset, bootloader_param_size, None),
        "riscv_elf": (riscv_elf_offset, riscv_elf_size, None),
        "manifest": (manifest_offset, manifest_size, NVIDIA_FLCN_BLOCK_ALIGNMENT),
        "monitor_data": (monitor_data_offset, monitor_data_size,
                         NVIDIA_FLCN_BLOCK_ALIGNMENT),
        "monitor_code": (monitor_code_offset, monitor_code_size,
                         NVIDIA_FLCN_BLOCK_ALIGNMENT),
    }
    section_metadata: dict[str, object] = {}
    image_spans: list[tuple[str, int, int]] = []
    for name, (offset, size, alignment) in sections.items():
        item = _firmware_section(image, offset, size, f"{label} {name}", alignment)
        section_metadata[name] = item
        if size:
            image_spans.append((name, offset, offset + size))
    _require_disjoint_file_spans(image_spans, label)

    return {
        "file_size_bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "container": {
            "magic": "0x10de",
            "version": 1,
            "padded_size_bytes": padded_size,
            "descriptor_offset_bytes": descriptor_offset,
            "descriptor_size_bytes": len(descriptor),
            "descriptor_sha256": hashlib.sha256(descriptor).hexdigest(),
            "image_offset_bytes": image_offset,
            "image_size_bytes": image_size,
            "image_sha256": hashlib.sha256(image).hexdigest(),
        },
        "descriptor": {
            "version": desc_version,
            "app_version": app_version,
            "sections": section_metadata,
        },
    }


def validate_ada_booter(data: bytes, label: str) -> dict[str, object]:
    """Validate an AD102 booter_load/unload blob using Nouveau's documented layout."""
    _, _, padded_size, hs_offset, image_offset, image_size = \
        _validate_nvidia_bin_header(data, label)
    if hs_offset != NVIDIA_NVFW_BIN_HEADER.size:
        raise RuntimeError(f"{label} nvfw_hs_header_v2 must follow nvfw_bin_hdr")
    hs_bytes = checked_span(data, hs_offset, NVIDIA_NVFW_HS_HEADER.size,
                            f"{label} nvfw_hs_header_v2")
    (signature_offset, signature_size, patch_loc_offset, patch_sig_offset,
     metadata_offset, metadata_size, signature_count_offset, descriptor_offset,
     descriptor_size) = NVIDIA_NVFW_HS_HEADER.unpack(hs_bytes)
    if (descriptor_size < 36 or descriptor_size > 20 + MAX_ADA_BOOTER_APPS * 16 or
            descriptor_size % 4):
        raise RuntimeError(f"{label} has an unsupported booter descriptor size")
    fixed_spans = [
        ("nvfw_bin_hdr", 0, NVIDIA_NVFW_BIN_HEADER.size),
        ("nvfw_hs_header_v2", hs_offset, hs_offset + len(hs_bytes)),
    ]
    checked_offsets = [
        ("signature array", signature_offset, signature_size),
        ("patch_loc", patch_loc_offset, 4),
        ("patch_sig", patch_sig_offset, 4),
        ("booter metadata", metadata_offset, metadata_size),
        ("signature count", signature_count_offset, 4),
        ("booter descriptor", descriptor_offset, descriptor_size),
        ("firmware image", image_offset, image_size),
    ]
    spans: list[tuple[str, int, int]] = list(fixed_spans)
    for name, offset, size in checked_offsets:
        if offset & 3:
            raise RuntimeError(f"{label} {name} offset is not 4-byte aligned")
        checked_span(data, offset, size, f"{label} {name}")
        if size:
            spans.append((name, offset, offset + size))
    if image_offset + image_size != len(data) or not image_size:
        raise RuntimeError(f"{label} firmware image must end at the file boundary")
    image = checked_span(data, image_offset, image_size,
                         f"{label} firmware image")
    _require_disjoint_file_spans(spans, label)

    if (signature_offset != 60 or signature_size == 0 or
            signature_size % NVIDIA_AD102_SIGNATURE_BYTES != 0 or
            signature_offset + signature_size != patch_loc_offset or
            patch_sig_offset != patch_loc_offset + 4 or
            metadata_offset != patch_sig_offset + 4 or metadata_size != 12 or
            signature_count_offset != metadata_offset + metadata_size or
            descriptor_offset != signature_count_offset + 4 or
            image_offset != descriptor_offset + descriptor_size):
        raise RuntimeError(f"{label} has inconsistent AD102 booter section offsets/sizes")
    num_signatures = signature_size // NVIDIA_AD102_SIGNATURE_BYTES
    if not 1 <= num_signatures <= MAX_ADA_BOOTER_SIGNATURES:
        raise RuntimeError(f"{label} signature count is outside the supported range")
    patch_loc, patch_sig, fuse_version, engine_id, ucode_id, stored_num_signatures = \
        struct.unpack_from("<6I", data, patch_loc_offset)
    # NVIDIA's kernel_gsp_booter.c writes engineIdMask to
    # NV_PFALCON2_FALCON_BROM_ENGIDMASK and indexes the SEC2 fuse table with
    # the 1-based ucodeId.  It does not require the Nouveau r535/r570 fwsec
    # 0x400 engine bit.  The 620.85.02 run files carry engine_id=1.
    if (patch_sig != 0 or stored_num_signatures != num_signatures or
            not engine_id or not 1 <= ucode_id <= 16 or
            (num_signatures > 1 and fuse_version >= num_signatures) or
            patch_loc > image_size or image_size - patch_loc < 4):
        raise RuntimeError(f"{label} has invalid patch metadata or signature count")
    descriptor = checked_span(data, descriptor_offset, descriptor_size,
                              f"{label} nvfw_hs_load_header_v2")
    os_code_offset, os_code_size, os_data_offset, os_data_size, app_count = \
        struct.unpack_from("<5I", descriptor)
    # s_allocateUcodeFromBinArchive() rejects any numApps value other than 1.
    if app_count != 1 or descriptor_size != 20 + app_count * 16:
        raise RuntimeError(f"{label} app count does not match its descriptor size")
    # NVIDIA patches the selected signature into hsSigDmemAddr =
    # patchLoc - osDataOffset, so the patch word must be inside OS data.
    if os_data_size < 4 or patch_loc < os_data_offset or \
            patch_loc - os_data_offset > os_data_size - 4:
        raise RuntimeError(f"{label} signature patch location is outside OS data")
    app_ranges: list[dict[str, object]] = []
    first_app_code_offset: int | None = None
    payload_spans: list[tuple[str, int, int]] = []
    payload_sections = [
        ("os_code", os_code_offset, os_code_size),
        ("os_data", os_data_offset, os_data_size),
    ]
    for index in range(app_count):
        app_code_offset, app_code_size, app_data_offset, app_data_size = \
            struct.unpack_from("<4I", descriptor, 20 + index * 16)
        if index == 0:
            first_app_code_offset = app_code_offset
        payload_sections.extend([
            (f"app_{index}_code", app_code_offset, app_code_size),
            (f"app_{index}_data", app_data_offset, app_data_size),
        ])
    if first_app_code_offset is None or os_code_size != first_app_code_offset:
        raise RuntimeError(f"{label} os_code_size must equal app0_code_offset")
    os_code_metadata: dict[str, object] = {}
    os_data_metadata: dict[str, object] = {}
    for name, offset, size in payload_sections:
        item = _firmware_section(image, offset, size, f"{label} {name}")
        if name.startswith("app_"):
            index = int(name.split("_")[1])
            role = name.rsplit("_", 1)[1]
            if len(app_ranges) <= index:
                app_ranges.append({})
            app_ranges[index][role] = item
        elif name == "os_code":
            os_code_metadata = item
        elif name == "os_data":
            os_data_metadata = item
        if size:
            payload_spans.append((name, offset, offset + size))
    _require_disjoint_file_spans(payload_spans, label)

    return {
        "file_size_bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "container": {
            "magic": "0x10de",
            "version": 1,
            "padded_size_bytes": padded_size,
            "hs_header_offset_bytes": hs_offset,
            "hs_header_size_bytes": len(hs_bytes),
            "descriptor_offset_bytes": descriptor_offset,
            "descriptor_size_bytes": descriptor_size,
            "descriptor_sha256": hashlib.sha256(descriptor).hexdigest(),
            "signature_offset_bytes": signature_offset,
            "signature_size_bytes": signature_size,
            "signature_sha256": hashlib.sha256(
                checked_span(data, signature_offset, signature_size,
                             f"{label} signature array")).hexdigest(),
            "image_offset_bytes": image_offset,
            "image_size_bytes": image_size,
            "image_sha256": hashlib.sha256(
                checked_span(data, image_offset, image_size,
                             f"{label} firmware image")).hexdigest(),
        },
        "signature_count": num_signatures,
        "patch_location_bytes": patch_loc,
        "patch_signature": patch_sig,
        "fuse_version": fuse_version,
        "engine_id": engine_id,
        "ucode_id": ucode_id,
        "app_count": app_count,
        "os_data_offset_bytes": os_data_offset,
        "os_data_size_bytes": os_data_size,
        "descriptor": {
            "os_code": os_code_metadata,
            "os_data": os_data_metadata,
            "apps": app_ranges,
        },
    }


def validate_ada_boot_asset_directory(directory: Path, release: str
                                      ) -> dict[str, object]:
    """Validate the exact AD102-family assets upstream aliases for AD107."""
    if not NVIDIA_RELEASE_RE.fullmatch(release):
        raise RuntimeError("Ada boot asset release must be an explicit NVIDIA release ID")
    profile = load_ad107_gsp_profile()
    if release != profile["release"]:
        raise RuntimeError(
            f"Ada boot asset release {release} has no pinned AD107-compatible profile")
    try:
        resolved = directory.resolve(strict=True)
    except OSError as error:
        raise RuntimeError(f"Ada boot asset directory is unavailable: {error}") from error
    if not resolved.is_dir() or [part.casefold() for part in resolved.parts[-2:]] != [
            "ad102", "gsp"]:
        raise RuntimeError(
            "Ada boot assets must come from the upstream nvidia/ad102/gsp output directory "
            "selected by the upstream nvidia/ad107 -> ad102 alias")
    expected = {
        "gsp_bootloader": Path(profile["assets"]["gsp_bootloader"]["source_file"]).name,
        "booter_load": Path(profile["assets"]["booter_load"]["source_file"]).name,
        "booter_unload": Path(profile["assets"]["booter_unload"]["source_file"]).name,
    }
    upstream = profile["upstream"]
    readiness = profile["boot_readiness"]
    result: dict[str, object] = {
        "schema": "os-nvidia-ada-gsp-boot-assets-v1",
        "target_pci": profile["target"],
        "upstream_asset_family": "AD102",
        "upstream_alias": upstream["ad107_alias"],
        "upstream_alias_source": (
            f"{upstream['extractor']}:{upstream['ad107_alias_source_line']} and "
            f"WHENCE line {upstream['ad107_alias_whence_line']}"),
        "source_release": release,
        "source_release_basis": (
            "exact size + SHA-256 pins in config/nvidia-ad107-gsp-620.85.02.json; "
            "the blobs do not embed a release ID"),
        "source_extractor": "NVIDIA/open-gpu-kernel-modules/nouveau/extract-firmware-nouveau.py",
        "source_layout": "NVIDIA/open-gpu-kernel-modules/nouveau_firmware_layout.ods",
        "exact_asset_identity": True,
        "gsp_boot_ready": False,
        "gsp_boot_ready_reason": readiness["reason"],
        "assets": {},
    }
    for role, filename in expected.items():
        path, data = read_bounded_file(
            resolved / filename, f"Ada {role} asset", MAX_ADA_BOOT_ASSET_BYTES)
        validate_ad107_profile_asset(profile, role, data, f"Ada {role} asset", release)
        if role == "gsp_bootloader":
            metadata = validate_ada_bootloader(data)
        else:
            metadata = validate_ada_booter(data, f"Ada AD102-family booter {role}")
            expected_metadata = {
                "fuse_version": metadata["fuse_version"],
                "engine_id": metadata["engine_id"],
                "ucode_id": metadata["ucode_id"],
                "signature_count": metadata["signature_count"],
                "app_count": metadata["app_count"],
                "patch_location": metadata["patch_location_bytes"],
                "os_data_offset": metadata["os_data_offset_bytes"],
                "os_data_size": metadata["os_data_size_bytes"],
            }
            if expected_metadata != profile["booter_metadata"][role]:
                raise RuntimeError(
                    f"Ada {role} metadata does not match the pinned AD107 profile")
            metadata["booter_metadata"] = profile["booter_metadata"][role]
        metadata["file"] = f"nvidia/ad102/gsp/{filename}"
        result["assets"][role] = metadata
    return result


def nvidia_module_supports_device(data: bytes, vendor_id: int,
                                  device_id: int) -> tuple[bool, str | None]:
    """Return exact PCI alias match and NVIDIA MODULE_VERSION metadata."""
    if len(data) < ELF_HEADER.size or len(data) > MAX_MODULE_BYTES:
        raise RuntimeError("nvidia.ko must be between 64 bytes and 64 MiB")
    (ident, elf_type, machine, version, _entry, program_offset,
     section_offset, _flags, header_size, program_entry_size, program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or ident[4] != 2 or ident[5] != 1 or
            ident[6] != 1 or elf_type != 1 or machine != 62 or version != 1 or
            program_offset != 0 or program_entry_size != 0 or program_count != 0 or
            header_size != ELF_HEADER.size or section_entry_size != ELF_SECTION.size):
        raise RuntimeError("expected little-endian ELF64 x86-64 NVIDIA ET_REL module")
    if not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count:
        raise RuntimeError("NVIDIA module section table exceeds packaging limits")
    section_table = checked_span(
        data, section_offset, section_count * ELF_SECTION.size,
        "NVIDIA module section table")
    sections = [ELF_SECTION.unpack_from(section_table, index * ELF_SECTION.size)
                for index in range(section_count)]
    if sections[0][1] != SHT_NULL:
        raise RuntimeError("NVIDIA module section zero is not SHT_NULL")
    names_header = sections[names_index]
    if names_header[1] != SHT_STRTAB:
        raise RuntimeError("NVIDIA module section-name table is not a string table")
    names_data = checked_span(data, names_header[4], names_header[5],
                              "NVIDIA module section-name table")

    modinfo: list[bytes] = []
    for index, section in enumerate(sections):
        name_offset, section_type, _flags, _address, offset, size = section[:6]
        if name_offset >= len(names_data):
            raise RuntimeError(f"NVIDIA module section {index} has an invalid name")
        name_end = names_data.find(b"\0", name_offset)
        if name_end < 0:
            raise RuntimeError(f"NVIDIA module section {index} name is unterminated")
        name = names_data[name_offset:name_end]
        if name == b".modinfo":
            if section_type != SHT_PROGBITS:
                raise RuntimeError("NVIDIA module .modinfo is not PROGBITS")
            modinfo.append(checked_span(data, offset, size, "NVIDIA .modinfo"))
    if len(modinfo) != 1 or (modinfo[0] and not modinfo[0].endswith(b"\0")):
        raise RuntimeError("NVIDIA module must contain one well-formed .modinfo section")

    target = {
        "vendor": f"{vendor_id:08x}",
        "device": f"{device_id:08x}",
        "base_class": "03",
        "sub_class": "00",
        "interface": "00",
    }
    aliases: list[str] = []
    versions: list[str] = []
    for field in modinfo[0].split(b"\0"):
        if not field:
            continue
        key, separator, value = field.partition(b"=")
        if not separator:
            continue
        if key == b"alias":
            try:
                aliases.append(value.decode("ascii").lower())
            except UnicodeDecodeError as error:
                raise RuntimeError("NVIDIA module contains a non-ASCII alias") from error
        elif key == b"version":
            try:
                versions.append(value.decode("ascii"))
            except UnicodeDecodeError as error:
                raise RuntimeError("NVIDIA module contains a non-ASCII version") from error
    if len(versions) > 1:
        raise RuntimeError("NVIDIA module has multiple MODULE_VERSION records")
    module_version = versions[0] if versions else None
    for alias in aliases:
        match = PCI_MODALIAS_RE.fullmatch(alias)
        if match and all(fnmatch.fnmatchcase(target[field], match[field])
                         for field in target):
            return True, module_version
    return False, module_version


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
    payload_path, payload = read_bounded_file(
        Path(parts[2]), f"firmware {name!r}", MAX_FIRMWARE_BYTES)
    if not 1 <= len(payload) <= MAX_FIRMWARE_BYTES:
        raise RuntimeError("firmware payloads must contain 1 through 67108864 bytes")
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
    parser.add_argument("module", type=Path, help="exact x86-64 NVIDIA nvidia.ko")
    parser.add_argument("module_symvers", type=Path,
                        help="Module.symvers from the same target kernel build")
    parser.add_argument("--group-profile", type=Path,
                        help=("rejected: NVIDIA Linux .ko module groups are "
                              "disabled until a shared guest address space and "
                              "ownership-scoped accounting exist; package one "
                              "nvidia.ko only"))
    parser.add_argument("--kernel-btf", required=True, type=Path,
                        help="vmlinux containing BTF from the same target kernel build")
    parser.add_argument("--kernel-config", required=True, type=Path,
                        help="exact target kernel .config")
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="audited exported-symbol allowlist for this profile")
    parser.add_argument("--vermagic", required=True,
                        help="exact target-kernel vermagic")
    parser.add_argument("--nvidia-release", required=True,
                        help="exact NVIDIA open-module/GSP release, e.g. 620.85.02")
    parser.add_argument("--firmware-release", required=True,
                        help="release recorded for the supplied firmware; must match --nvidia-release")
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
                              "page count; may be repeated up to five times "
                              "(six grants total) and must use the slots after "
                              "firmware resources"))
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
                        help=("one exact firmware image; repeat for each image "
                              "(Ada requires gsp_ga10x.bin and ucodes_ga10x.bin)"))
    parser.add_argument("--clang", help="explicit clang executable (otherwise existing packager lookup)")
    parser.add_argument("--linker", help="explicit ld.lld executable (otherwise existing packager lookup)")
    args = parser.parse_args()

    try:
        # Fail closed: do not stage or claim NVIDIA support for module groups.
        # The current group design cannot pass raw guest pointers between the
        # per-member address spaces, and the shared runner context is not
        # ownership-scoped.  The single nvidia.ko path is unaffected.
        if args.group_profile is not None:
            raise RuntimeError(
                "NVIDIA Linux .ko module groups are disabled: the shared guest "
                "address space, per-member ownership, and guest-memory "
                "accounting are not implemented; package a single nvidia.ko "
                "instead")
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
        module = resolve_file(args.module, "nvidia.ko")
        with module.open("rb") as source:
            module_bytes = source.read(MAX_MODULE_BYTES + 1)
        if len(module_bytes) > MAX_MODULE_BYTES:
            raise RuntimeError("nvidia.ko must be between 64 bytes and 64 MiB")
        symvers = resolve_file(args.module_symvers, "Module.symvers")
        btf = resolve_file(args.kernel_btf, "target vmlinux BTF")
        kernel_config = resolve_file(args.kernel_config, "target kernel .config")
        allowlist = resolve_file(args.allowlist, "symbol allowlist")
        if not args.vermagic.strip() or not args.profile_id.strip():
            raise RuntimeError("vermagic and profile ID must be explicit nonempty values")
        if (not NVIDIA_RELEASE_RE.fullmatch(args.nvidia_release) or
                args.firmware_release != args.nvidia_release):
            raise RuntimeError("NVIDIA module and GSP firmware release IDs must be explicit and identical")
        try:
            profile_id = int(args.profile_id, 0)
        except ValueError as error:
            raise RuntimeError("profile ID must be decimal or 0x-prefixed") from error
        if not 0 <= profile_id <= 0xFFFFFFFFFFFFFFFF:
            raise RuntimeError("profile ID must fit in 64 bits")
        if not 1 <= args.driver_id <= 0xFFFFFFFF:
            raise RuntimeError("driver ID must be a nonzero 32-bit module ID")
        if args.pci_vendor_id != 0x10DE:
            raise RuntimeError("NVIDIA profile requires PCI vendor ID 0x10de")
        if not 1 <= args.pci_device_id <= 0xFFFF:
            raise RuntimeError("NVIDIA PCI device ID must be a nonzero 16-bit value")
        if args.pci_device_id not in load_ada_device_ids():
            raise RuntimeError(
                f"PCI device ID 10de:{args.pci_device_id:04x} is not in the "
                "current NVIDIA Ada/GSP-Ada allowlist")
        module_matches, module_version = nvidia_module_supports_device(
            module_bytes, args.pci_vendor_id, args.pci_device_id)
        if not module_matches:
            raise RuntimeError(
                f"nvidia.ko has no PCI alias for NVIDIA display device "
                f"{args.pci_vendor_id:04x}:{args.pci_device_id:04x} "
                "(class 030000)")
        if module_version != args.nvidia_release:
            raise RuntimeError(
                "nvidia.ko MODULE_VERSION must exactly match --nvidia-release")
        group_mode = args.group_profile is not None
        group_profile_path = None
        group_modules: list[dict] = []
        group_exports: list[dict] = []
        group_bundle = b""
        if group_mode:
            group_profile_path = args.group_profile.resolve(strict=True)
            (_group_document, group_modules, group_exports,
             group_bundle, _group_ranges, _group_header) = (
                 linux_module_group_profile.prepare(group_profile_path))
            roles = [module["role"] for module in group_modules]
            if (roles[:3] != ["nvidia", "nvidia-modeset", "nvidia-drm"] or
                    roles[3:] not in ([], ["nvidia-uvm"])):
                raise RuntimeError(
                    "NVIDIA group profile must order nvidia, nvidia-modeset, "
                    "nvidia-drm, and optionally nvidia-uvm")
            if hashlib.sha256(group_modules[0]["bytes"]).hexdigest() != \
                    hashlib.sha256(module_bytes).hexdigest():
                raise RuntimeError(
                    "NVIDIA group profile's first module must match the "
                    "positional nvidia.ko bytes")
            for module in group_modules[1:]:
                if module["version"] and module["version"] != args.nvidia_release:
                    raise RuntimeError(
                        f"{module['role']} version must match --nvidia-release")
            group_max = max(int(module["image_max"])
                            for module in group_modules)
            if args.module_image_max != group_max:
                raise RuntimeError(
                    "--module-image-max must equal the largest per-module "
                    f"image_max in the group profile ({group_max})")
        if not 0 <= args.pci_bus <= 255 or not 0 <= args.pci_device < 32 or \
                not 0 <= args.pci_function < 8:
            raise RuntimeError("PCI BDF is outside bus/device/function ranges")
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

        firmware = [
            parse_firmware(specification, 6 + index)
            for index, specification in enumerate(args.firmware)
        ]
        names = [item[0] for item in firmware]
        ids = [item[1] for item in firmware]
        if len(set(names)) != len(names) or len(set(ids)) != len(ids):
            raise RuntimeError("firmware names and opaque IDs must be unique")
        if any(not NVIDIA_FIRMWARE_ID_MIN <= firmware_id <= NVIDIA_FIRMWARE_ID_MAX
               for firmware_id in ids):
            raise RuntimeError(
                "NVIDIA firmware IDs must use the globally reserved 0x4exxxxxx range")
        firmware_prefix = f"nvidia/{args.nvidia_release}"
        expected_gsp = f"{firmware_prefix}/{ADA_GSP_FIRMWARE_BASENAME}.bin"
        expected_ucodes = f"{firmware_prefix}/{ADA_UCODES_FIRMWARE_BASENAME}.bin"
        noncanonical_gsp = (
            f"{firmware_prefix}/{NONCANONICAL_ADA_GSP_FIRMWARE_BASENAME}.bin")
        # The open module requests both names for AD10X, and its Linux GSP
        # fetch path treats a missing UCODES image as a firmware-load failure.
        missing = [name for name in (expected_gsp, expected_ucodes)
                   if name not in names]
        if missing:
            noncanonical_note = ""
            if noncanonical_gsp in names and expected_gsp in missing:
                noncanonical_note = (
                    f"; {noncanonical_gsp!r} is not the name the open module requests")
            raise RuntimeError(
                "Ada profile requires upstream open-module firmware names "
                f"{expected_gsp!r} and {expected_ucodes!r}{noncanonical_note}")
        if noncanonical_gsp in names:
            raise RuntimeError(
                f"Ada profile must not stage {noncanonical_gsp!r}; the open module "
                f"requests {expected_gsp!r} and {expected_ucodes!r}")
        gsp_payload = next(item[4] for item in firmware
                           if item[0] == expected_gsp)
        ucodes_payload = next(item[4] for item in firmware
                              if item[0] == expected_ucodes)
        fwimage_size, signature_size, fwversion = validate_ada_gsp_firmware_elf(
            gsp_payload, args.nvidia_release)
        print("Validated Ada GSP ELF container: "
              f".fwimage={fwimage_size} bytes, "
              f".fwsignature_ad10x={signature_size} bytes, "
              f".fwversion={fwversion!r}, "
              f"ucodes={len(ucodes_payload)} bytes")
        if sum(len(item[4]) for item in firmware) > MAX_FIRMWARE_BYTES:
            raise RuntimeError("combined firmware payloads may not exceed 64 MiB")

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

        module_artifact_bytes = group_bundle if group_mode else module_bytes
        module_image_size = len(module_artifact_bytes)
        if not ELF_HEADER.size <= module_image_size <= MAX_MODULE_BYTES:
            raise RuntimeError("staged module image must be between 64 bytes and 64 MiB")
        module_image_sha256 = hashlib.sha256(module_artifact_bytes).hexdigest()
        module_extension = ".kog" if group_mode else ".ko"
        module_image_file = (
            f"driver-module-{args.driver_id:08x}-{module_image_sha256}"
            f"{module_extension}")
        module_image_tag = (
            f"driver-module:{args.driver_id:08x}:{module_image_sha256}")

        stage_directory = STAGE_DIR
        if stage_directory.exists():
            raise RuntimeError(
                f"refusing to overwrite existing staging directory {stage_directory}; "
                "review/remove it before packaging a new profile")
        stage_directory.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".nvidia-package-",
                                         dir=stage_directory.parent) as temporary:
            stage = Path(temporary)
            runner = stage / "nvidia-linux-compat.elf"
            binary_manifest = stage / "nvidia-linux-compat.manifest"
            manifest_config = stage / "nvidia-linux-compat.manifest.json"
            staged_module = stage / module_image_file
            staged_module.write_bytes(module_artifact_bytes)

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

            if group_mode:
                for index, module in enumerate(group_modules):
                    run([
                        sys.executable,
                        str(ROOT / "scripts/audit-linux-driver-module.py"),
                        str(module["path"]),
                        "--module-symvers", str(symvers),
                        "--allowlist", str(allowlist),
                        "--vermagic", args.vermagic,
                        "--module-image-max", str(module["image_max"]),
                        "--group-profile", str(group_profile_path),
                        "--module-index", str(index),
                    ])
            else:
                audit_command = [
                    sys.executable,
                    str(ROOT / "scripts/audit-linux-driver-module.py"),
                    str(staged_module), "--module-symvers", str(symvers),
                    "--allowlist", str(allowlist),
                    "--vermagic", args.vermagic,
                    "--module-image-max", str(args.module_image_max),
                ]
                run(audit_command)

            package_command = [
                sys.executable,
                str(ROOT / "scripts/package-linux-driver-compat.py"),
                *((
                    ["--group-profile", str(group_profile_path),
                     "--group-bundle-output", str(staged_module)]
                ) if group_mode else (
                    [str(staged_module)]
                )),
                str(symvers),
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
            # Additional grants occupy the consecutive capability slots after
            # the firmware_blob resources. The runner profile above names the
            # same explicit handles, so a reordered or stale manifest cannot
            # silently retarget an MMIO mapping.
            for _handle, bar_index, offset_pages, _base, pages in mmio_grants[1:]:
                resources.append({
                    "type": "mmio_bar", "rights": ["read", "write"],
                    "parent_resource": 0, "arg0": bar_index,
                    "arg1": offset_pages, "arg2": pages,
                })
            config = {
                "id": args.driver_id,
                "name": "nvidia-linux-compat",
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
                "schema": "os-nvidia-linux-driver-staging-v3",
                "driver_id": args.driver_id,
                "driver_name": "nvidia-linux-compat",
                "nvidia_release": args.nvidia_release,
                "firmware_release": args.firmware_release,
                "module_tag": MODULE_TAG,
                "manifest_tag": MANIFEST_TAG,
                "runner_file": "nvidia-linux-compat.elf",
                "manifest_file": "nvidia-linux-compat.manifest",
                "irq": irq_staging,
                "module_image": {
                    "module_id": args.driver_id,
                    "size": module_image_size,
                    "sha256": module_image_sha256,
                    "file": module_image_file,
                },
                "module_image_tag": module_image_tag,
                "input_module_sha256": module_image_sha256,
                "input_nvidia_sha256": hashlib.sha256(module_bytes).hexdigest(),
                "runner_sha256": hashlib.sha256(runner.read_bytes()).hexdigest(),
                "manifest_sha256": hashlib.sha256(binary_manifest.read_bytes()).hexdigest(),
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
            if group_mode:
                staging["module_group"] = {
                    "schema": "os-linux-module-group-v1",
                    "group_id": _group_document["group_id"],
                    "export_count": len(group_exports),
                    "modules": [
                        {
                            "role": module["role"],
                            "version": module["version"],
                            "size": len(module["bytes"]),
                            "sha256": module["sha256"],
                            "image_max": module["image_max"],
                        }
                        for module in group_modules
                    ],
                }
            (stage / "staging.json").write_text(
                json.dumps(staging, indent=2) + "\n", encoding="utf-8")

            os.replace(stage, stage_directory)

        print(f"Staged NVIDIA runner, manifest, and firmware bundle under {stage_directory}")
        print("This package only stages the supplied exact profile; it does not prove module initialization, display output, or 3D acceleration.")
        return 0
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
