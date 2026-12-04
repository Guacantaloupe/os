#!/usr/bin/env python3
"""Generate a sorted C symbol-policy table for a Linux driver profile."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import sys


MAX_PROFILE_SYMBOLS = 1 << 16
MAX_SYMBOL_NAME_BYTES = 255
MAX_NAMESPACE_NAME_BYTES = 127
MAX_GUEST_PERCPU_SIZE = 64 * 1024
EXPORT_SYMBOL = "EXPORT_SYMBOL"
EXPORT_SYMBOL_GPL = "EXPORT_SYMBOL_GPL"
IDENTIFIER_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
CRC_RE = re.compile(r"^0[xX][0-9A-Fa-f]{1,8}$")
SG_LAYOUT_IMPORTS = {
    "sg_init_table", "sg_alloc_table", "sg_free_table",
    "sg_init_one", "sg_next", "sg_nents", "sg_nents_for_len",
    "sg_last", "dma_map_page_attrs", "dma_unmap_page_attrs",
    "dma_map_sg_attrs", "dma_unmap_sg_attrs",
    "__dma_sync_sg_for_cpu", "__dma_sync_sg_for_device",
}
PAGE_LAYOUT_IMPORTS = {
    "sg_init_one", "dma_map_page_attrs", "dma_unmap_page_attrs",
    "dma_map_sg_attrs", "dma_unmap_sg_attrs",
    "__dma_sync_sg_for_cpu", "__dma_sync_sg_for_device",
    "alloc_pages", "alloc_pages_noprof", "__free_pages",
}
STRUCT_PAGE_FIELD_IMPORTS = {
    "alloc_pages", "alloc_pages_noprof", "__free_pages",
}


class SymversError(Exception):
    """Raised when Module.symvers or generator arguments are invalid."""


def fail(message: str) -> None:
    raise SymversError(message)


def read_allowlist(path: Path | None) -> set[str] | None:
    if path is None:
        return None
    selected: set[str] = set()
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        fail(f"cannot read allowlist {path}: {error}")
    for line_number, raw_line in enumerate(lines, 1):
        name = raw_line.strip()
        if not name or name.startswith("#"):
            continue
        try:
            encoded = name.encode("ascii")
        except UnicodeEncodeError:
            fail(f"allowlist line {line_number}: symbol name is not ASCII")
        if (len(encoded) > MAX_SYMBOL_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E for character in name)):
            fail(f"allowlist line {line_number}: invalid symbol name {name!r}")
        if name in selected:
            fail(f"allowlist line {line_number}: duplicate symbol {name!r}")
        selected.add(name)
    if not selected:
        fail("allowlist contains no symbol names")
    return selected


def parse_symvers(path: Path, selected: set[str] | None
                  ) -> tuple[list[tuple[str, int, int, str, int]], str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("utf-8").splitlines()
    except OSError as error:
        fail(f"cannot read Module.symvers {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"Module.symvers is not valid UTF-8: {error}")

    symbols: dict[str, tuple[int, int, str]] = {}
    for line_number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) == 4:
            fields.append("")  # Older exporters omit an empty namespace column.
        if len(fields) != 5:
            fail(f"{path}:{line_number}: expected five tab-separated fields")
        crc_text, name, _module, export_type, namespace = fields
        if not CRC_RE.fullmatch(crc_text):
            fail(f"{path}:{line_number}: invalid CRC {crc_text!r}")
        if export_type == EXPORT_SYMBOL:
            flags = 0
        elif export_type == EXPORT_SYMBOL_GPL:
            flags = 1
        else:
            fail(f"{path}:{line_number}: unsupported export type "
                 f"{export_type!r}")
        try:
            name_bytes = name.encode("ascii")
        except UnicodeEncodeError:
            fail(f"{path}:{line_number}: symbol name is not ASCII")
        if (not name or len(name_bytes) > MAX_SYMBOL_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E for character in name)):
            fail(f"{path}:{line_number}: invalid symbol name {name!r}")
        try:
            namespace_bytes = namespace.encode("ascii")
        except UnicodeEncodeError:
            fail(f"{path}:{line_number}: namespace is not ASCII")
        if (len(namespace_bytes) > MAX_NAMESPACE_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E
                    for character in namespace)):
            fail(f"{path}:{line_number}: invalid namespace {namespace!r}")
        crc = int(crc_text, 16)
        if name in symbols:
            fail(f"{path}:{line_number}: duplicate exported symbol {name!r}")
        symbols[name] = (crc, flags, namespace)

    if not symbols:
        fail(f"{path}: no symbols found")
    if selected is not None:
        missing = sorted(selected - set(symbols))
        if missing:
            fail("allowlisted symbols absent from Module.symvers: " +
                 ", ".join(missing[:16]))
        symbols = {name: symbols[name] for name in selected}
    private_namespace_symbols = sorted(
        name for name, (_crc, _flags, namespace) in symbols.items()
        if namespace.startswith("module:")
    )
    if private_namespace_symbols:
        fail("module-private exports cannot be included in a driver profile: "
             + ", ".join(private_namespace_symbols[:16]))
    if len(symbols) > MAX_PROFILE_SYMBOLS:
        fail(f"selected {len(symbols)} symbols, profile limit is "
             f"{MAX_PROFILE_SYMBOLS}; provide an allowlist")
    rows = [
        (name, *symbols[name], 0xFFFFFFFF)
        for name in sorted(symbols, key=lambda item: item.encode("ascii"))
    ]
    return rows, hashlib.sha256(raw_data).hexdigest()


def parse_system_map(path: Path, rows: list[tuple[str, int, int, str, int]],
                     percpu_names: set[str] | None
                     ) -> tuple[list[tuple[str, int, int, str, int]], int, str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("ascii").splitlines()
    except OSError as error:
        fail(f"cannot read target System.map {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"System.map is not ASCII: {error}")

    symbols: dict[str, int] = {}
    for line_number, line in enumerate(lines, 1):
        fields = line.split()
        if not fields:
            continue
        if len(fields) != 3 or not re.fullmatch(r"[0-9A-Fa-f]+", fields[0]) or \
                len(fields[1]) != 1:
            fail(f"{path}:{line_number}: expected address, type, and symbol")
        address = int(fields[0], 16)
        name = fields[2]
        if name in symbols and symbols[name] != address:
            fail(f"{path}:{line_number}: duplicate symbol {name!r}")
        symbols[name] = address
    if "__per_cpu_start" not in symbols or "__per_cpu_end" not in symbols:
        fail("System.map must contain __per_cpu_start and __per_cpu_end")
    start = symbols["__per_cpu_start"]
    end = symbols["__per_cpu_end"]
    if end <= start or end - start > 0xFFFFFFFF:
        fail("System.map has an invalid or oversized per-CPU range")

    selected_rows = {name for name, *_rest in rows}
    percpu_names = percpu_names or set()
    if percpu_names and end - start > MAX_GUEST_PERCPU_SIZE:
        fail("target per-CPU range exceeds the guest's 64 KiB data limit")
    missing_exports = sorted(percpu_names - selected_rows)
    if missing_exports:
        fail("per-CPU allowlist symbols must also be in the export allowlist: "
             + ", ".join(missing_exports[:16]))
    offsets: dict[str, int] = {}
    for name in percpu_names:
        address = symbols.get(name)
        if address is None or not start <= address < end:
            fail(f"per-CPU allowlist symbol {name!r} is outside the target range")
        offsets[name] = address - start
    mapped_rows = [
        (name, crc, flags, namespace, offsets.get(name, 0xFFFFFFFF))
        for name, crc, flags, namespace, _old_offset in rows
    ]
    guest_percpu_size = end - start if percpu_names else 0
    return mapped_rows, guest_percpu_size, hashlib.sha256(raw_data).hexdigest()


def parse_kernel_config(path: Path) -> tuple[bool, bool, bool, bool, str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("ascii").splitlines()
    except OSError as error:
        fail(f"cannot read target kernel config {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"target kernel config is not ASCII: {error}")
    vmemmap = "CONFIG_SPARSEMEM_VMEMMAP=y" in lines
    need_sg_dma_length = "CONFIG_NEED_SG_DMA_LENGTH=y" in lines
    need_sg_dma_flags = "CONFIG_NEED_SG_DMA_FLAGS=y" in lines
    arch_no_sg_chain = "CONFIG_ARCH_NO_SG_CHAIN=y" in lines
    return (vmemmap, need_sg_dma_length, need_sg_dma_flags,
            arch_no_sg_chain,
            hashlib.sha256(raw_data).hexdigest())


def c_string(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def canonical_x64(value: int) -> bool:
    if value < 0 or value > 0xFFFFFFFFFFFFFFFF:
        return False
    canonical48 = ((value >> 47) == 0 or
                   (value >> 47) == 0x1FFFF)
    canonical57 = ((value >> 56) == 0 or
                   (value >> 56) == 0x7F)
    return canonical48 or canonical57


def render_header(rows: list[tuple[str, int, int, str, int]], prefix: str,
                  profile_id: int, vermagic: str,
                  source_sha256: str, kernel_percpu_size: int,
                  kernel_page_offset_base: int,
                  kernel_vmemmap_base: int,
                  kernel_struct_page_size: int,
                  kernel_struct_page_flags_offset: int,
                  kernel_struct_page_mapcount_offset: int,
                  kernel_struct_page_refcount_offset: int,
                  kernel_scatterlist_size: int,
                  kernel_sg_dma_length_offset: int,
                  kernel_sg_chain_enabled: bool) -> str:
    guard = f"GENERATED_{prefix.upper()}_H"
    canonical = bytearray(vermagic.encode("utf-8"))
    canonical.append(0)
    canonical.extend(kernel_percpu_size.to_bytes(4, "little"))
    canonical.extend(kernel_page_offset_base.to_bytes(8, "little"))
    canonical.extend(kernel_vmemmap_base.to_bytes(8, "little"))
    canonical.extend(kernel_struct_page_size.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_flags_offset.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_mapcount_offset.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_refcount_offset.to_bytes(4, "little"))
    canonical.extend(kernel_scatterlist_size.to_bytes(4, "little"))
    canonical.extend(kernel_sg_dma_length_offset.to_bytes(4, "little"))
    canonical.append(int(kernel_sg_chain_enabled))
    for name, crc, flags, namespace, percpu_offset in rows:
        canonical.extend(name.encode("ascii"))
        canonical.append(0)
        canonical.extend(crc.to_bytes(4, "little"))
        canonical.extend(flags.to_bytes(4, "little"))
        canonical.extend(namespace.encode("ascii"))
        canonical.append(0)
        canonical.extend(percpu_offset.to_bytes(4, "little"))
    fingerprint = hashlib.sha256(canonical).hexdigest()

    output = [
        "/* Generated from a target kernel Module.symvers file.",
        f" * Source SHA-256: {source_sha256}",
        f" * Profile fingerprint (vermagic, policy, and memory layout): "
        f"{fingerprint}",
        " * Keep this table sorted by symbol name. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        '#include "driver_compat_linux_shims.h"',
        "",
        f"#define {prefix.upper()}_PROFILE_ID UINT64_C(0x{profile_id:016X})",
        f"#define {prefix.upper()}_VERMAGIC {c_string(vermagic)}",
        f"#define {prefix.upper()}_VERMAGIC_LENGTH "
        f"(sizeof({prefix.upper()}_VERMAGIC) - 1U)",
        f"#define {prefix.upper()}_KERNEL_SYMBOL_CRC_COUNT {len(rows)}U",
        f"#define {prefix.upper()}_KERNEL_PERCPU_SIZE "
        f"{kernel_percpu_size}U",
        f"#define {prefix.upper()}_PAGE_OFFSET_BASE "
        f"UINT64_C(0x{kernel_page_offset_base:016X})",
        f"#define {prefix.upper()}_VMEMMAP_BASE "
        f"UINT64_C(0x{kernel_vmemmap_base:016X})",
        f"#define {prefix.upper()}_STRUCT_PAGE_SIZE "
        f"{kernel_struct_page_size}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_FLAGS_OFFSET "
        f"{kernel_struct_page_flags_offset}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_MAPCOUNT_OFFSET "
        f"{kernel_struct_page_mapcount_offset}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_REFCOUNT_OFFSET "
        f"{kernel_struct_page_refcount_offset}U",
        f"#define {prefix.upper()}_SCATTERLIST_SIZE "
        f"{kernel_scatterlist_size}U",
        f"#define {prefix.upper()}_SG_DMA_LENGTH_OFFSET "
        f"{kernel_sg_dma_length_offset}U",
        f"#define {prefix.upper()}_SG_CHAINING_ENABLED "
        f"{int(kernel_sg_chain_enabled)}U",
        f"static const driver_compat_linux_kernel_symbol_crc_t {prefix}[] = {{",
    ]
    for name, crc, flags, namespace, percpu_offset in rows:
        output.append(
            f"    {{{c_string(name)}, {len(name.encode('ascii'))}U, "
            f"0x{crc:08X}U, {flags}U, {c_string(namespace)}, "
            f"{len(namespace.encode('ascii'))}U, "
            f"{percpu_offset}U}},"
        )
    output.extend([
        "};",
        "",
        f"#endif /* {guard} */",
        "",
    ])
    return "\n".join(output)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=("Convert a target Linux Module.symvers file into a "
                     "sorted C symbol-policy table for a driver profile."))
    parser.add_argument("module_symvers", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--vermagic", required=True,
                        help="exact module vermagic for this kernel profile")
    parser.add_argument("--profile-id", required=True,
                        help="stable nonzero profile ID (decimal or 0x-prefixed)")
    parser.add_argument("--allowlist", type=Path,
                        help="optional UTF-8 file with one required symbol per line")
    parser.add_argument("--system-map", type=Path,
                        help="exact target kernel System.map for per-CPU layout")
    parser.add_argument("--percpu-allowlist", type=Path,
                        help="audited exported per-CPU data imports")
    parser.add_argument("--page-offset-base", type=lambda value: int(value, 0),
                        default=0xFFFF888000000000,
                        help="exact target x86-64 guest page_offset_base")
    parser.add_argument("--vmemmap-base", type=lambda value: int(value, 0),
                        default=0xFFFFEA0000000000,
                        help="exact target x86-64 guest vmemmap_base")
    parser.add_argument("--struct-page-size", type=lambda value: int(value, 0),
                        default=0,
                        help=("exact target sizeof(struct page); zero "
                              "leaves dma_map_page_attrs disabled"))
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
                        help=("exact target kernel .config; required to "
                              "enable vmemmap page handles and DMA"))
    parser.add_argument("--prefix", default="os_linux_kernel_symbols",
                        help="C identifier prefix for generated names")
    arguments = parser.parse_args(argv)

    try:
        if not IDENTIFIER_RE.fullmatch(arguments.prefix):
            fail("--prefix must be a C identifier")
        try:
            profile_id = int(arguments.profile_id, 0)
        except ValueError:
            fail("--profile-id must be an integer")
        if profile_id <= 0 or profile_id > 0xFFFFFFFFFFFFFFFF:
            fail("--profile-id must be a nonzero 64-bit integer")
        if not arguments.vermagic or "\0" in arguments.vermagic:
            fail("--vermagic must be a nonempty string without NUL")
        if (not canonical_x64(arguments.page_offset_base) or
                not canonical_x64(arguments.vmemmap_base) or
                arguments.page_offset_base & 0xFFF or
                arguments.vmemmap_base & 0xFFF or
                arguments.page_offset_base == arguments.vmemmap_base):
            fail("memory layout bases must be distinct, page-aligned, "
                 "canonical x86-64 addresses")
        if (arguments.struct_page_size != 0 and
                (arguments.struct_page_size < 8 or
                 arguments.struct_page_size > 4096 or
                 arguments.struct_page_size % 8)):
            fail("--struct-page-size must be zero or an 8-byte-aligned "
                 "value from 8 through 4096")
        if arguments.struct_page_size and not arguments.kernel_config:
            fail("--struct-page-size requires --kernel-config")
        page_offsets = (
            arguments.struct_page_flags_offset,
            arguments.struct_page_mapcount_offset,
            arguments.struct_page_refcount_offset,
        )
        if any(value is not None for value in page_offsets) and any(
                value is None for value in page_offsets):
            fail("all three --struct-page-*-offset options must be supplied "
                 "together")
        if any(value is not None for value in page_offsets):
            flags_offset, mapcount_offset, refcount_offset = page_offsets
            if not arguments.struct_page_size:
                fail("struct page field offsets require --struct-page-size")
            if (flags_offset < 0 or flags_offset & 7 or
                    flags_offset > arguments.struct_page_size - 8 or
                    mapcount_offset < 0 or mapcount_offset & 3 or
                    mapcount_offset > arguments.struct_page_size - 4 or
                    refcount_offset < 0 or refcount_offset & 3 or
                    refcount_offset > arguments.struct_page_size - 4):
                fail("struct page field offsets are unaligned or outside "
                     "the target struct page")
            if ((flags_offset < mapcount_offset + 4 and
                 mapcount_offset < flags_offset + 8) or
                (flags_offset < refcount_offset + 4 and
                 refcount_offset < flags_offset + 8) or
                (mapcount_offset < refcount_offset + 4 and
                 refcount_offset < mapcount_offset + 4)):
                fail("struct page field offsets overlap")
        try:
            vermagic_bytes = arguments.vermagic.encode("ascii")
        except UnicodeEncodeError:
            fail("--vermagic must contain ASCII characters")
        if len(vermagic_bytes) >= 256:
            fail("--vermagic must be shorter than 256 bytes")
        if any(not 0x20 <= byte <= 0x7E for byte in vermagic_bytes):
            fail("--vermagic must contain printable ASCII characters")

        selected = read_allowlist(arguments.allowlist)
        percpu_names = read_allowlist(arguments.percpu_allowlist)
        if percpu_names is not None and arguments.system_map is None:
            fail("--percpu-allowlist requires --system-map")
        rows, source_sha256 = parse_symvers(arguments.module_symvers, selected)
        selected_symbols = {row[0] for row in rows}
        layout_imports = selected_symbols & SG_LAYOUT_IMPORTS
        if layout_imports and arguments.kernel_config is None:
            fail("scatterlist imports require the exact --kernel-config")
        page_imports = selected_symbols & PAGE_LAYOUT_IMPORTS
        if page_imports and not arguments.struct_page_size:
            fail("page or SG DMA imports require --struct-page-size; "+
                 "missing for: " + ", ".join(sorted(page_imports)[:8]))
        descriptor_imports = selected_symbols & STRUCT_PAGE_FIELD_IMPORTS
        if descriptor_imports and any(value is None for value in page_offsets):
            fail("alloc_pages imports require exact --struct-page-flags-offset, "
                 "--struct-page-mapcount-offset, and "
                 "--struct-page-refcount-offset")
        kernel_scatterlist_size = 0
        kernel_sg_dma_length_offset = 0
        kernel_sg_chain_enabled = False
        if arguments.kernel_config is not None:
            (vmemmap_enabled, need_sg_dma_length, need_sg_dma_flags,
             arch_no_sg_chain, config_sha256) = parse_kernel_config(
                 arguments.kernel_config)
            kernel_sg_chain_enabled = not arch_no_sg_chain
            if arguments.struct_page_size and not vmemmap_enabled:
                fail("page handles and DMA require "
                     "CONFIG_SPARSEMEM_VMEMMAP=y in "
                     "the target kernel config")
            scatterlist_payload_size = (
                24 + 4 * int(need_sg_dma_length) +
                4 * int(need_sg_dma_flags))
            kernel_scatterlist_size = (scatterlist_payload_size + 7) & ~7
            kernel_sg_dma_length_offset = (
                24 if need_sg_dma_length else 0)
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) + bytes.fromhex(config_sha256)
            ).hexdigest()
        kernel_percpu_size = 0
        if arguments.system_map is not None:
            rows, kernel_percpu_size, map_sha256 = parse_system_map(
                arguments.system_map, rows, percpu_names)
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) + bytes.fromhex(map_sha256)
            ).hexdigest()
        header = render_header(rows, arguments.prefix, profile_id,
                               arguments.vermagic, source_sha256,
                               kernel_percpu_size,
                               arguments.page_offset_base,
                               arguments.vmemmap_base,
                               arguments.struct_page_size,
                               (arguments.struct_page_flags_offset
                                if arguments.struct_page_flags_offset is not None
                                else 0xFFFFFFFF),
                               (arguments.struct_page_mapcount_offset
                                if arguments.struct_page_mapcount_offset is not None
                                else 0xFFFFFFFF),
                               (arguments.struct_page_refcount_offset
                                if arguments.struct_page_refcount_offset is not None
                                else 0xFFFFFFFF),
                               kernel_scatterlist_size,
                               kernel_sg_dma_length_offset,
                               kernel_sg_chain_enabled)
        try:
            arguments.output.parent.mkdir(parents=True, exist_ok=True)
            arguments.output.write_text(header, encoding="utf-8", newline="\n")
        except OSError as error:
            fail(f"cannot write generated header {arguments.output}: {error}")
    except SymversError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    print(f"wrote {len(rows)} sorted symbol CRC entries to {arguments.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
