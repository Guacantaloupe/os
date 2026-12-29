#!/usr/bin/env python3
"""Verify the Chrome / VS Code / OBS Studio package pins against upstream.

This is a host-side, read-only check. It fetches only public metadata
(Packages indexes, the VS Code update API, the GitHub release API) and, unless
--no-controls is given, the first 4 MiB of each pinned .deb to read its
control file. It never downloads or stages a whole package and never touches
the OS data image or a QEMU image.

Usage:
    python scripts/check-linux-app-pins.py
    python scripts/check-linux-app-pins.py --no-controls
    python scripts/check-linux-app-pins.py --json
"""

from __future__ import annotations

import argparse
import gzip
import io
import json
import lzma
import re
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PINS_PATH = ROOT / "config" / "linux-app-pins.json"
USER_AGENT = "os-linux-app-pin-check/1"
CONTROL_PREFIX_BYTES = 4 * 1024 * 1024
TIMEOUT_SECONDS = 60


def fetch(url: str, *, headers: dict[str, str] | None = None) -> bytes:
    request_headers = {"User-Agent": USER_AGENT}
    if headers:
        request_headers.update(headers)
    request = urllib.request.Request(url, headers=request_headers)
    with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
        return response.read()


def fetch_prefix(url: str, limit: int) -> tuple[bytes, int]:
    """Fetch the first `limit` bytes; return the data and the HTTP status."""
    request = urllib.request.Request(
        url,
        headers={
            "User-Agent": USER_AGENT,
            "Range": f"bytes=0-{limit - 1}",
        },
    )
    with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
        return response.read(limit), response.status


def range_total_size(url: str) -> int:
    """Ask for one byte and return the complete resource size."""
    request = urllib.request.Request(
        url,
        headers={"User-Agent": USER_AGENT, "Range": "bytes=0-0"},
    )
    with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
        content_range = response.headers.get("Content-Range", "")
        match = re.search(r"/([0-9]+)$", content_range)
        if match:
            return int(match.group(1))
        if response.status == 200:
            length = response.headers.get("Content-Length")
            if length:
                return int(length)
        response.read(1)
        raise ValueError("no total size in Content-Range or Content-Length")


def json_document(url: str) -> dict:
    return json.loads(fetch(url).decode("utf-8"))


def parse_control_paragraphs(text: str) -> list[dict[str, str]]:
    paragraphs: list[dict[str, str]] = []
    for block in re.split(r"\r?\n\r?\n", text):
        if not block.strip():
            continue
        fields: dict[str, str] = {}
        key: str | None = None
        for line in block.splitlines():
            if line[:1] in (" ", "\t") and key is not None:
                fields[key] += "\n" + line.strip()
                continue
            if ":" not in line:
                continue
            key, value = line.split(":", 1)
            key = key.strip()
            fields[key] = value.strip()
        if fields:
            paragraphs.append(fields)
    return paragraphs


def version_tuple(value: str) -> tuple[int, ...]:
    return tuple(int(part) for part in value.split("."))


def max_libc6(depends: str) -> str | None:
    versions = re.findall(r"libc6\s*\(>=\s*([0-9.]+)\)", depends)
    if not versions:
        return None
    return max(versions, key=version_tuple)


def deb_control_from_prefix(url: str) -> tuple[str, str]:
    """Return (control text, compression suffix) from a .deb prefix."""
    prefix, status = fetch_prefix(url, CONTROL_PREFIX_BYTES)
    if not prefix.startswith(b"!<arch>\n"):
        raise ValueError("not an ar archive")
    position = 8
    control_member: bytes | None = None
    control_suffix = ""
    while position + 60 <= len(prefix):
        header = prefix[position : position + 60]
        name = header[0:16].decode("ascii", "replace").strip().rstrip("/")
        try:
            size = int(header[48:58].decode("ascii").strip())
        except ValueError:
            break
        start = position + 60
        end = start + size
        if start > len(prefix) or end > len(prefix):
            # The control member is small and comes before the data member.
            if name.startswith("control.tar"):
                raise ValueError(
                    "control member crosses the "
                    f"{CONTROL_PREFIX_BYTES}-byte prefix (HTTP {status})"
                )
            break
        if name.startswith("control.tar"):
            control_member = prefix[start:end]
            control_suffix = name[len("control.tar") :]
            break
        position = end + (size % 2)
    if control_member is None:
        raise ValueError("no control.tar member in the .deb prefix")
    if control_suffix == ".gz":
        tar_bytes = gzip.decompress(control_member)
    elif control_suffix == ".xz":
        tar_bytes = lzma.decompress(control_member)
    else:
        raise ValueError(f"unsupported control compression: {control_suffix or 'none'}")
    with tarfile.open(fileobj=io.BytesIO(tar_bytes), mode="r:") as archive:
        for member in archive.getmembers():
            if member.name in ("control", "./control"):
                file = archive.extractfile(member)
                if file is None:
                    break
                return file.read().decode("utf-8", "replace"), control_suffix
    raise ValueError("control file not found inside control.tar")


class Results:
    def __init__(self) -> None:
        self.rows: list[tuple[str, str, bool, str]] = []

    def add(self, app: str, check: str, ok: bool, detail: str) -> None:
        self.rows.append((app, check, ok, detail))

    @property
    def failed(self) -> bool:
        return any(not ok for _, _, ok, _ in self.rows)

    def print_text(self) -> None:
        for app, check, ok, detail in self.rows:
            print(f"[{'PASS' if ok else 'FAIL'}] {app}: {check}: {detail}")


def verify_apt_package(app: dict, results: Results) -> None:
    metadata = app["metadata"]
    artifact = app["artifact"]
    text = fetch(metadata["url"]).decode("utf-8", "replace")
    paragraphs = parse_control_paragraphs(text)
    match = None
    for fields in paragraphs:
        if (
            fields.get("Package") == metadata["package"]
            and fields.get("Version") == artifact["version"]
        ):
            match = fields
            break
    if match is None:
        results.add(
            app["id"],
            "apt Packages",
            False,
            f"{metadata['package']} {artifact['version']} not found",
        )
        return
    results.add(
        app["id"],
        "package version",
        match.get("Version") == artifact["version"],
        match.get("Version", "<missing>"),
    )
    expected_filename = urllib.parse.urlparse(artifact["url"]).path
    marker = "/pool/"
    if marker in expected_filename:
        expected_filename = expected_filename[expected_filename.index(marker) + 1 :]
    results.add(
        app["id"],
        "package filename",
        match.get("Filename") == expected_filename,
        f"{match.get('Filename', '<missing>')}",
    )
    results.add(
        app["id"],
        "package size",
        int(match.get("Size", "0")) == artifact["size_bytes"],
        f"{match.get('Size', '<missing>')} bytes",
    )
    results.add(
        app["id"],
        "package sha256",
        match.get("SHA256") == artifact["sha256"],
        match.get("SHA256", "<missing>"),
    )
    if "Installed-Size" in match:
        results.add(
            app["id"],
            "installed size",
            int(match["Installed-Size"]) == artifact["installed_size_kib"],
            f"{match['Installed-Size']} KiB",
        )
    libc6 = max_libc6(match.get("Depends", ""))
    results.add(
        app["id"],
        "minimum glibc",
        libc6 == artifact["min_glibc"],
        f"{libc6} (Packages Depends)",
    )


def verify_vscode_update(app: dict, results: Results) -> None:
    update = app["latest_check"]
    document = json_document(update["url"])
    results.add(
        app["id"],
        "update product version",
        document.get("productVersion") == app["version"],
        str(document.get("productVersion")),
    )
    results.add(
        app["id"],
        "update commit",
        document.get("version") == app["commit"],
        str(document.get("version")),
    )
    results.add(
        app["id"],
        "update tar sha256",
        document.get("sha256hash") == update["tar_sha256"],
        str(document.get("sha256hash")),
    )
    tar_url = document.get("url")
    if tar_url:
        try:
            size = range_total_size(tar_url)
            results.add(
                app["id"],
                "update tar size",
                size == update["tar_size_bytes"],
                f"{size} bytes",
            )
        except (urllib.error.URLError, ValueError, OSError) as error:
            results.add(app["id"], "update tar size", False, str(error))


def verify_obs_release(app: dict, results: Results) -> None:
    metadata = app["metadata"]
    release = json_document(metadata["url"])
    results.add(
        app["id"],
        "release tag",
        release.get("tag_name") == app["version"],
        str(release.get("tag_name")),
    )
    asset_name = metadata["asset"]
    asset = next(
        (item for item in release.get("assets", []) if item.get("name") == asset_name),
        None,
    )
    if asset is None:
        results.add(app["id"], "release asset", False, f"{asset_name} not found")
        return
    results.add(
        app["id"],
        "release asset size",
        asset.get("size") == app["artifact"]["size_bytes"],
        f"{asset.get('size')} bytes",
    )
    body = release.get("body") or ""
    matches = re.findall(
        rf"^\s*{re.escape(asset_name)}:\s*([0-9a-f]{{64}})\s*$",
        body,
        flags=re.MULTILINE,
    )
    results.add(
        app["id"],
        "release checksum",
        bool(matches) and matches[-1] == app["artifact"]["sha256"],
        matches[-1] if matches else "<missing>",
    )


def verify_deb_controls(app: dict, results: Results) -> None:
    artifact = app["artifact"]
    control_text, suffix = deb_control_from_prefix(artifact["url"])
    fields: dict[str, str] = {}
    for line in control_text.splitlines():
        if ":" in line:
            key, value = line.split(":", 1)
            fields[key.strip()] = value.strip()
    libc6 = max_libc6(fields.get("Depends", ""))
    results.add(
        app["id"],
        "deb control min glibc",
        libc6 == artifact["min_glibc"],
        f"{libc6} (control.tar{suffix})",
    )
    if "Installed-Size" in fields:
        results.add(
            app["id"],
            "deb control installed size",
            int(fields["Installed-Size"]) == artifact["installed_size_kib"],
            f"{fields['Installed-Size']} KiB",
        )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--no-controls",
        action="store_true",
        help="skip the 4 MiB .deb prefix reads used for control-file checks",
    )
    parser.add_argument("--json", action="store_true", help="emit JSON results")
    arguments = parser.parse_args(argv)

    pins = json.loads(PINS_PATH.read_text(encoding="utf-8"))
    results = Results()
    for app in pins["apps"]:
        try:
            if app["metadata"]["kind"] == "apt-packages":
                verify_apt_package(app, results)
            if app["id"] == "vscode":
                verify_vscode_update(app, results)
            if app["id"] == "obs-studio":
                verify_obs_release(app, results)
            if not arguments.no_controls:
                verify_deb_controls(app, results)
        except (urllib.error.URLError, ValueError, OSError, KeyError) as error:
            results.add(app["id"], "verification", False, str(error))

    if arguments.json:
        print(
            json.dumps(
                [
                    {"app": app, "check": check, "ok": ok, "detail": detail}
                    for app, check, ok, detail in results.rows
                ],
                indent=2,
            )
        )
    else:
        results.print_text()
        print(
            f"\n{len(results.rows)} checks, "
            f"{sum(1 for row in results.rows if not row[2])} failed"
        )
    return 1 if results.failed else 0


if __name__ == "__main__":
    sys.exit(main())
