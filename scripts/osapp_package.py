#!/usr/bin/env python3
"""Create, sign, build, and verify OS-native .osapp.zip packages."""

from __future__ import annotations

import argparse
import base64
import binascii
import getpass
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unicodedata
import zipfile
import zlib


FORMAT_ID = "org.os.app"
FORMAT_VERSION = 1
SIGNATURE_PATH = "META-INF/signature.json"
MAX_SIGNATURE_BYTES = 16 * 1024
MAX_ARCHIVE_BYTES = 64 * 1024 * 1024
MAX_EXPANDED_BYTES = 256 * 1024 * 1024
MAX_MEMBERS = 4096
MAX_PATH_BYTES = 240
MAX_MANIFEST_BYTES = 4 * 1024 * 1024
MAX_COMPRESSION_RATIO = 200
MAX_JSON_INTEGER_DIGITS = 20
MAX_JSON_NESTING = 64
CHUNK_SIZE = 64 * 1024
SIDELOAD_MAGIC = 0x314544495341534F
SIDELOAD_HEADER = struct.Struct("<QIIQQ129s129s32s")
SIDELOAD_MAX_CAPSULE_BYTES = 16 * 1024 * 1024
SIDELOAD_MAX_ELF_BYTES = SIDELOAD_MAX_CAPSULE_BYTES - SIDELOAD_HEADER.size
OS_NATIVE_ABI_MARKER = b"org.os.native.preview-1\0"

APP_ID_RE = re.compile(
    r"^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+"
    r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$"
)
SEMVER_RE = re.compile(
    r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)"
    r"(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?$"
)
CAPABILITY_RE = re.compile(r"^[a-z][a-z0-9]*(?:[.-][a-z0-9]+)*$")
ACTION_RE = re.compile(r"^[a-z][a-z0-9.-]*$")
LOCALE_RE = re.compile(r"^[A-Za-z0-9]+(?:-[A-Za-z0-9]+)*$")
MIME_RE = re.compile(r"^[a-z0-9][a-z0-9.+-]*/[a-z0-9][a-z0-9.+-]*$")
SIGNATURE_KEY_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$")

MANIFEST_REQUIRED = {
    "format",
    "formatVersion",
    "id",
    "version",
    "displayName",
    "runtime",
    "abi",
    "build",
    "requestedCapabilities",
    "dependencies",
}
MANIFEST_OPTIONAL = {
    "description",
    "publisher",
    "icons",
    "screenshots",
    "dataTypes",
    "actions",
    "files",
}
BUILD_REQUIRED = {
    "toolchain", "recipe", "entrySymbol", "sources", "includeDirs", "targetISAs"
}
BUILD_ALLOWED = BUILD_REQUIRED
CAPABILITY_SCOPES_BY_NAME = {
    "filesystem.read": {"user-selected", "user-owned"},
    "filesystem.write": {"user-selected", "user-owned"},
    "clipboard.read": {"user-selected"},
    "clipboard.write": {"user-selected"},
    "notifications.send": {"system-policy"},
    "network.connect": {"system-policy"},
    "network.listen": {"system-policy"},
    "global-shortcuts.register": {"system-policy"},
    "accessibility.observe": {"system-policy"},
    "window.create": {"self"},
}
DATA_TYPE_CAPABILITIES = {"filesystem.read", "filesystem.write"}
TARGET_ISAS = {"x86_64", "aarch64"}
TARGET_TRIPLES = {
    "x86_64": "x86_64-unknown-none",
    "aarch64": "aarch64-unknown-none",
}
PACKAGE_ROOTS = ("src", "include", "assets")
WINDOWS_RESERVED_COMPONENTS = {
    "con", "prn", "aux", "nul",
    *(f"com{number}" for number in range(1, 10)),
    *(f"lpt{number}" for number in range(1, 10)),
}


class PackageError(Exception):
    """A package violated the v1 authoring or archive contract."""


def fail(message: str) -> None:
    raise PackageError(message)


def _pairs_without_duplicates(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            fail(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def _reject_json_constant(value: str) -> object:
    fail(f"non-standard JSON numeric constant is forbidden: {value}")


def _parse_json_integer(value: str) -> int:
    digits = value[1:] if value.startswith("-") else value
    if len(digits) > MAX_JSON_INTEGER_DIGITS:
        fail("JSON integer exceeds the v1 digit limit")
    return int(value)


def _reject_json_float(_value: str) -> object:
    fail("floating-point JSON numbers are forbidden in v1")


def _check_json_nesting(text: str, label: str) -> None:
    depth = 0
    in_string = False
    escaped = False
    for character in text:
        if in_string:
            if escaped:
                escaped = False
            elif character == "\\":
                escaped = True
            elif character == '"':
                in_string = False
            continue
        if character == '"':
            in_string = True
        elif character in "[{":
            depth += 1
            if depth > MAX_JSON_NESTING:
                fail(
                    f"{label} exceeds the {MAX_JSON_NESTING}-level "
                    "JSON nesting limit"
                )
        elif character in "]}":
            depth -= 1
            if depth < 0:
                fail(f"{label} has unbalanced JSON containers")


def _decode_manifest(data: bytes, label: str) -> dict[str, object]:
    if len(data) > MAX_MANIFEST_BYTES:
        fail(f"{label} exceeds the {MAX_MANIFEST_BYTES}-byte manifest limit")
    if data.startswith(b"\xef\xbb\xbf"):
        fail(f"{label} must not contain a UTF-8 BOM")
    try:
        text = data.decode("utf-8", errors="strict")
        _check_json_nesting(text, label)
        parsed = json.loads(
            text,
            object_pairs_hook=_pairs_without_duplicates,
            parse_constant=_reject_json_constant,
            parse_int=_parse_json_integer,
            parse_float=_reject_json_float,
        )
    except (UnicodeDecodeError, ValueError, RecursionError) as exc:
        fail(f"{label} is not valid bounded UTF-8 JSON: {exc}")
    if not isinstance(parsed, dict):
        fail(f"{label} must contain a JSON object")
    return parsed


def _canonical_manifest(manifest: dict[str, object]) -> bytes:
    try:
        return (
            json.dumps(
                manifest,
                ensure_ascii=False,
                sort_keys=True,
                separators=(",", ":"),
                allow_nan=False,
            )
            + "\n"
        ).encode("utf-8")
    except (TypeError, UnicodeEncodeError, RecursionError) as exc:
        fail(f"manifest cannot be encoded canonically: {exc}")


def _signature_message(manifest_bytes: bytes,
                       manifest: dict[str, object]) -> bytes:
    message = bytearray(b"OSAPP1\0")
    message.extend(hashlib.sha256(manifest_bytes).digest())
    for item in manifest["files"]:
        path = item["path"].encode("utf-8")
        if len(path) > 0xFFFF:
            fail("signature inventory path is too long")
        message.extend(struct.pack(">H", len(path)))
        message.extend(path)
        message.extend(struct.pack(">Q", item["size"]))
        message.extend(bytes.fromhex(item["sha256"]))
    return bytes(message)


def _ed25519_crypto():
    try:
        from cryptography.exceptions import InvalidSignature
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric.ed25519 import (
            Ed25519PrivateKey,
            Ed25519PublicKey,
        )
    except ImportError:
        fail("Ed25519 package operations require the Python cryptography package")
    return InvalidSignature, serialization, Ed25519PrivateKey, Ed25519PublicKey


def _load_trusted_keys(specifications: list[str]) -> dict[str, object]:
    trusted_keys: dict[str, object] = {}
    if not specifications:
        return trusted_keys
    _, serialization, _, Ed25519PublicKey = _ed25519_crypto()
    for specification in specifications:
        key_id, separator, key_path_text = specification.partition("=")
        if (not separator or not SIGNATURE_KEY_ID_RE.fullmatch(key_id) or
                not key_path_text):
            fail("trusted keys must use KEY_ID=PUBLIC_KEY_PEM syntax")
        if key_id in trusted_keys:
            fail(f"trusted key ID is repeated: {key_id}")
        key_path = Path(key_path_text)
        try:
            key_bytes = key_path.read_bytes()
        except OSError as exc:
            fail(f"cannot read trusted public key {key_path}: {exc}")
        if not key_bytes or len(key_bytes) > 64 * 1024:
            fail(f"trusted public key has an invalid size: {key_path}")
        try:
            public_key = serialization.load_pem_public_key(key_bytes)
        except (TypeError, ValueError) as exc:
            fail(f"cannot parse trusted public key {key_path}: {exc}")
        if not isinstance(public_key, Ed25519PublicKey):
            fail(f"trusted public key is not Ed25519: {key_path}")
        trusted_keys[key_id] = public_key
    return trusted_keys


def _load_ed25519_private_key(path: Path):
    _, serialization, Ed25519PrivateKey, _ = _ed25519_crypto()
    try:
        key_bytes = path.read_bytes()
    except OSError as exc:
        fail(f"cannot read signing private key {path}: {exc}")
    if not key_bytes or len(key_bytes) > 64 * 1024:
        fail("signing private key has an invalid size")
    try:
        private_key = serialization.load_pem_private_key(
            key_bytes, password=None
        )
    except TypeError:
        try:
            password = getpass.getpass("Signing key passphrase: ").encode("utf-8")
        except (EOFError, OSError) as exc:
            fail(f"cannot read signing key passphrase: {exc}")
        try:
            private_key = serialization.load_pem_private_key(
                key_bytes, password=password
            )
        except (TypeError, ValueError) as exc:
            fail(f"cannot unlock signing private key: {exc}")
    except ValueError as exc:
        fail(f"cannot parse signing private key: {exc}")
    if not isinstance(private_key, Ed25519PrivateKey):
        fail("signing private key is not Ed25519")
    return private_key


def _object(value: object, label: str, required: set[str],
            allowed: set[str] | None = None) -> dict[str, object]:
    if not isinstance(value, dict):
        fail(f"{label} must be an object")
    result = value
    if allowed is None:
        allowed = required
    missing = required - result.keys()
    unknown = result.keys() - allowed
    if missing:
        fail(f"{label} is missing fields: {', '.join(sorted(missing))}")
    if unknown:
        fail(f"{label} has unknown fields: {', '.join(sorted(unknown))}")
    return result


def _string(value: object, label: str, *, minimum: int = 1,
            maximum: int = 4096) -> str:
    if not isinstance(value, str) or not minimum <= len(value) <= maximum:
        fail(f"{label} must be a string of {minimum}..{maximum} characters")
    return value


def _array(value: object, label: str, *, minimum: int = 0,
           maximum: int = 4096) -> list[object]:
    if not isinstance(value, list) or not minimum <= len(value) <= maximum:
        fail(f"{label} must be an array of {minimum}..{maximum} items")
    return value


def validate_package_path(value: object, label: str, *,
                          allow_root_directory: bool = False) -> str:
    path = _string(value, label, maximum=MAX_PATH_BYTES)
    try:
        encoded = path.encode("utf-8")
    except UnicodeEncodeError:
        fail(f"{label} contains an invalid Unicode scalar")
    if len(encoded) > MAX_PATH_BYTES:
        fail(f"{label} exceeds {MAX_PATH_BYTES} UTF-8 bytes")
    if path != unicodedata.normalize("NFC", path):
        fail(f"{label} is not Unicode NFC")
    if path.startswith("/") or "\\" in path or "\x00" in path or ":" in path:
        fail(f"{label} must be a relative POSIX path")
    parts = path.split("/")
    if any(part in ("", ".", "..") for part in parts):
        fail(f"{label} contains an empty, '.' or '..' path component")
    for part in parts:
        if (part.endswith((".", " ")) or
                any(ord(character) < 0x20 or character in '<>"|?*'
                    for character in part)):
            fail(f"{label} contains a non-portable path component")
        device_stem = part.split(".", 1)[0].casefold()
        if device_stem in WINDOWS_RESERVED_COMPONENTS:
            fail(f"{label} contains a reserved device-name component")
    if not path.startswith(tuple(root + "/" for root in PACKAGE_ROOTS)) and not (
        allow_root_directory and path in PACKAGE_ROOTS
    ):
        fail(f"{label} must be below src/, include/, or assets/")
    return path


def _validate_manifest(manifest: dict[str, object], *, require_files: bool,
                       file_names: set[str] | None = None) -> None:
    required = MANIFEST_REQUIRED | ({"files"} if require_files else set())
    allowed = MANIFEST_REQUIRED | MANIFEST_OPTIONAL
    _object(manifest, "manifest", required, allowed)

    if (manifest["format"] != FORMAT_ID or
            type(manifest["formatVersion"]) is not int or
            manifest["formatVersion"] != FORMAT_VERSION):
        fail("unsupported application package format or version")
    app_id = _string(manifest["id"], "id", maximum=128)
    if not APP_ID_RE.fullmatch(app_id):
        fail("id must be a lower-case reverse-DNS application ID")
    version = _string(manifest["version"], "version", maximum=64)
    if not SEMVER_RE.fullmatch(version):
        fail("version must use semantic-version syntax")
    _string(manifest["displayName"], "displayName", maximum=128)
    if "description" in manifest:
        _string(manifest["description"], "description", maximum=2048)
    if "publisher" in manifest:
        publisher = _object(manifest["publisher"], "publisher", {"name"})
        _string(publisher["name"], "publisher.name", maximum=128)
    if manifest["runtime"] != "os-native":
        fail("package v1 only accepts the os-native runtime")
    if manifest["abi"] != "org.os.native.preview-1":
        fail("unsupported OS-native ABI ID")

    build = _object(manifest["build"], "build", BUILD_REQUIRED, BUILD_ALLOWED)
    if build["toolchain"] != "os-managed-llvm":
        fail("build.toolchain must be os-managed-llvm")
    if build["recipe"] != "c17-executable-v1":
        fail("build.recipe must be c17-executable-v1")
    if build["entrySymbol"] != "main":
        fail("build.entrySymbol must be main")
    sources = _array(build["sources"], "build.sources", minimum=1, maximum=512)
    source_paths = [validate_package_path(item, "build.sources[]") for item in sources]
    if any(not path.startswith("src/") or not path.endswith(".c")
           for path in source_paths):
        fail("c17-executable-v1 sources must be .c files below src/")
    if len(set(source_paths)) != len(source_paths):
        fail("build.sources contains a repeated path")
    includes = _array(build["includeDirs"], "build.includeDirs", maximum=64)
    include_paths = [
        validate_package_path(item, "build.includeDirs[]",
                              allow_root_directory=True)
        for item in includes
    ]
    if len(set(include_paths)) != len(include_paths):
        fail("build.includeDirs contains a repeated path")
    targets = _array(build["targetISAs"], "build.targetISAs", minimum=1, maximum=2)
    if any(not isinstance(target, str) or target not in TARGET_ISAS
           for target in targets):
        fail("build.targetISAs entries must be x86_64 or aarch64")
    if len(set(targets)) != len(targets):
        fail("build.targetISAs contains a repeated ISA")

    requests = _array(manifest["requestedCapabilities"],
                      "requestedCapabilities", maximum=64)
    seen_requests: set[tuple[str, str, str | None]] = set()
    for index, item in enumerate(requests):
        request = _object(
            item,
            f"requestedCapabilities[{index}]",
            {"name", "scope", "reason"},
            {"name", "scope", "reason", "dataType"},
        )
        name = _string(request["name"], f"requestedCapabilities[{index}].name",
                       maximum=96)
        if (not CAPABILITY_RE.fullmatch(name) or
                name not in CAPABILITY_SCOPES_BY_NAME):
            fail(f"requestedCapabilities[{index}].name is unknown or invalid")
        scope = request["scope"]
        if (not isinstance(scope, str) or
                scope not in CAPABILITY_SCOPES_BY_NAME[name]):
            allowed = ", ".join(sorted(CAPABILITY_SCOPES_BY_NAME[name]))
            fail(
                f"requestedCapabilities[{index}].scope must be one of: "
                f"{allowed}"
            )
        _string(request["reason"], f"requestedCapabilities[{index}].reason",
                maximum=512)
        data_type = None
        if "dataType" in request:
            data_type = _string(
                request["dataType"],
                f"requestedCapabilities[{index}].dataType", maximum=128
            )
            if (name not in DATA_TYPE_CAPABILITIES or
                    not MIME_RE.fullmatch(data_type)):
                fail(
                    f"requestedCapabilities[{index}].dataType requires a "
                    "filesystem capability and a valid MIME type"
                )
        request_key = (name, scope, data_type)
        if request_key in seen_requests:
            fail(f"requestedCapabilities[{index}] duplicates an existing request")
        seen_requests.add(request_key)

    dependencies = _array(manifest["dependencies"], "dependencies", maximum=64)
    dependency_ids: set[str] = set()
    for index, item in enumerate(dependencies):
        dependency = _object(item, f"dependencies[{index}]",
                             {"id", "versionRange"})
        dep_id = _string(dependency["id"], f"dependencies[{index}].id",
                         maximum=128)
        if not APP_ID_RE.fullmatch(dep_id):
            fail(f"dependencies[{index}].id is invalid")
        if dep_id in dependency_ids or dep_id == app_id:
            fail(f"dependencies[{index}].id is repeated or self-referential")
        dependency_ids.add(dep_id)
        _string(dependency["versionRange"],
                f"dependencies[{index}].versionRange", maximum=128)

    if "dataTypes" in manifest:
        data_types = _array(manifest["dataTypes"], "dataTypes", maximum=128)
        normalized_types: set[str] = set()
        for item in data_types:
            data_type = _string(item, "dataTypes[]", maximum=128)
            if not MIME_RE.fullmatch(data_type) or data_type in normalized_types:
                fail("dataTypes entries must be unique lower-case MIME types")
            normalized_types.add(data_type)

    if "actions" in manifest:
        actions = _array(manifest["actions"], "actions", maximum=32)
        action_ids: set[str] = set()
        for index, item in enumerate(actions):
            action = _object(item, f"actions[{index}]", {"id", "label"})
            action_id = _string(action["id"], f"actions[{index}].id", maximum=64)
            if not ACTION_RE.fullmatch(action_id) or action_id in action_ids:
                fail(f"actions[{index}].id is invalid or repeated")
            action_ids.add(action_id)
            _string(action["label"], f"actions[{index}].label", maximum=128)

    for key, required_keys, allowed_keys in (
        ("icons", {"path", "size"}, {"path", "size", "scale"}),
        ("screenshots", {"path", "locale"}, {"path", "locale", "caption"}),
    ):
        if key not in manifest:
            continue
        items = _array(manifest[key], key,
                       maximum=16 if key == "icons" else 32)
        for index, item in enumerate(items):
            entry = _object(item, f"{key}[{index}]", required_keys, allowed_keys)
            validate_package_path(entry["path"], f"{key}[{index}].path")
            if key == "icons":
                size = entry["size"]
                if type(size) is not int or not 16 <= size <= 1024:
                    fail(f"icons[{index}].size must be in 16..1024")
                if "scale" in entry and entry["scale"] not in (1, 2, 3):
                    fail(f"icons[{index}].scale must be 1, 2, or 3")
            else:
                locale = _string(entry["locale"], f"screenshots[{index}].locale",
                                 maximum=35)
                if not LOCALE_RE.fullmatch(locale):
                    fail(f"screenshots[{index}].locale is invalid")
                if "caption" in entry:
                    _string(entry["caption"],
                            f"screenshots[{index}].caption", maximum=256)

    if not require_files:
        if "files" in manifest:
            fail("app.json must omit the generated files inventory")
        return

    files = _array(manifest["files"], "files", minimum=1, maximum=4094)
    inventory: dict[str, tuple[int, str]] = {}
    folded: set[str] = set()
    ordered_paths: list[str] = []
    for index, item in enumerate(files):
        entry = _object(item, f"files[{index}]", {"path", "size", "sha256"})
        path = validate_package_path(entry["path"], f"files[{index}].path")
        if path in inventory:
            fail(f"files contains repeated path {path}")
        folded_path = path.casefold()
        if folded_path in folded:
            fail(f"files contains a case-folding path collision at {path}")
        folded.add(folded_path)
        size = entry["size"]
        if type(size) is not int or not 0 <= size <= MAX_EXPANDED_BYTES:
            fail(f"files[{index}].size is outside the v1 limit")
        digest = _string(entry["sha256"], f"files[{index}].sha256", maximum=64)
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            fail(f"files[{index}].sha256 must be lower-case SHA-256 hex")
        inventory[path] = (size, digest)
        ordered_paths.append(path)
    if ordered_paths != sorted(ordered_paths, key=lambda item: item.encode("utf-8")):
        fail("files must be sorted by UTF-8 path bytes")

    expected_names = set(inventory)
    for path in source_paths:
        if path not in expected_names:
            fail(f"build source is absent from files inventory: {path}")
    for item in includes:
        include_path = validate_package_path(
            item, "build.includeDirs[]", allow_root_directory=True
        )
        if not any(path.startswith(include_path.rstrip("/") + "/")
                   for path in expected_names):
            fail(f"include directory has no inventoried members: {include_path}")
    for key in ("icons", "screenshots"):
        for index, item in enumerate(manifest.get(key, [])):
            path = item["path"]
            if path not in expected_names:
                fail(f"{key}[{index}].path is absent from files inventory: {path}")
    if file_names is not None and expected_names != file_names:
        missing = expected_names - file_names
        extra = file_names - expected_names
        if missing:
            fail(f"archive is missing inventoried members: {', '.join(sorted(missing))}")
        if extra:
            fail(f"archive has unlisted members: {', '.join(sorted(extra))}")


def _hash_file(path: Path, *, limit: int | None = MAX_EXPANDED_BYTES
               ) -> tuple[int, str]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as source:
        while chunk := source.read(CHUNK_SIZE):
            size += len(chunk)
            if limit is not None and size > limit:
                fail(f"file exceeds package member limit: {path}")
            digest.update(chunk)
    return size, digest.hexdigest()


def _is_link_or_reparse_point(path: Path,
                              metadata: os.stat_result | None = None) -> bool:
    details = metadata if metadata is not None else path.lstat()
    if stat.S_ISLNK(details.st_mode):
        return True
    reparse_flag = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    if getattr(details, "st_file_attributes", 0) & reparse_flag:
        return True
    is_junction = getattr(path, "is_junction", None)
    return bool(is_junction and is_junction())


def _collect_project_files(root: Path) -> list[tuple[str, Path]]:
    allowed = {"app.json", *PACKAGE_ROOTS}
    for entry in root.iterdir():
        if entry.name not in allowed:
            fail(f"project root contains unsupported entry: {entry.name}")
        if _is_link_or_reparse_point(entry):
            fail(f"project root entry must not be a link or reparse point: {entry.name}")
    app_json = root / "app.json"
    if not app_json.is_file():
        fail("project directory must contain a regular app.json")

    collected: list[tuple[str, Path]] = []
    for directory_name in PACKAGE_ROOTS:
        directory = root / directory_name
        if not directory.exists():
            continue
        if not directory.is_dir():
            fail(f"{directory_name} must be a directory")
        for current, dirs, names in os.walk(directory, followlinks=False):
            current_path = Path(current)
            for dirname in list(dirs):
                child = current_path / dirname
                if _is_link_or_reparse_point(child):
                    fail(f"package directories must not be links or reparse points: {child}")
            dirs.sort()
            for filename in sorted(names):
                child = current_path / filename
                metadata = child.lstat()
                if (_is_link_or_reparse_point(child, metadata) or
                        not stat.S_ISREG(metadata.st_mode)):
                    fail(f"package members must be regular files: {child}")
                relative = child.relative_to(root).as_posix()
                validate_package_path(relative, "project member path")
                collected.append((relative, child))
                if len(collected) + 1 > MAX_MEMBERS:
                    fail(f"package exceeds the {MAX_MEMBERS}-member limit")
    collected.sort(key=lambda item: item[0].encode("utf-8"))
    folded: set[str] = set()
    for name, _ in collected:
        if name.casefold() in folded:
            fail(f"project contains a case-folding path collision: {name}")
        folded.add(name.casefold())
    if not collected:
        fail("project must contain at least one member under src/, include/, or assets/")
    return collected


def _zip_info(name: str, compression: int) -> zipfile.ZipInfo:
    info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
    info.compress_type = compression
    info.create_system = 3
    info.external_attr = (stat.S_IFREG | 0o644) << 16
    return info


def pack_project(project: Path, output: Path) -> None:
    root = project.resolve(strict=True)
    if not root.is_dir():
        fail("project path must be a directory")
    if output.is_symlink():
        fail("output path must not be a symlink")
    output = output.resolve(strict=False)
    try:
        output.relative_to(root)
    except ValueError:
        pass
    else:
        fail("output file must be outside the source project directory")
    if not str(output).lower().endswith(".osapp.zip"):
        fail("output name must end in .osapp.zip")

    members = _collect_project_files(root)
    app_json_path = root / "app.json"
    try:
        with app_json_path.open("rb") as source:
            source_bytes = source.read(MAX_MANIFEST_BYTES + 1)
    except OSError as exc:
        fail(f"cannot read app.json: {exc}")
    manifest = _decode_manifest(source_bytes, "app.json")
    _validate_manifest(manifest, require_files=False)

    total_expanded = 0
    inventory = []
    for name, path in members:
        size, digest = _hash_file(path)
        total_expanded += size
        if total_expanded > MAX_EXPANDED_BYTES:
            fail("project exceeds the expanded package size limit")
        inventory.append({"path": name, "size": size, "sha256": digest})
    manifest["files"] = inventory
    _validate_manifest(manifest, require_files=True,
                       file_names={name for name, _ in members})
    manifest_bytes = _canonical_manifest(manifest)
    if len(manifest_bytes) > MAX_MANIFEST_BYTES:
        fail("generated manifest exceeds the v1 manifest size limit")
    if total_expanded + len(manifest_bytes) > MAX_EXPANDED_BYTES:
        fail("project and manifest exceed the expanded package size limit")

    output.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary_name = tempfile.mkstemp(
        prefix=output.name + ".", suffix=".tmp", dir=output.parent
    )
    os.close(fd)
    temporary = Path(temporary_name)
    try:
        with zipfile.ZipFile(
            temporary,
            mode="w",
            compression=zipfile.ZIP_DEFLATED,
            compresslevel=9,
            allowZip64=False,
        ) as archive:
            archive.writestr(_zip_info("manifest.json", zipfile.ZIP_DEFLATED),
                             manifest_bytes)
            for name, path in members:
                info = _zip_info(name, zipfile.ZIP_DEFLATED)
                with path.open("rb") as source, archive.open(info, mode="w") as dest:
                    shutil.copyfileobj(source, dest, length=CHUNK_SIZE)
        archive_bytes = temporary.stat().st_size
        if archive_bytes > MAX_ARCHIVE_BYTES:
            fail("compressed package exceeds the 64 MiB v1 limit")
        verify_package(temporary, announce=False)
        os.replace(temporary, output)
    finally:
        try:
            temporary.unlink()
        except FileNotFoundError:
            pass
    print(f"Created unsigned developer package: {output}")
    print(f"Application: {manifest['id']} {manifest['version']}")
    print(f"Members: {len(members) + 1}; expanded payload: {total_expanded} bytes")


def _validate_zip_members(archive: zipfile.ZipFile) -> dict[str, zipfile.ZipInfo]:
    infos = archive.infolist()
    if not 1 <= len(infos) <= MAX_MEMBERS:
        fail(f"archive must contain 1..{MAX_MEMBERS} members")
    names: dict[str, zipfile.ZipInfo] = {}
    folded: set[str] = set()
    expanded = 0
    compressed = 0
    for info in infos:
        name = validate_package_path(info.filename, "ZIP member path") \
            if info.filename not in ("manifest.json", SIGNATURE_PATH) \
            else info.filename
        if info.is_dir():
            fail(f"explicit directory entries are not allowed: {name}")
        if name in names:
            fail(f"ZIP contains duplicate member: {name}")
        if name.casefold() in folded:
            fail(f"ZIP contains a case-folding path collision: {name}")
        names[name] = info
        folded.add(name.casefold())
        if info.flag_bits & (0x0001 | 0x0040 | 0x2000):
            fail(f"encrypted ZIP member is not allowed: {name}")
        allowed_flag_bits = 0x0808  # UTF-8 names and data descriptors.
        if info.compress_type == zipfile.ZIP_DEFLATED:
            allowed_flag_bits |= 0x0006  # Deflate compression-level hints.
        if info.flag_bits & ~allowed_flag_bits:
            fail(f"unsupported ZIP general-purpose flags: {name}")
        if any(ord(character) > 0x7F for character in name) and not (
            info.flag_bits & 0x800
        ):
            fail(f"non-ASCII ZIP paths must use the UTF-8 flag: {name}")
        if info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            fail(f"unsupported ZIP compression method for {name}")
        if info.extract_version > 20:
            fail(f"ZIP64 or unsupported ZIP feature is not allowed: {name}")
        if info.file_size < 0 or info.file_size > MAX_EXPANDED_BYTES:
            fail(f"ZIP member exceeds the expanded size limit: {name}")
        if info.file_size and info.compress_size == 0:
            fail(f"invalid zero-length compressed member: {name}")
        if (info.compress_size and
                info.file_size / info.compress_size > MAX_COMPRESSION_RATIO):
            fail(f"ZIP member exceeds the compression ratio limit: {name}")
        if info.create_system == 3:
            mode = (info.external_attr >> 16) & 0xFFFF
            kind = stat.S_IFMT(mode)
            if kind not in (0, stat.S_IFREG):
                fail(f"non-regular ZIP member is not allowed: {name}")
        expanded += info.file_size
        compressed += info.compress_size
        if expanded > MAX_EXPANDED_BYTES:
            fail("archive exceeds the 256 MiB expanded size limit")
        if compressed > MAX_ARCHIVE_BYTES:
            fail("archive exceeds the 64 MiB compressed size limit")

    if "manifest.json" not in names:
        fail("archive has no root manifest.json")
    if len(names) != len(infos):
        fail("archive contains duplicate members")
    return names


def _read_zip_member_bounded(archive: zipfile.ZipFile,
                             info: zipfile.ZipInfo,
                             max_size: int) -> bytes:
    chunks: list[bytes] = []
    size = 0
    try:
        with archive.open(info, "r") as member:
            while True:
                chunk = member.read(min(CHUNK_SIZE, max_size - size + 1))
                if not chunk:
                    break
                size += len(chunk)
                if size > max_size:
                    fail(f"expanded member exceeds size limit: {info.filename}")
                chunks.append(chunk)
    except (OSError, zipfile.BadZipFile, RuntimeError, zlib.error) as exc:
        fail(f"cannot read ZIP member {info.filename}: {exc}")
    if size != info.file_size:
        fail(f"uncompressed size mismatch for {info.filename}")
    return b"".join(chunks)


def _decode_signature(data: bytes) -> tuple[str, bytes]:
    if len(data) > MAX_SIGNATURE_BYTES:
        fail("signature metadata exceeds the 16 KiB v1 limit")
    signature_record = _decode_manifest(data, SIGNATURE_PATH)
    if data != _canonical_manifest(signature_record):
        fail("signature metadata is not in canonical v1 encoding")
    record = _object(
        signature_record, SIGNATURE_PATH,
        {"format", "formatVersion", "algorithm", "keyId", "signature"},
    )
    if record["format"] != "org.os.app.signature":
        fail("signature format is not org.os.app.signature")
    if type(record["formatVersion"]) is not int or record["formatVersion"] != 1:
        fail("signature formatVersion must be 1")
    if record["algorithm"] != "ed25519":
        fail("signature algorithm must be ed25519")
    key_id = _string(record["keyId"], "signature keyId", maximum=128)
    if not SIGNATURE_KEY_ID_RE.fullmatch(key_id):
        fail("signature keyId has an invalid format")
    encoded = _string(record["signature"], "signature signature", maximum=128)
    try:
        signature = base64.b64decode(encoded, validate=True)
    except (ValueError, binascii.Error) as exc:
        fail(f"signature is not valid base64: {exc}")
    if len(signature) != 64 or base64.b64encode(signature).decode("ascii") != encoded:
        fail("Ed25519 signature must be the canonical base64 encoding of 64 bytes")
    return key_id, signature


def _hash_zip_member(archive: zipfile.ZipFile,
                     info: zipfile.ZipInfo,
                     max_size: int) -> tuple[int, str]:
    digest = hashlib.sha256()
    size = 0
    try:
        with archive.open(info, "r") as member:
            while True:
                chunk = member.read(min(CHUNK_SIZE, max_size - size + 1))
                if not chunk:
                    break
                size += len(chunk)
                if size > max_size:
                    fail(f"expanded member exceeds size limit: {info.filename}")
                digest.update(chunk)
    except (OSError, zipfile.BadZipFile, RuntimeError, zlib.error) as exc:
        fail(f"cannot read ZIP member {info.filename}: {exc}")
    if size != info.file_size:
        fail(f"uncompressed size mismatch for {info.filename}")
    return size, digest.hexdigest()


def _extract_verified_zip_member(archive: zipfile.ZipFile,
                                 info: zipfile.ZipInfo,
                                 extract_root: Path,
                                 relative: PurePosixPath,
                                 max_size: int) -> tuple[int, str]:
    root_metadata = extract_root.lstat()
    if (_is_link_or_reparse_point(extract_root, root_metadata) or
            not stat.S_ISDIR(root_metadata.st_mode)):
        fail("extraction staging root changed or is not a directory")
    parent = extract_root
    for component in relative.parts[:-1]:
        parent = parent / component
        try:
            parent.mkdir()
        except FileExistsError:
            pass
        parent_metadata = parent.lstat()
        if (_is_link_or_reparse_point(parent, parent_metadata) or
                not stat.S_ISDIR(parent_metadata.st_mode)):
            fail(f"unsafe extraction parent for {info.filename}")
    destination = parent / relative.parts[-1]
    try:
        destination_metadata = destination.lstat()
    except FileNotFoundError:
        destination_metadata = None
    if (destination_metadata is not None and
            _is_link_or_reparse_point(destination, destination_metadata)):
        fail(f"extraction destination is a link or reparse point: {info.filename}")
    digest = hashlib.sha256()
    size = 0
    try:
        with archive.open(info, "r") as member, destination.open("xb") as output:
            while True:
                chunk = member.read(min(CHUNK_SIZE, max_size - size + 1))
                if not chunk:
                    break
                size += len(chunk)
                if size > max_size:
                    fail(f"expanded member exceeds size limit: {info.filename}")
                digest.update(chunk)
                output.write(chunk)
    except (OSError, zipfile.BadZipFile, RuntimeError, zlib.error) as exc:
        fail(f"cannot extract ZIP member {info.filename}: {exc}")
    if size != info.file_size:
        fail(f"uncompressed size mismatch for {info.filename}")
    return size, digest.hexdigest()


def _verify_package_contents(path: Path, *, announce: bool = True,
                             extract_to: Path | None = None,
                             trusted_keys: dict[str, object] | None = None,
                             signature_status: list[str | None] | None = None
                             ) -> dict[str, object]:
    extract_root: Path | None = None
    if extract_to is not None:
        try:
            extract_metadata = extract_to.lstat()
        except OSError as exc:
            fail(f"cannot inspect extraction staging root: {exc}")
        if _is_link_or_reparse_point(extract_to, extract_metadata):
            fail("extraction staging root must not be a link or reparse point")
        if not stat.S_ISDIR(extract_metadata.st_mode):
            fail("extraction staging root must be a directory")
        try:
            if next(extract_to.iterdir(), None) is not None:
                fail("extraction staging root must be empty")
            extract_root = extract_to.resolve(strict=True)
        except OSError as exc:
            fail(f"cannot prepare extraction staging root: {exc}")

    package = path.resolve(strict=True)
    if not package.is_file():
        fail("package path must be a regular file")
    if package.stat().st_size > MAX_ARCHIVE_BYTES:
        fail("compressed package exceeds the 64 MiB v1 limit")
    try:
        archive = zipfile.ZipFile(package, mode="r", allowZip64=False)
    except (OSError, zipfile.BadZipFile) as exc:
        fail(f"cannot open ZIP package: {exc}")
    with archive:
        members = _validate_zip_members(archive)
        manifest_info = members["manifest.json"]
        if manifest_info.file_size > MAX_MANIFEST_BYTES:
            fail("manifest.json exceeds the v1 manifest size limit")
        manifest_bytes = _read_zip_member_bounded(
            archive, manifest_info, manifest_info.file_size
        )
        manifest = _decode_manifest(manifest_bytes, "manifest.json")
        if manifest_bytes != _canonical_manifest(manifest):
            fail("manifest.json is not in canonical v1 encoding")
        payload_names = set(members) - {"manifest.json", SIGNATURE_PATH}
        _validate_manifest(manifest, require_files=True, file_names=payload_names)
        signature_key_id = None
        signature_bytes = None
        signature_info = members.get(SIGNATURE_PATH)
        if signature_info is not None:
            if signature_info.file_size > MAX_SIGNATURE_BYTES:
                fail("signature metadata exceeds the 16 KiB v1 limit")
            signature_key_id, signature_bytes = _decode_signature(
                _read_zip_member_bounded(
                    archive, signature_info, MAX_SIGNATURE_BYTES
                )
            )
            if not trusted_keys or signature_key_id not in trusted_keys:
                fail(
                    f"signed package key {signature_key_id} is not in the "
                    "supplied trusted key set"
                )
        inventory = {
            item["path"]: (item["size"], item["sha256"])
            for item in manifest["files"]
        }
        actual_expanded = len(manifest_bytes)
        for name in sorted(payload_names, key=lambda item: item.encode("utf-8")):
            info = members[name]
            expected_size, expected_digest = inventory[name]
            if expected_size != info.file_size:
                fail(f"manifest and ZIP sizes disagree for {name}")
            remaining = MAX_EXPANDED_BYTES - actual_expanded
            if info.file_size > remaining:
                fail("archive exceeds the 256 MiB actual expanded size limit")
            if extract_root is None:
                actual_size, actual_digest = _hash_zip_member(
                    archive, info, min(info.file_size, remaining)
                )
            else:
                relative = PurePosixPath(name)
                actual_size, actual_digest = _extract_verified_zip_member(
                    archive, info, extract_root, relative,
                    min(info.file_size, remaining)
                )
            if actual_size != expected_size:
                fail(f"uncompressed size mismatch for {name}")
            if actual_digest != expected_digest:
                fail(f"SHA-256 mismatch for {name}")
            actual_expanded += actual_size
        if signature_key_id is not None:
            InvalidSignature, _, _, Ed25519PublicKey = _ed25519_crypto()
            public_key = trusted_keys[signature_key_id]
            if not isinstance(public_key, Ed25519PublicKey):
                fail(f"trusted key {signature_key_id} is not an Ed25519 public key")
            try:
                public_key.verify(
                    signature_bytes,
                    _signature_message(manifest_bytes, manifest),
                )
            except InvalidSignature:
                fail(f"Ed25519 signature verification failed for key {signature_key_id}")
        if signature_status is not None:
            signature_status[:] = [signature_key_id]
    if announce:
        _announce_package_verification(manifest, signature_key_id)
    return manifest


def _announce_package_verification(manifest: dict[str, object],
                                   signature_key_id: str | None = None) -> None:
    print("Package structure, CRCs, manifest, and file hashes: PASS")
    print(f"Application: {manifest['id']} {manifest['version']}")
    if signature_key_id is None:
        print("Trust: unsigned developer input; not a trusted install")
    else:
        print(f"Trust: Ed25519 signature verified for trusted key {signature_key_id}")


def verify_package(path: Path, *, announce: bool = True,
                   extract_to: Path | None = None,
                   trusted_keys: dict[str, object] | None = None,
                   signature_status: list[str | None] | None = None
                   ) -> dict[str, object]:
    if extract_to is None:
        return _verify_package_contents(
            path, announce=announce, trusted_keys=trusted_keys,
            signature_status=signature_status,
        )

    target = Path(extract_to)
    try:
        target_metadata = target.lstat()
    except OSError as exc:
        fail(f"cannot inspect extraction staging root: {exc}")
    if _is_link_or_reparse_point(target, target_metadata):
        fail("extraction staging root must not be a link or reparse point")
    if not stat.S_ISDIR(target_metadata.st_mode):
        fail("extraction staging root must be a directory")
    try:
        if next(target.iterdir(), None) is not None:
            fail("extraction staging root must be empty")
        parent = target.parent.resolve(strict=True)
    except OSError as exc:
        fail(f"cannot prepare extraction staging root: {exc}")
    if not target.name:
        fail("extraction staging root must have a final path component")
    target = parent / target.name
    stage_root = Path(tempfile.mkdtemp(
        prefix=f".{target.name}.stage-", dir=parent
    ))
    target_removed = False
    committed = False
    try:
        manifest = _verify_package_contents(
            path, announce=False, extract_to=stage_root,
            trusted_keys=trusted_keys, signature_status=signature_status,
        )
        current_metadata = target.lstat()
        if (_is_link_or_reparse_point(target, current_metadata) or
                not stat.S_ISDIR(current_metadata.st_mode) or
                next(target.iterdir(), None) is not None):
            fail("extraction staging root changed during verification")
        target.rmdir()
        target_removed = True
        os.replace(stage_root, target)
        committed = True
    except BaseException:
        if target_removed and not target.exists():
            try:
                target.mkdir()
            except OSError:
                pass
        raise
    finally:
        if not committed:
            shutil.rmtree(stage_root, ignore_errors=True)
    if announce:
        signature_key_id = (
            signature_status[0] if signature_status else None
        )
        _announce_package_verification(manifest, signature_key_id)
    return manifest


def sign_package(package_path: Path, output_path: Path,
                 private_key_path: Path, key_id: str) -> None:
    if not SIGNATURE_KEY_ID_RE.fullmatch(key_id):
        fail("key ID must contain 1..128 ASCII letters, digits, '.', '_', ':', or '-'")
    package = package_path.resolve(strict=True)
    if not package.is_file():
        fail("package path must be a regular file")
    output = output_path.absolute()
    if output == package or output.resolve(strict=False) == package:
        fail("signed output must not overwrite the input package")
    if output.is_symlink():
        fail("signed output path must not be a symlink")
    if not str(output).lower().endswith(".osapp.zip"):
        fail("signed output name must end in .osapp.zip")

    # This also rejects an already signed input: signing is an explicit step
    # over a verified unsigned developer package, never a signature rewrite.
    manifest = verify_package(package, announce=False)
    private_key = _load_ed25519_private_key(private_key_path)
    public_key = private_key.public_key()
    _, _, _, Ed25519PublicKey = _ed25519_crypto()
    if not isinstance(public_key, Ed25519PublicKey):
        fail("signing private key did not produce an Ed25519 public key")

    with zipfile.ZipFile(package, mode="r", allowZip64=False) as source_archive:
        source_members = _validate_zip_members(source_archive)
        if SIGNATURE_PATH in source_members:
            fail("input package is already signed")
        manifest_bytes = _read_zip_member_bounded(
            source_archive, source_members["manifest.json"], MAX_MANIFEST_BYTES
        )
        signature = private_key.sign(_signature_message(manifest_bytes, manifest))
        signature_record = {
            "format": "org.os.app.signature",
            "formatVersion": 1,
            "algorithm": "ed25519",
            "keyId": key_id,
            "signature": base64.b64encode(signature).decode("ascii"),
        }
        signature_bytes = _canonical_manifest(signature_record)
        if len(signature_bytes) > MAX_SIGNATURE_BYTES:
            fail("generated signature metadata exceeds the 16 KiB v1 limit")

        output.parent.mkdir(parents=True, exist_ok=True)
        fd, temporary_name = tempfile.mkstemp(
            prefix=output.name + ".", suffix=".tmp", dir=output.parent
        )
        os.close(fd)
        temporary = Path(temporary_name)
        committed = False
        try:
            try:
                with zipfile.ZipFile(
                    temporary, mode="w", compression=zipfile.ZIP_DEFLATED,
                    compresslevel=9, allowZip64=False,
                ) as signed_archive:
                    names = ["manifest.json"] + [
                        item["path"] for item in manifest["files"]
                    ]
                    for name in names:
                        source_info = source_members[name]
                        destination_info = _zip_info(
                            name, zipfile.ZIP_DEFLATED
                        )
                        with (source_archive.open(source_info, "r") as source,
                              signed_archive.open(destination_info, "w") as dest):
                            shutil.copyfileobj(source, dest, length=CHUNK_SIZE)
                    signed_archive.writestr(
                        _zip_info(SIGNATURE_PATH, zipfile.ZIP_DEFLATED),
                        signature_bytes,
                    )
            except (OSError, zipfile.BadZipFile, RuntimeError, zlib.error) as exc:
                fail(f"cannot create signed package: {exc}")
            if temporary.stat().st_size > MAX_ARCHIVE_BYTES:
                fail("signed package exceeds the 64 MiB compressed size limit")
            verify_package(
                temporary, announce=False,
                trusted_keys={key_id: public_key},
            )
            os.replace(temporary, output)
            committed = True
        finally:
            if not committed:
                try:
                    temporary.unlink()
                except FileNotFoundError:
                    pass

    print(f"Signed package: {output}")
    print(f"Trusted key ID: {key_id}")
    print("Signature: Ed25519 over canonical manifest and inventoried files")


def _build_environment() -> dict[str, str]:
    environment = os.environ.copy()
    for name in (
        "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH",
        "LIBRARY_PATH", "COMPILER_PATH", "GCC_EXEC_PREFIX",
        "CCC_OVERRIDE_OPTIONS", "CLANG_CONFIG_FILE", "CLANG_CONFIG_FILE_USER",
        "CLANG_CONFIG_FILE_SYSTEM", "SDKROOT",
    ):
        environment.pop(name, None)
    environment["LC_ALL"] = "C"
    environment["LANG"] = "C"
    return environment


def _stage_os_abi(repository: Path, destination: Path) -> Path:
    source = repository / "kernel/include/abi"
    if not source.is_dir() or _is_link_or_reparse_point(source):
        fail(f"missing OS public ABI headers: {source}")
    for current, directories, files in os.walk(source, followlinks=False):
        current_path = Path(current)
        for name in [*directories, *files]:
            entry = current_path / name
            if _is_link_or_reparse_point(entry):
                fail(f"OS ABI SDK contains a link or reparse point: {entry}")
    destination.mkdir(parents=True)
    shutil.copytree(source, destination / "abi")
    return destination


def build_package(package_path: Path, output_path: Path, target_isa: str,
                  clang: Path, linker: Path, *, announce: bool = True,
                  sdk_include_root: Path | None = None,
                  trusted_keys: dict[str, object] | None = None) -> None:
    package = package_path.resolve(strict=True)
    if not package.is_file():
        fail("package path must be a regular file")
    output = output_path.absolute()
    if package == output.resolve(strict=False):
        fail("build output must not overwrite the source package")

    repository = Path(__file__).resolve().parent.parent
    isa_settings = {
        "x86_64": {
            "triple": TARGET_TRIPLES["x86_64"],
            "startup": repository / "kernel/user/os_app_start_x86_64.S",
            "linker_script": repository / "kernel/user/os_app_x86_64.ld",
        },
        "aarch64": {
            "triple": TARGET_TRIPLES["aarch64"],
            "startup": repository / "kernel/user/os_app_start_aarch64.S",
            "linker_script": repository / "kernel/user/os_app_aarch64.ld",
        },
    }
    settings = isa_settings[target_isa]
    clang_path = clang.resolve(strict=True)
    linker_path = linker.resolve(strict=True)
    if not clang_path.is_file() or not linker_path.is_file():
        fail("clang and ld.lld must name regular executable files")
    for support_file in (settings["startup"], settings["linker_script"]):
        if not support_file.is_file():
            fail(f"missing OS-owned build input: {support_file}")

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="osapp-build-", dir=output.parent) as temp:
        build_root = Path(temp)
        source_root = build_root / "package"
        source_root.mkdir()
        signature_status: list[str | None] = []
        manifest = verify_package(
            package, announce=False, extract_to=source_root,
            trusted_keys=trusted_keys, signature_status=signature_status,
        )
        build = manifest["build"]
        if target_isa not in build["targetISAs"]:
            fail(f"package does not declare target ISA {target_isa}")

        object_root = build_root / "objects"
        object_root.mkdir()
        if sdk_include_root is None:
            sdk_include_root = _stage_os_abi(
                repository, build_root / "os-sdk")
        elif not (sdk_include_root / "abi").is_dir():
            fail("staged OS ABI SDK is missing its abi/ directory")
        flags = [
            f"--target={settings['triple']}", "-std=c17", "-O2", "-Wall", "-Wextra",
            "-ffreestanding", "-fno-stack-protector", "-fno-pic", "-mcmodel=small",
            "-nostdlib",
        ]
        include_dirs = [sdk_include_root]
        include_dirs.extend(
            source_root.joinpath(*PurePosixPath(item).parts)
            for item in build["includeDirs"]
        )
        for include_dir in include_dirs:
            flags.extend(("-I", str(include_dir)))
        flags.append("-c")

        environment = _build_environment()
        startup_object = object_root / "os_app_start.o"
        subprocess.run(
            [str(clang_path), *flags, "-o", str(startup_object),
             str(settings["startup"])],
            cwd=repository, env=environment, check=True,
        )
        objects = [startup_object]
        for index, source in enumerate(build["sources"]):
            source_path = source_root.joinpath(*PurePosixPath(source).parts)
            object_path = object_root / f"source-{index}.o"
            subprocess.run(
                [str(clang_path), *flags, "-o", str(object_path), str(source_path)],
                cwd=repository, env=environment, check=True,
            )
            objects.append(object_path)

        temporary_output = build_root / "application.elf"
        subprocess.run(
            [str(linker_path), "-T", str(settings["linker_script"]),
             "-o", str(temporary_output), *(str(item) for item in objects)],
            cwd=repository, env=environment, check=True,
        )
        os.replace(temporary_output, output)

    if announce:
        print(f"Built {manifest['id']} {manifest['version']} for {target_isa}: {output}")
        if signature_status and signature_status[0] is not None:
            print(f"Signature: verified with trusted key {signature_status[0]}")
        else:
            print("Trust: unsigned developer input; this command does not install or authorize it")


def build_package_all(package_path: Path, output_dir: Path, clang: Path,
                      linker: Path, *,
                      trusted_keys: dict[str, object] | None = None) -> None:
    package = package_path.resolve(strict=True)
    if not package.is_file():
        fail("package path must be a regular file")

    output = output_dir.absolute()
    if not output.name:
        fail("build output directory must have a final path component")
    output.parent.mkdir(parents=True, exist_ok=True)
    output = output.parent.resolve(strict=True) / output.name
    try:
        output.lstat()
    except FileNotFoundError:
        pass
    else:
        fail("build output directory must not already exist")

    repository = Path(__file__).resolve().parent.parent
    tool_paths = {
        "clang": clang.resolve(strict=True),
        "ld.lld": linker.resolve(strict=True),
    }
    for role, path in tool_paths.items():
        if not path.is_file():
            fail(f"{role} must name a regular executable file")

    startup_inputs = {
        "x86_64": [
            repository / "kernel/user/os_app_start_x86_64.S",
            repository / "kernel/user/os_app_x86_64.ld",
        ],
        "aarch64": [
            repository / "kernel/user/os_app_start_aarch64.S",
            repository / "kernel/user/os_app_aarch64.ld",
        ],
    }
    with tempfile.TemporaryDirectory(
            prefix=".osapp-matrix-", dir=output.parent) as temporary:
        package_snapshot = Path(temporary) / "source.osapp.zip"
        shutil.copyfile(package, package_snapshot)
        signature_status: list[str | None] = []
        manifest = verify_package(
            package_snapshot, announce=False, trusted_keys=trusted_keys,
            signature_status=signature_status,
        )
        targets = manifest["build"]["targetISAs"]
        staged = Path(temporary) / "artifacts"
        staged.mkdir()
        sdk_include_root = _stage_os_abi(
            repository, Path(temporary) / "os-sdk")
        for target_isa in targets:
            build_package(
                package_snapshot, staged / f"{target_isa}.elf", target_isa,
                clang, linker, announce=False,
                sdk_include_root=sdk_include_root, trusted_keys=trusted_keys)

        package_size, package_sha256 = _hash_file(
            package_snapshot, limit=MAX_ARCHIVE_BYTES)
        artifact_records = []
        for target_isa in targets:
            artifact_path = staged / f"{target_isa}.elf"
            artifact_size, artifact_sha256 = _hash_file(
                artifact_path, limit=None)
            artifact_records.append({
                "targetISA": target_isa,
                "targetTriple": TARGET_TRIPLES[target_isa],
                "path": artifact_path.name,
                "size": artifact_size,
                "sha256": artifact_sha256,
            })

        tool_records = []
        for role, path in tool_paths.items():
            size, digest = _hash_file(path, limit=None)
            tool_records.append({"role": role, "size": size, "sha256": digest})

        abi_inputs = sorted(
            (sdk_include_root / "abi").rglob("*"),
            key=lambda path: path.relative_to(sdk_include_root).as_posix().encode("utf-8"),
        )
        os_input_records = []
        for path in abi_inputs:
            if not path.is_file():
                continue
            size, digest = _hash_file(path, limit=None)
            relative_path = Path("kernel/include/abi") / path.relative_to(
                sdk_include_root / "abi")
            os_input_records.append({
                "path": relative_path.as_posix(),
                "size": size,
                "sha256": digest,
            })
        for path in (path for target in targets
                     for path in startup_inputs[target]):
            if not path.is_file():
                fail(f"missing OS-owned build input: {path}")
            size, digest = _hash_file(path, limit=None)
            os_input_records.append({
                "path": path.relative_to(repository).as_posix(),
                "size": size,
                "sha256": digest,
            })
        os_input_records.sort(key=lambda item: item["path"].encode("utf-8"))

        build_record = {
            "format": "org.os.app.build-matrix",
            "formatVersion": 1,
            "application": {
                "id": manifest["id"],
                "version": manifest["version"],
                "abi": manifest["abi"],
            },
            "sourcePackage": {
                "size": package_size,
                "sha256": package_sha256,
            },
            "packageSignature": (
                {"status": "verified", "keyId": signature_status[0]}
                if signature_status and signature_status[0] is not None
                else {"status": "absent"}
            ),
            "recipe": manifest["build"]["recipe"],
            "toolExecutables": tool_records,
            "osBuildInputs": os_input_records,
            "artifacts": artifact_records,
            "trust": "build-input-only; no installation or permission grant",
        }
        (staged / "build-record.json").write_bytes(
            _canonical_manifest(build_record))

        try:
            output.lstat()
        except FileNotFoundError:
            pass
        else:
            fail("build output directory appeared during the build")
        os.rename(staged, output)

    print(f"Built {manifest['id']} {manifest['version']} for:")
    for target_isa in targets:
        print(f"  {target_isa}: {output / f'{target_isa}.elf'}")
    print(f"Published complete ISA build matrix: {output}")
    if signature_status and signature_status[0] is not None:
        print(f"Signature: verified with trusted key {signature_status[0]}")
    else:
        print("Trust: unsigned developer input; this command does not install or authorize it")


def create_sideload_capsule(elf_path: Path, application_id: str,
                            display_name: str, target_isa: str,
                            output: Path) -> None:
    """Wrap an already-built OS-native ELF for the local Settings sideload."""
    if not APP_ID_RE.fullmatch(application_id):
        fail("id must be a lower-case reverse-DNS application ID")
    _string(display_name, "display-name", maximum=128)
    if any(ord(character) < 0x20 or ord(character) > 0x7E
           for character in display_name):
        fail("display-name must use printable ASCII")
    if target_isa not in TARGET_ISAS:
        fail("isa must be x86_64 or aarch64")
    try:
        source_info = elf_path.lstat()
    except OSError as exc:
        fail(f"cannot inspect ELF input: {exc}")
    if stat.S_ISLNK(source_info.st_mode) or not stat.S_ISREG(source_info.st_mode):
        fail("ELF input must be a regular, non-symlink file")
    if not 64 <= source_info.st_size <= SIDELOAD_MAX_ELF_BYTES:
        fail(f"ELF input must be 64..{SIDELOAD_MAX_ELF_BYTES} bytes")
    try:
        with elf_path.open("rb") as source:
            opened_info = os.fstat(source.fileno())
            if not stat.S_ISREG(opened_info.st_mode):
                fail("opened ELF input is not a regular file")
            image = source.read(SIDELOAD_MAX_ELF_BYTES + 1)
    except OSError as exc:
        fail(f"cannot read ELF input: {exc}")
    if len(image) != source_info.st_size or len(image) > SIDELOAD_MAX_ELF_BYTES:
        fail("ELF input changed while it was read or exceeds the size limit")
    if (image[:4] != b"\x7fELF" or len(image) < 64 or
            image[4] != 2 or image[5] != 1 or image[6] != 1):
        fail("ELF input must be a little-endian ELF64 image")
    expected_machine = {"x86_64": 62, "aarch64": 183}[target_isa]
    if struct.unpack_from("<H", image, 18)[0] != expected_machine:
        fail(f"ELF machine does not match requested {target_isa} ISA")
    if OS_NATIVE_ABI_MARKER not in image:
        fail("ELF does not contain the OS-native preview ABI startup marker")

    app_id_field = (application_id.encode("ascii") + b"\0").ljust(129, b"\0")
    display_field = (display_name.encode("ascii") + b"\0").ljust(129, b"\0")
    digest = hashlib.sha256(image).digest()
    total_size = SIDELOAD_HEADER.size + len(image)
    header = SIDELOAD_HEADER.pack(
        SIDELOAD_MAGIC, 1, SIDELOAD_HEADER.size, total_size, len(image),
        app_id_field, display_field, digest,
    )
    if output.suffix.casefold() != ".osbin":
        fail("sideload capsule output must use the .osbin extension")
    output.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary_name = tempfile.mkstemp(
        prefix=output.name + ".", suffix=".tmp", dir=output.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as destination:
            destination.write(header)
            destination.write(image)
            destination.flush()
            os.fsync(destination.fileno())
        os.replace(temporary, output)
    finally:
        try:
            temporary.unlink()
        except FileNotFoundError:
            pass
    print(f"Created local developer sideload capsule: {output}")
    print(f"Application: {application_id} ({display_name})")
    print(f"ISA: {target_isa}; ELF bytes: {len(image)}; SHA-256: {digest.hex()}")
    print("Publisher authenticity is not verified; this does not sign or install the image")


def prepare_sideload_from_package(package_path: Path, target_isa: str,
                                  clang: Path, linker: Path,
                                  output: Path,
                                  trusted_keys: dict[str, object]) -> None:
    """Build a trusted signed package for one ISA and wrap it for local review.

    This is a host-side bridge to the existing user-confirmed developer
    sideload, not an OS publisher installation: the capsule format does not
    carry the package signature or publisher key identity.
    """
    if target_isa not in TARGET_ISAS:
        fail("target-isa must be x86_64 or aarch64")
    if not trusted_keys:
        fail("prepare-sideload requires at least one explicit trusted Ed25519 key")
    output = output.absolute()
    try:
        output.lstat()
    except FileNotFoundError:
        pass
    else:
        fail("sideload output must not already exist")
    if output.suffix.casefold() != ".osbin":
        fail("output must use the .osbin extension")

    signature_status: list[str | None] = []
    manifest = verify_package(
        package_path, announce=False, trusted_keys=trusted_keys,
        signature_status=signature_status,
    )
    if not signature_status or signature_status[0] is None:
        fail("prepare-sideload requires a package signed by an explicit trusted key")
    if target_isa not in manifest["build"]["targetISAs"]:
        fail(f"package does not declare target ISA {target_isa}")
    display_name = manifest["displayName"]
    if any(ord(character) < 0x20 or ord(character) > 0x7E
           for character in display_name):
        fail("current local sideload metadata requires printable ASCII displayName")

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(
            prefix=".osapp-sideload-", dir=output.parent) as temporary:
        staging = Path(temporary)
        elf_path = staging / "application.elf"
        build_package(
            package_path, elf_path, target_isa, clang, linker,
            announce=False, trusted_keys=trusted_keys,
        )
        staged_capsule = staging / "application.osbin"
        create_sideload_capsule(
            elf_path, manifest["id"], display_name, target_isa,
            staged_capsule)
        try:
            # The temporary directory is a sibling on the same volume. A hard
            # link publishes atomically and fails if output appeared after the
            # earlier existence check, so this helper never replaces a file.
            os.link(staged_capsule, output)
        except FileExistsError:
            fail("sideload output appeared during preparation; refusing to overwrite it")

    print(f"Source package signature was verified with trusted key {signature_status[0]}.")
    print("The OS sideload remains publisher-unverified: it receives a local .osbin capsule, not the signed .osapp.zip.")
    print("Copy the capsule to /data/system/sideload.osbin and approve it in Settings to install with no optional capabilities.")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    pack_parser = commands.add_parser("pack", help="pack a source project")
    pack_parser.add_argument("project", type=Path)
    pack_parser.add_argument("--output", required=True, type=Path)
    verify_parser = commands.add_parser(
        "verify", help="verify package structure and optional publisher signature"
    )
    verify_parser.add_argument("package", type=Path)
    verify_parser.add_argument(
        "--trusted-key", action="append", default=[], metavar="KEY_ID=PUBLIC_KEY_PEM",
        help="trusted Ed25519 public key; repeat for a local trust set",
    )
    sign_parser = commands.add_parser(
        "sign", help="sign a verified unsigned package with an Ed25519 key"
    )
    sign_parser.add_argument("package", type=Path)
    sign_parser.add_argument("--private-key", required=True, type=Path)
    sign_parser.add_argument("--key-id", required=True)
    sign_parser.add_argument("--output", required=True, type=Path)
    build_parser = commands.add_parser(
        "build", help="build a package with the fixed OS-owned LLVM recipe"
    )
    build_parser.add_argument("package", type=Path)
    build_parser.add_argument("--target-isa", choices=sorted(TARGET_ISAS), required=True)
    build_parser.add_argument("--clang", type=Path, required=True)
    build_parser.add_argument("--linker", type=Path, required=True)
    build_parser.add_argument("--output", type=Path, required=True)
    build_parser.add_argument(
        "--trusted-key", action="append", default=[], metavar="KEY_ID=PUBLIC_KEY_PEM",
        help="trusted Ed25519 public key; required when building a signed package",
    )
    matrix_parser = commands.add_parser(
        "build-all", help="build every ISA declared by the package"
    )
    matrix_parser.add_argument("package", type=Path)
    matrix_parser.add_argument("--clang", type=Path, required=True)
    matrix_parser.add_argument("--linker", type=Path, required=True)
    matrix_parser.add_argument("--output-dir", type=Path, required=True)
    matrix_parser.add_argument(
        "--trusted-key", action="append", default=[], metavar="KEY_ID=PUBLIC_KEY_PEM",
        help="trusted Ed25519 public key; required when building a signed package",
    )
    sideload_parser = commands.add_parser(
        "sideload-elf",
        help="wrap a precompiled OS-native ELF for the local unverified Settings sideload",
    )
    sideload_parser.add_argument("elf", type=Path)
    sideload_parser.add_argument("--id", required=True)
    sideload_parser.add_argument("--display-name", required=True)
    sideload_parser.add_argument("--isa", choices=sorted(TARGET_ISAS), required=True)
    sideload_parser.add_argument("--output", required=True, type=Path)
    prepare_sideload_parser = commands.add_parser(
        "prepare-sideload",
        help=("verify a signed package, build one ISA, and prepare the "
              "existing local .osbin sideload capsule"),
    )
    prepare_sideload_parser.add_argument("package", type=Path)
    prepare_sideload_parser.add_argument(
        "--target-isa", choices=sorted(TARGET_ISAS), required=True)
    prepare_sideload_parser.add_argument("--clang", type=Path, required=True)
    prepare_sideload_parser.add_argument("--linker", type=Path, required=True)
    prepare_sideload_parser.add_argument("--output", type=Path, required=True)
    prepare_sideload_parser.add_argument(
        "--trusted-key", action="append", required=True,
        metavar="KEY_ID=PUBLIC_KEY_PEM",
        help="trusted Ed25519 public key; repeat for a local trust set",
    )
    args = parser.parse_args(argv)
    try:
        if args.command == "pack":
            pack_project(args.project, args.output)
        elif args.command == "verify":
            trusted_keys = _load_trusted_keys(args.trusted_key)
            verify_package(args.package, trusted_keys=trusted_keys)
        elif args.command == "sign":
            sign_package(args.package, args.output, args.private_key, args.key_id)
        elif args.command == "build":
            trusted_keys = _load_trusted_keys(args.trusted_key)
            build_package(args.package, args.output, args.target_isa,
                          args.clang, args.linker, trusted_keys=trusted_keys)
        elif args.command == "build-all":
            trusted_keys = _load_trusted_keys(args.trusted_key)
            build_package_all(args.package, args.output_dir, args.clang,
                              args.linker, trusted_keys=trusted_keys)
        elif args.command == "sideload-elf":
            create_sideload_capsule(args.elf, args.id, args.display_name,
                                    args.isa, args.output)
        else:
            trusted_keys = _load_trusted_keys(args.trusted_key)
            prepare_sideload_from_package(
                args.package, args.target_isa, args.clang, args.linker,
                args.output, trusted_keys)
    except (PackageError, OSError, zipfile.BadZipFile, zlib.error,
            subprocess.CalledProcessError) as exc:
        if isinstance(exc, subprocess.CalledProcessError):
            print(f"osapp: error: tool exited with status {exc.returncode}",
                  file=sys.stderr)
            return 2
        print(f"osapp: error: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
