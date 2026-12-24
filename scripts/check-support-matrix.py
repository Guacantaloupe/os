#!/usr/bin/env python3
"""Validate and render the OS support matrix.

The support matrix is the machine-readable source for support claims.  This
script intentionally has no third-party dependencies so it can run in a clean
checkout.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MATRIX = REPO_ROOT / "config" / "support-matrix.json"
DEFAULT_RENDER = REPO_ROOT / "docs" / "support-matrix.md"

KIND_ORDER = ("feature", "app", "compat", "driver", "hardware")
KIND_TITLES = {
    "feature": "Features",
    "app": "Applications",
    "compat": "Compatibility",
    "driver": "Drivers",
    "hardware": "Hardware",
}
STATUSES = (
    "implemented",
    "compiled",
    "host-verified",
    "qemu-verified",
    "hardware-verified",
    "released",
)
ARCHITECTURES = ("x86_64", "aarch64", "host")
VERIFIED_STATUSES = ("host-verified", "qemu-verified", "hardware-verified", "released")
ID_PATTERN = re.compile(r"^[a-z0-9][a-z0-9._-]*$")
DATE_PATTERN = re.compile(r"^[0-9]{4}-[0-9]{2}-[0-9]{2}$")


def is_nonempty_string(value: object) -> bool:
    return isinstance(value, str) and bool(value.strip())


def check_string_list(entry: dict, field: str, errors: list[str], *, required: bool) -> None:
    value = entry.get(field)
    if value is None:
        if required:
            errors.append(f"{entry.get('id', '?')}: missing {field}")
        return
    if not isinstance(value, list) or not value:
        errors.append(f"{entry.get('id', '?')}: {field} must be a non-empty list")
        return
    if any(not is_nonempty_string(item) for item in value):
        errors.append(f"{entry.get('id', '?')}: {field} contains an empty or non-string item")


def validate_entry(entry: object, index: int, errors: list[str], seen: set[str]) -> dict | None:
    if not isinstance(entry, dict):
        errors.append(f"entry {index}: must be an object")
        return None

    label = entry.get("id", f"entry {index}")
    for field in ("kind", "id", "name", "version", "architectures", "status", "limitations", "doc"):
        if field not in entry:
            errors.append(f"{label}: missing {field}")

    kind = entry.get("kind")
    if kind not in KIND_ORDER:
        errors.append(f"{label}: invalid kind {kind!r}")

    entry_id = entry.get("id")
    if not isinstance(entry_id, str) or not ID_PATTERN.fullmatch(entry_id):
        errors.append(f"{label}: id must match {ID_PATTERN.pattern}")
    else:
        if entry_id in seen:
            errors.append(f"{label}: duplicate id")
        seen.add(entry_id)

    for field in ("name", "version"):
        if not is_nonempty_string(entry.get(field)):
            errors.append(f"{label}: {field} must be a non-empty string")

    architectures = entry.get("architectures")
    if not isinstance(architectures, list) or not architectures:
        errors.append(f"{label}: architectures must be a non-empty list")
    else:
        for arch in architectures:
            if arch not in ARCHITECTURES:
                errors.append(f"{label}: unsupported architecture {arch!r}")

    status = entry.get("status")
    if status not in STATUSES:
        errors.append(f"{label}: invalid status {status!r}")

    check_string_list(entry, "limitations", errors, required=True)
    if isinstance(entry.get("limitations"), list) and not entry["limitations"]:
        errors.append(f"{label}: limitations must not be empty")

    doc = entry.get("doc")
    if not is_nonempty_string(doc):
        errors.append(f"{label}: doc must be a non-empty string")
    elif not (REPO_ROOT / doc).is_file():
        errors.append(f"{label}: doc does not exist: {doc}")

    for optional in ("scope", "upstream"):
        if optional in entry and not is_nonempty_string(entry[optional]):
            errors.append(f"{label}: {optional} must be a non-empty string")

    if entry.get("hardware") is not None:
        hardware = entry["hardware"]
        if not isinstance(hardware, dict):
            errors.append(f"{label}: hardware must be an object")
        else:
            for field in ("model", "firmware"):
                if not is_nonempty_string(hardware.get(field)):
                    errors.append(f"{label}: hardware.{field} must be a non-empty string")

    check_string_list(entry, "testCommands", errors, required=status in VERIFIED_STATUSES)
    check_string_list(entry, "evidence", errors, required=status in VERIFIED_STATUSES)

    if status == "qemu-verified" and isinstance(architectures, list):
        if not any(arch in ("x86_64", "aarch64") for arch in architectures):
            errors.append(f"{label}: qemu-verified entries must target an emulated architecture")

    if status == "hardware-verified":
        hardware = entry.get("hardware")
        if not isinstance(hardware, dict):
            errors.append(f"{label}: hardware-verified entries require a hardware object")
        else:
            for field in ("model", "firmware"):
                if not is_nonempty_string(hardware.get(field)):
                    errors.append(f"{label}: hardware-verified entries require hardware.{field}")

    return entry


def load_matrix(path: Path) -> tuple[dict | None, list[str]]:
    errors: list[str] = []
    if not path.is_file():
        return None, [f"matrix does not exist: {path}"]
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except OSError as exc:
        return None, [f"cannot read matrix: {exc}"]
    except json.JSONDecodeError as exc:
        return None, [f"invalid JSON: {exc}"]

    if not isinstance(data, dict):
        return None, ["matrix top level must be an object"]

    if data.get("schemaVersion") != 1:
        errors.append("schemaVersion must be 1")
    if not isinstance(data.get("updated"), str) or not DATE_PATTERN.fullmatch(data["updated"]):
        errors.append("updated must be YYYY-MM-DD")

    entries = data.get("entries")
    if not isinstance(entries, list) or not entries:
        errors.append("entries must be a non-empty list")
        return data, errors

    seen: set[str] = set()
    for index, entry in enumerate(entries):
        validate_entry(entry, index, errors, seen)
    return data, errors


def render_matrix(data: dict, output: Path) -> None:
    entries = sorted(
        data["entries"],
        key=lambda entry: (KIND_ORDER.index(entry["kind"]), entry["id"]),
    )
    kind_counts = {kind: sum(1 for entry in entries if entry["kind"] == kind) for kind in KIND_ORDER}
    status_counts = {status: sum(1 for entry in entries if entry["status"] == status) for status in STATUSES}

    lines = [
        "# Support matrix",
        "",
        "> Generated from [`config/support-matrix.json`](../config/support-matrix.json) by "
        "`scripts/check-support-matrix.py --render docs/support-matrix.md`. Do not edit by hand.",
        "",
        f"Updated: {data['updated']}",
        "",
        "This matrix is the canonical index of demonstrated support claims. "
        "See [evidence-policy.md](evidence-policy.md) for the status definitions and "
        "[roadmap.md](roadmap.md) for the staged gates.",
        "",
        "## Counts",
        "",
        "| Kind | Entries |",
        "| --- | ---: |",
    ]
    for kind in KIND_ORDER:
        lines.append(f"| {KIND_TITLES[kind]} | {kind_counts[kind]} |")
    lines.extend(["", "| Status | Entries |", "| --- | ---: |"])
    for status in STATUSES:
        if status_counts[status]:
            lines.append(f"| `{status}` | {status_counts[status]} |")

    lines.extend(["", "## Entries", ""])
    for kind in KIND_ORDER:
        group = [entry for entry in entries if entry["kind"] == kind]
        if not group:
            continue
        lines.extend([f"### {KIND_TITLES[kind]}", ""])
        for entry in group:
            doc_path = Path(entry["doc"])
            relative_doc = os.path.relpath(
                (REPO_ROOT / doc_path).resolve(), start=output.parent.resolve()
            ).replace(os.sep, "/")
            lines.extend([
                f"#### `{entry['id']}` — {entry['name']}",
                "",
                f"- Status: **`{entry['status']}`**",
                f"- Version: `{entry['version']}`",
                f"- Architectures: `{', '.join(entry['architectures'])}`",
            ])
            if entry.get("scope"):
                lines.append(f"- Scope: {entry['scope']}")
            if entry.get("hardware"):
                lines.append(
                    f"- Hardware: {entry['hardware']['model']} / firmware {entry['hardware']['firmware']}"
                )
            if entry.get("upstream"):
                lines.append(f"- Upstream: {entry['upstream']}")

            for field, display in (
                ("testCommands", "Test commands"),
                ("evidence", "Evidence"),
                ("limitations", "Limitations"),
            ):
                values = entry.get(field) or []
                if values:
                    lines.append(f"- {display}:")
                    for value in values:
                        lines.append(f"  - `{value}`" if field != "limitations" else f"  - {value}")
            lines.append(f"- Doc: [{doc_path.name}]({relative_doc})")
            lines.append("")

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8", newline="\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--matrix", default=str(DEFAULT_MATRIX), help="support-matrix JSON path")
    parser.add_argument(
        "--render",
        nargs="?",
        const=str(DEFAULT_RENDER),
        default=None,
        help="render the human-readable matrix (default: docs/support-matrix.md)",
    )
    args = parser.parse_args(argv)

    matrix_path = Path(args.matrix)
    if not matrix_path.is_absolute():
        matrix_path = REPO_ROOT / matrix_path
    data, errors = load_matrix(matrix_path)
    if errors:
        print("support matrix: FAIL")
        for error in errors:
            print(f"- {error}")
        return 1

    assert data is not None
    print(f"support matrix: OK ({len(data['entries'])} entries)")

    if args.render:
        render_path = Path(args.render)
        if not render_path.is_absolute():
            render_path = REPO_ROOT / render_path
        render_matrix(data, render_path)
        print(f"support matrix render: {render_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
