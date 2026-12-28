#!/usr/bin/env python3
"""Stage the pinned official Blender 5.2.6 Linux archive into an OS /data image.

The archive is extracted with symlinks materialized as regular files, matching
the lwext4 file/directory-only model. Blender lives under /data/blender so its
$ORIGIN/lib RUNPATH and /data/blender/5.2 datafiles resolve inside the image.
This script does not claim Blender is runnable on the OS yet.
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import shutil
import subprocess
import sys
from pathlib import Path, PurePosixPath

EXPECTED_SHA256 = "cb46b4a3f2cb033e4a1813d024ca5b184bd8738194e5aca8e6d313cd8a4cde4e"
EXPECTED_ARCHIVE = "blender-5.2.6-linux-x64.tar.xz"


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"stage-linux-blender: {message}")


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while chunk := handle.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def load_materializer(repo: Path):
    source = repo / "scripts/stage-wine-gui-data.py"
    spec = importlib.util.spec_from_file_location("blender_stage_materializer", source)
    if spec is None or spec.loader is None:
        fail(f"cannot load materializer from {source}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.extract_materialized


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--gui-probe", type=Path)
    parser.add_argument("--runtime-directory", type=Path)
    parser.add_argument("--staging-directory", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--seed", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--size-mib", type=int, default=4096)
    parser.add_argument("--keep-seed", action="store_true")
    args = parser.parse_args()

    repo = Path(__file__).resolve().parent.parent
    if not args.package.is_file():
        fail(f"Blender archive is missing: {args.package}")
    if not args.probe.is_file():
        fail(f"Blender GPU probe is missing: {args.probe}")
    if args.gui_probe and not args.gui_probe.is_file():
        fail(f"Blender GUI probe is missing: {args.gui_probe}")
    if args.package.name != EXPECTED_ARCHIVE:
        fail(f"expected archive {EXPECTED_ARCHIVE}, got {args.package.name}")
    actual_hash = sha256(args.package)
    if actual_hash != EXPECTED_SHA256:
        fail(f"archive SHA-256 mismatch: got {actual_hash}, expected {EXPECTED_SHA256}")
    if args.size_mib < 2 or args.size_mib > 4096:
        fail("--size-mib must be in 2..4096 (lwext4 4G image builder)")

    for path in (args.seed, args.output, args.manifest):
        if path.exists():
            fail(f"refusing to overwrite existing artifact: {path}")

    staging = args.staging_directory.resolve()
    expected_staging = (repo / "build/blender-data").resolve()
    if staging != expected_staging:
        fail(f"staging directory must be {expected_staging}, got {staging}")
    if staging.exists():
        shutil.rmtree(staging)
    rootfs = staging / "rootfs"
    blender_root = rootfs / "blender"
    blender_root.mkdir(parents=True)

    print(f"Extracting {args.package} into {blender_root} ...", flush=True)
    extract_materialized = load_materializer(repo)
    modes = extract_materialized(args.package, blender_root, strip_components=1)
    modes["blender"] = 0o755
    for required in ("blender", "lib/libblender_cpu_check.so", "5.2/scripts"):
        if not (blender_root / required).exists():
            fail(f"Blender archive is missing {required}")
    if not (blender_root / "blender").is_file():
        fail("Blender executable is not a regular file")
    modes["blender/blender"] = 0o755

    if args.runtime_directory:
        runtime = args.runtime_directory.resolve()
        if not runtime.is_dir():
            fail(f"Blender runtime directory is missing: {runtime}")
        for required in ("lib/libEGL.so.1", "lib/libEGL_mesa.so.0",
                         "egl_vendor.json"):
            if not (runtime / required).is_file():
                fail(f"Blender runtime is missing {required}")
        if not (runtime / "lib/dri/virtio_gpu_dri.so").is_file() and \
                not list((runtime / "lib").glob("libgallium-*.so")):
            fail("Blender runtime lacks a Mesa virgl driver "
                 "(dri/virtio_gpu_dri.so or libgallium-*.so)")
        shutil.copytree(runtime, blender_root, dirs_exist_ok=True,
                        symlinks=False)
        print(f"Merged runtime closure from {runtime}", flush=True)

    probe_target = rootfs / "tests" / "blender_gpu_probe.py"
    probe_target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(args.probe, probe_target)
    modes["tests/blender_gpu_probe.py"] = 0o644
    if args.gui_probe:
        gui_target = rootfs / "tests" / "blender_gui_probe.py"
        shutil.copyfile(args.gui_probe, gui_target)
        modes["tests/blender_gui_probe.py"] = 0o644
    for relative, mode in (
        ("users", 0o755),
        ("users/blender", 0o755),
        ("users/blender/config", 0o700),
        ("users/blender/tmp", 0o700),
        ("users/blender/run", 0o700),
    ):
        directory = rootfs / relative
        directory.mkdir(parents=True, exist_ok=True)
        modes[relative] = mode

    manifest_lines: list[str] = [
        "# B3 Blender 5.2.6 Linux OS data filesystem manifest",
        "# Generated by scripts/stage-linux-blender.py; D=directory F=file.",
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
            mode = 0o755 if relative in ("blender/blender",
                                         "blender/blender-launcher") else 0o644
        manifest_lines.append(f"F|{mode:04o}|{path.resolve()}|{relative}")

    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    total_bytes = sum(path.stat().st_size for path in files)
    print(f"Rootfs: {len(files)} files, {len(directories)} directories, "
          f"{total_bytes / (1024 * 1024):.1f} MiB", flush=True)
    if total_bytes > args.size_mib * 1024 * 1024 * 3 // 4:
        fail("staging tree is too large for the requested ext4 image size")

    image_tool = repo / "build/lwext4-journal-image-4g/lwext4-journal-image.exe"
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
        "B3 Blender 5.2.6 Linux OS data disk\n"
        f"package: {args.package.resolve()} sha256={actual_hash}\n"
        f"probe: {args.probe.resolve()}\n"
        f"gui-probe: {args.gui_probe.resolve() if args.gui_probe else 'none'}\n"
        f"staging-directory: {staging}\n"
        f"manifest: {args.manifest.resolve()} entries={len(manifest_lines) - 2}\n"
        f"tree-bytes: {total_bytes}\n"
        f"seed-sha256: {seed_hash}{' (removed)' if not args.keep_seed else ''}\n"
        f"output: {args.output.resolve()} sha256={output_hash} "
        f"bytes={args.output.stat().st_size}\n",
        encoding="utf-8")
    print(f"Created {args.output} ({args.output.stat().st_size} bytes, "
          f"sha256 {output_hash})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
