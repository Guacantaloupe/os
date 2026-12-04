#!/usr/bin/env python3
"""Audit an AMD64 Native .sys import table against a built-in NT shim profile.

This is a static dependency report only. It does not validate instruction
coverage, structure layouts, runtime semantics, signatures, or device safety.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import struct
import sys


MAX_DRIVER_BYTES = 16 * 1024 * 1024
MAX_SECTIONS = 96
MAX_IMPORT_DESCRIPTORS = 128
MAX_IMPORTS = 65536
MAX_IMPORT_NAME = 512
MAX_MODULE_NAME = 260
IMAGE_FILE_MACHINE_AMD64 = 0x8664
IMAGE_SUBSYSTEM_NATIVE = 1
IMAGE_NT_OPTIONAL_HDR64_MAGIC = 0x20B
IMAGE_ORDINAL_FLAG64 = 1 << 63

PROFILE_ARRAYS = {
    "minimal_rtl": "minimal_rtl_exports",
    "nt_pool": "nt_pool_exports",
    "nt_base": "nt_base_exports",
    "nt_io_device_10_0_26100_9974": "nt_io_device_exports",
}
PROFILE_IDS = {
    "minimal_rtl": "DRIVER_COMPAT_WINDOWS_PROFILE_MINIMAL_RTL",
    "nt_pool": "DRIVER_COMPAT_WINDOWS_PROFILE_NT_POOL_V1",
    "nt_base": "DRIVER_COMPAT_WINDOWS_PROFILE_NT_BASE_V1",
    "nt_io_device_10_0_26100_9974": (
        "DRIVER_COMPAT_WINDOWS_PROFILE_NT_IO_DEVICE_10_0_26100_9974_V2"
    ),
}
KERNEL_IMPORT_MODULES = {
    "ntoskrnl.exe",
    "ntkrnlmp.exe",
    "ntkrnlpa.exe",
    "ntkrpamp.exe",
}


class AuditError(Exception):
    """Malformed input or an unsupported profile source."""


def checked_span(data: bytes, offset: int, size: int, label: str) -> bytes:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise AuditError(f"{label} extends outside the file")
    return data[offset:offset + size]


def parse_pe_imports(data: bytes) -> list[dict[str, str | int | None]]:
    if len(data) < 0x40 or len(data) > MAX_DRIVER_BYTES or data[:2] != b"MZ":
        raise AuditError("input must be an MZ image between 64 bytes and 16 MiB")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    checked_span(data, pe_offset, 24, "PE/COFF header")
    if data[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise AuditError("invalid PE signature")

    machine, section_count, _, _, _, optional_size, characteristics = \
        struct.unpack_from("<HHIIIHH", data, pe_offset + 4)
    optional_offset = pe_offset + 24
    optional = checked_span(data, optional_offset, optional_size,
                            "optional header")
    if machine != IMAGE_FILE_MACHINE_AMD64:
        raise AuditError("driver must be AMD64")
    if not 0 < section_count <= MAX_SECTIONS:
        raise AuditError("section count is outside the supported range")
    if not (characteristics & 0x0002):
        raise AuditError("input must be a PE executable image")
    if len(optional) < 120 or struct.unpack_from("<H", optional, 0)[0] != \
            IMAGE_NT_OPTIONAL_HDR64_MAGIC:
        raise AuditError("driver must have a complete PE32+ optional header")
    subsystem = struct.unpack_from("<H", optional, 68)[0]
    if subsystem != IMAGE_SUBSYSTEM_NATIVE:
        raise AuditError("driver must use the Native subsystem")

    image_size = struct.unpack_from("<I", optional, 56)[0]
    headers_size = struct.unpack_from("<I", optional, 60)[0]
    directory_count = struct.unpack_from("<I", optional, 108)[0]
    if not image_size or headers_size > len(data):
        raise AuditError("invalid image or header size")
    if directory_count < 2:
        return []
    import_rva, import_size = struct.unpack_from("<II", optional, 112 + 8)
    if not import_rva and not import_size:
        return []
    if not import_rva or import_size < 20:
        raise AuditError("invalid import directory")

    section_offset = optional_offset + optional_size
    section_bytes = checked_span(data, section_offset, section_count * 40,
                                 "section table")
    sections: list[tuple[int, int, int, int]] = []
    for i in range(section_count):
        header = section_bytes[i * 40:(i + 1) * 40]
        virtual_size, virtual_address, raw_size, raw_offset = \
            struct.unpack_from("<IIII", header, 8)
        checked_span(data, raw_offset, raw_size, "section raw data")
        span = max(virtual_size, raw_size)
        if virtual_address > 0xFFFFFFFF - span:
            raise AuditError("section RVA range overflows")
        sections.append((virtual_address, span, raw_size, raw_offset))
    by_rva = sorted(sections)
    for previous, current in zip(by_rva, by_rva[1:]):
        if previous[0] + previous[1] > current[0]:
            raise AuditError("overlapping section RVA ranges")

    def rva_to_file(rva: int, size: int, label: str) -> int:
        if rva < 0 or size <= 0 or rva > 0xFFFFFFFF or \
                size > 0x1_0000_0000 - rva:
            raise AuditError(f"invalid {label} RVA range")
        end = rva + size
        if rva < headers_size:
            if end > headers_size:
                raise AuditError(f"{label} crosses the PE headers")
            checked_span(data, rva, size, label)
            return rva
        for virtual_address, _span, raw_size, raw_offset in sections:
            if rva >= virtual_address and end <= virtual_address + raw_size:
                file_offset = raw_offset + (rva - virtual_address)
                checked_span(data, file_offset, size, label)
                return file_offset
        raise AuditError(f"{label} is not backed by file data")

    def read_ascii_z(rva: int, limit: int, label: str) -> str:
        chars = bytearray()
        for offset in range(limit):
            file_offset = rva_to_file(rva + offset, 1, label)
            value = data[file_offset]
            if value == 0:
                if not chars:
                    raise AuditError(f"empty {label}")
                try:
                    return chars.decode("ascii")
                except UnicodeDecodeError as error:
                    raise AuditError(f"non-ASCII {label}") from error
            if value < 0x20 or value > 0x7E:
                raise AuditError(f"invalid byte in {label}")
            chars.append(value)
        raise AuditError(f"unterminated or oversized {label}")

    imports: list[dict[str, str | int | None]] = []
    terminated = False
    for descriptor_index in range(min(import_size // 20, MAX_IMPORT_DESCRIPTORS)):
        descriptor_rva = import_rva + descriptor_index * 20
        descriptor_offset = rva_to_file(descriptor_rva, 20,
                                        "import descriptor")
        original_thunk, timestamp, forwarder, name_rva, first_thunk = \
            struct.unpack_from("<IIIII", data, descriptor_offset)
        if not (original_thunk or timestamp or forwarder or name_rva or first_thunk):
            terminated = True
            break
        if not name_rva or not first_thunk:
            raise AuditError("import descriptor is missing a module or IAT")
        module = read_ascii_z(name_rva, MAX_MODULE_NAME, "import module name")
        lookup_rva = original_thunk or first_thunk
        thunk_terminated = False
        for thunk_index in range(MAX_IMPORTS):
            thunk_rva = lookup_rva + thunk_index * 8
            thunk_offset = rva_to_file(thunk_rva, 8, "import lookup thunk")
            thunk = struct.unpack_from("<Q", data, thunk_offset)[0]
            if thunk == 0:
                thunk_terminated = True
                break
            if thunk & IMAGE_ORDINAL_FLAG64:
                if thunk & 0x7FFFFFFFFFFF0000:
                    raise AuditError("malformed ordinal import thunk")
                imports.append({
                    "module": module,
                    "symbol": None,
                    "ordinal": thunk & 0xFFFF,
                })
            else:
                if thunk > 0xFFFFFFFF:
                    raise AuditError("import name RVA exceeds PE32+ RVA range")
                hint_offset = rva_to_file(thunk, 2, "import hint")
                del hint_offset  # The hint is advisory and is not policy input.
                symbol = read_ascii_z(thunk + 2, MAX_IMPORT_NAME,
                                      "import symbol name")
                imports.append({"module": module, "symbol": symbol,
                                "ordinal": None})
            if len(imports) > MAX_IMPORTS:
                raise AuditError("driver has too many imports")
        if not thunk_terminated:
            raise AuditError("unterminated import lookup table")
    else:
        raise AuditError("too many or unterminated import descriptors")
    if not terminated:
        raise AuditError("import directory has no terminating descriptor")
    return imports


def profile_export_names(source: Path, profile: str) -> dict[str, set[str]]:
    text = source.read_text(encoding="utf-8")

    def read_export_table(array_name: str) -> set[str]:
        pattern = re.compile(
            r"static\s+const\s+driver_compat_windows_shim_export_t\s+" +
            re.escape(array_name) + r"\[\]\s*=\s*\{(.*?)\n\};",
            re.DOTALL,
        )
        match = pattern.search(text)
        if not match:
            raise AuditError(f"could not find profile export table {array_name}")
        body = match.group(1)
        names = re.findall(r'^\s*\{"([A-Za-z_][A-Za-z0-9_]*)"\s*,',
                           body, re.MULTILINE)
        if not names or len(names) != body.count('{'):
            raise AuditError(
                f"profile table {array_name} changed format; refusing an incomplete audit")
        return {name.casefold() for name in names}

    exports = {"ntoskrnl.exe": read_export_table(PROFILE_ARRAYS[profile])}
    profile_table = re.search(
        r"static\s+const\s+driver_compat_windows_shim_profile_t\s+profiles\[\]"
        r"\s*=\s*\{(.*?)\n\};",
        text,
        re.DOTALL,
    )
    if not profile_table:
        raise AuditError("could not find the built-in Windows shim profile table")
    profile_blocks = re.findall(r"\{\s*(.*?)\n\s*\},?", profile_table.group(1),
                                re.DOTALL)
    profile_id = PROFILE_IDS[profile]
    matching_blocks = [
        block for block in profile_blocks
        if re.search(r"\.profile_id\s*=\s*" + re.escape(profile_id) + r"\b",
                     block)
    ]
    if len(matching_blocks) != 1:
        raise AuditError(f"could not identify exactly one profile entry for {profile}")
    module_table_match = re.search(
        r"\.modules\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\b",
        matching_blocks[0],
    )
    if module_table_match:
        module_table_name = module_table_match.group(1)
        module_table = re.search(
            r"static\s+const\s+driver_compat_windows_shim_module_profile_t\s+" +
            re.escape(module_table_name) + r"\[\]\s*=\s*\{(.*?)\n\s*\};",
            text,
            re.DOTALL,
        )
        if not module_table:
            raise AuditError(f"could not find profile module table {module_table_name}")
        module_blocks = re.findall(r"\{\s*(.*?)\n\s*\},?",
                                   module_table.group(1), re.DOTALL)
        if not module_blocks or len(module_blocks) != module_table.group(1).count("{"):
            raise AuditError(
                f"profile module table {module_table_name} changed format; refusing an incomplete audit")
        for block in module_blocks:
            module_name = re.search(r'\.name\s*=\s*"([^"/\\]+)"', block)
            array_name = re.search(
                r"\.exports\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\b", block)
            if not module_name or not array_name:
                raise AuditError(
                    f"profile module table {module_table_name} changed format")
            key = module_name.group(1).casefold()
            if key in exports:
                raise AuditError(f"duplicate import module {module_name.group(1)}")
            exports[key] = read_export_table(array_name.group(1))
    return exports


def main() -> int:
    parser = argparse.ArgumentParser(
        description=("List the static import dependencies of an AMD64 Native "
                     ".sys and compare them to one built-in OS shim profile."))
    parser.add_argument("driver", type=Path)
    parser.add_argument("--profile", required=True,
                        choices=tuple(PROFILE_ARRAYS))
    parser.add_argument("--shim-source", type=Path,
                        default=Path("kernel/user/driver_compat_windows_shims.c"))
    parser.add_argument("--json", action="store_true",
                        help="write the result as JSON")
    args = parser.parse_args()
    try:
        driver = args.driver.resolve(strict=True)
        shim_source = args.shim_source.resolve(strict=True)
        data = driver.read_bytes()
        imports = parse_pe_imports(data)
        exports = profile_export_names(shim_source, args.profile)
        rows = []
        for item in imports:
            module = str(item["module"])
            symbol = item["symbol"]
            module_exports = (
                exports["ntoskrnl.exe"] if module.casefold() in KERNEL_IMPORT_MODULES
                else exports.get(module.casefold())
            )
            if module_exports is None:
                supported = False
                reason = "module has no registered shim provider in this profile"
            elif symbol is None:
                supported = False
                reason = "ordinal imports are not implemented by this profile"
            elif str(symbol).casefold() not in module_exports:
                supported = False
                reason = "symbol is not registered in this profile"
            else:
                supported = True
                reason = "registered import; runtime semantics remain profile-limited"
            rows.append({**item, "supported_by_profile": supported,
                         "reason": reason})
        result = {
            "driver": str(driver),
            "format": "AMD64 PE Native driver",
            "profile": args.profile,
            "import_count": len(rows),
            "registered_import_count": sum(
                1 for row in rows if row["supported_by_profile"]),
            "unsupported_import_count": sum(
                1 for row in rows if not row["supported_by_profile"]),
            "imports": rows,
            "limitations": [
                "Static import presence does not reveal all runtime call paths.",
                "A registered shim does not prove matching NT structure layouts or semantics.",
                "The audit does not check signatures, devices, DMA, or runtime behavior.",
            ],
        }
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            print(f"{driver.name}: {result['import_count']} imports; "
                  f"{result['registered_import_count']} registered; "
                  f"{result['unsupported_import_count']} unsupported "
                  f"({args.profile})")
            for row in rows:
                status = "OK" if row["supported_by_profile"] else "MISSING"
                symbol_text = row["symbol"] or f"ordinal #{row['ordinal']}"
                print(f"{status:7} {row['module']}!{symbol_text}: {row['reason']}")
        return 0
    except (AuditError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())

