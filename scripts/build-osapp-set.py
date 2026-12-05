#!/usr/bin/env python3
"""Build the OS-native applications selected for one target ISA."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import osapp_package


REPOSITORY = Path(__file__).resolve().parent.parent
PACKAGE_DIRECTORY = Path("build/osapps")
APP_ID_RE = re.compile(
    r"^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+"
    r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$"
)
SLUG_RE = re.compile(r"^[a-z0-9-]{1,63}$")


class BuildSetError(Exception):
    pass


def _fail(message: str) -> None:
    raise BuildSetError(message)


def _is_link(path: Path) -> bool:
    try:
        metadata = path.lstat()
    except FileNotFoundError:
        return False
    return osapp_package._is_link_or_reparse_point(path, metadata)


def _repository_path(value: Path, label: str) -> Path:
    candidate = value if value.is_absolute() else REPOSITORY / value
    candidate = Path(os.path.abspath(candidate))
    try:
        relative = candidate.relative_to(REPOSITORY)
    except ValueError:
        _fail(f"{label} must stay inside the repository: {value}")

    cursor = REPOSITORY
    for component in relative.parts:
        cursor = cursor / component
        if _is_link(cursor):
            _fail(f"{label} path contains a link or reparse point: {cursor}")

    resolved = candidate.resolve(strict=False)
    try:
        resolved.relative_to(REPOSITORY)
    except ValueError:
        _fail(f"{label} resolves outside the repository: {value}")
    return resolved


def _path_overlaps(first: Path, second: Path) -> bool:
    return first == second or first in second.parents or second in first.parents


def _discover_projects() -> list[Path]:
    hello = _repository_path(
        Path("examples/osapp-hello"), "required example project"
    )
    if _is_link(hello) or not hello.is_dir():
        _fail(f"required example project is missing or invalid: {hello}")
    projects = [hello.resolve(strict=True)]

    applications = _repository_path(Path("applications"), "applications root")
    if applications.exists() or applications.is_symlink():
        if _is_link(applications) or not applications.is_dir():
            _fail(f"applications root must be a real directory: {applications}")
        for project in sorted(applications.iterdir(), key=lambda item: item.name):
            if _is_link(project):
                _fail(f"application entry must not be a link or reparse point: {project}")
            if not project.is_dir():
                continue
            app_json = project / "app.json"
            if not app_json.exists() and not app_json.is_symlink():
                continue
            if _is_link(app_json) or not app_json.is_file():
                _fail(f"application manifest must be a regular file: {app_json}")
            projects.append(project.resolve(strict=True))

    if len(set(projects)) != len(projects):
        _fail("the same application project was discovered more than once")
    return projects


def _read_project_manifest(project: Path) -> dict[str, object]:
    app_json = project / "app.json"
    if _is_link(app_json) or not app_json.is_file():
        _fail(f"application manifest is missing or invalid: {app_json}")
    try:
        manifest = osapp_package._decode_manifest(
            app_json.read_bytes(), f"{project.name}/app.json"
        )
        osapp_package._validate_manifest(manifest, require_files=False)
    except (osapp_package.PackageError, OSError) as error:
        _fail(str(error))
    return manifest


def _run_generator(packages: list[Path], output: Path) -> None:
    generator = REPOSITORY / "scripts" / "generate-osapp-catalog.py"
    command = [sys.executable, str(generator)]
    for package in packages:
        command.extend(("--package", str(package)))
    command.extend(("--output", str(output)))
    result = subprocess.run(
        command, cwd=REPOSITORY, capture_output=True, text=True, check=False
    )
    if result.returncode:
        detail = (result.stderr or result.stdout).strip()
        _fail(f"catalog generation failed: {detail or result.returncode}")


def _write_temporary_file(parent: Path, content: str, prefix: str) -> Path:
    descriptor, name = tempfile.mkstemp(prefix=prefix, suffix=".tmp", dir=parent)
    temporary = Path(name)
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8", newline="\n") as output:
            output.write(content)
            output.flush()
            os.fsync(output.fileno())
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise
    return temporary


def _parse_arguments(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target-isa", required=True,
                        choices=("x86_64", "aarch64"))
    parser.add_argument("--clang", required=True, type=Path)
    parser.add_argument("--linker", required=True, type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument(
        "--catalog", type=Path,
        default=Path("kernel/include/abi/os_app_catalog_generated.h"),
    )
    parser.add_argument("--set", dest="set_path", type=Path)
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    temporaries: list[Path] = []
    try:
        args = _parse_arguments(argv)
        target_isa = args.target_isa
        output_dir = _repository_path(
            args.output_dir or Path("build/osapps") / target_isa,
            "output directory",
        )
        catalog_path = _repository_path(args.catalog, "catalog output")
        set_path = _repository_path(
            args.set_path or Path(f"build/osapp-set-{target_isa}.json"),
            "application set output",
        )
        package_dir = _repository_path(PACKAGE_DIRECTORY, "package directory")
        if catalog_path == set_path:
            _fail("catalog and application set outputs must be different files")

        projects = _discover_projects()
        manifests: list[tuple[Path, dict[str, object], str, Path]] = []
        seen_ids: set[str] = set()
        seen_slugs: set[str] = set()
        package_paths: list[Path] = []

        for project in projects:
            manifest = _read_project_manifest(project)
            app_id = manifest["id"]
            if not isinstance(app_id, str) or not APP_ID_RE.fullmatch(app_id):
                _fail(f"{project}/app.json has an invalid application ID")
            slug = app_id.rsplit(".", 1)[-1]
            if not SLUG_RE.fullmatch(slug):
                _fail(f"{app_id}: final ID component is not a boot-safe slug")
            if app_id in seen_ids:
                _fail(f"duplicate application ID: {app_id}")
            if slug in seen_slugs:
                _fail(f"duplicate application slug: {slug}")
            seen_ids.add(app_id)
            seen_slugs.add(slug)

            package_path = package_dir / f"{slug}.osapp.zip"
            package_path = _repository_path(package_path, "package output")
            if _path_overlaps(package_path, project):
                _fail(f"package output overlaps its source project: {package_path}")
            package_paths.append(package_path)
            manifests.append((project, manifest, slug, package_path))

        for output_path, label in ((output_dir, "ELF output directory"),
                                   (package_dir, "package directory")):
            if any(_path_overlaps(output_path, project) for project in projects):
                _fail(f"{label} overlaps an application source project")
        elf_paths = [output_dir / f"{slug}.elf"
                     for _, manifest, slug, _ in manifests
                     if target_isa in manifest["build"]["targetISAs"]]

        if any(path in (catalog_path, set_path) for path in
               [*package_paths, *elf_paths]):
            _fail("catalog or application set output collides with an app artifact")

        package_dir.mkdir(parents=True, exist_ok=True)
        output_dir.mkdir(parents=True, exist_ok=True)
        _repository_path(package_dir, "package directory")
        _repository_path(output_dir, "ELF output directory")
        for parent in {catalog_path.parent, set_path.parent}:
            parent.mkdir(parents=True, exist_ok=True)
            _repository_path(parent, "metadata output directory")

        built_apps: list[dict[str, str]] = []
        for project, source_manifest, slug, package_path in manifests:
            osapp_package.pack_project(project, package_path)
            verified_manifest = osapp_package.verify_package(
                package_path, announce=False
            )
            if verified_manifest["id"] != source_manifest["id"]:
                _fail(f"packed package identity changed: {package_path}")
            if target_isa not in verified_manifest["build"]["targetISAs"]:
                continue

            elf_path = output_dir / f"{slug}.elf"
            if _is_link(elf_path):
                _fail(f"ELF output must not be a link or reparse point: {elf_path}")
            clang = args.clang if args.clang.is_absolute() else REPOSITORY / args.clang
            linker = args.linker if args.linker.is_absolute() else REPOSITORY / args.linker
            osapp_package.build_package(
                package_path, elf_path, target_isa, clang, linker,
                announce=False,
            )
            if (_is_link(elf_path) or not elf_path.is_file() or
                    elf_path.stat().st_size == 0):
                _fail(f"application build did not produce a regular ELF: {elf_path}")
            relative_elf = elf_path.resolve(strict=True).relative_to(REPOSITORY)
            boot_filename = (f"osapp-{slug}.elf" if target_isa == "x86_64"
                             else f"osapp-{slug}-aarch64.elf")
            built_apps.append({
                "id": verified_manifest["id"],
                "slug": slug,
                "moduleTag": f"osapp:{slug}",
                "elfPath": relative_elf.as_posix(),
                "bootFilename": boot_filename,
            })

        if not built_apps:
            _fail(f"no discovered application declares target ISA {target_isa}")

        catalog_path.parent.mkdir(parents=True, exist_ok=True)
        set_path.parent.mkdir(parents=True, exist_ok=True)
        catalog_stage = catalog_path.with_name(
            f".{catalog_path.name}.osapp-stage-{os.getpid()}"
        )
        set_stage: Path | None = None
        temporaries.append(catalog_stage)
        if catalog_stage.exists() or _is_link(catalog_stage):
            _fail(f"temporary catalog path already exists: {catalog_stage}")
        _run_generator(package_paths, catalog_stage)

        output_set = {
            "formatVersion": 1,
            "targetISA": target_isa,
            "applications": built_apps,
        }
        set_stage = _write_temporary_file(
            set_path.parent,
            json.dumps(output_set, ensure_ascii=False, indent=2) + "\n",
            f".{set_path.name}.osapp-stage-",
        )
        temporaries.append(set_stage)

        _repository_path(catalog_path, "catalog output")
        _repository_path(set_path, "application set output")
        os.replace(catalog_stage, catalog_path)
        temporaries.remove(catalog_stage)
        os.replace(set_stage, set_path)
        temporaries.remove(set_stage)
        print(f"Built {len(built_apps)} OS-native apps for {target_isa}.")
        print(f"Catalog: {catalog_path.relative_to(REPOSITORY).as_posix()}")
        print(f"Application set: {set_path.relative_to(REPOSITORY).as_posix()}")
        return 0
    except (BuildSetError, osapp_package.PackageError,
            OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"OS app set: error: {error}", file=sys.stderr)
        return 2
    finally:
        for temporary in temporaries:
            temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    raise SystemExit(main())
