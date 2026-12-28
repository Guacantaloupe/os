#!/usr/bin/env python3
"""Stage the wayland-gui Wine tree, probe, font config and DejaVu fonts into a
new OS /data ext4 image and wrap it in an OS data GPT disk.

The Wine package is extracted with symlinks materialized as regular files,
matching the lwext4 manifest's file/directory-only model. This script owns only
build/wine-gui-data, build/wine-wow64/w4-gui-data-seed.img and
build/wine-wow64/w4-gui-data-gpt.img; it refuses to overwrite existing images.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"stage-wine-gui-data: {message}")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while chunk := handle.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def safe_member_name(name: str) -> PurePosixPath:
    relative = PurePosixPath(name)
    if relative.is_absolute() or any(part in ("", ".", "..") for part in relative.parts):
        fail(f"unsafe tar member name: {name!r}")
    return relative


def extract_materialized(package: Path, rootfs: Path,
                         strip_components: int = 0) -> dict[str, int]:
    modes: dict[str, int] = {}
    symlinks: list[tuple[PurePosixPath, PurePosixPath, int]] = []
    hardlinks: list[tuple[PurePosixPath, PurePosixPath, int]] = []

    def member_path(name: str) -> PurePosixPath | None:
        relative = safe_member_name(name)
        if strip_components:
            if len(relative.parts) <= strip_components:
                return None
            relative = PurePosixPath(*relative.parts[strip_components:])
        return relative

    with tarfile.open(package, "r:*") as archive:
        for member in archive.getmembers():
            relative = member_path(member.name)
            if relative is None:
                continue
            target = rootfs.joinpath(*relative.parts)
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
                modes[relative.as_posix()] = member.mode & 0o7777
            elif member.isfile():
                target.parent.mkdir(parents=True, exist_ok=True)
                source = archive.extractfile(member)
                if source is None:
                    fail(f"cannot read tar member: {member.name}")
                with target.open("wb") as destination:
                    shutil.copyfileobj(source, destination)
                modes[relative.as_posix()] = member.mode & 0o7777
            elif member.issym():
                symlinks.append((relative, PurePosixPath(member.linkname), member.mode & 0o7777))
            elif member.islnk():
                link = member_path(member.linkname)
                if link is None:
                    fail(f"hardlink target was stripped: {member.name} -> {member.linkname}")
                hardlinks.append((relative, link, member.mode & 0o7777))
            else:
                fail(f"unsupported tar member type: {member.name}")
    for relative, linkname, _mode in hardlinks:
        target = rootfs.joinpath(*relative.parts)
        source = rootfs.joinpath(*linkname.parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        modes[relative.as_posix()] = modes.get(linkname.as_posix(), 0o644)
    for relative, linkname, _mode in symlinks:
        target = rootfs.joinpath(*relative.parts)
        if linkname.is_absolute():
            fail(f"absolute symlink in package: {relative} -> {linkname}")
        resolved = relative.parent.joinpath(linkname)
        # Resolve chains of symlinks inside the archive.
        seen: set[PurePosixPath] = set()
        while resolved.as_posix() in {item[0].as_posix() for item in symlinks}:
            if resolved in seen:
                fail(f"symlink loop in package: {relative}")
            seen.add(resolved)
            link = next(item for item in symlinks if item[0] == resolved)
            resolved = resolved.parent.joinpath(link[1])
            if resolved.is_absolute() or ".." in resolved.parts:
                fail(f"escaping symlink in package: {relative}")
        source = rootfs.joinpath(*resolved.parts)
        if source.is_dir():
            target.mkdir(parents=True, exist_ok=True)
            modes[relative.as_posix()] = modes.get(resolved.as_posix(), 0o755)
        elif source.is_file():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            modes[relative.as_posix()] = modes.get(resolved.as_posix(), 0o644)
        else:
            fail(f"symlink target is missing from package: {relative} -> {linkname}")
    return modes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--probes-directory", required=True, type=Path)
    parser.add_argument("--fonts-directory", required=True, type=Path)
    parser.add_argument("--fontconfig", required=True, type=Path)
    parser.add_argument("--staging-directory", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--seed", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--size-mib", type=int, default=768)
    parser.add_argument("--keep-seed", action="store_true")
    args = parser.parse_args()

    repo = Path(__file__).resolve().parent.parent
    for path in (args.package, args.probes_directory, args.fonts_directory,
                 args.fontconfig):
        if not path.exists():
            fail(f"required input is missing: {path}")
    for path in (args.manifest, args.seed, args.output):
        if path.exists():
            fail(f"refusing to overwrite existing artifact: {path}")

    staging = args.staging_directory.resolve()
    expected_staging = (repo / "build/wine-gui-data").resolve()
    if staging != expected_staging:
        fail(f"staging directory must be {expected_staging}, got {staging}")
    if staging.exists():
        shutil.rmtree(staging)
    rootfs = staging / "rootfs"
    rootfs.mkdir(parents=True)

    print(f"Extracting {args.package} with symlinks materialized ...", flush=True)
    modes = extract_materialized(args.package, rootfs)
    wine_root = rootfs / "system/wine/11.0"
    for required in ("bin/wine", "bin/wineserver", "bin/wineboot",
                     "lib/wine/x86_64-unix/winewayland.so",
                     "lib/wine/x86_64-unix/win32u.so",
                     "lib/wine/x86_64-unix/ntdll.so"):
        if not (wine_root / required).is_file():
            fail(f"Wine wayland-gui package is missing {required}")
    if (wine_root / "lib/wine/x86_64-unix/winex11.so").exists():
        fail("wayland-gui package unexpectedly contains winex11.so")

    profile = json.loads((repo / "config/wine-profile-11.0-wow64.json").read_text())
    pinned = {entry["file"]: entry["sha256"].lower()
              for entry in profile["testPrograms"]["definitions"]}
    for name in ("wine-gui-x86_64.exe", "wine-gui-i386.exe"):
        source = args.probes_directory / name
        expected = pinned.get(name)
        if not source.is_file() or not expected:
            fail(f"missing pinned GUI probe or config hash: {name}")
        actual = sha256(source)
        if actual != expected:
            fail(f"GUI probe hash mismatch for {name}: got {actual}, expected {expected}")
        destination = rootfs / "tests" / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)
        modes[destination.relative_to(rootfs).as_posix()] = 0o755

    font_root = rootfs / "share/fonts/dejavu"
    font_root.mkdir(parents=True, exist_ok=True)
    font_count = 0
    for font in sorted(args.fonts_directory.glob("*.ttf")):
        shutil.copyfile(font, font_root / font.name)
        modes[(font_root / font.name).relative_to(rootfs).as_posix()] = 0o644
        font_count += 1
    if not font_count:
        fail("no .ttf fonts were supplied")
    license_file = args.fonts_directory / "DejaVu-LICENSE.txt"
    if license_file.is_file():
        shutil.copyfile(license_file, font_root / license_file.name)
        modes[(font_root / license_file.name).relative_to(rootfs).as_posix()] = 0o644

    fontconfig_target = rootfs / "system/fontconfig/fonts.conf"
    fontconfig_target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(args.fontconfig, fontconfig_target)
    modes["system/fontconfig/fonts.conf"] = 0o644

    for relative, mode in (
        ("users", 0o755),
        ("users/w3", 0o755),
        ("users/w3/wineprefixes", 0o755),
        ("users/w3/wineprefixes/w4gui", 0o700),
        ("users/w3/tmp", 0o700),
        ("users/w3/run", 0o700),
        ("users/w3/fontcache", 0o700),
    ):
        directory = rootfs / relative
        directory.mkdir(parents=True, exist_ok=True)
        modes[relative] = mode

    manifest_lines: list[str] = [
        "# W4 Wine Wayland GUI OS data filesystem manifest",
        "# Generated by scripts/stage-wine-gui-data.py; D=directory F=file.",
    ]
    directories = sorted(
        (path for path in rootfs.rglob("*") if path.is_dir()),
        key=lambda path: (len(path.relative_to(rootfs).parts),
                          path.relative_to(rootfs).as_posix()))
    for directory in directories:
        relative = directory.relative_to(rootfs).as_posix()
        manifest_lines.append(f"D|{modes.get(relative, 0o755):04o}|{relative}")

    files = sorted(path for path in rootfs.rglob("*") if path.is_file())
    for path in files:
        relative = path.relative_to(rootfs).as_posix()
        mode = modes.get(relative)
        if mode is None:
            mode = 0o755 if relative.startswith("tests/") else 0o644
        manifest_lines.append(f"F|{mode:04o}|{path.resolve()}|{relative}")

    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    total_bytes = sum(path.stat().st_size for path in files)
    print(f"Rootfs: {len(files)} files, {len(directories)} directories, "
          f"{total_bytes / (1024 * 1024):.1f} MiB, {font_count} fonts", flush=True)
    if total_bytes > args.size_mib * 1024 * 1024 * 3 // 4:
        fail("staging tree is too large for the requested ext4 image size")

    image_tool = repo / "build/lwext4-journal-image/lwext4-journal-image.exe"
    gpt_tool = repo / "scripts/make-os-data-gpt-image.py"
    if not image_tool.is_file():
        fail(f"ext4 image tool not found: {image_tool}")
    args.seed.parent.mkdir(parents=True, exist_ok=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([
        str(image_tool), str(args.seed), "--size-mib", str(args.size_mib),
        "--manifest", str(args.manifest), "--sparse", "--skip-readme",
    ], check=True)
    subprocess.run([sys.executable, str(gpt_tool), "--seed", str(args.seed),
                    "--output", str(args.output)], check=True)
    seed_hash = sha256(args.seed)
    output_hash = sha256(args.output)
    if not args.keep_seed:
        args.seed.unlink()
    summary = args.manifest.with_name(args.manifest.stem + "-image.txt")
    summary.write_text(
        "W4 Wine Wayland GUI OS data disk\n"
        f"package: {args.package.resolve()} sha256={sha256(args.package)}\n"
        f"probes-directory: {args.probes_directory.resolve()}\n"
        f"fonts-directory: {args.fonts_directory.resolve()}\n"
        f"fontconfig: {args.fontconfig.resolve()}\n"
        f"staging-directory: {staging}\n"
        f"manifest: {args.manifest.resolve()} entries={len(manifest_lines) - 2}\n"
        f"seed-sha256: {seed_hash}{' (removed)' if not args.keep_seed else ''}\n"
        f"output: {args.output.resolve()} sha256={output_hash} bytes={args.output.stat().st_size}\n",
        encoding="utf-8")
    print(f"Created {args.output} ({args.output.stat().st_size} bytes, sha256 {output_hash})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
