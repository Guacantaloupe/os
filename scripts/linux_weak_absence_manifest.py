#!/usr/bin/env python3
"""Create and verify module-specific proof for absent weak Linux imports.

This manifest is build metadata, not a substitute for runtime import policy.
It proves only that a weak undefined import referenced by this exact module is
absent from this exact target Module.symvers export set.
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import sys
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
AUDITOR_PATH = ROOT / "scripts/audit-linux-driver-module.py"


def _load_auditor():
    scripts_directory = str(AUDITOR_PATH.parent)
    if scripts_directory not in sys.path:
        sys.path.insert(0, scripts_directory)
    spec = importlib.util.spec_from_file_location(
        "os_linux_driver_auditor", AUDITOR_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError("cannot load Linux module auditor")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def create_manifest(module_bytes: bytes, symvers_bytes: bytes,
                    weak_imports: set[str], exported_symbols: set[str]
                    ) -> dict[str, Any]:
    """Build the canonical manifest from independently parsed inputs."""
    if not module_bytes or not symvers_bytes:
        raise ValueError("module and Module.symvers must be nonempty")
    if any(not name or "\0" in name for name in weak_imports):
        raise ValueError("weak import names must be nonempty strings")
    absent = sorted(weak_imports - exported_symbols, key=lambda x: x.encode())
    return {
        "schema": "os.linux-weak-absence.v1",
        "module_sha256": sha256_bytes(module_bytes),
        "module_symvers_sha256": sha256_bytes(symvers_bytes),
        "absent_weak_symbols": absent,
    }


def parse_symvers_exports(symvers_bytes: bytes) -> set[str]:
    """Return all exported names from a full target Module.symvers file."""
    try:
        lines = symvers_bytes.decode("utf-8").splitlines()
    except UnicodeDecodeError as error:
        raise ValueError("Module.symvers is not UTF-8") from error
    exported: set[str] = set()
    for line_number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) == 4:
            fields.append("")
        if len(fields) != 5:
            raise ValueError(f"Module.symvers:{line_number}: malformed row")
        crc, name, _owner, export_type, _namespace = fields
        if (not crc.startswith(("0x", "0X")) or
                not 1 <= len(crc[2:]) <= 8 or
                any(c not in "0123456789abcdefABCDEF" for c in crc[2:]) or
                not name or export_type not in ("EXPORT_SYMBOL",
                                                "EXPORT_SYMBOL_GPL")):
            raise ValueError(f"Module.symvers:{line_number}: invalid export")
        if name in exported:
            raise ValueError(f"Module.symvers:{line_number}: duplicate {name}")
        exported.add(name)
    if not exported:
        raise ValueError("Module.symvers contains no exports")
    return exported


def _parse_inputs(module_bytes: bytes, symvers_bytes: bytes
                  ) -> tuple[set[str], set[str]]:
    auditor = _load_auditor()
    try:
        sections, symbol_tables = auditor.parse_elf(module_bytes)
        imports, errors, _counts = auditor.extract_imports(
            module_bytes, sections, symbol_tables)
    except Exception as error:
        raise ValueError(f"invalid Linux module: {error}") from error
    if errors:
        raise ValueError("module import parse rejected: " + "; ".join(errors[:8]))
    weak_imports = {
        name for name, item in imports.items()
        if item["binding"] == auditor.STB_WEAK
    }

    # Parse every row instead of consulting the generated ABI allowlist. A
    # symbol filtered out of an ABI profile is still an existing target export.
    exported = parse_symvers_exports(symvers_bytes)
    return weak_imports, exported


def verify_manifest(document: dict[str, Any], module_bytes: bytes,
                    symvers_bytes: bytes) -> None:
    if not isinstance(document, dict) or set(document) != {
            "schema", "module_sha256", "module_symvers_sha256",
            "absent_weak_symbols"}:
        raise ValueError("weak absence manifest has unexpected fields")
    weak_imports, exported = _parse_inputs(module_bytes, symvers_bytes)
    expected = create_manifest(module_bytes, symvers_bytes,
                               weak_imports, exported)
    if document != expected:
        raise ValueError("weak absence manifest does not match exact module and Module.symvers")


def render_profile_defines(document: dict[str, Any]) -> list[str]:
    """Render the verified proof as constants compiled into one runner."""
    names = document.get("absent_weak_symbols")
    if (not isinstance(document, dict) or
            document.get("schema") != "os.linux-weak-absence.v1" or
            not isinstance(names, list) or
            any(not isinstance(name, str) or not name for name in names) or
            len(names) > 256 or
            names != sorted(set(names), key=lambda name: name.encode("ascii"))):
        raise ValueError("weak absence evidence is not canonical or exceeds loader limits")

    def digest_initializer(field: str) -> str:
        digest = document.get(field)
        if (not isinstance(digest, str) or len(digest) != 64 or
                any(value not in "0123456789abcdef" for value in digest)):
            raise ValueError(f"weak absence evidence has invalid {field}")
        return "{" + ",".join(
            f"0x{digest[index:index + 2]}U"
            for index in range(0, 64, 2)) + "}"

    entries = ",".join(
        "{%s,%uU}" % (json.dumps(name), len(name.encode("ascii")))
        for name in names
    ) or "{0,0U}"
    return [
        "#define OS_LINUX_DRIVER_MODULE_SHA256_INITIALIZER " +
        digest_initializer("module_sha256"),
        "#define OS_LINUX_DRIVER_MODULE_SYMVERS_SHA256_INITIALIZER " +
        digest_initializer("module_symvers_sha256"),
        "#define OS_LINUX_DRIVER_WEAK_ABSENT_SYMBOL_COUNT " +
        f"{len(names)}U",
        "static const driver_compat_linux_weak_absent_symbol_t "
        "os_linux_driver_weak_absent_symbols[] = {" + entries + "};",
    ]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path)
    parser.add_argument("module_symvers", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--write", action="store_true",
                        help="generate canonical manifest (otherwise verify)")
    args = parser.parse_args(argv)
    try:
        module_bytes = args.module.read_bytes()
        symvers_bytes = args.module_symvers.read_bytes()
        if args.write:
            weak_imports, exported = _parse_inputs(module_bytes, symvers_bytes)
            document = create_manifest(module_bytes, symvers_bytes,
                                       weak_imports, exported)
            args.manifest.write_text(
                json.dumps(document, indent=2, sort_keys=True) + "\n",
                encoding="utf-8")
        else:
            document = json.loads(args.manifest.read_text(encoding="utf-8"))
            verify_manifest(document, module_bytes, symvers_bytes)
        print("validated weak-import absence evidence")
        return 0
    except (OSError, json.JSONDecodeError, ValueError, RuntimeError) as error:
        print(f"weak absence manifest rejected: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
