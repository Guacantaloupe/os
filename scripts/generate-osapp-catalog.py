#!/usr/bin/env python3
"""Generate the immutable boot app catalog from verified OS app packages."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import sys
import zipfile
import zlib

import osapp_package


RESERVED_ENTRY_IDS = {1, 2, 3, 4}
SLUG_RE = re.compile(r"^[a-z0-9-]{1,63}$")

# Keep generated metadata within the fixed-size Desktop Session snapshot.
# These ABI layout sizes mirror desktop_session.h; a versioned ABI change must
# update this guard alongside the C producer and reader.
DESKTOP_SNAPSHOT_MAX_BYTES = 4096
DESKTOP_SNAPSHOT_HEADER_BYTES = 72
DESKTOP_APP_RECORD_BYTES = 72
DESKTOP_ACTION_RECORD_BYTES = 16
DESKTOP_DATA_TYPE_RECORD_BYTES = 8
DESKTOP_PERMISSION_RECORD_BYTES = 32
BUILTIN_APP_STRINGS = (
    ("org.os.system.welcome", "Welcome"),
    ("org.os.system.settings", "Settings"),
    ("org.os.example.clipboard", "Clipboard Example"),
)


def c_string(value: str) -> str:
    if "\0" in value:
        raise osapp_package.PackageError(
            "manifest strings used by the C catalog must not contain NUL"
        )
    encoded = value.encode("utf-8")
    pieces = ['"']
    for byte in encoded:
        if byte == 0x22:
            pieces.append('\\"')
        elif byte == 0x5C:
            pieces.append("\\\\")
        elif 0x20 <= byte <= 0x7E:
            pieces.append(chr(byte))
        else:
            pieces.append(f"\\{byte:03o}")
    pieces.append('"')
    return "".join(pieces)


def _load_packages(paths: list[Path], trusted_keys: dict[str, object]
                   ) -> list[dict[str, object]]:
    packages: list[dict[str, object]] = []
    seen_ids: set[str] = set()
    seen_slugs: set[str] = set()
    seen_entry_ids = set(RESERVED_ENTRY_IDS)

    for package_path in paths:
        manifest = osapp_package.verify_package(
            package_path, announce=False, trusted_keys=trusted_keys
        )
        app_id = manifest["id"]
        if not isinstance(app_id, str):
            raise osapp_package.PackageError("verified package has an invalid id")
        if app_id in seen_ids:
            raise osapp_package.PackageError(f"duplicate application ID: {app_id}")
        seen_ids.add(app_id)

        slug = app_id.rsplit(".", 1)[-1]
        if not SLUG_RE.fullmatch(slug):
            raise osapp_package.PackageError(
                f"{app_id}: final ID component cannot be used as a boot module name"
            )
        if slug in seen_slugs:
            raise osapp_package.PackageError(
                f"duplicate boot module name '{slug}'; package IDs need unique final components"
            )
        seen_slugs.add(slug)

        entry_id = int.from_bytes(hashlib.sha256(app_id.encode("ascii")).digest()[:8],
                                  "big") & 0x7FFFFFFFFFFFFFFF
        if entry_id == 0 or entry_id in seen_entry_ids:
            raise osapp_package.PackageError(
                f"{app_id}: generated catalog ID collides with a reserved or existing ID"
            )
        seen_entry_ids.add(entry_id)

        symbol = re.sub(r"[^A-Za-z0-9]", "_", slug).upper()
        packages.append({
            "app_id": app_id,
            "display_name": manifest["displayName"],
            "slug": slug,
            "symbol": symbol,
            "entry_id": entry_id,
            "targets": manifest["build"]["targetISAs"],
            "actions": manifest.get("actions", []),
            "data_types": manifest.get("dataTypes", []),
            "permissions": manifest.get("requestedCapabilities", []),
        })

    return packages


def _catalog_snapshot_size(packages: list[dict[str, object]], isa: str) -> int:
    selected = [package for package in packages if isa in package["targets"]]
    app_count = len(BUILTIN_APP_STRINGS) + len(selected)
    if app_count > 64:
        raise osapp_package.PackageError(
            f"{isa}: app catalog has {app_count} entries; the snapshot limit is 64"
        )

    size = (DESKTOP_SNAPSHOT_HEADER_BYTES +
            app_count * DESKTOP_APP_RECORD_BYTES)

    def add_string(value: str, label: str, maximum: int) -> None:
        nonlocal size
        encoded_length = len(value.encode("utf-8"))
        if not encoded_length or encoded_length > maximum:
            raise osapp_package.PackageError(
                f"{isa}: {label} uses {encoded_length} UTF-8 bytes; "
                f"the catalog ABI limit is {maximum}"
            )
        size += encoded_length

    for app_id, display_name in BUILTIN_APP_STRINGS:
        add_string(app_id, f"built-in application ID '{app_id}'", 128)
        add_string(display_name, f"built-in display name '{display_name}'", 128)

    for package in selected:
        app_id = package["app_id"]
        add_string(app_id, f"{app_id} application ID", 128)
        add_string(package["display_name"], f"{app_id} displayName", 128)

        actions = package["actions"]
        size += len(actions) * DESKTOP_ACTION_RECORD_BYTES
        for index, action in enumerate(actions):
            add_string(action["id"], f"{app_id} actions[{index}].id", 64)
            add_string(action["label"],
                       f"{app_id} actions[{index}].label", 128)

        data_types = package["data_types"]
        size += len(data_types) * DESKTOP_DATA_TYPE_RECORD_BYTES
        for index, data_type in enumerate(data_types):
            add_string(data_type, f"{app_id} dataTypes[{index}]", 128)

        permissions = package["permissions"]
        size += len(permissions) * DESKTOP_PERMISSION_RECORD_BYTES
        for index, permission in enumerate(permissions):
            prefix = f"{app_id} requestedCapabilities[{index}]"
            add_string(permission["name"], f"{prefix}.name", 96)
            add_string(permission["scope"], f"{prefix}.scope", 32)
            add_string(permission["reason"], f"{prefix}.reason", 512)
            if "dataType" in permission:
                add_string(permission["dataType"],
                           f"{prefix}.dataType", 128)

        if size > DESKTOP_SNAPSHOT_MAX_BYTES:
            raise osapp_package.PackageError(
                f"{isa}: app catalog metadata requires {size} bytes; "
                f"the Desktop Session snapshot limit is "
                f"{DESKTOP_SNAPSHOT_MAX_BYTES}"
            )

    return size


def _render(packages: list[dict[str, object]]) -> str:
    lines = [
        "/* Generated from verified .osapp.zip package manifests. Do not edit. */",
        "#ifndef OS_ABI_OS_APP_CATALOG_GENERATED_H",
        "#define OS_ABI_OS_APP_CATALOG_GENERATED_H",
        "",
    ]
    for package in packages:
        symbol = package["symbol"]
        slug = package["slug"]
        entry_id = package["entry_id"]
        app_id = package["app_id"]
        lines.extend([
            f"#define OS_APP_ENTRY_{symbol} 0x{entry_id:016X}ULL",
            f"#define OS_APP_PACKAGE_{symbol}_APPLICATION_ID {c_string(app_id)}",
            f"#define OS_APP_PACKAGE_{symbol}_DISPLAY_NAME {c_string(package['display_name'])}",
            f"#define OS_APP_PACKAGE_{symbol}_MODULE_TAG {c_string(f'osapp:{slug}')}",
            f"#define OS_APP_PACKAGE_{symbol}_IMAGE_PATH {c_string(f'/ext/system/apps/{slug}.elf')}",
            f"#define OS_APP_PACKAGE_{symbol}_EXECFN {c_string(f'/system/apps/{slug}')}",
            f"#define OS_APP_PACKAGE_{symbol}_BOOT_THREAD_NAME {c_string(f'osapp-{slug}')}",
            f"#define OS_APP_PACKAGE_{symbol}_MANAGER_THREAD_NAME {c_string(f'osapp-{slug}-launched')}",
        ])
        actions = package["actions"]
        if actions:
            action_array = f"os_app_package_{str(symbol).lower()}_actions"
            lines.append(
                f"static const os_app_action_v1_t {action_array}[] = {{"
            )
            for action in actions:
                lines.append(
                    f"    {{{c_string(action['id'])}, "
                    f"{c_string(action['label'])}}},"
                )
            lines.extend([
                "};",
                f"#define OS_APP_PACKAGE_{symbol}_ACTIONS {action_array}",
                f"#define OS_APP_PACKAGE_{symbol}_ACTION_COUNT {len(actions)}U",
            ])
        else:
            lines.extend([
                f"#define OS_APP_PACKAGE_{symbol}_ACTIONS 0",
                f"#define OS_APP_PACKAGE_{symbol}_ACTION_COUNT 0U",
            ])
        data_types = package["data_types"]
        if data_types:
            data_type_array = f"os_app_package_{str(symbol).lower()}_data_types"
            lines.append(
                f"static const char *const {data_type_array}[] = {{"
            )
            for data_type in data_types:
                lines.append(f"    {c_string(data_type)},")
            lines.extend([
                "};",
                f"#define OS_APP_PACKAGE_{symbol}_DATA_TYPES {data_type_array}",
                f"#define OS_APP_PACKAGE_{symbol}_DATA_TYPE_COUNT {len(data_types)}U",
            ])
        else:
            lines.extend([
                f"#define OS_APP_PACKAGE_{symbol}_DATA_TYPES 0",
                f"#define OS_APP_PACKAGE_{symbol}_DATA_TYPE_COUNT 0U",
            ])
        permissions = package["permissions"]
        if permissions:
            permission_array = (
                f"os_app_package_{str(symbol).lower()}_permissions"
            )
            lines.append(
                "static const os_app_permission_request_v1_t "
                f"{permission_array}[] = {{"
            )
            for permission in permissions:
                data_type = permission.get("dataType")
                lines.append(
                    f"    {{{c_string(permission['name'])}, "
                    f"{c_string(permission['scope'])}, "
                    f"{c_string(permission['reason'])}, "
                    f"{c_string(data_type) if data_type is not None else '0'}}},"
                )
            lines.extend([
                "};",
                f"#define OS_APP_PACKAGE_{symbol}_PERMISSIONS {permission_array}",
                f"#define OS_APP_PACKAGE_{symbol}_PERMISSION_COUNT {len(permissions)}U",
            ])
        else:
            lines.extend([
                f"#define OS_APP_PACKAGE_{symbol}_PERMISSIONS 0",
                f"#define OS_APP_PACKAGE_{symbol}_PERMISSION_COUNT 0U",
            ])
        lines.append("")

    for isa, target_macro in (("x86_64", "__x86_64__"),
                              ("aarch64", "__aarch64__")):
        lines.append(f"#if defined({target_macro})")
        selected = [package for package in packages
                    if isa in package["targets"]]
        lines.append(
            f"#define OS_GENERATED_OSAPP_CATALOG_{isa.upper()}_COUNT "
            f"{len(selected)}U"
        )
        if selected:
            lines.append(f"#define OS_GENERATED_OSAPP_CATALOG_{isa.upper()}_V1(ENTRY) \\")
            for index, package in enumerate(selected):
                symbol = package["symbol"]
                suffix = " \\" if index + 1 < len(selected) else ""
                lines.append(
                    f"    ENTRY(OS_APP_ENTRY_{symbol}, "
                    f"OS_APP_PACKAGE_{symbol}_APPLICATION_ID, "
                    f"OS_APP_PACKAGE_{symbol}_DISPLAY_NAME, "
                    f"OS_APP_PACKAGE_{symbol}_MODULE_TAG, "
                    f"OS_APP_PACKAGE_{symbol}_IMAGE_PATH, "
                    f"OS_APP_PACKAGE_{symbol}_EXECFN, "
                    f"OS_APP_PACKAGE_{symbol}_MANAGER_THREAD_NAME, "
                    f"OS_APP_RUNTIME_OS_NATIVE_ELF, 0U, "
                    f"OS_APP_PACKAGE_{symbol}_ACTIONS, "
                    f"OS_APP_PACKAGE_{symbol}_ACTION_COUNT, "
                    f"OS_APP_PACKAGE_{symbol}_DATA_TYPES, "
                    f"OS_APP_PACKAGE_{symbol}_DATA_TYPE_COUNT, "
                    f"OS_APP_PACKAGE_{symbol}_PERMISSIONS, "
                    f"OS_APP_PACKAGE_{symbol}_PERMISSION_COUNT){suffix}"
                )
        else:
            lines.append(
                f"#define OS_GENERATED_OSAPP_CATALOG_{isa.upper()}_V1(ENTRY)"
            )
        lines.append("#endif")
        lines.append("")

    lines.extend([
        "#if defined(__x86_64__)",
        "#define OS_GENERATED_OSAPP_CATALOG_V1(ENTRY) \\",
        "    OS_GENERATED_OSAPP_CATALOG_X86_64_V1(ENTRY)",
        "#elif defined(__aarch64__)",
        "#define OS_GENERATED_OSAPP_CATALOG_V1(ENTRY) \\",
        "    OS_GENERATED_OSAPP_CATALOG_AARCH64_V1(ENTRY)",
        "#else",
        "#define OS_GENERATED_OSAPP_CATALOG_V1(ENTRY)",
        "#endif",
        "",
        "#endif",
        "",
    ])
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", action="append", required=True, type=Path,
                        help="verified OS-native .osapp.zip; repeat for each package")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--trusted-key", action="append", default=[],
                        metavar="KEY_ID=PUBLIC_KEY_PEM",
                        help="trusted key for signed packages; repeat as needed")
    args = parser.parse_args(argv)

    try:
        trusted_keys = osapp_package._load_trusted_keys(args.trusted_key)
        packages = _load_packages(args.package, trusted_keys)
        for isa in ("x86_64", "aarch64"):
            _catalog_snapshot_size(packages, isa)
        content = _render(packages)
        output = args.output
        output.parent.mkdir(parents=True, exist_ok=True)
        if output.exists() and output.read_text(encoding="utf-8") == content:
            return 0
        temporary = output.with_name(output.name + ".tmp")
        temporary.write_text(content, encoding="utf-8", newline="\n")
        os.replace(temporary, output)
    except (osapp_package.PackageError, OSError, UnicodeError,
            zipfile.BadZipFile, zlib.error, RuntimeError) as error:
        print(f"osapp catalog: error: {error}", file=sys.stderr)
        return 2

    print(f"Generated immutable boot app catalog: {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
