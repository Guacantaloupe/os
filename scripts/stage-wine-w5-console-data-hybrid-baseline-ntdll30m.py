#!/usr/bin/env python3
"""Stage a separate W5 32-bit Windows console /data image.

Uses the same Wine 11.0 wayland-gui package and font closure. The unmodified
i386 console probe is placed at /tests/wine-console-i386.exe; a clean prefix
/data/users/w3/wineprefixes/w5console is created. Wine and the probe are not run
by this script, and W3/W4/S2 images are not modified.
"""

from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path, PurePosixPath

PROBE_SHA256 = "f53b7cd4fe23ac9f0a51393f192a274f9fb6ef0ce784881881802758edf45622"
PROBE_BYTES = 2560


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"stage-wine-w5-console-data-hybrid-baseline-ntdll30m: {message}")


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


def extract_materialized(package: Path, rootfs: Path) -> dict[str, int]:
    modes: dict[str, int] = {}
    symlinks: list[tuple[PurePosixPath, PurePosixPath, int]] = []
    hardlinks: list[tuple[PurePosixPath, PurePosixPath, int]] = []
    with tarfile.open(package, "r:gz") as archive:
        for member in archive.getmembers():
            relative = safe_member_name(member.name)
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
                hardlinks.append((relative, safe_member_name(member.linkname),
                                  member.mode & 0o7777))
            else:
                fail(f"unsupported tar member type: {member.name}")
    for relative, linkname, _mode in hardlinks:
        target = rootfs.joinpath(*relative.parts)
        source = rootfs.joinpath(*linkname.parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        modes[relative.as_posix()] = modes.get(linkname.as_posix(), 0o644)
    link_names = {item[0].as_posix() for item in symlinks}
    for relative, linkname, _mode in symlinks:
        target = rootfs.joinpath(*relative.parts)
        if linkname.is_absolute():
            fail(f"absolute symlink in package: {relative} -> {linkname}")
        resolved = relative.parent.joinpath(linkname)
        seen: set[PurePosixPath] = set()
        while resolved.as_posix() in link_names:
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
    parser.add_argument("--fonts-directory", required=True, type=Path)
    parser.add_argument("--fontconfig", required=True, type=Path)
    parser.add_argument("--console-probe", required=True, type=Path)
    parser.add_argument("--staging-directory", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--seed", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--size-mib", type=int, default=768)
    parser.add_argument("--keep-seed", action="store_true")
    args = parser.parse_args()

    repo = Path(__file__).resolve().parent.parent
    for path in (args.package, args.fonts_directory, args.fontconfig, args.console_probe):
        if not path.exists():
            fail(f"required input is missing: {path}")
    for path in (args.manifest, args.seed, args.output):
        if path.exists():
            fail(f"refusing to overwrite existing artifact: {path}")

    staging = args.staging_directory.resolve()
    expected_staging = (repo / "build/wine-wow64-diagnostic-hybrid-ntdll30m-gui/w5-console-data").resolve()
    if staging != expected_staging:
        fail(f"staging directory must be {expected_staging}, got {staging}")
    if staging.exists():
        shutil.rmtree(staging)
    rootfs = staging / "rootfs"
    rootfs.mkdir(parents=True)

    probe_bytes = args.console_probe.stat().st_size
    probe_sha = sha256(args.console_probe)
    if probe_bytes != PROBE_BYTES or probe_sha != PROBE_SHA256:
        fail(f"console probe is not the pinned original: bytes={probe_bytes} sha256={probe_sha}")
    print(f"Pinned i386 console probe verified: {probe_bytes} bytes, sha256 {probe_sha}", flush=True)

    print(f"Extracting {args.package} with symlinks materialized ...", flush=True)
    modes = extract_materialized(args.package, rootfs)
    wine_root = rootfs / "system/wine/11.0"
    for required in ("bin/wine", "bin/wineserver", "bin/wineboot",
                     "lib/wine/x86_64-unix/winewayland.so",
                     "lib/wine/x86_64-unix/win32u.so",
                     "lib/wine/x86_64-unix/ntdll.so",
                     "lib/wine/i386-windows/ntdll.dll",
                     "lib/wine/i386-windows/kernel32.dll",
                     "lib/wine/i386-windows/kernelbase.dll",
                     "lib/wine/x86_64-windows/wow64cpu.dll",
                     "lib/wine/x86_64-windows/wow64win.dll",
                     "lib/wine/x86_64-windows/wow64.dll"):
        if not (wine_root / required).is_file():
            fail(f"Wine wayland-gui package is missing {required}")
    if (wine_root / "lib/wine/i386-unix").exists():
        fail("wayland-gui package unexpectedly contains i386-unix")
    if (wine_root / "lib/wine/x86_64-unix/winex11.so").exists():
        fail("wayland-gui package unexpectedly contains winex11.so")

    test_root = rootfs / "tests"
    test_root.mkdir(parents=True, exist_ok=True)
    probe_target = test_root / "wine-console-i386.exe"
    shutil.copyfile(args.console_probe, probe_target)
    modes["tests/wine-console-i386.exe"] = 0o644
    (test_root / "wine-console-i386.exe.sha256").write_text(
        f"{PROBE_SHA256}  wine-console-i386.exe\n", encoding="ascii")
    modes["tests/wine-console-i386.exe.sha256"] = 0o644
    if sha256(probe_target) != PROBE_SHA256:
        fail("staged console probe hash changed while copying")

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
        ("users/w3/wineprefixes/w5console", 0o700),
        ("users/w3/tmp", 0o700),
        ("users/w3/run", 0o700),
        ("users/w3/fontcache", 0o700),
    ):
        directory = rootfs / relative
        directory.mkdir(parents=True, exist_ok=True)
        modes[relative] = mode

    manifest_lines: list[str] = [
        "# W5 32-bit Windows console data filesystem manifest (DIAGNOSTIC-HYBRID baseline package + timeout-30m ntdll.so)",
        "# Generated by scripts/stage-wine-w5-console-data-hybrid-baseline-ntdll30m.py; D=directory F=file.",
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
        mode = modes.get(relative, 0o644)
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
        "W5 32-bit Windows console OS data disk (DIAGNOSTIC-HYBRID: baseline wayland-gui package + timeout-30m rebuilt ntdll.so)\n"
        f"package: {args.package.resolve()} sha256={sha256(args.package)}\n"
        f"console-probe: {args.console_probe.resolve()} sha256={probe_sha} bytes={probe_bytes}\n"
        f"fonts-directory: {args.fonts_directory.resolve()}\n"
        f"fontconfig: {args.fontconfig.resolve()}\n"
        f"staging-directory: {staging}\n"
        f"manifest: {args.manifest.resolve()} entries={len(manifest_lines) - 2}\n"
        f"seed-sha256: {seed_hash}{' (retained)' if args.keep_seed else ' (removed)'}\n"
        f"output: {args.output.resolve()} sha256={output_hash} bytes={args.output.stat().st_size}\n",
        encoding="utf-8")
    print(f"Created {args.output} ({args.output.stat().st_size} bytes, sha256 {output_hash})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
