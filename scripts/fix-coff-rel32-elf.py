#!/usr/bin/env python3
"""Translate BFD's COFF REL32 addends to ELF x86-64 PC32 semantics."""

import struct
import sys
from pathlib import Path


def fix(path: Path) -> int:
    data = bytearray(path.read_bytes())
    if data[:4] != b"\x7fELF" or data[4:6] != b"\x02\x01":
        raise SystemExit(f"not a little-endian ELF64 object: {path}")

    machine = struct.unpack_from("<H", data, 18)[0]
    if machine != 62:
        raise SystemExit(f"expected x86-64 ELF machine 62, got {machine}")

    shoff = struct.unpack_from("<Q", data, 40)[0]
    shentsize, shnum = struct.unpack_from("<HH", data, 58)
    if shentsize < 64 or shoff + shentsize * shnum > len(data):
        raise SystemExit(f"invalid ELF64 section table: {path}")
    changed = 0
    for index in range(shnum):
        header = shoff + index * shentsize
        sh_type = struct.unpack_from("<I", data, header + 4)[0]
        if sh_type != 4:  # SHT_RELA
            continue
        offset = struct.unpack_from("<Q", data, header + 24)[0]
        size = struct.unpack_from("<Q", data, header + 32)[0]
        target_index = struct.unpack_from("<I", data, header + 44)[0]
        entsize = struct.unpack_from("<Q", data, header + 56)[0]
        if entsize < 24 or offset + size > len(data):
            raise SystemExit(f"invalid ELF64 RELA section in {path}")
        target_header = shoff + target_index * shentsize
        target_offset = struct.unpack_from("<Q", data, target_header + 24)[0]
        target_size = struct.unpack_from("<Q", data, target_header + 32)[0]
        for rela in range(offset, offset + size, entsize):
            relocation_offset = struct.unpack_from("<Q", data, rela)[0]
            info = struct.unpack_from("<Q", data, rela + 8)[0]
            if info & 0xFFFFFFFF != 2:  # R_X86_64_PC32 from IMAGE_REL_AMD64_REL32
                continue
            if relocation_offset + 4 > target_size:
                raise SystemExit(f"PC32 relocation is outside its target section: {path}")
            # COFF AMD64 REL32 computes S + A - P - 4; ELF PC32 computes
            # S + A - P. The addend translation is therefore always A - 4.
            implicit_addend = struct.unpack_from(
                "<i", data, target_offset + relocation_offset
            )[0]
            struct.pack_into("<q", data, rela + 16, implicit_addend - 4)
            changed += 1

    if changed == 0:
        raise SystemExit(f"no x86-64 PC32 relocations to repair: {path}")
    path.write_bytes(data)
    return changed


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: fix-coff-rel32-elf.py ELF_OBJECT")
    count = fix(Path(sys.argv[1]))
    print(f"fixed {count} COFF REL32 -> ELF PC32 addends")
