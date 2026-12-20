#!/usr/bin/env python3
"""Rewrite host-text RPATH/RUNPATH entries in staged ELF64 binaries.

The KDE/Qt build stages are populated on a Windows host, so CMake records
Windows absolute search paths in DT_RPATH/DT_RUNPATH. Target libraries are
merged under /usr/lib. This script replaces those entries with target-valid
search paths while preserving relative segments such as $ORIGIN.

It only rewrites the existing dynamic string in place. A rewrite is refused if
the replacement would be longer than the existing string.
"""

from __future__ import annotations

import argparse
import re
import struct
import sys
from pathlib import Path

PT_LOAD = 1
PT_DYNAMIC = 2
DT_NULL = 0
DT_STRTAB = 5
DT_RPATH = 15
DT_RUNPATH = 29

HOST_SEGMENT_RE = re.compile(r"[A-Za-z]:[\\/]")
REQUIRED_TARGET_SEGMENTS = ("/lib", "/usr/lib")


def _u16(data: bytes, offset: int) -> int:
    return struct.unpack_from("<H", data, offset)[0]


def _u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def _u64(data: bytes, offset: int) -> int:
    return struct.unpack_from("<Q", data, offset)[0]


def _vaddr_to_file_offset(loads: list[tuple[int, int, int]], address: int):
    for virtual_address, file_offset, file_size in loads:
        if virtual_address <= address < virtual_address + file_size:
            return file_offset + (address - virtual_address)
    return None


def load_elf(path: Path):
    """Return (file bytes, [(tag, file offset, string bytes), ...]) or None.

    Returns None for files that are not ELF64 little-endian. Raises ValueError
    for ELF files whose dynamic metadata is malformed.
    """
    try:
        with path.open("rb") as stream:
            header = stream.read(6)
            if (len(header) < 6 or header[:4] != b"\x7fELF" or
                    header[4] != 2 or header[5] != 1):
                return None
            stream.seek(0)
            data = stream.read()
    except OSError:
        return None

    if len(data) < 64:
        raise ValueError("truncated ELF header")
    file_type = _u16(data, 16)
    if file_type not in (2, 3):
        return None
    program_offset = _u64(data, 32)
    program_entry_size = _u16(data, 54)
    program_count = _u16(data, 56)
    if program_count == 0:
        return None
    if program_entry_size < 56:
        raise ValueError("unsupported program-header size")
    if program_offset + program_entry_size * program_count > len(data):
        raise ValueError("program headers exceed file size")

    loads: list[tuple[int, int, int]] = []
    dynamic_offset = None
    dynamic_size = None
    for index in range(program_count):
        offset = program_offset + index * program_entry_size
        (p_type, _p_flags, p_offset, p_vaddr, _p_paddr, p_filesz,
         _p_memsz, _p_align) = struct.unpack_from(
             "<IIQQQQQQ", data, offset)
        if p_type == PT_LOAD:
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == PT_DYNAMIC:
            dynamic_offset = p_offset
            dynamic_size = p_filesz
    if dynamic_offset is None or dynamic_size is None:
        return None
    if dynamic_offset + dynamic_size > len(data):
        raise ValueError("dynamic segment exceeds file size")

    entries: list[tuple[int, int]] = []
    dynamic_end = dynamic_offset + dynamic_size - (dynamic_size % 16)
    for offset in range(dynamic_offset, dynamic_end, 16):
        d_tag, d_value = struct.unpack_from("<qQ", data, offset)
        if d_tag == DT_NULL:
            break
        entries.append((d_tag, d_value))

    string_table_address = None
    for tag, value in entries:
        if tag == DT_STRTAB:
            string_table_address = value
            break
    if string_table_address is None:
        return None
    string_table_offset = _vaddr_to_file_offset(loads, string_table_address)
    if string_table_offset is None:
        raise ValueError("DT_STRTAB is not covered by a load segment")

    strings: list[tuple[int, int, bytes]] = []
    for tag, value in entries:
        if tag not in (DT_RPATH, DT_RUNPATH):
            continue
        start = string_table_offset + value
        if start >= len(data):
            raise ValueError("dynamic string offset exceeds file size")
        end = data.find(b"\0", start)
        if end < 0:
            raise ValueError("unterminated dynamic string")
        strings.append((tag, start, data[start:end]))
    return data, strings


def split_search_path(text: str) -> list[str]:
    """Split an RPATH list while keeping Windows drive-letter colons intact."""
    segments: list[str] = []
    current: list[str] = []
    for index, character in enumerate(text):
        if character == ":" and not (
                len(current) == 1 and current[0].isalpha() and
                index + 1 < len(text) and text[index + 1] in "/\\"):
            segments.append("".join(current))
            current = []
        else:
            current.append(character)
    segments.append("".join(current))
    return segments


def is_host_segment(segment: str) -> bool:
    if not segment:
        return False
    if HOST_SEGMENT_RE.match(segment):
        return True
    return "\\" in segment and not segment.startswith("$ORIGIN")


def clean_search_path(old: bytes):
    """Return a target-valid replacement, or None when no host path exists."""
    segments = split_search_path(old.decode("utf-8", "surrogateescape"))
    if not any(is_host_segment(segment) for segment in segments):
        return None
    kept: list[str] = []
    for segment in segments:
        if is_host_segment(segment):
            continue
        if segment and segment not in kept:
            kept.append(segment)
    for required in REQUIRED_TARGET_SEGMENTS:
        if required not in kept:
            kept.append(required)
    return ":".join(kept).encode("utf-8", "surrogateescape")


def iter_elf_files(root: Path):
    if root.is_file():
        yield root
        return
    for path in sorted(root.rglob("*")):
        if path.is_file() and not path.is_symlink():
            yield path


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Rewrite host-text ELF64 RPATH/RUNPATH values.")
    parser.add_argument("roots", nargs="+", type=Path)
    parser.add_argument("--apply", action="store_true",
                        help="write changes; without it only report")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    scanned_elf = 0
    rpath_entries = 0
    tainted_files = 0
    tainted_strings = 0
    patched_files = 0
    patched_strings = 0
    would_files = 0
    would_strings = 0
    errors = 0
    examples = 0

    for root in args.roots:
        if not root.exists():
            print(f"ERROR missing root: {root}", file=sys.stderr)
            errors += 1
            continue
        for path in iter_elf_files(root):
            try:
                loaded = load_elf(path)
            except (OSError, ValueError, struct.error) as error:
                print(f"ERROR {path}: {error}", file=sys.stderr)
                errors += 1
                continue
            if loaded is None:
                continue
            scanned_elf += 1
            data, strings = loaded
            rpath_entries += len(strings)
            patches: dict[int, tuple[bytes, int, bytes]] = {}
            for _tag, start, old in strings:
                replacement = clean_search_path(old)
                if replacement is None or replacement == old:
                    continue
                if len(replacement) > len(old):
                    print(
                        f"ERROR {path}: replacement is longer than the "
                        f"existing RPATH ({len(replacement)} > {len(old)})",
                        file=sys.stderr)
                    errors += 1
                    continue
                previous = patches.get(start)
                if previous is not None and previous[0] != replacement:
                    print(f"ERROR {path}: conflicting rewrites at {start}",
                          file=sys.stderr)
                    errors += 1
                    continue
                patches[start] = (replacement, len(old), old)
            if not patches:
                continue

            tainted_files += 1
            tainted_strings += len(patches)
            if args.verbose and examples < 20:
                for start, (replacement, _length, old) in patches.items():
                    print(f"REWRITE {path}@{start}: "
                          f"{old.decode('utf-8', 'replace')} -> "
                          f"{replacement.decode('utf-8', 'replace')}")
                    examples += 1
            if not args.apply:
                would_files += 1
                would_strings += len(patches)
                continue

            try:
                with path.open("r+b") as stream:
                    for start, (replacement, old_length, _old) in patches.items():
                        payload = replacement + b"\0"
                        payload += b"\0" * (old_length - len(replacement))
                        stream.seek(start)
                        stream.write(payload)
                verified = load_elf(path)
                if verified is None:
                    raise ValueError("file is no longer ELF64 little-endian")
                remaining = [tag for tag, _start, old in verified[1]
                             if clean_search_path(old) is not None]
                if remaining:
                    raise ValueError(
                        f"host paths remain in dynamic tags {sorted(set(remaining))}")
            except (OSError, ValueError, struct.error) as error:
                print(f"ERROR {path}: rewrite failed: {error}",
                      file=sys.stderr)
                errors += 1
                continue
            patched_files += 1
            patched_strings += len(patches)

    print(f"scanned_elf={scanned_elf}")
    print(f"rpath_entries={rpath_entries}")
    print(f"host_tainted_files={tainted_files}")
    print(f"host_tainted_strings={tainted_strings}")
    if args.apply:
        print(f"patched_files={patched_files}")
        print(f"patched_strings={patched_strings}")
    else:
        print(f"would_patch_files={would_files}")
        print(f"would_patch_strings={would_strings}")
    print(f"errors={errors}")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
