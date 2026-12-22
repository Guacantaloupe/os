#!/usr/bin/env python3
"""Extract Linux x86-64 PCI and workqueue ABI layouts from vmlinux BTF."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct
import sys


BTF_MAGIC = 0xEB9F
BTF_HEADER_SIZE = 24
BTF_EXT_HEADER_SIZE = 32
BTF_KIND_INT = 1
BTF_KIND_PTR = 2
BTF_KIND_ARRAY = 3
BTF_KIND_STRUCT = 4
BTF_KIND_UNION = 5
BTF_KIND_ENUM = 6
BTF_KIND_FWD = 7
BTF_KIND_TYPEDEF = 8
BTF_KIND_VOLATILE = 9
BTF_KIND_CONST = 10
BTF_KIND_RESTRICT = 11
BTF_KIND_FUNC = 12
BTF_KIND_FUNC_PROTO = 13
BTF_KIND_VAR = 14
BTF_KIND_DATASEC = 15
BTF_KIND_FLOAT = 16
BTF_KIND_DECL_TAG = 17
BTF_KIND_TYPE_TAG = 18
BTF_KIND_ENUM64 = 19
BTF_KIND_LOC_PARAM = 20
BTF_KIND_LOC_PROTO = 21
BTF_KIND_LOCSEC = 22
MODIFIER_KINDS = {
    BTF_KIND_TYPEDEF, BTF_KIND_VOLATILE, BTF_KIND_CONST,
    BTF_KIND_RESTRICT, BTF_KIND_TYPE_TAG,
}
INTEGER_KINDS = {BTF_KIND_INT, BTF_KIND_ENUM, BTF_KIND_ENUM64}
PCI_LAYOUT_SCHEMA = "os-linux-pci-layout-v1"
MAX_STRUCT_SIZE = 4096


class BtfError(Exception):
    """Invalid, ambiguous, or unsupported BTF input."""


@dataclass(frozen=True)
class BtfMember:
    name: str
    type_id: int
    bit_offset: int
    bitfield_size: int


@dataclass(frozen=True)
class BtfType:
    type_id: int
    name: str
    kind: int
    vlen: int
    kind_flag: bool
    size_or_type: int
    members: tuple[BtfMember, ...] = ()
    array_type: int = 0
    array_count: int = 0


def checked_slice(data: bytes, offset: int, size: int, what: str) -> bytes:
    if offset < 0 or size < 0 or offset > len(data) or size > len(data) - offset:
        raise BtfError(f"{what} exceeds the input file")
    return data[offset:offset + size]


def read_u16(data: bytes, offset: int, what: str) -> int:
    return struct.unpack("<H", checked_slice(data, offset, 2, what))[0]


def read_u32(data: bytes, offset: int, what: str) -> int:
    return struct.unpack("<I", checked_slice(data, offset, 4, what))[0]


def read_u64(data: bytes, offset: int, what: str) -> int:
    return struct.unpack("<Q", checked_slice(data, offset, 8, what))[0]


def elf_btf_section(data: bytes) -> bytes:
    if not data.startswith(b"\x7fELF"):
        return data
    if len(data) < 64 or data[4] != 2 or data[5] != 1 or data[6] != 1:
        raise BtfError("vmlinux must be a little-endian ELF64 image")
    machine = read_u16(data, 18, "ELF machine")
    if machine != 62:
        raise BtfError("vmlinux must target EM_X86_64 (machine 62)")
    section_offset = read_u64(data, 40, "ELF section table offset")
    section_entry_size = read_u16(data, 58, "ELF section entry size")
    section_count = read_u16(data, 60, "ELF section count")
    string_index = read_u16(data, 62, "ELF section string index")
    if section_entry_size < 64 or not section_count or \
            string_index >= section_count:
        raise BtfError("ELF section table uses unsupported extended indexes")
    checked_slice(data, section_offset, section_entry_size * section_count,
                  "ELF section table")

    def section_header(index: int) -> tuple[int, int, int, int, int]:
        base = section_offset + index * section_entry_size
        name_offset = read_u32(data, base, "ELF section name")
        section_type = read_u32(data, base + 4, "ELF section type")
        section_flags = read_u64(data, base + 8, "ELF section flags")
        file_offset = read_u64(data, base + 24, "ELF section offset")
        file_size = read_u64(data, base + 32, "ELF section size")
        return name_offset, section_type, section_flags, file_offset, file_size

    _, names_type, _, names_offset, names_size = section_header(string_index)
    if names_type != 3:  # SHT_STRTAB
        raise BtfError("ELF section-name table is not SHT_STRTAB")
    names = checked_slice(data, names_offset, names_size,
                          "ELF section name string table")
    matches: list[tuple[int, int]] = []
    for index in range(section_count):
        (name_offset, section_type, section_flags,
         file_offset, file_size) = section_header(index)
        if name_offset >= len(names):
            raise BtfError("ELF section name offset is invalid")
        end = names.find(b"\0", name_offset)
        if end < 0:
            raise BtfError("ELF section name is not terminated")
        if names[name_offset:end] == b".BTF":
            if section_type == 8:  # SHT_NOBITS cannot contain BTF bytes.
                raise BtfError("ELF .BTF section has no file contents")
            if section_type != 1 or section_flags & 0x800:
                raise BtfError("ELF .BTF must be uncompressed SHT_PROGBITS")
            checked_slice(data, file_offset, file_size, "ELF .BTF section")
            matches.append((file_offset, file_size))
    if len(matches) != 1:
        raise BtfError(f"expected exactly one ELF .BTF section, found {len(matches)}")
    offset, size = matches[0]
    return data[offset:offset + size]


class Btf:
    def __init__(self, raw: bytes, pointer_size: int = 8):
        self.raw = raw
        self.pointer_size = pointer_size
        self.types: list[BtfType | None] = [None]
        self.strings = b""
        self.layouts: list[tuple[int, int, int]] = []
        self._parse()

    def _parse(self) -> None:
        if len(self.raw) < BTF_HEADER_SIZE:
            raise BtfError("BTF blob is shorter than its header")
        magic = read_u16(self.raw, 0, "BTF magic")
        if magic != BTF_MAGIC:
            raise BtfError("BTF must be little-endian and use magic 0xeb9f")
        if self.raw[2] != 1:
            raise BtfError(f"unsupported BTF version {self.raw[2]}")
        if self.raw[3] != 0:
            raise BtfError("unsupported nonzero BTF header flags")
        header_size = read_u32(self.raw, 4, "BTF header length")
        if header_size < BTF_HEADER_SIZE or header_size > len(self.raw):
            raise BtfError("invalid BTF header length")
        if BTF_HEADER_SIZE < header_size < BTF_EXT_HEADER_SIZE:
            raise BtfError("truncated extended BTF header")
        if any(self.raw[BTF_EXT_HEADER_SIZE:header_size]):
            raise BtfError("unknown nonzero BTF header extension")

        type_offset = read_u32(self.raw, 8, "BTF type offset")
        type_length = read_u32(self.raw, 12, "BTF type length")
        string_offset = read_u32(self.raw, 16, "BTF string offset")
        string_length = read_u32(self.raw, 20, "BTF string length")
        layout_offset = layout_length = 0
        if header_size >= BTF_EXT_HEADER_SIZE:
            layout_offset = read_u32(self.raw, 24, "BTF layout offset")
            layout_length = read_u32(self.raw, 28, "BTF layout length")
        if type_offset & 3:
            raise BtfError("BTF type section is not 4-byte aligned")
        type_start = header_size + type_offset
        type_data = checked_slice(self.raw, type_start, type_length,
                                  "BTF type section")
        string_start = header_size + string_offset
        self.strings = checked_slice(self.raw, string_start, string_length,
                                     "BTF string section")
        if not self.strings or self.strings[0] or self.strings[-1]:
            raise BtfError("BTF string table must start and end with NUL")
        if layout_length:
            if layout_offset & 3 or layout_length % 4:
                raise BtfError("invalid BTF kind-layout section alignment")
            layout_start = header_size + layout_offset
            layout_data = checked_slice(self.raw, layout_start, layout_length,
                                        "BTF kind-layout section")
            if layout_start < type_start + type_length or \
                    layout_start + layout_length > string_start:
                raise BtfError("BTF kind-layout section overlaps another section")
            for offset in range(0, len(layout_data), 4):
                info_size, element_size, flags = struct.unpack_from(
                    "<BBH", layout_data, offset)
                if flags:
                    raise BtfError("unsupported nonzero BTF kind-layout flags")
                self.layouts.append((info_size, element_size, flags))
        if type_start + type_length > string_start:
            raise BtfError("BTF type section overlaps the string section")

        cursor = 0
        while cursor < len(type_data):
            if len(type_data) - cursor < 12:
                raise BtfError("truncated BTF type record")
            name_offset, info, size_or_type = struct.unpack_from(
                "<III", type_data, cursor)
            kind = (info >> 24) & 0x7F
            vlen = info & 0xFFFFFF
            kind_flag = bool(info >> 31)
            if not kind:
                raise BtfError("BTF type records cannot use the reserved void kind")
            name = self._string(name_offset)
            extra_start = cursor + 12
            extra_size = self._extra_size(kind, vlen)
            extra = checked_slice(type_data, extra_start, extra_size,
                                  f"BTF kind {kind} payload")
            members: list[BtfMember] = []
            array_type = array_count = 0
            if kind in (BTF_KIND_STRUCT, BTF_KIND_UNION):
                for member_index in range(vlen):
                    member_offset = member_index * 12
                    member_name, member_type, encoded_offset = struct.unpack_from(
                        "<III", extra, member_offset)
                    if kind_flag:
                        bitfield_size = encoded_offset >> 24
                        bit_offset = encoded_offset & 0xFFFFFF
                    else:
                        bitfield_size = 0
                        bit_offset = encoded_offset
                    members.append(BtfMember(
                        self._string(member_name), member_type,
                        bit_offset, bitfield_size))
            elif kind == BTF_KIND_ARRAY:
                array_type, _index_type, array_count = struct.unpack(
                    "<III", extra)
            self.types.append(BtfType(
                len(self.types), name, kind, vlen, kind_flag,
                size_or_type, tuple(members), array_type, array_count))
            cursor = extra_start + extra_size
        if cursor != len(type_data):
            raise BtfError("BTF type section did not end on a type boundary")

    def _extra_size(self, kind: int, vlen: int) -> int:
        fixed = {
            BTF_KIND_INT: 4,
            BTF_KIND_PTR: 0,
            BTF_KIND_ARRAY: 12,
            BTF_KIND_STRUCT: 12 * vlen,
            BTF_KIND_UNION: 12 * vlen,
            BTF_KIND_ENUM: 8 * vlen,
            BTF_KIND_FWD: 0,
            BTF_KIND_TYPEDEF: 0,
            BTF_KIND_VOLATILE: 0,
            BTF_KIND_CONST: 0,
            BTF_KIND_RESTRICT: 0,
            BTF_KIND_FUNC: 0,
            BTF_KIND_FUNC_PROTO: 8 * vlen,
            BTF_KIND_VAR: 4,
            BTF_KIND_DATASEC: 12 * vlen,
            BTF_KIND_FLOAT: 0,
            BTF_KIND_DECL_TAG: 4,
            BTF_KIND_TYPE_TAG: 0,
            BTF_KIND_ENUM64: 12 * vlen,
            BTF_KIND_LOC_PARAM: 4 + 4 * vlen,
            BTF_KIND_LOC_PROTO: 4 * vlen,
            BTF_KIND_LOCSEC: 12 * vlen,
        }
        if kind in fixed:
            return fixed[kind]
        if kind >= len(self.layouts):
            raise BtfError(f"unsupported BTF kind {kind} without layout metadata")
        info_size, element_size, _ = self.layouts[kind]
        if info_size % 4 or element_size % 4:
            raise BtfError(f"unsupported BTF kind {kind} layout sizes")
        return info_size + vlen * element_size

    def _string(self, offset: int) -> str:
        if offset >= len(self.strings):
            raise BtfError("BTF string offset is out of bounds")
        end = self.strings.find(b"\0", offset)
        if end < 0:
            raise BtfError("unterminated BTF string")
        try:
            return self.strings[offset:end].decode("ascii")
        except UnicodeDecodeError as error:
            raise BtfError("non-ASCII BTF type/member name") from error

    def type_by_id(self, type_id: int) -> BtfType:
        if type_id <= 0 or type_id >= len(self.types):
            raise BtfError(f"invalid BTF type ID {type_id}")
        result = self.types[type_id]
        if result is None:
            raise BtfError(f"missing BTF type ID {type_id}")
        return result

    def resolve(self, type_id: int) -> BtfType:
        visited: set[int] = set()
        current = type_id
        while True:
            if current in visited:
                raise BtfError("cycle in BTF typedef/modifier chain")
            visited.add(current)
            item = self.type_by_id(current)
            if item.kind not in MODIFIER_KINDS:
                return item
            current = item.size_or_type

    def type_size(self, type_id: int) -> int:
        item = self.resolve(type_id)
        if item.kind == BTF_KIND_PTR:
            return self.pointer_size
        if item.kind == BTF_KIND_ARRAY:
            if not item.array_count:
                raise BtfError("zero-length BTF array is not a usable PCI field")
            return item.array_count * self.type_size(item.array_type)
        if item.kind in (BTF_KIND_INT, BTF_KIND_STRUCT, BTF_KIND_UNION,
                         BTF_KIND_ENUM, BTF_KIND_FLOAT, BTF_KIND_ENUM64):
            if not item.size_or_type:
                # GCC may emit empty architecture-private structs (for
                # example dev_archdata) as zero-sized members in BTF. Their
                # size is valid when describing an enclosing struct layout;
                # Btf.struct() separately rejects zero-sized top-level
                # structs used as required ABI layouts.
                if item.kind in (BTF_KIND_STRUCT, BTF_KIND_UNION):
                    return 0
                raise BtfError(f"BTF type {item.name!r} has zero size")
            return item.size_or_type
        raise BtfError(f"cannot determine size for BTF kind {item.kind}")

    def type_shape(self, type_id: int) -> tuple[object, ...]:
        item = self.resolve(type_id)
        if item.kind == BTF_KIND_PTR:
            if not item.size_or_type:
                target_shape: tuple[object, ...] = (0, "void")
            else:
                target = self.resolve(item.size_or_type)
                target_shape = (target.kind, target.name, target.vlen)
            return (BTF_KIND_PTR, target_shape)
        if item.kind == BTF_KIND_ARRAY:
            return (BTF_KIND_ARRAY, item.array_count,
                    self.type_shape(item.array_type))
        if item.kind == BTF_KIND_FUNC_PROTO:
            return (item.kind, item.vlen, item.size_or_type)
        return (item.kind, item.name, self.type_size(type_id))

    def struct(self, name: str) -> BtfType:
        matches = [item for item in self.types[1:]
                   if item is not None and item.kind == BTF_KIND_STRUCT
                   and item.name == name]
        if not matches:
            raise BtfError(f"BTF has no complete struct {name}")
        first = matches[0]
        signature = (first.size_or_type, tuple(
            (member.name, member.bit_offset, member.bitfield_size,
             self.type_shape(member.type_id)) for member in first.members))
        for candidate in matches[1:]:
            candidate_signature = (candidate.size_or_type, tuple(
                (member.name, member.bit_offset, member.bitfield_size,
                 self.type_shape(member.type_id)) for member in candidate.members))
            if signature != candidate_signature:
                raise BtfError(f"BTF has conflicting definitions for struct {name}")
        if first.size_or_type < 1 or first.size_or_type > MAX_STRUCT_SIZE:
            raise BtfError(f"struct {name} size is outside 1..{MAX_STRUCT_SIZE}")
        return first

    def field(self, structure: BtfType, name: str,
              expected_size: int) -> tuple[int, BtfType]:
        matches = [member for member in structure.members if member.name == name]
        if len(matches) != 1:
            raise BtfError(f"struct {structure.name} must have one {name} field")
        member = matches[0]
        if member.bit_offset & 7 or member.bitfield_size:
            raise BtfError(f"struct {structure.name}.{name} is a bitfield or unaligned")
        byte_offset = member.bit_offset // 8
        actual_size = self.type_size(member.type_id)
        if actual_size != expected_size:
            raise BtfError(
                f"struct {structure.name}.{name} has size {actual_size}, "
                f"expected {expected_size}")
        if byte_offset > structure.size_or_type - actual_size:
            raise BtfError(f"struct {structure.name}.{name} exceeds its struct")
        return byte_offset, self.resolve(member.type_id)

    def integer_field(self, structure: BtfType, name: str,
                      expected_size: int) -> int:
        offset, item = self.field(structure, name, expected_size)
        if item.kind not in INTEGER_KINDS:
            raise BtfError(
                f"struct {structure.name}.{name} is not an integer field")
        return offset

    def pointer_field(self, structure: BtfType, name: str,
                      target_kind: int | None = None,
                      target_name: str | None = None) -> int:
        offset, item = self.field(structure, name, self.pointer_size)
        if item.kind != BTF_KIND_PTR:
            raise BtfError(f"struct {structure.name}.{name} is not a pointer")
        if target_kind is not None:
            target = self.resolve(item.size_or_type)
            if target.kind != target_kind or \
                    (target_name is not None and target.name != target_name):
                raise BtfError(
                    f"struct {structure.name}.{name} points to an unexpected type")
        return offset


def extract_layout(btf: Btf) -> dict[str, object]:
    id_struct = btf.struct("pci_device_id")
    driver_struct = btf.struct("pci_driver")
    pdev_struct = btf.struct("pci_dev")
    device_struct = btf.struct("device")
    device_driver_struct = btf.struct("device_driver")
    bus_type_struct = btf.struct("bus_type")
    class_struct = btf.struct("class")
    bus_struct = btf.struct("pci_bus")
    resource_struct = btf.struct("resource")
    kobject_struct = btf.struct("kobject")

    id_fields: dict[str, int] = {}
    for name in ("vendor", "device", "subvendor", "subdevice", "class",
                 "class_mask"):
        id_fields[name] = btf.integer_field(id_struct, name, 4)
    id_fields["driver_data"] = btf.integer_field(
        id_struct, "driver_data", 8)
    override = [member for member in id_struct.members
                if member.name == "override_only"]
    if len(override) > 1:
        raise BtfError("struct pci_device_id has duplicate override_only fields")
    id_fields["override_only"] = (
        btf.integer_field(id_struct, "override_only", 4)
        if override else 0xFFFFFFFF)

    driver_fields = {
        name: btf.pointer_field(driver_struct, name)
        for name in ("name", "id_table", "probe", "remove")
    }
    btf.pointer_field(driver_struct, "id_table", BTF_KIND_STRUCT,
                      "pci_device_id")
    for callback in ("probe", "remove"):
        btf.pointer_field(driver_struct, callback, BTF_KIND_FUNC_PROTO)

    dev_offset, embedded_device = btf.field(
        pdev_struct, "dev", device_struct.size_or_type)
    if embedded_device.kind != BTF_KIND_STRUCT or \
            embedded_device.name != "device":
        raise BtfError("pci_dev.dev is not the embedded struct device")
    pdev_fields: dict[str, int] = {"dev": dev_offset}
    pdev_fields["bus"] = btf.pointer_field(
        pdev_struct, "bus", BTF_KIND_STRUCT, "pci_bus")
    for name, width in (
        ("devfn", 4), ("vendor", 2), ("device", 2),
        ("subsystem_vendor", 2), ("subsystem_device", 2),
        ("class", 4), ("revision", 1), ("irq", 4),
    ):
        pdev_fields[name] = btf.integer_field(pdev_struct, name, width)
    resource_members = [member for member in pdev_struct.members
                        if member.name == "resource"]
    if len(resource_members) != 1:
        raise BtfError("struct pci_dev must have one resource field")
    resource_field_size = btf.type_size(resource_members[0].type_id)
    resource_offset, resource_array = btf.field(
        pdev_struct, "resource", resource_field_size)
    if resource_array.kind != BTF_KIND_ARRAY or resource_array.array_count < 6:
        raise BtfError("pci_dev.resource is not an array of at least six resources")
    array_element = btf.resolve(resource_array.array_type)
    if array_element.kind != BTF_KIND_STRUCT or array_element.name != "resource" or \
            btf.type_size(resource_array.array_type) != resource_struct.size_or_type:
        raise BtfError("pci_dev.resource does not contain struct resource entries")
    pdev_fields["resource"] = resource_offset

    btf.pointer_field(device_struct, "driver_data")
    kobj_offset, embedded_kobject = btf.field(
        device_struct, "kobj", kobject_struct.size_or_type)
    if embedded_kobject.kind != BTF_KIND_STRUCT or \
            embedded_kobject.name != "kobject":
        raise BtfError("device.kobj is not the embedded struct kobject")
    device_fields = {name: btf.pointer_field(device_struct, name)
                     for name in ("parent", "bus", "driver", "driver_data",
                                  "class", "init_name")}
    device_fields["kobj"] = kobj_offset
    kobject_fields = {"name": btf.pointer_field(kobject_struct, "name")}
    device_driver_fields = {
        "name": btf.pointer_field(device_driver_struct, "name"),
        "bus": btf.pointer_field(device_driver_struct, "bus"),
    }
    bus_type_fields = {"name": btf.pointer_field(bus_type_struct, "name")}
    class_fields = {"name": btf.pointer_field(class_struct, "name")}
    bus_fields = {"number": btf.integer_field(bus_struct, "number", 1)}
    resource_fields = {
        name: btf.integer_field(resource_struct, name, 8)
        for name in ("start", "end", "flags")
    }

    structs: dict[str, object] = {
        "pci_device_id": {"size": id_struct.size_or_type, "fields": id_fields},
        "pci_driver": {"size": driver_struct.size_or_type,
                       "fields": driver_fields},
        "pci_dev": {"size": pdev_struct.size_or_type,
                    "fields": pdev_fields},
        "device": {"size": device_struct.size_or_type,
                   "fields": device_fields},
        "device_driver": {"size": device_driver_struct.size_or_type,
                          "fields": device_driver_fields},
        "bus_type": {"size": bus_type_struct.size_or_type,
                     "fields": bus_type_fields},
        "class": {"size": class_struct.size_or_type,
                  "fields": class_fields},
        "pci_bus": {"size": bus_struct.size_or_type, "fields": bus_fields},
        "resource": {"size": resource_struct.size_or_type,
                     "fields": resource_fields},
        "kobject": {"size": kobject_struct.size_or_type,
                    "fields": kobject_fields},
    }
    return structs


def extract_work_struct_layout(btf: Btf) -> dict[str, int]:
    """Extract scalar work state and callback fields for the runner."""
    work_struct = btf.struct("work_struct")
    data_offset, data_type = btf.field(
        work_struct, "data", btf.pointer_size)
    if data_offset & (btf.pointer_size - 1):
        raise BtfError("struct work_struct.data is not pointer-aligned")

    def atomic_storage_is_scalar(type_id: int,
                                 visited: set[int] | None = None) -> bool:
        if visited is None:
            visited = set()
        if type_id in visited:
            return False
        visited.add(type_id)
        item = btf.resolve(type_id)
        if item.kind in INTEGER_KINDS:
            return btf.type_size(type_id) == btf.pointer_size
        if item.kind != BTF_KIND_STRUCT or \
                item.size_or_type != btf.pointer_size or len(item.members) != 1:
            return False
        member = item.members[0]
        return (member.bit_offset == 0 and not member.bitfield_size and
                btf.type_size(member.type_id) == btf.pointer_size and
                atomic_storage_is_scalar(member.type_id, visited))

    if not atomic_storage_is_scalar(data_type.type_id):
        raise BtfError(
            "struct work_struct.data is not a pointer-sized atomic scalar")
    func_offset = btf.pointer_field(
        work_struct, "func", BTF_KIND_FUNC_PROTO)
    if func_offset > work_struct.size_or_type - btf.pointer_size:
        raise BtfError("struct work_struct.func exceeds its struct")
    if data_offset > work_struct.size_or_type - btf.pointer_size:
        raise BtfError("struct work_struct.data exceeds its struct")
    if not (data_offset + btf.pointer_size <= func_offset or
            func_offset + btf.pointer_size <= data_offset):
        raise BtfError("struct work_struct.data overlaps func")
    return {"size": work_struct.size_or_type, "data_offset": data_offset,
            "func_offset": func_offset}


def extract_timer_layout(btf: Btf) -> tuple[dict[str, int], dict[str, int], dict[str, int]]:
    """Read the timer and delayed-work ABI from the target kernel BTF."""
    timer = btf.struct("timer_list")
    work = btf.struct("delayed_work")
    node = btf.struct("hlist_node")

    def embedded(structure: BtfType, field: str, target: BtfType) -> int:
        offset, actual = btf.field(structure, field, target.size_or_type)
        if actual.kind != BTF_KIND_STRUCT or actual.name != target.name:
            raise BtfError(f"struct {structure.name}.{field} has an unexpected type")
        return offset

    return (
        {"size": work.size_or_type,
         "work_offset": embedded(work, "work", btf.struct("work_struct")),
         "timer_offset": embedded(work, "timer", timer),
         "wq_offset": btf.pointer_field(work, "wq"),
         "cpu_offset": btf.integer_field(work, "cpu", 4)},
        {"size": timer.size_or_type, "entry_offset": embedded(timer, "entry", node),
         "expires_offset": btf.integer_field(timer, "expires", btf.pointer_size),
         "function_offset": btf.pointer_field(timer, "function", BTF_KIND_FUNC_PROTO),
         "flags_offset": btf.integer_field(timer, "flags", 4)},
        {"size": node.size_or_type, "next_offset": btf.pointer_field(node, "next"),
         "pprev_offset": btf.pointer_field(node, "pprev")},
    )


def parse_profile_id(value: str) -> int:
    try:
        profile_id = int(value, 0)
    except ValueError as error:
        raise argparse.ArgumentTypeError("profile ID must be an integer") from error
    if profile_id <= 0 or profile_id > 0xFFFFFFFFFFFFFFFF:
        raise argparse.ArgumentTypeError("profile ID must be in 1..2^64-1")
    return profile_id


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel_btf", type=Path,
                        help="x86-64 vmlinux ELF with .BTF, or raw BTF blob")
    parser.add_argument("--profile-id", required=True, type=parse_profile_id)
    parser.add_argument("--vermagic", required=True,
                        help="exact vermagic string from the target kernel")
    parser.add_argument("--output", required=True, type=Path,
                        help="write the generated PCI layout JSON here")
    arguments = parser.parse_args()
    if not arguments.vermagic or "\0" in arguments.vermagic:
        parser.error("--vermagic must be a nonempty string without NUL")
    try:
        raw_file = arguments.kernel_btf.read_bytes()
        btf_blob = elf_btf_section(raw_file)
        if len(btf_blob) < BTF_HEADER_SIZE or \
                btf_blob[:2] != struct.pack("<H", BTF_MAGIC):
            raise BtfError("input does not contain a little-endian BTF blob")
        parsed_btf = Btf(btf_blob, pointer_size=8)
        layout = extract_layout(parsed_btf)
        document = {
            "schema": PCI_LAYOUT_SCHEMA,
            "profile_id": arguments.profile_id,
            "vermagic": arguments.vermagic,
            "source_btf_sha256": hashlib.sha256(raw_file).hexdigest(),
            "structs": layout,
        }
        output = json.dumps(document, indent=2, sort_keys=True) + "\n"
        arguments.output.parent.mkdir(parents=True, exist_ok=True)
        arguments.output.write_text(output, encoding="utf-8", newline="\n")
    except (OSError, BtfError) as error:
        print(f"linux_btf_pci_layout.py: {error}", file=sys.stderr)
        return 2
    print(f"Wrote exact x86-64 PCI layout for profile "
          f"0x{arguments.profile_id:016x}: {arguments.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
