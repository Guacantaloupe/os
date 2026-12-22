#!/usr/bin/env python3
"""Read-only preflight report for an x86-64 Linux kernel module (.ko)."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import re
import struct
import sys

from linux_module_symvers_to_header import (
    SymversError, parse_symvers, parse_system_map, read_allowlist,
)


MAX_FILE_SIZE = 64 * 1024 * 1024
MAX_SECTIONS = 1024
MAX_SYMBOLS = 262144
MAX_RELOCATIONS = 262144
MAX_VERSIONS = 256
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_SECTION = struct.Struct("<IIQQQQIIQQ")
ELF_SYMBOL = struct.Struct("<IBBHQQ")
ELF_RELA = struct.Struct("<QQq")

SHT_NULL = 0
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_NOTE = 7
SHT_NOBITS = 8
SHT_REL = 9
SHT_DYNSYM = 11
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
STB_GLOBAL = 1
STB_WEAK = 2
STT_NOTYPE = 0
STT_OBJECT = 1
STT_FUNC = 2
STT_SECTION = 3
SUPPORTED_RELOCATION_SYMBOL_TYPES = {
    STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION,
}
SHN_UNDEF = 0
ALLOC_NOTE_MAX_SIZE = 4096
ALLOC_NOTE_MAX_RECORDS = 64
GUEST_RET_THUNK = "__x86_return_thunk"
GUEST_FENTRY = "__fentry__"
GUEST_INDIRECT_THUNKS = {
    "__x86_indirect_thunk_rax",
    "__x86_indirect_thunk_rcx",
    "__x86_indirect_thunk_rdx",
    "__x86_indirect_thunk_rbx",
    "__x86_indirect_thunk_rsp",
    "__x86_indirect_thunk_rbp",
    "__x86_indirect_thunk_rsi",
    "__x86_indirect_thunk_rdi",
    "__x86_indirect_thunk_r8",
    "__x86_indirect_thunk_r9",
    "__x86_indirect_thunk_r10",
    "__x86_indirect_thunk_r11",
    "__x86_indirect_thunk_r12",
    "__x86_indirect_thunk_r13",
    "__x86_indirect_thunk_r14",
    "__x86_indirect_thunk_r15",
}
FENTRY_NO_CONSUMER_CONFIG = {
    "CONFIG_FTRACE=y",
    "CONFIG_FUNCTION_TRACER=y",
    "CONFIG_DYNAMIC_FTRACE=y",
    "CONFIG_FTRACE_MCOUNT_RECORD=y",
    "CONFIG_FTRACE_MCOUNT_USE_CC=y",
    "CONFIG_CALL_DEPTH_TRACKING=y",
}

RELOCATION_NAMES = {
    0: "R_X86_64_NONE",
    1: "R_X86_64_64",
    2: "R_X86_64_PC32",
    4: "R_X86_64_PLT32",
    9: "R_X86_64_GOTPCREL",
    10: "R_X86_64_32",
    11: "R_X86_64_32S",
    24: "R_X86_64_PC64",
    41: "R_X86_64_GOTPCRELX",
    42: "R_X86_64_REX_GOTPCRELX",
}
SUPPORTED_RELOCATIONS = set(RELOCATION_NAMES)
GOT_RELOCATIONS = {9, 41, 42}
RELOCATION_WIDTHS = {
    1: 8, 2: 4, 4: 4, 9: 4, 10: 4, 11: 4, 24: 8, 41: 4, 42: 4,
}
GPL_LICENSES = {
    "GPL", "GPL v2", "GPL and additional rights", "Dual BSD/GPL",
    "Dual MIT/GPL", "Dual MPL/GPL",
}
SHIM_EXPORT_RE = re.compile(r'SHIM_EXPORT\s*\(\s*"([^"]+)"')
EXTRA_EXPORT_RE = re.compile(
    r'^\s*\{\s*"([A-Za-z_][A-Za-z0-9_]*)"\s*,', re.MULTILINE)


class ModuleError(Exception):
    """A malformed or unsupported input that prevents meaningful analysis."""


def validate_fentry_no_consumer_config(path: Path) -> None:
    try:
        lines = set(path.read_text(encoding="ascii").splitlines())
    except OSError as error:
        raise ModuleError(f"cannot read target kernel config {path}: {error}") from error
    except UnicodeDecodeError as error:
        raise ModuleError(f"target kernel config {path} is not ASCII") from error
    missing = sorted(FENTRY_NO_CONSUMER_CONFIG - lines)
    if missing:
        raise ModuleError(
            "no-consumer __fentry__ mapping requires exact kernel config "
            "options: " + ", ".join(missing))


@dataclass(frozen=True)
class Section:
    index: int
    name_offset: int
    section_type: int
    flags: int
    offset: int
    size: int
    link: int
    info: int
    alignment: int
    entry_size: int
    name: str = ""


@dataclass(frozen=True)
class Symbol:
    name: str
    binding: int
    symbol_type: int
    section_index: int
    value: int
    size: int
    visibility: int = 0


def checked_span(data: bytes, offset: int, size: int, label: str) -> bytes:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise ModuleError(f"{label} lies outside the input file")
    return data[offset:offset + size]


def c_string(data: bytes, offset: int, label: str) -> str:
    if offset < 0 or offset >= len(data):
        raise ModuleError(f"{label} has an invalid string-table offset")
    end = data.find(b"\0", offset)
    if end < 0:
        raise ModuleError(f"{label} is not NUL-terminated")
    try:
        return data[offset:end].decode("ascii")
    except UnicodeDecodeError as error:
        raise ModuleError(f"{label} is not ASCII") from error


def section_data(data: bytes, section: Section) -> bytes:
    if section.section_type == SHT_NOBITS:
        return b""
    return checked_span(data, section.offset, section.size,
                        f"section {section.name or section.index}")


def is_bounded_alloc_note(data: bytes, section: Section) -> bool:
    """Accept bounded, well-formed allocated note metadata for discard."""
    if (not section.name.startswith(".note.") or
            section.section_type != SHT_NOTE or
            section.flags != SHF_ALLOC or section.alignment != 4 or
            not 16 <= section.size <= ALLOC_NOTE_MAX_SIZE):
        return False
    payload = section_data(data, section)
    cursor = 0
    records = 0
    while cursor < len(payload):
        if len(payload) - cursor < 12 or records >= ALLOC_NOTE_MAX_RECORDS:
            return False
        namesz, descsz, _note_type = struct.unpack_from("<III", payload, cursor)
        name_start = cursor + 12
        name_end = name_start + namesz
        desc_start = (name_end + 3) & ~3
        desc_end = desc_start + descsz
        note_end = (desc_end + 3) & ~3
        if (namesz < 2 or namesz > 64 or descsz > 1024 or
                name_end > len(payload) or desc_start > len(payload) or
                desc_end > len(payload) or note_end > len(payload) or
                payload[name_end - 1:name_end] != b"\0" or
                any(payload[name_end:desc_start]) or
                any(payload[desc_end:note_end])):
            return False
        cursor = note_end
        records += 1
    return records > 0 and cursor == len(payload)


def parse_elf(data: bytes) -> tuple[list[Section], dict[int, list[Symbol]]]:
    if len(data) < ELF_HEADER.size or len(data) > MAX_FILE_SIZE:
        raise ModuleError("module size must be between 64 bytes and 64 MiB")
    (ident, elf_type, machine, version, _entry, program_offset,
     section_offset, _flags, header_size, program_entry_size, program_count,
     section_entry_size, section_count, names_index) = ELF_HEADER.unpack_from(data)
    if (ident[:4] != b"\x7fELF" or ident[4] != 2 or ident[5] != 1 or
            ident[6] != 1 or ident[7] not in (0, 3) or ident[8] != 0 or
            elf_type != 1 or machine != 62 or version != 1 or
            program_offset != 0 or program_entry_size != 0 or program_count != 0 or
            header_size != ELF_HEADER.size or section_entry_size != ELF_SECTION.size):
        raise ModuleError("expected little-endian ELF64 x86-64 ET_REL")
    if not 1 <= section_count <= MAX_SECTIONS or names_index >= section_count:
        raise ModuleError(f"section count/index is outside loader limits (max {MAX_SECTIONS})")
    table_size = section_count * ELF_SECTION.size
    checked_span(data, section_offset, table_size, "section table")

    sections: list[Section] = []
    for index in range(section_count):
        fields = ELF_SECTION.unpack_from(
            data, section_offset + index * ELF_SECTION.size)
        name, section_type, flags, _address, offset, size, link, info, alignment, entry_size = fields
        if alignment > 1 and alignment & (alignment - 1):
            raise ModuleError(f"section {index} alignment is not a power of two")
        if section_type != SHT_NOBITS:
            checked_span(data, offset, size, f"section {index}")
        sections.append(Section(index, name, section_type, flags, offset, size,
                                link, info, alignment, entry_size))
    if sections[0].section_type != SHT_NULL:
        raise ModuleError("section zero is not SHT_NULL")
    names_section = sections[names_index]
    if names_section.section_type != SHT_STRTAB:
        raise ModuleError("section-name table is not SHT_STRTAB")
    names_data = section_data(data, names_section)
    named_sections: list[Section] = []
    for section in sections:
        name = c_string(names_data, section.name_offset,
                        f"section {section.index} name")
        named_sections.append(Section(
            section.index, section.name_offset, section.section_type,
            section.flags, section.offset, section.size, section.link,
            section.info, section.alignment, section.entry_size, name))

    forbidden_alloc_flags = 0x400 | 0x200 | 0x800 | 0x80000000
    percpu_sections = 0
    allocated_note_sections: set[int] = set()
    for section in named_sections:
        if not section.flags & SHF_ALLOC:
            continue
        if section.flags & forbidden_alloc_flags:
            raise ModuleError(
                f"allocated section {section.name} uses a loader-rejected flag")
        if section.name.startswith(".data..percpu."):
            raise ModuleError("vendor-specific per-CPU section name is unsupported")
        if section.section_type == SHT_NOTE:
            if not is_bounded_alloc_note(data, section):
                raise ModuleError(
                    f"allocated note section {section.name} is not bounded well-formed metadata")
            allocated_note_sections.add(section.index)
        elif section.name == ".data..percpu":
            percpu_sections += 1
            if (not section.flags & 0x1 or
                    section.flags & SHF_EXECINSTR or
                    section.section_type not in (SHT_PROGBITS, SHT_NOBITS)):
                raise ModuleError(".data..percpu has unsupported flags or section type")
        elif section.flags & SHF_EXECINSTR:
            if section.section_type != SHT_PROGBITS:
                raise ModuleError(f"executable section {section.name} is not PROGBITS")
        elif section.section_type not in (SHT_PROGBITS, SHT_NOBITS):
            raise ModuleError(f"allocated data section {section.name} has unsupported type")
        if section.size > 0xFFFFFFFF:
            raise ModuleError(f"allocated section {section.name} is too large")
    if percpu_sections > 1:
        raise ModuleError("multiple .data..percpu sections are unsupported")

    total_symbols = 0
    symbol_tables: dict[int, list[Symbol]] = {}
    for section in named_sections:
        if section.section_type not in (SHT_SYMTAB, SHT_DYNSYM):
            continue
        if (section.entry_size != ELF_SYMBOL.size or
                section.size % ELF_SYMBOL.size or section.link >= len(sections) or
                named_sections[section.link].section_type != SHT_STRTAB):
            raise ModuleError(f"symbol table {section.name} has invalid layout")
        count = section.size // ELF_SYMBOL.size
        total_symbols += count
        if total_symbols > MAX_SYMBOLS:
            raise ModuleError(f"symbol count exceeds loader limit ({MAX_SYMBOLS})")
        strings = section_data(data, named_sections[section.link])
        symbols: list[Symbol] = []
        table_data = section_data(data, section)
        for index in range(count):
            name_offset, info, other, symbol_section, value, size = \
                ELF_SYMBOL.unpack_from(table_data, index * ELF_SYMBOL.size)
            name = c_string(strings, name_offset,
                            f"symbol {index} in {section.name}")
            symbols.append(Symbol(name, info >> 4, info & 0xF,
                                  symbol_section, value, size, other & 0x3))
        symbol_tables[section.index] = symbols
    for section in named_sections:
        if section.section_type not in (SHT_REL, SHT_RELA):
            continue
        if section.info >= len(named_sections):
            raise ModuleError(f"{section.name}: invalid target section")
        target = named_sections[section.info]
        if target.index in allocated_note_sections:
            raise ModuleError(
                "allocated note metadata is targeted by a relocation section")
        if not target.flags & SHF_ALLOC:
            continue
        if section.section_type == SHT_REL:
            continue  # The active REL path is rejected by the loader audit below.
        if (section.link not in symbol_tables or
                section.entry_size != ELF_RELA.size or
                section.size % ELF_RELA.size):
            continue  # Existing relocation validation reports malformed layout.
        payload = section_data(data, section)
        symbols = symbol_tables[section.link]
        # A symbol-table definition is not itself a reference. Check only
        # symbols selected by active relocations, so an unused STT_SECTION
        # entry in discarded note metadata remains harmless.
        for offset in range(0, len(payload), ELF_RELA.size):
            _relocation_offset, info, _addend = ELF_RELA.unpack_from(payload, offset)
            symbol_index = info >> 32
            if (symbol_index < len(symbols) and
                    symbols[symbol_index].section_index in allocated_note_sections):
                raise ModuleError(
                    "allocated note metadata is referenced by a relocation symbol")
    return named_sections, symbol_tables


def parse_module_info(data: bytes, sections: list[Section]) -> dict[str, list[str]]:
    fields: dict[str, list[str]] = {}
    for section in sections:
        if section.name != ".modinfo":
            continue
        if section.section_type != SHT_PROGBITS:
            raise ModuleError(".modinfo is not SHT_PROGBITS")
        contents = section_data(data, section)
        if contents and not contents.endswith(b"\0"):
            raise ModuleError(".modinfo contains a non-NUL-terminated field")
        for item in contents.split(b"\0"):
            if not item:
                continue
            key_bytes, separator, value_bytes = item.partition(b"=")
            if not separator or key_bytes not in (
                    b"vermagic", b"license", b"version", b"import_ns"):
                continue
            try:
                key = key_bytes.decode("ascii")
                value = value_bytes.decode("ascii")
            except UnicodeDecodeError as error:
                raise ModuleError(f".modinfo {key_bytes!r} field is non-ASCII") from error
            fields.setdefault(key, []).append(value)
    return fields


def parse_versions(data: bytes, sections: list[Section]
                   ) -> tuple[dict[str, int], list[str]]:
    special_names = {
        "__versions", "__version_ext_names", "__version_ext_crcs",
    }
    found_sections: dict[str, Section] = {}
    errors: list[str] = []
    for section in sections:
        if section.name not in special_names:
            continue
        if section.name in found_sections:
            errors.append(f"duplicate version section: {section.name}")
        found_sections[section.name] = section
    by_name = found_sections
    basic = by_name.get("__versions")
    ext_names = by_name.get("__version_ext_names")
    ext_crcs = by_name.get("__version_ext_crcs")
    versions: dict[str, int] = {}
    if basic and (ext_names or ext_crcs):
        return versions, ["module mixes basic and extended version sections"]
    if not basic and bool(ext_names) != bool(ext_crcs):
        return versions, ["module has only one extended version section"]
    if basic:
        payload = section_data(data, basic)
        if basic.section_type != SHT_PROGBITS:
            return versions, ["__versions section is not PROGBITS"]
        if basic.size % 64 == 0:
            count = basic.size // 64
            if count == 0 or count > MAX_VERSIONS:
                return versions, ["__versions count is outside loader limits"]
            basic_versions: dict[str, int] = {}
            basic_valid = True
            for index in range(count):
                entry = payload[index * 64:(index + 1) * 64]
                crc64 = struct.unpack_from("<Q", entry)[0]
                name_field = entry[8:]
                end = name_field.find(b"\0")
                if crc64 > 0xFFFFFFFF or end <= 0 or any(name_field[end + 1:]):
                    basic_valid = False
                    break
                try:
                    name = name_field[:end].decode("ascii")
                except UnicodeDecodeError:
                    basic_valid = False
                    break
                if name in basic_versions:
                    basic_valid = False
                    break
                basic_versions[name] = crc64
            if basic_valid:
                versions.update(basic_versions)
            else:
                versions.clear()
        if not versions:
            cursor = 0
            while cursor < len(payload):
                tail = payload[cursor:]
                if (len(tail) < basic.alignment <= 32 and
                        not any(tail)):
                    cursor = len(payload)
                    break
                if len(payload) - cursor < 12 or len(versions) >= MAX_VERSIONS:
                    errors.append("__versions assembler records exceed loader limits")
                    break
                record_size, crc = struct.unpack_from("<II", payload, cursor)
                record_end = cursor + record_size
                name_start = cursor + 8
                if (record_size < 12 or record_size % 4 or
                        record_end > len(payload)):
                    errors.append("__versions assembler record has invalid size")
                    break
                end = payload.find(b"\0", name_start, record_end)
                if end <= name_start or end - name_start >= 256:
                    errors.append("__versions assembler record has invalid name")
                    break
                name_end = end + 1
                expected_end = (name_end + 3) & ~3
                if expected_end != record_end or any(payload[name_end:record_end]):
                    errors.append("__versions assembler record has invalid padding")
                    break
                try:
                    name = payload[name_start:end].decode("ascii")
                except UnicodeDecodeError:
                    errors.append("__versions assembler record has a non-ASCII name")
                    break
                if name in versions:
                    errors.append(f"duplicate version record: {name}")
                    break
                versions[name] = crc
                cursor = record_end
            if cursor != len(payload) and not errors:
                errors.append("__versions assembler records have trailing bytes")
    elif ext_names and ext_crcs:
        if (ext_names.section_type != SHT_PROGBITS or
                ext_crcs.section_type != SHT_PROGBITS or
                ext_crcs.size % 4):
            return versions, ["extended version sections have invalid layout"]
        names_data = section_data(data, ext_names)
        crcs_data = section_data(data, ext_crcs)
        count = len(crcs_data) // 4
        if count == 0 or count > MAX_VERSIONS:
            return versions, ["extended version count is outside loader limits"]
        cursor = 0
        for index in range(count):
            end = names_data.find(b"\0", cursor)
            if end <= cursor:
                errors.append(f"extended version name {index} is malformed")
                break
            try:
                name = names_data[cursor:end].decode("ascii")
            except UnicodeDecodeError:
                errors.append(f"extended version name {index} is non-ASCII")
                break
            if end - cursor >= 256:
                errors.append(f"extended version name {index} exceeds loader limit")
            crc = struct.unpack_from("<I", crcs_data, index * 4)[0]
            if name in versions:
                errors.append(f"duplicate version record: {name}")
            versions[name] = crc
            cursor = end + 1
        if cursor != len(names_data):
            errors.append("extended version names and CRC count differ")
    return versions, errors


def is_legacy_prefix(byte: int) -> bool:
    return byte in {0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66,
                    0x67, 0xF0, 0xF2, 0xF3}


def valid_gotpcrel_mov(data: bytes, section: Section,
                       relocation_offset: int, relocation_type: int) -> bool:
    if section.section_type == SHT_NOBITS or relocation_offset + 4 > section.size:
        return False
    contents = section_data(data, section)
    rex_form = False
    if (relocation_offset >= 3 and
            0x40 <= contents[relocation_offset - 3] <= 0x4F and
            contents[relocation_offset - 2] == 0x8B and
            contents[relocation_offset - 1] & 0xC7 == 0x05):
        opcode_offset = relocation_offset - 2
        rex_form = True
        if opcode_offset >= 2 and (
                is_legacy_prefix(contents[opcode_offset - 2]) or
                0x40 <= contents[opcode_offset - 2] <= 0x4F):
            return False
    elif (relocation_type != 42 and relocation_offset >= 2 and
          contents[relocation_offset - 2] == 0x8B and
          contents[relocation_offset - 1] & 0xC7 == 0x05):
        opcode_offset = relocation_offset - 2
        if opcode_offset and (
                is_legacy_prefix(contents[opcode_offset - 1]) or
                0x40 <= contents[opcode_offset - 1] <= 0x4F):
            return False
    else:
        return False
    return relocation_type != 42 or rex_form


def valid_percpu_relocation(data: bytes, section: Section, offset: int,
                            relocation_type: int, addend: int,
                            name: str, symbol_type: int) -> bool:
    """Match the loader's supported GS-relative per-CPU references."""
    if not section.flags & SHF_EXECINSTR:
        return False
    if relocation_type == 11:
        return True
    if (relocation_type != 2 or section.section_type != SHT_PROGBITS or
            symbol_type != STT_NOTYPE or offset < 3 or offset + 4 > section.size):
        return False
    contents = section_data(data, section)
    instruction = contents[offset - 3:offset + 4]
    if instruction[3:] != bytes(4):
        return False
    if name == "softnet_data":
        return addend == 0x76 and instruction[:3] == b"\x65\x8a\x05"
    if name != "pcpu_hot":
        return False
    if addend == 4:
        return instruction[:3] in (b"\x65\xff\x05", b"\x65\xff\x0d")
    if addend == 8:
        return (instruction[:2] == b"\x65\x8b" and
                instruction[2] & 0xc7 == 0x05)
    return (offset == 0x7202 and addend == 0 and
            instruction[:3] == b"\x65\x81\x05" and
            contents[offset + 4:offset + 8] == b"\x00\x02\x00\x00")


def extract_imports(data: bytes, sections: list[Section],
                    symbol_tables: dict[int, list[Symbol]]) -> tuple[
                        dict[str, dict[str, object]], list[str], dict[str, int]]:
    imports: dict[str, dict[str, object]] = {}
    errors: list[str] = []
    relocation_counts: dict[str, int] = {}
    relocation_total = 0
    for relocation_section in sections:
        if relocation_section.section_type not in (SHT_REL, SHT_RELA):
            continue
        if relocation_section.info >= len(sections):
            errors.append(f"{relocation_section.name}: invalid target section")
            continue
        if (relocation_section.section_type == SHT_RELA and
                relocation_section.link >= len(sections)):
            errors.append(f"{relocation_section.name}: invalid symbol table link")
            continue
        target = sections[relocation_section.info]
        if not target.flags & SHF_ALLOC:
            continue
        if relocation_section.section_type == SHT_REL:
            errors.append(
                f"{relocation_section.name}: SHT_REL targets allocated data; loader requires RELA")
            continue
        if (relocation_section.entry_size != ELF_RELA.size or
                relocation_section.size % ELF_RELA.size or
                relocation_section.link not in symbol_tables):
            errors.append(f"{relocation_section.name}: invalid RELA layout")
            continue
        symbols = symbol_tables[relocation_section.link]
        payload = section_data(data, relocation_section)
        for offset in range(0, len(payload), ELF_RELA.size):
            relocation_total += 1
            if relocation_total > MAX_RELOCATIONS:
                errors.append(f"RELA count exceeds loader limit ({MAX_RELOCATIONS})")
                return imports, errors, relocation_counts
            relocation_offset, info, addend = ELF_RELA.unpack_from(payload, offset)
            symbol_index, relocation_type = info >> 32, info & 0xFFFFFFFF
            relocation_name = RELOCATION_NAMES.get(
                relocation_type, f"R_X86_64_{relocation_type}")
            relocation_counts[relocation_name] = relocation_counts.get(
                relocation_name, 0) + 1
            if relocation_type == 0:
                continue
            width = RELOCATION_WIDTHS.get(relocation_type)
            if width is None:
                errors.append(
                    f"{relocation_section.name}: unsupported {relocation_name}")
                continue
            if relocation_offset > target.size or width > target.size - relocation_offset:
                errors.append(
                    f"{relocation_section.name}: {relocation_name} field is outside {target.name}")
                continue
            if relocation_type in GOT_RELOCATIONS and (
                    not target.flags & SHF_EXECINSTR or addend != -4 or
                    not valid_gotpcrel_mov(data, target, relocation_offset,
                                          relocation_type)):
                errors.append(
                    f"{relocation_section.name}: {relocation_name} does not match the loader's bounded RIP-relative MOV form")
            if symbol_index >= len(symbols):
                errors.append(f"{relocation_section.name}: invalid symbol index")
                continue
            if symbol_index == 0:
                continue
            symbol = symbols[symbol_index]
            if symbol.symbol_type not in SUPPORTED_RELOCATION_SYMBOL_TYPES:
                errors.append(
                    f"{relocation_section.name}: relocation references "
                    f"unsupported ELF symbol type {symbol.symbol_type} "
                    f"for {symbol.name or '<anonymous>'}")
                continue
            if symbol.section_index != SHN_UNDEF:
                continue
            if symbol.visibility != 0:
                errors.append(
                    f"undefined symbol {symbol.name} has non-default visibility")
                continue
            if symbol.binding not in (STB_GLOBAL, STB_WEAK):
                errors.append(f"undefined symbol {symbol.name} has unsupported binding")
                continue
            if symbol.symbol_type not in (STT_NOTYPE, STT_FUNC, STT_OBJECT):
                errors.append(f"undefined symbol {symbol.name} has unsupported type")
                continue
            if not symbol.name or len(symbol.name) >= 256:
                errors.append(f"undefined symbol name exceeds loader limit")
                continue
            item = imports.setdefault(symbol.name, {
                "type": symbol.symbol_type,
                "binding": symbol.binding,
                "relocations": set(),
                "targets": set(),
                "sites": [],
            })
            item["relocations"].add(relocation_name)
            item["targets"].add((target.index, relocation_type))
            item["sites"].append((target.index, relocation_type,
                                  relocation_offset, addend))
    if relocation_total > MAX_RELOCATIONS:
        errors.append(f"RELA count exceeds loader limit ({MAX_RELOCATIONS})")
    return imports, errors, relocation_counts


def find_entries(sections: list[Section],
                 symbol_tables: dict[int, list[Symbol]]) -> tuple[dict[str, str], list[str]]:
    entries: dict[str, str] = {}
    errors: list[str] = []
    module_descriptor_found = False
    for symbols in symbol_tables.values():
        for symbol in symbols:
            if symbol.name == "__this_module":
                if (symbol.symbol_type != STT_OBJECT or
                        symbol.section_index == SHN_UNDEF or
                        symbol.section_index >= len(sections)):
                    errors.append("__this_module is not a defined module descriptor")
                    continue
                descriptor = sections[symbol.section_index]
                if (not descriptor.flags & SHF_ALLOC or
                        not descriptor.flags & 0x1 or
                        descriptor.flags & SHF_EXECINSTR or
                        symbol.value >= descriptor.size or symbol.size == 0):
                    errors.append("__this_module is outside writable module data")
                    continue
                module_descriptor_found = True
                continue
            if symbol.name not in ("init_module", "cleanup_module"):
                continue
            if (symbol.section_index == SHN_UNDEF or
                    symbol.section_index >= len(sections) or
                    symbol.symbol_type != STT_FUNC):
                errors.append(f"{symbol.name} is not a defined function")
                continue
            section = sections[symbol.section_index]
            if (not section.flags & SHF_ALLOC or
                    not section.flags & SHF_EXECINSTR or
                    symbol.value >= section.size):
                errors.append(f"{symbol.name} is outside executable module code")
                continue
            location = f"{section.name}+0x{symbol.value:x}"
            if symbol.name in entries and entries[symbol.name] != location:
                errors.append(f"multiple distinct {symbol.name} definitions")
            entries[symbol.name] = location
    if "init_module" not in entries and not module_descriptor_found:
        errors.append(
            "module has neither an init_module function nor a valid __this_module descriptor")
    return entries, errors


def read_shim_candidates(paths: list[Path], builtin_path: Path
                         ) -> tuple[set[str], set[str]]:
    unconditional: set[str] = set()
    conditional: set[str] = set()
    for path in paths:
        depth = 0
        for line in path.read_text(encoding="utf-8").splitlines():
            stripped = line.lstrip()
            if re.match(r"#\s*(if|ifdef|ifndef)\b", stripped):
                depth += 1
            found = set(SHIM_EXPORT_RE.findall(line))
            if path != builtin_path:
                found.update(EXTRA_EXPORT_RE.findall(line))
            if depth:
                conditional.update(found)
            else:
                unconditional.update(found)
            if re.match(r"#\s*endif\b", stripped):
                depth = max(depth - 1, 0)
    conditional.difference_update(unconditional)
    return unconditional, conditional


def align_layout(cursor: int, alignment: int) -> int:
    if alignment > 0xFFFFFFFF:
        raise ModuleError("allocated section alignment exceeds loader limit")
    if alignment <= 1:
        return cursor
    return (cursor + alignment - 1) & ~(alignment - 1)


KERNEL_DATA_SLOT_SIZES = {
    "page_offset_base": 8,
    "vmemmap_base": 8,
    "_ctype": 256,
    "__cpu_online_mask": 8192 // 8,
    "nr_cpu_ids": 4,
}


def estimate_image_lower_bound(
        sections: list[Section], imports: dict[str, dict[str, object]],
        relocation_counts: dict[str, int], kernel_percpu_size: int,
        shim_names: set[str]) -> tuple[int, int]:
    """Return loader code/data sizes before hostcall thunk bytes are appended."""
    code_size = 0
    for section in sections:
        if section.flags & SHF_ALLOC and section.flags & SHF_EXECINSTR:
            code_size = align_layout(code_size, section.alignment) + section.size

    percpu_section = next(
        (section for section in sections
         if section.name == ".data..percpu" and section.flags & SHF_ALLOC),
        None)
    data_size = 0
    for readonly_pass in (True, False):
        for section in sections:
            if (not section.flags & SHF_ALLOC or
                    section.flags & SHF_EXECINSTR or
                    section is percpu_section):
                continue
            relro = (section.name == ".data.rel.ro" or
                     section.name.startswith(".data.rel.ro."))
            is_readonly = not (section.flags & 0x1) or relro
            if is_readonly != readonly_pass:
                continue
            absolute = align_layout(code_size + data_size, section.alignment)
            data_size = absolute - code_size + section.size
        if readonly_pass:
            got_count = sum(relocation_counts.get(RELOCATION_NAMES[kind], 0)
                            for kind in GOT_RELOCATIONS)
            if got_count:
                data_size = align_layout(data_size, 8) + got_count * 8
            kernel_data_slots = {
                name for name, item in imports.items()
                if name in KERNEL_DATA_SLOT_SIZES and
                int(item["type"]) in (STT_OBJECT, STT_NOTYPE) and
                (int(item["type"]) == STT_OBJECT or name not in shim_names)
            }
            for name in sorted(kernel_data_slots):
                data_size = align_layout(data_size, 8) + KERNEL_DATA_SLOT_SIZES[name]

    if percpu_section is not None or kernel_percpu_size:
        module_alignment = (min(percpu_section.alignment, 4096)
                            if percpu_section is not None else 1)
        percpu_offset = align_layout(data_size, module_alignment)
        section_size = percpu_section.size if percpu_section is not None else 0
        module_percpu_offset = align_layout(
            percpu_offset + kernel_percpu_size, module_alignment)
        data_size = module_percpu_offset + section_size
    # The loader always reserves all 16 guest-only indirect-jump stubs
    # (eight two-byte rax..rdi stubs and eight three-byte r8..r15 stubs)
    # after hostcall thunks. They remain part of the lower bound even when
    # this module does not import them.
    code_size += 40
    if GUEST_RET_THUNK in imports or GUEST_FENTRY in imports:
        code_size += 1  # Dedicated one-byte guest RET intrinsic.
    return code_size, data_size


GROUP_SCHEMA = "os-linux-module-group-v1"
MAX_GROUP_MODULES = 4
MAX_GROUP_EXPORTS = 64
MAX_GROUP_SHARED_DATA_BYTES = 16 * 1024 * 1024
MAX_GROUP_SHARED_DATA_ALIGNMENT = 4096
GROUP_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,62}$")
GROUP_CRC_RE = re.compile(r"^0[xX][0-9A-Fa-f]{1,8}$")


def read_group_uint(value: object, label: str, maximum: int) -> int:
    if isinstance(value, str):
        try:
            value = int(value, 0)
        except ValueError as error:
            raise ModuleError(f"{label} is not an integer") from error
    if (isinstance(value, bool) or not isinstance(value, int) or
            not 0 <= value <= maximum):
        raise ModuleError(f"{label} must be in 0..{maximum}")
    return value


def read_group_profile(path: Path, module_index: int
                       ) -> tuple[dict[str, dict[str, object]], int]:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ModuleError(f"cannot read group profile {path}: {error}") from error
    if (not isinstance(document, dict) or document.get("schema") != GROUP_SCHEMA or
            set(document) != {"schema", "group_id", "modules", "exports"}):
        raise ModuleError("group profile must use the os-linux-module-group-v1 schema")
    modules = document["modules"]
    exports = document["exports"]
    if not isinstance(modules, list) or not 1 <= len(modules) <= MAX_GROUP_MODULES:
        raise ModuleError(f"group profile modules must contain 1..{MAX_GROUP_MODULES} entries")
    if not isinstance(exports, list) or len(exports) > MAX_GROUP_EXPORTS:
        raise ModuleError(
            f"group profile exports must contain at most {MAX_GROUP_EXPORTS} entries")
    if not isinstance(module_index, int) or not 0 <= module_index < len(modules):
        raise ModuleError("--module-index is outside the group profile")
    result: dict[str, dict[str, object]] = {}
    shared_ranges: list[tuple[int, int, str]] = []
    for index, entry in enumerate(exports):
        base_keys = {"name", "provider", "crc", "gpl_only", "namespace"}
        object_keys = base_keys | {
            "type", "size", "shared_data_offset", "shared_data_alignment",
            "permissions",
        }
        if not isinstance(entry, dict):
            raise ModuleError(f"group export {index} must be an object")
        if set(entry) == base_keys or (
                set(entry) == base_keys | {"type"} and
                entry.get("type") == "function"):
            export_type = "function"
        elif set(entry) == object_keys and entry.get("type") == "object":
            export_type = "object"
        else:
            raise ModuleError(
                f"group export {index} must be a legacy function record or "
                "an object record with type, size, shared_data_offset, "
                "shared_data_alignment, and permissions")
        name = entry["name"]
        if not isinstance(name, str) or not GROUP_NAME_RE.fullmatch(name):
            raise ModuleError(f"group export {index} has an invalid name")
        if name in result:
            raise ModuleError(f"duplicate group export {name!r}")
        provider = entry["provider"]
        if isinstance(provider, str):
            try:
                provider = int(provider, 0)
            except ValueError as error:
                raise ModuleError(
                    f"group export {name!r} provider is not an integer") from error
        if (isinstance(provider, bool) or not isinstance(provider, int) or
                not 0 <= provider < len(modules)):
            raise ModuleError(f"group export {name!r} provider is invalid")
        crc = entry["crc"]
        if isinstance(crc, str):
            if not GROUP_CRC_RE.fullmatch(crc):
                raise ModuleError(f"group export {name!r} crc is malformed")
            crc = int(crc, 16)
        if (isinstance(crc, bool) or not isinstance(crc, int) or
                not 0 <= crc <= 0xFFFFFFFF):
            raise ModuleError(f"group export {name!r} crc is invalid")
        if not isinstance(entry["gpl_only"], bool):
            raise ModuleError(f"group export {name!r} gpl_only is invalid")
        namespace = entry["namespace"]
        if (not isinstance(namespace, str) or len(namespace) > 63 or
                any(not 0x21 <= ord(character) <= 0x7E
                    for character in namespace) or
                namespace.startswith("module:")):
            raise ModuleError(f"group export {name!r} namespace is invalid")
        if export_type == "function":
            symbol_type = STT_FUNC
            symbol_size = 0
            shared_data_offset = 0
            shared_data_alignment = 0
            shared_data_permissions = 0
        else:
            symbol_type = STT_OBJECT
            symbol_size = read_group_uint(
                entry["size"], f"group object export {name!r} size",
                MAX_GROUP_SHARED_DATA_BYTES)
            shared_data_offset = read_group_uint(
                entry["shared_data_offset"],
                f"group object export {name!r} shared_data_offset",
                MAX_GROUP_SHARED_DATA_BYTES)
            shared_data_alignment = read_group_uint(
                entry["shared_data_alignment"],
                f"group object export {name!r} shared_data_alignment",
                MAX_GROUP_SHARED_DATA_ALIGNMENT)
            permissions = entry["permissions"]
            if permissions not in ("ro", "rw"):
                raise ModuleError(
                    f"group object export {name!r} permissions must be 'ro' or 'rw'")
            if (symbol_size == 0 or shared_data_alignment == 0 or
                    shared_data_alignment & (shared_data_alignment - 1)):
                raise ModuleError(
                    f"group object export {name!r} requires positive size and "
                    "a power-of-two alignment in 1..4096")
            if shared_data_offset % shared_data_alignment:
                raise ModuleError(
                    f"group object export {name!r} shared_data_offset is not aligned")
            if shared_data_offset > MAX_GROUP_SHARED_DATA_BYTES - symbol_size:
                raise ModuleError(
                    f"group object export {name!r} exceeds the 16 MiB shared-data limit")
            shared_data_permissions = 1 if permissions == "ro" else 3
            shared_ranges.append((shared_data_offset,
                                  shared_data_offset + symbol_size, name))
        result[name] = {
            "provider": provider,
            "crc": crc,
            "gpl_only": entry["gpl_only"],
            "namespace": namespace,
            "type": export_type,
            "symbol_type": symbol_type,
            "symbol_size": symbol_size,
            "shared_data_offset": shared_data_offset,
            "shared_data_alignment": shared_data_alignment,
            "shared_data_permissions": shared_data_permissions,
        }
    shared_ranges.sort()
    for previous, current in zip(shared_ranges, shared_ranges[1:]):
        if previous[1] > current[0]:
            raise ModuleError(
                f"group object exports {previous[2]!r} and {current[2]!r} "
                "overlap in shared-data layout")
    return result, len(modules)


def validate_group_provider_exports(
        group_exports: dict[str, dict[str, object]], module_index: int,
        sections: list[Section],
        symbol_tables: dict[int, list[Symbol]]) -> None:
    """Check exports provided by the module currently being audited."""
    for name, row in group_exports.items():
        if int(row["provider"]) != module_index:
            continue
        expected_type = int(row["symbol_type"])
        matches: list[tuple[Symbol, Section]] = []
        for symbols in symbol_tables.values():
            for symbol in symbols:
                if (symbol.name != name or symbol.binding not in
                        (STB_GLOBAL, STB_WEAK) or
                        symbol.symbol_type != expected_type or
                        symbol.section_index == SHN_UNDEF or
                        symbol.section_index >= len(sections)):
                    continue
                matches.append((symbol, sections[symbol.section_index]))
        if len(matches) != 1:
            raise ModuleError(
                f"group export {name!r} must name exactly one defined global "
                f"symbol of the declared ELF type in this provider module")
        symbol, section = matches[0]
        if expected_type == STT_FUNC:
            if (not section.flags & SHF_ALLOC or
                    not section.flags & SHF_EXECINSTR or
                    symbol.value >= section.size):
                raise ModuleError(
                    f"group function export {name!r} is not in allocated executable code")
            continue
        symbol_size = int(row["symbol_size"])
        alignment = int(row["shared_data_alignment"])
        if (symbol.size != symbol_size or symbol.size == 0 or
                not section.flags & SHF_ALLOC or
                section.flags & SHF_EXECINSTR or
                section.section_type not in (SHT_PROGBITS, SHT_NOBITS) or
                max(1, section.alignment) < alignment or
                max(1, section.alignment) % alignment != 0 or
                symbol.value % alignment != 0 or
                symbol.value > section.size or
                symbol_size > section.size - symbol.value):
            raise ModuleError(
                f"group object export {name!r} does not match its allocated, "
                "non-executable provider symbol layout or alignment")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Report static Linux .ko load blockers for this OS runner")
    parser.add_argument("module", type=Path)
    parser.add_argument("--module-symvers", required=True, type=Path,
                        help="Module.symvers from the exact target Linux kernel")
    parser.add_argument("--allowlist", required=True, type=Path,
                        help="same exported-symbol allowlist used by the packager")
    parser.add_argument("--vermagic", required=True,
                        help="exact vermagic configured for the driver profile")
    parser.add_argument("--kernel-config", type=Path,
                        help="exact target kernel .config for specialized profile checks")
    parser.add_argument("--fentry-no-consumer", action="store_true",
                        help=("opt in to the guest RET __fentry__ intrinsic "
                              "only when this OS profile provides no ftrace "
                              "consumer; requires the exact target .config"))
    parser.add_argument("--module-image-max", type=lambda value: int(value, 0),
                        default=64 * 1024,
                        help="same combined loader image limit as the packager")
    parser.add_argument("--extra-shim-source", action="append", type=Path,
                        help="additional shim C source to scan (may be repeated)")
    parser.add_argument("--percpu-allowlist", type=Path,
                        help="target kernel per-CPU symbols used by this profile")
    parser.add_argument("--system-map", type=Path,
                        help="exact target kernel System.map (required with per-CPU allowlist)")
    parser.add_argument("--group-profile", type=Path,
                        help=("offline audit only: os-linux-module-group-v1 "
                              "profile; group packaging/loading is disabled"))
    parser.add_argument("--module-index", type=lambda value: int(value, 0),
                        help="zero-based index of this module in --group-profile")
    args = parser.parse_args()

    try:
        if args.fentry_no_consumer:
            if args.kernel_config is None:
                raise ModuleError("--fentry-no-consumer requires --kernel-config")
            validate_fentry_no_consumer_config(
                args.kernel_config.resolve(strict=True))
        module_path = args.module.resolve(strict=True)
        symvers_path = args.module_symvers.resolve(strict=True)
        allowlist_path = args.allowlist.resolve(strict=True)
        module_data = module_path.read_bytes()
        sections, symbol_tables = parse_elf(module_data)
        module_info = parse_module_info(module_data, sections)
        versions, version_errors = parse_versions(module_data, sections)
        imports, relocation_errors, relocation_counts = extract_imports(
            module_data, sections, symbol_tables)
        entries, entry_errors = find_entries(sections, symbol_tables)

        selected = read_allowlist(allowlist_path)
        profile_rows, symvers_digest = parse_symvers(symvers_path, selected)
        percpu_names: set[str] = set()
        kernel_percpu_size = 0
        system_map_digest: str | None = None
        if args.system_map and not args.percpu_allowlist:
            raise ModuleError("--system-map requires --percpu-allowlist")
        if args.percpu_allowlist:
            if not args.system_map:
                raise ModuleError("--percpu-allowlist requires --system-map")
            percpu_path = args.percpu_allowlist.resolve(strict=True)
            for line in percpu_path.read_text(encoding="utf-8").splitlines():
                name = line.strip()
                if name and not name.startswith("#"):
                    percpu_names.add(name)
            if not percpu_names:
                raise ModuleError("--percpu-allowlist contains no symbols")
            system_map_path = args.system_map.resolve(strict=True)
            profile_rows, kernel_percpu_size, system_map_digest = parse_system_map(
                system_map_path, profile_rows, percpu_names)
        if (args.module_image_max < 64 * 1024 or
                args.module_image_max > 32 * 1024 * 1024 or
                args.module_image_max % 4096):
            raise ModuleError(
                "--module-image-max must be page-aligned and between 64 KiB and 32 MiB")
        profile = {
            name: {"crc": crc, "gpl_only": bool(flags), "namespace": namespace,
                   "percpu_offset": percpu_offset}
            for name, crc, flags, namespace, percpu_offset in profile_rows
        }
        group_exports: dict[str, dict[str, object]] = {}
        group_module_count = 0
        if (args.group_profile is None) != (args.module_index is None):
            raise ModuleError(
                "--group-profile and --module-index must be used together")
        if args.group_profile is not None:
            group_exports, group_module_count = read_group_profile(
                args.group_profile.resolve(strict=True), args.module_index)
            validate_group_provider_exports(
                group_exports, args.module_index, sections, symbol_tables)
        builtin_shim_path = (Path(__file__).resolve().parent.parent /
                             "kernel/user/driver_compat_linux_shims.c")
        shim_paths = [builtin_shim_path]
        shim_paths.extend(path.resolve(strict=True)
                          for path in args.extra_shim_source or [])
        unconditional_shims, conditional_shims = read_shim_candidates(
            shim_paths, builtin_shim_path)
        shim_names = unconditional_shims | conditional_shims

        blockers = list(version_errors) + list(relocation_errors) + list(entry_errors)
        expected = args.vermagic
        vermagic_values = module_info.get("vermagic", [])
        license_values = module_info.get("license", [])
        if len(vermagic_values) != 1:
            blockers.append(".modinfo must contain exactly one vermagic field")
        elif vermagic_values[0] != expected:
            blockers.append(
                f"vermagic mismatch: module={vermagic_values[0]!r}, profile={expected!r}")
        if not license_values:
            blockers.append(".modinfo license field is missing")
        elif any(not value for value in license_values):
            blockers.append(".modinfo contains an empty license field")
        if any(any(ord(char) < 0x20 or ord(char) > 0x7E for char in value)
               for value in license_values):
            blockers.append(".modinfo license field contains a non-printable byte")
        namespaces = module_info.get("import_ns", [])
        if len(set(namespaces)) != len(namespaces):
            blockers.append(".modinfo contains duplicate import_ns fields")
        if len(namespaces) > 64:
            blockers.append(".modinfo import_ns count exceeds loader limit (64)")
        if any(not namespace or namespace.startswith("module:") or
               len(namespace) >= 128 or
               any(ord(char) < 0x21 or ord(char) > 0x7E for char in namespace)
               for namespace in namespaces):
            blockers.append(".modinfo contains an invalid import_ns field")

        try:
            expected_vermagic_bytes = expected.encode("ascii")
        except UnicodeEncodeError:
            expected_vermagic_bytes = b""
        if not expected_vermagic_bytes or len(expected_vermagic_bytes) >= 256:
            blockers.append("profile vermagic must be 1..255 ASCII bytes")
        requires_versions = "modversions" in expected.split(" ")
        if requires_versions and "module_layout" not in versions:
            blockers.append("modversions profile requires a module_layout CRC record")
        if not requires_versions and versions:
            blockers.append("module has version records but profile vermagic omits modversions")
        module_layout = profile.get("module_layout")
        if requires_versions and module_layout is None:
            blockers.append("module_layout is absent from the selected Module.symvers profile")
        elif (requires_versions and module_layout is not None and
              "module_layout" in versions and
              versions["module_layout"] != module_layout["crc"]):
            blockers.append(
                f"module_layout CRC mismatch module=0x{versions['module_layout']:08x}, "
                f"profile=0x{module_layout['crc']:08x}")

        gpl_compatible = bool(license_values) and all(
            value in GPL_LICENSES for value in license_values)
        percpu_profile_names = {
            name for name, row in profile.items()
            if row["percpu_offset"] != 0xFFFFFFFF
        }
        imported_rows: list[tuple[str, str, str]] = []
        resolution_review: list[str] = []
        for name, item in sorted(imports.items()):
            if (name.startswith("ftrace_") or name.startswith(
                    ("register_ftrace", "unregister_ftrace"))):
                blockers.append(
                    f"import {name}: ftrace consumer APIs are forbidden "
                    "in the no-consumer profile")
            if name in GUEST_INDIRECT_THUNKS:
                if int(item["type"]) not in (STT_NOTYPE, STT_FUNC):
                    blockers.append(
                        f"import {name}: guest indirect thunk has unsupported ELF type")
                unsupported_relocations = sorted(
                    set(item["relocations"]) - {
                        "R_X86_64_PC32", "R_X86_64_PLT32"})
                if unsupported_relocations or not item["relocations"]:
                    blockers.append(
                        f"import {name}: guest indirect thunk requires only "
                        "R_X86_64_PC32/R_X86_64_PLT32 relocations")
                thunk_profile = profile.get(name)
                if thunk_profile is None:
                    blockers.append(
                        f"import {name}: absent from the selected Module.symvers profile allowlist")
                    kernel_status = "not in selected Module.symvers profile"
                else:
                    kernel_status = "profile export present"
                if requires_versions:
                    module_crc = versions.get(name)
                    if module_crc is None:
                        blockers.append(f"import {name}: module has no CRC record")
                        kernel_status += "; CRC missing"
                    elif (thunk_profile is not None and
                          module_crc != int(thunk_profile["crc"])):
                        blockers.append(
                            f"import {name}: CRC mismatch module=0x{module_crc:08x}, "
                            f"profile=0x{int(thunk_profile['crc']):08x}")
                        kernel_status += "; CRC mismatch"
                    else:
                        kernel_status += f"; CRC 0x{module_crc:08x} matches"
                imported_rows.append((
                    name, kernel_status,
                    "profile-verified guest indirect jump; targets stay in "
                    "validated guest code"))
                continue
            if name in (GUEST_RET_THUNK, GUEST_FENTRY):
                if int(item["type"]) not in (STT_NOTYPE, STT_FUNC):
                    blockers.append(
                        f"import {name}: guest RET intrinsic has unsupported ELF type")
                if name == GUEST_FENTRY and not args.fentry_no_consumer:
                    blockers.append(
                        "import __fentry__: no-consumer profile was not "
                        "selected (--fentry-no-consumer with exact .config required)")
                thunk_profile = profile.get(name)
                if thunk_profile is None:
                    blockers.append(
                        f"import {name}: absent from the selected Module.symvers profile allowlist")
                    kernel_status = "not in selected Module.symvers profile"
                else:
                    kernel_status = "profile export present"
                if requires_versions:
                    module_crc = versions.get(name)
                    if module_crc is None:
                        blockers.append(
                            f"import {name}: module has no CRC record")
                        kernel_status += "; CRC missing"
                    elif (thunk_profile is not None and
                          module_crc != int(thunk_profile["crc"])):
                        blockers.append(
                            f"import {name}: CRC mismatch module=0x{module_crc:08x}, "
                            f"profile=0x{int(thunk_profile['crc']):08x}")
                        kernel_status += "; CRC mismatch"
                    else:
                        kernel_status += f"; CRC 0x{module_crc:08x} matches"
                imported_rows.append((
                    name, kernel_status,
                    ("profile-verified no-consumer ftrace hook mapped to guest RET"
                     if name == GUEST_FENTRY and args.fentry_no_consumer else
                     "requires explicit no-consumer profile; unresolved"
                     if name == GUEST_FENTRY else
                     "profile-verified compiler intrinsic mapped to guest RET")))
                continue
            row = profile.get(name)
            group_row = group_exports.get(name)
            group_resolved = False
            if group_row is not None and row is not None:
                blockers.append(
                    f"import {name}: resolves to both a kernel export and a "
                    "group export")
                kernel_status = "ambiguous kernel/group export"
            elif group_row is not None:
                provider = int(group_row["provider"])
                if provider >= args.module_index:
                    blockers.append(
                        f"import {name}: group provider {provider} is not "
                        f"loaded before module index {args.module_index}")
                    kernel_status = "group provider is not a dependency"
                else:
                    group_resolved = True
                    kernel_status = f"group export from module {provider}"
                if group_row["gpl_only"] and not gpl_compatible:
                    blockers.append(
                        f"import {name}: GPL-only group export with "
                        "incompatible module license")
                    kernel_status += "; GPL license mismatch"
                if (group_row["namespace"] and
                        group_row["namespace"] not in namespaces):
                    blockers.append(
                        f"import {name}: required group namespace "
                        f"{group_row['namespace']} is not imported")
                    kernel_status += (
                        f"; missing namespace {group_row['namespace']}")
            elif row is None:
                blockers.append(f"import {name}: absent from Module.symvers profile allowlist")
                kernel_status = "not in selected Module.symvers profile"
            else:
                kernel_status = "profile export present"
                if row["gpl_only"] and not gpl_compatible:
                    blockers.append(f"import {name}: GPL-only export with incompatible module license")
                    kernel_status += "; GPL license mismatch"
                if row["namespace"] and row["namespace"] not in namespaces:
                    blockers.append(f"import {name}: required namespace {row['namespace']} is not imported")
                    kernel_status += f"; missing namespace {row['namespace']}"
            if requires_versions:
                module_crc = versions.get(name)
                expected_crc = (int(group_row["crc"]) if group_row is not None
                                else row["crc"] if row is not None else None)
                if module_crc is None:
                    blockers.append(f"import {name}: module has no CRC record")
                    kernel_status += "; CRC missing"
                elif expected_crc is not None and module_crc != expected_crc:
                    blockers.append(
                        f"import {name}: CRC mismatch module=0x{module_crc:08x}, "
                        f"profile=0x{expected_crc:08x}")
                    kernel_status += "; CRC mismatch"
                elif expected_crc is not None:
                    kernel_status += f"; CRC 0x{module_crc:08x} matches"
            symbol_type = int(item["type"])
            if group_resolved:
                expected_group_type = int(group_row["symbol_type"])
                if (expected_group_type == STT_OBJECT and
                        symbol_type != STT_OBJECT):
                    blockers.append(
                        f"group object export {name}: consumer import is not STT_OBJECT")
                elif (expected_group_type == STT_FUNC and
                      symbol_type == STT_OBJECT):
                    blockers.append(
                        f"group function export {name}: consumer import is STT_OBJECT")
                resolution = (
                    f"group export from provider module "
                    f"{int(group_row['provider'])}")
            elif name in percpu_profile_names:
                if symbol_type == STT_FUNC:
                    blockers.append(
                        f"per-CPU import {name}: ELF symbol is incorrectly typed as a function")
                target_ok = all(
                    valid_percpu_relocation(module_data, sections[target_index], offset,
                                            relocation_type, addend, name,
                                            symbol_type)
                    for target_index, relocation_type, offset, addend
                    in item["sites"])
                if not target_ok:
                    blockers.append(
                        f"per-CPU import {name}: relocation does not match a supported executable GS form")
                resolution = "per-CPU profile entry present"
            elif name in unconditional_shims and symbol_type != STT_OBJECT:
                resolution = "unconditional shim source-text candidate"
                resolution_review.append(
                    f"{name}: confirm it is present in the exact compiled registry profile")
            elif name in conditional_shims and symbol_type != STT_OBJECT:
                resolution = "conditional shim candidate; exact profile macro state unknown"
                resolution_review.append(
                    f"{name}: conditional shim candidate; confirm its profile macro is enabled")
            elif name in KERNEL_DATA_SLOT_SIZES and symbol_type in (STT_OBJECT, STT_NOTYPE):
                resolution = "kernel-data special case (profile layout required)"
            else:
                resolution = "no visible built-in or supplied shim candidate"
                resolution_review.append(
                    f"{name}: no source-visible shim/per-CPU/kernel-data resolution candidate")
            relocation_text = ", ".join(sorted(item["relocations"]))
            imported_rows.append((name, kernel_status,
                                  f"{resolution}; relocations: {relocation_text}"))

        code_lower_bound, data_lower_bound = estimate_image_lower_bound(
            sections, imports, relocation_counts, kernel_percpu_size, shim_names)
        if code_lower_bound == 0:
            blockers.append("module has no allocated executable code")
        if (code_lower_bound > args.module_image_max or
                data_lower_bound > args.module_image_max or
                code_lower_bound + data_lower_bound > args.module_image_max):
            blockers.append(
                f"relocated image lower bound ({code_lower_bound + data_lower_bound} bytes) "
                f"exceeds --module-image-max ({args.module_image_max} bytes)")

        print(f"Module: {module_path}")
        print(f"Size: {len(module_data)} bytes; sections: {len(sections)}")
        print(f"Module.symvers SHA-256: {symvers_digest}")
        print("System.map SHA-256: " + (system_map_digest or "<not supplied>"))
        print(f"vermagic: {vermagic_values[0] if vermagic_values else '<missing>'}")
        print(f"license: {', '.join(license_values) if license_values else '<missing>'}")
        print("Entry points: " + (", ".join(
            f"{name}={location}" for name, location in sorted(entries.items())) or "<none>"))
        print("RELA counts: " + (", ".join(
            f"{name}={count}" for name, count in sorted(relocation_counts.items())) or "<none>"))
        print(f"Version records: {len(versions)}; active imported symbols: {len(imports)}")
        print("\nImports:")
        if not imported_rows:
            print("  <no undefined imports referenced by allocated relocations>")
        for name, kernel_status, resolution in imported_rows:
            print(f"  {name}: {kernel_status}; {resolution}")
        print(f"\nRelocated image limit: {args.module_image_max} bytes")
        lower_bound = code_lower_bound + data_lower_bound
        print("Code/data image lower bound before hostcall thunks: "
              f"{lower_bound} bytes (code={code_lower_bound}, data={data_lower_bound})")
        print("Hostcall thunk storage is profile-dependent; the loader can append "
              "up to 256 seven-byte thunks (1792 bytes).")
        print("Per-CPU symbols: " +
              (f"{len(percpu_names)} names checked against System.map; "
               f"kernel per-CPU size={kernel_percpu_size} bytes"
               if percpu_names else "none supplied"))
        print("\nResolution review:")
        if resolution_review:
            for item in dict.fromkeys(resolution_review):
                print(f"  - {item}")
        else:
            print("  none identified by the source-text scan")
        if blockers:
            print("\nPreflight status: STATIC BLOCKERS FOUND")
        elif resolution_review:
            print("\nPreflight status: MANUAL RESOLUTION REVIEW REQUIRED")
        else:
            print("\nPreflight status: NO STATIC BLOCKERS FOUND")
        print("\nStatic blockers:")
        if blockers:
            for blocker in dict.fromkeys(blockers):
                print(f"  - {blocker}")
        else:
            print("  none found by this static preflight")
        print("\nRegistry caveat: SHIM_EXPORT names are source-text candidates only; "
              "conditional profile flags and runtime resource/layout checks still apply.")
        print("This report does not execute or prove successful module initialization.")
        return 1 if blockers or resolution_review else 0
    except (OSError, UnicodeError, ModuleError, SymversError, struct.error) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
