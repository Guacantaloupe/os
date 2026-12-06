#!/usr/bin/env python3
"""Reserved validator for one bounded Linux driver module-group profile.

Group packaging is currently disabled: the runtime gives each member its own
guest address space and shares one guest-address-keyed runner context, so
cross-member pointers and resource ownership are unsafe.  ``prepare()`` fails
closed so direct callers cannot stage a bundle or generated group header.
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
from pathlib import Path
import re
import struct
import sys


def _load_audit_module():
    path = Path(__file__).resolve().with_name("audit-linux-driver-module.py")
    if str(path.parent) not in sys.path:
        sys.path.insert(0, str(path.parent))
    spec = importlib.util.spec_from_file_location(
        "os_audit_linux_driver_module", path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


_AUDIT = _load_audit_module()
ModuleError = _AUDIT.ModuleError
find_entries = _AUDIT.find_entries
parse_elf = _AUDIT.parse_elf
parse_module_info = _AUDIT.parse_module_info


SCHEMA = "os-linux-module-group-v1"
MAX_MODULES = 4
MAX_EXPORTS = 64
MAX_IMAGE_BYTES = 32 * 1024 * 1024
MIN_IMAGE_BYTES = 64 * 1024
MAX_FILE_BYTES = 64 * 1024 * 1024
PAGE_SIZE = 4096
ROLE_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,31}$")
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,62}$")
VERSION_RE = re.compile(r"^[0-9A-Za-z][0-9A-Za-z._+-]{0,62}$")
CRC_RE = re.compile(r"^0[xX][0-9A-Fa-f]{1,8}$")
NAMESPACE_RE = re.compile(r"^[!-~]{0,63}$")
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
RESERVED_EXPORTS = {"init_module", "cleanup_module", "module_layout"}


class GroupProfileError(RuntimeError):
    """The group profile, bundle, or module set is invalid."""


def _require(condition: bool, message: str) -> None:
    if not condition:
        raise GroupProfileError(message)


def _ascii(value: object, label: str, pattern: re.Pattern[str],
            allow_empty: bool = False) -> str:
    _require(isinstance(value, str), f"{label} must be a string")
    if not value and allow_empty:
        return value
    _require(bool(pattern.fullmatch(value)), f"{label} has an invalid form")
    return value


def load_profile(path: Path) -> dict:
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise GroupProfileError(f"cannot read group profile {path}: {error}") from error
    _require(isinstance(document, dict), "group profile must be an object")
    _require(set(document) == {
        "schema", "group_id", "modules", "exports",
    }, "group profile must contain exactly schema, group_id, modules, exports")
    _require(document["schema"] == SCHEMA,
             f"group profile schema must be {SCHEMA!r}")
    group_id = document["group_id"]
    if isinstance(group_id, str):
        try:
            group_id = int(group_id, 0)
        except ValueError as error:
            raise GroupProfileError("group_id must be an integer") from error
    _require(isinstance(group_id, int) and not isinstance(group_id, bool) and
             0 < group_id <= 0xFFFFFFFFFFFFFFFF,
             "group_id must be a nonzero 64-bit integer")
    modules = document["modules"]
    _require(isinstance(modules, list) and 1 <= len(modules) <= MAX_MODULES,
             f"modules must contain 1..{MAX_MODULES} entries")
    exports = document["exports"]
    _require(isinstance(exports, list) and len(exports) <= MAX_EXPORTS,
             f"exports must contain at most {MAX_EXPORTS} entries")
    return document


def resolve_modules(document: dict, profile_path: Path) -> list[dict]:
    modules: list[dict] = []
    roles: set[str] = set()
    for index, item in enumerate(document["modules"]):
        _require(isinstance(item, dict), f"module {index} must be an object")
        _require(set(item) == {"role", "file", "image_max", "version"},
                 f"module {index} must contain exactly role, file, image_max, version")
        role = _ascii(item["role"], f"module {index} role", ROLE_RE)
        _require(role not in roles, f"duplicate module role {role!r}")
        roles.add(role)
        file_value = item["file"]
        _require(isinstance(file_value, str) and file_value,
                 f"module {index} file must be a nonempty string")
        module_path = Path(file_value)
        if not module_path.is_absolute():
            module_path = profile_path.parent / module_path
        try:
            module_path = module_path.resolve(strict=True)
        except OSError as error:
            raise GroupProfileError(
                f"module {role!r} does not exist: {module_path}: {error}") from error
        _require(module_path.is_file(),
                 f"module {role!r} must be a regular file")
        image_max = item["image_max"]
        if isinstance(image_max, str):
            try:
                image_max = int(image_max, 0)
            except ValueError as error:
                raise GroupProfileError(
                    f"module {role!r} image_max must be an integer") from error
        _require(isinstance(image_max, int) and not isinstance(image_max, bool) and
                 MIN_IMAGE_BYTES <= image_max <= MAX_IMAGE_BYTES and
                 image_max % PAGE_SIZE == 0,
                 f"module {role!r} image_max must be page-aligned in "
                 f"64 KiB..32 MiB")
        expected_version = _ascii(
            item["version"], f"module {role!r} version", VERSION_RE,
            allow_empty=True)
        module_bytes = module_path.read_bytes()
        _require(64 <= len(module_bytes) <= MAX_FILE_BYTES,
                 f"module {role!r} size must be 64 bytes..64 MiB")
        header = module_bytes[:ELF_HEADER.size]
        _require(len(header) == ELF_HEADER.size,
                 f"module {role!r} is too short to be ELF64")
        (ident, elf_type, machine, version, _entry, program_offset,
         _section_offset, _flags, header_size, program_entry_size,
         program_count, section_entry_size, _section_count,
         _names_index) = ELF_HEADER.unpack_from(header)
        _require(ident[:4] == b"\x7fELF" and ident[4] == 2 and ident[5] == 1 and
                 ident[6] == 1 and elf_type == 1 and machine == 62 and
                 version == 1 and program_offset == 0 and
                 program_entry_size == 0 and program_count == 0 and
                 header_size == ELF_HEADER.size and
                 section_entry_size == 64,
                 f"module {role!r} must be little-endian ELF64 x86-64 ET_REL")
        try:
            sections, symbol_tables = parse_elf(module_bytes)
            module_info = parse_module_info(module_bytes, sections)
            entries, entry_errors = find_entries(sections, symbol_tables)
        except ModuleError as error:
            raise GroupProfileError(
                f"module {role!r} failed ELF validation: {error}") from error
        _require(not entry_errors and "init_module" in entries,
                 f"module {role!r} lacks a clean init_module entry")
        version_values = module_info.get("version", [])
        _require(len(version_values) <= 1,
                 f"module {role!r} has multiple version records")
        actual_version = version_values[0] if version_values else ""
        if actual_version:
            _require(bool(re.fullmatch(r"[!-~]{1,63}", actual_version)),
                     f"module {role!r} version is not printable ASCII")
        _require(actual_version == expected_version,
                 f"module {role!r} version {actual_version!r} does not match "
                 f"profile version {expected_version!r}")
        modules.append({
            "role": role,
            "path": module_path,
            "bytes": module_bytes,
            "sha256": hashlib.sha256(module_bytes).hexdigest(),
            "image_max": image_max,
            "version": expected_version,
            "sections": sections,
            "symbol_tables": symbol_tables,
        })
    return modules


def resolve_exports(document: dict, modules: list[dict]) -> list[dict]:
    exports: list[dict] = []
    names: set[str] = set()
    for index, item in enumerate(document["exports"]):
        _require(isinstance(item, dict), f"export {index} must be an object")
        _require(set(item) == {
            "name", "provider", "crc", "gpl_only", "namespace",
        }, f"export {index} must contain exactly name, provider, crc, "
           "gpl_only, namespace")
        name = _ascii(item["name"], f"export {index} name", NAME_RE)
        _require(name not in RESERVED_EXPORTS,
                 f"export {name!r} uses a reserved entry name")
        _require(name not in names, f"duplicate group export {name!r}")
        names.add(name)
        provider = item["provider"]
        if isinstance(provider, str):
            try:
                provider = int(provider, 0)
            except ValueError as error:
                raise GroupProfileError(
                    f"export {name!r} provider must be an integer") from error
        _require(isinstance(provider, int) and not isinstance(provider, bool) and
                 0 <= provider < len(modules),
                 f"export {name!r} provider is outside the module list")
        crc_value = item["crc"]
        if isinstance(crc_value, str):
            _require(bool(CRC_RE.fullmatch(crc_value)),
                     f"export {name!r} crc must be 0x-prefixed")
            crc = int(crc_value, 16)
        else:
            crc = crc_value
        _require(isinstance(crc, int) and not isinstance(crc, bool) and
                 0 <= crc <= 0xFFFFFFFF,
                 f"export {name!r} crc must fit in 32 bits")
        gpl_only = item["gpl_only"]
        _require(isinstance(gpl_only, bool),
                 f"export {name!r} gpl_only must be boolean")
        namespace = _ascii(item["namespace"], f"export {name!r} namespace",
                           NAMESPACE_RE, allow_empty=True)
        _require(not namespace.startswith("module:"),
                 f"export {name!r} namespace is private")
        provider_module = modules[provider]
        matches = 0
        for symbols in provider_module["symbol_tables"].values():
            for symbol in symbols:
                if (symbol.name != name or symbol.section_index == 0 or
                        symbol.section_index >= len(provider_module["sections"]) or
                        symbol.binding not in (1, 2) or
                        (symbol.symbol_type & 0xF) != 2):
                    continue
                section = provider_module["sections"][symbol.section_index]
                if section.flags & 0x2 and section.flags & 0x4:
                    matches += 1
        _require(matches == 1,
                 f"export {name!r} must name exactly one defined global "
                 f"function in provider module {provider_module['role']!r}")
        exports.append({
            "name": name,
            "provider": provider,
            "crc": crc,
            "gpl_only": gpl_only,
            "namespace": namespace,
        })
    return exports


def build_bundle(modules: list[dict]) -> tuple[bytes, list[tuple[int, int]]]:
    bundle = bytearray()
    ranges: list[tuple[int, int]] = []
    for module in modules:
        while len(bundle) % 16:
            bundle.append(0)
        offset = len(bundle)
        bundle.extend(module["bytes"])
        ranges.append((offset, len(module["bytes"])))
    _require(len(bundle) <= 64 * 1024 * 1024,
             "combined group bundle exceeds 64 MiB")
    return bytes(bundle), ranges


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def render_header(document: dict, modules: list[dict],
                  exports: list[dict],
                  ranges: list[tuple[int, int]]) -> str:
    group_id = document["group_id"]
    if isinstance(group_id, str):
        group_id = int(group_id, 0)
    lines = [
        "/* Generated exact Linux driver module-group profile. */",
        "#ifndef GENERATED_OS_LINUX_DRIVER_GROUP_H",
        "#define GENERATED_OS_LINUX_DRIVER_GROUP_H",
        "",
        '#include "driver_compat_linux_group.h"',
        "",
        "static const driver_compat_linux_group_module_profile_t",
        "    os_linux_driver_group_modules[] = {",
    ]
    for module, (offset, size) in zip(modules, ranges):
        lines.append(
            "    {"
            f"{c_string(module['role'])}, {len(module['role'])}U, "
            f"UINT64_C(0x{offset:X}), UINT64_C(0x{size:X}), "
            f"{module['image_max']}U, "
            "DRIVER_COMPAT_LINUX_GROUP_MODULE_REQUIRED, "
            f"{c_string(module['version'])}, {len(module['version'])}U, 0U"
            "},")
    lines.extend([
        "};",
        "",
        "static const driver_compat_linux_group_export_profile_t",
        "    os_linux_driver_group_exports[] = {",
    ])
    for export in exports:
        flags = ("DRIVER_COMPAT_LINUX_GROUP_EXPORT_GPL_ONLY"
                 if export["gpl_only"] else "0U")
        lines.append(
            "    {"
            f"{c_string(export['name'])}, {len(export['name'])}U, "
            f"{export['provider']}U, 0x{export['crc']:08X}U, {flags}, "
            f"{c_string(export['namespace'])}, {len(export['namespace'])}U, 0U"
            "},")
    if not exports:
        lines.append("    {0, 0U, 0U, 0U, 0U, 0, 0U, 0U},")
    lines.extend([
        "};",
        "",
        "static const driver_compat_linux_group_profile_t",
        "    os_linux_driver_group_profile = {",
        "    .struct_size = sizeof(driver_compat_linux_group_profile_t),",
        "    .abi_version = DRIVER_COMPAT_LINUX_GROUP_PROFILE_ABI_VERSION,",
        f"    .group_id = UINT64_C(0x{group_id:016X}),",
        "    .modules = os_linux_driver_group_modules,",
        f"    .module_count = {len(modules)}U,",
        "    .exports = os_linux_driver_group_exports,",
        f"    .export_count = {len(exports)}U,",
        "};",
        "",
        "#define OS_LINUX_DRIVER_GROUP_MODULE_COUNT " + f"{len(modules)}U",
        "",
        "#endif /* GENERATED_OS_LINUX_DRIVER_GROUP_H */",
        "",
    ])
    return "\n".join(lines)


def prepare(profile_path: Path) -> tuple[dict, list[dict], list[dict],
                                         bytes, list[tuple[int, int]], str]:
    # Fail closed before reading modules or emitting a header/bundle.  The
    # current per-member address spaces cannot carry Linux cross-module
    # pointers, and the shared runner state has no member ownership.  Re-enable
    # only after the shared-VM/accounting work is complete and validated.
    raise GroupProfileError(
        "Linux .ko module groups are disabled: shared guest address space, "
        "per-member ownership, and guest-memory accounting are not "
        "implemented; package a single .ko instead")
    document = load_profile(profile_path)
    modules = resolve_modules(document, profile_path)
    exports = resolve_exports(document, modules)
    bundle, ranges = build_bundle(modules)
    header = render_header(document, modules, exports, ranges)
    return document, modules, exports, bundle, ranges, header


def main() -> int:
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--bundle-output", type=Path)
    parser.add_argument("--header-output", type=Path)
    args = parser.parse_args()
    try:
        document, modules, exports, bundle, ranges, header = prepare(
            args.profile.resolve(strict=True))
        if args.bundle_output:
            args.bundle_output.parent.mkdir(parents=True, exist_ok=True)
            args.bundle_output.write_bytes(bundle)
        if args.header_output:
            args.header_output.parent.mkdir(parents=True, exist_ok=True)
            args.header_output.write_text(header, encoding="utf-8", newline="\n")
        print(f"group: {document['group_id']}; modules: {len(modules)}; "
              f"exports: {len(exports)}; bundle bytes: {len(bundle)}")
        for module, (offset, size) in zip(modules, ranges):
            print(f"  {module['role']}: offset={offset} size={size} "
                  f"sha256={module['sha256']}")
        return 0
    except (OSError, GroupProfileError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
