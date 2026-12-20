#!/usr/bin/env python3
"""Generate a pinned Ubuntu 6.8.0-31 x86_64 PCI layout profile from headers.

The layout authority is a freestanding clang compilation against the exact
generic/common kernel headers. A supplied vmlinux BTF is cross-checked and
recorded as corroboration; it is not used to generate the layout values.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from linux_btf_pci_layout import Btf, BtfError, elf_btf_section, extract_layout


PROFILE_ID = 0x680031
VERMAGIC = "6.8.0-31-generic SMP preempt mod_unload modversions "
EXPECTED = {
    "generic_headers_package_sha256":
        "dae8b1c95ad3a07d6a280c505cde6fa214bbc08db9e8ff75f58bbfab7ac991ae",
    "common_headers_package_sha256":
        "b332a7edf4ea4b5124c52496b5a18d0c1858dd85b1d91fd4dba6f1e2978b3548",
    "config_sha256":
        "8992e8fa18ce928434108a9caef58812199c0a15a291341e041229bfb107f1a1",
    "module_symvers_sha256":
        "3b9b363198a8f0dd4e5aa430f3c321f1c134a3c8c1e1b048239b0c222eaf4d57",
    "compiled_header_dependencies_sha256":
        "6846c8f4a32cf41de9f8fb00f4ff6fd1e69cc4601088f34a979dd2d711b0693f",
    "compiled_header_dependency_count": 594,
}
SYMBOL_PREFIX = "os_linux_pci_layout_"
SYMBOL_RE = re.compile(
    r"^[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+[A-Za-z]\s+"
    r"os_linux_pci_layout_([A-Za-z0-9_]+)$")

STRUCT_FIELDS: dict[str, dict[str, str]] = {
    "pci_device_id": {
        "vendor": "pci_device_id_vendor",
        "device": "pci_device_id_device",
        "subvendor": "pci_device_id_subvendor",
        "subdevice": "pci_device_id_subdevice",
        "class": "pci_device_id_class",
        "class_mask": "pci_device_id_class_mask",
        "driver_data": "pci_device_id_driver_data",
        "override_only": "pci_device_id_override_only",
    },
    "pci_driver": {
        "name": "pci_driver_name", "id_table": "pci_driver_id_table",
        "probe": "pci_driver_probe", "remove": "pci_driver_remove",
    },
    "pci_dev": {
        "dev": "pci_dev_dev", "bus": "pci_dev_bus", "devfn": "pci_dev_devfn",
        "vendor": "pci_dev_vendor", "device": "pci_dev_device",
        "subsystem_vendor": "pci_dev_subsystem_vendor",
        "subsystem_device": "pci_dev_subsystem_device",
        "class": "pci_dev_class", "revision": "pci_dev_revision",
        "irq": "pci_dev_irq", "resource": "pci_dev_resource",
    },
    "device": {"parent": "device_parent", "bus": "device_bus",
               "driver": "device_driver",
               "driver_data": "device_driver_data", "class": "device_class",
               "kobj": "device_kobj", "init_name": "device_init_name"},
    "device_driver": {"name": "device_driver_name", "bus": "device_driver_bus"},
    "bus_type": {"name": "bus_type_name"},
    "class": {"name": "class_name"},
    "pci_bus": {"number": "pci_bus_number"},
    "resource": {
        "start": "resource_start", "end": "resource_end",
        "flags": "resource_flags",
    },
    "kobject": {"name": "kobject_name"},
}


class ProfileError(Exception):
    pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def dependency_digest(depfile: Path, roots: tuple[Path, ...]) -> tuple[str, int]:
    """Hash exact header files consumed by clang, including generated headers."""
    raw = depfile.read_text(encoding="utf-8")
    raw = raw.replace("\\\r\n", " ").replace("\\\n", " ")
    if ":" not in raw:
        raise ProfileError("clang dependency output has no target separator")
    dependencies = raw.split(":", 1)[1].split()
    selected: dict[Path, str] = {}
    resolved_roots = tuple(root.resolve() for root in roots)
    for token in dependencies:
        path = Path(token).resolve()
        if any(path == root or root in path.parents for root in resolved_roots):
            if not path.is_file():
                raise ProfileError(f"clang dependency is missing: {path}")
            selected[path] = path.as_posix()
    if not selected:
        raise ProfileError("clang dependency output contains no target headers")
    h = hashlib.sha256()
    for path, display in sorted(selected.items(), key=lambda item: item[1]):
        name = display.encode("utf-8")
        h.update(len(name).to_bytes(4, "little"))
        h.update(name)
        h.update(path.stat().st_size.to_bytes(8, "little"))
        h.update(bytes.fromhex(sha256_file(path)))
    return h.hexdigest(), len(selected)


def check_hash(path: Path, expected: str, label: str) -> str:
    actual = sha256_file(path)
    if actual != expected:
        raise ProfileError(f"{label} SHA-256 mismatch: {actual} != {expected}")
    return actual


def parse_symbols(nm: Path, obj: Path) -> dict[str, int]:
    result = subprocess.run([str(nm), "-S", "--size-sort", str(obj)],
                            check=False, capture_output=True, text=True)
    if result.returncode:
        raise ProfileError(f"llvm-nm failed: {result.stderr.strip()}")
    values: dict[str, int] = {}
    for line in result.stdout.splitlines():
        match = SYMBOL_RE.match(line.strip())
        if not match:
            continue
        name = match.group(2)
        size = int(match.group(1), 16)
        if size < 1 or name in values:
            raise ProfileError(f"invalid or duplicate probe symbol {name}")
        values[name] = size - 1
    expected = {"pci_device_id_size", "pci_driver_size", "pci_dev_size",
                "device_size", "device_driver_size", "bus_type_size",
                "class_size", "pci_bus_size", "resource_size",
                "kobject_size"}
    for fields in STRUCT_FIELDS.values():
        expected.update(fields.values())
    if set(values) != expected:
        raise ProfileError(
            f"probe symbol set mismatch; missing={sorted(expected - set(values))}, "
            f"extra={sorted(set(values) - expected)}")
    return values


def to_structs(values: dict[str, int]) -> dict[str, object]:
    structs: dict[str, object] = {}
    for name, fields in STRUCT_FIELDS.items():
        structs[name] = {
            "size": values[f"{name}_size"],
            "fields": {field: values[symbol] for field, symbol in fields.items()},
        }
    return structs


def compile_probe(args: argparse.Namespace) -> tuple[dict[str, int], str, str, int]:
    common = args.common_headers.resolve(strict=True)
    generic = args.generic_headers.resolve(strict=True)
    include_dirs = [
        common / "arch/x86/include",
        generic / "arch/x86/include/generated",
        common / "include", generic / "include",
        common / "arch/x86/include/uapi",
        generic / "arch/x86/include/generated/uapi",
        common / "include/uapi", generic / "include/generated/uapi",
    ]
    for directory in include_dirs:
        if not directory.is_dir():
            raise ProfileError(f"required include directory missing: {directory}")
    clang = args.clang.resolve(strict=True)
    llvm_nm = args.llvm_nm.resolve(strict=True)
    source = args.probe_source.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="os-linux-pci-layout-") as temp:
        obj = Path(temp) / "linux_pci_layout_probe.o"
        depfile = Path(temp) / "linux_pci_layout_probe.d"
        command = [str(clang), "--target=x86_64-linux-gnu", "-m64",
                   "-D__KERNEL__", "-ffreestanding", "-fno-pic", "-fno-pie",
                   "-nostdinc"]
        for include_dir in include_dirs:
            command.extend(["-I", str(include_dir)])
        command.extend([
            "-include", str(generic / "include/generated/autoconf.h"),
            "-include", str(common / "include/linux/kconfig.h"),
            "-MD", "-MF", str(depfile),
            "-c", str(source), "-o", str(obj),
        ])
        compiled = subprocess.run(command, check=False, capture_output=True,
                                  text=True)
        if compiled.returncode:
            raise ProfileError("header probe compile failed:\n" +
                               compiled.stderr[-12000:])
        values = parse_symbols(llvm_nm, obj)
        dep_sha, dep_count = dependency_digest(depfile, (common, generic))
    version = subprocess.run([str(clang), "--version"], check=True,
                             capture_output=True, text=True).stdout.splitlines()[0]
    return values, version, dep_sha, dep_count


def build_profile(args: argparse.Namespace) -> tuple[dict[str, object], dict[str, object]]:
    generic_pkg = args.generic_package.resolve(strict=True)
    common_pkg = args.common_package.resolve(strict=True)
    generic = args.generic_headers.resolve(strict=True)
    common = args.common_headers.resolve(strict=True)
    config = args.kernel_config.resolve(strict=True)
    symvers = args.module_symvers.resolve(strict=True)
    btf_path = args.kernel_btf.resolve(strict=True)
    generic_pkg_sha = check_hash(
        generic_pkg, EXPECTED["generic_headers_package_sha256"],
        "Ubuntu generic headers package")
    common_pkg_sha = check_hash(
        common_pkg, EXPECTED["common_headers_package_sha256"],
        "Ubuntu common headers package")
    config_sha = check_hash(config, EXPECTED["config_sha256"], "kernel config")
    symvers_sha = check_hash(symvers, EXPECTED["module_symvers_sha256"],
                             "Module.symvers")
    release = (generic / "include/generated/utsrelease.h").read_text()
    if 'UTS_RELEASE "6.8.0-31-generic"' not in release:
        raise ProfileError("generic headers UTS_RELEASE is not 6.8.0-31-generic")
    config_text = config.read_text(encoding="utf-8")
    for option in ("CONFIG_DEBUG_INFO_BTF=y", "CONFIG_DEBUG_INFO_BTF_MODULES=y",
                   "CONFIG_RANDSTRUCT_NONE=y"):
        if option not in config_text:
            raise ProfileError(f"target kernel config lacks {option}")

    values, compiler, dep_sha, dep_count = compile_probe(args)
    if (dep_sha != EXPECTED["compiled_header_dependencies_sha256"] or
            dep_count != EXPECTED["compiled_header_dependency_count"]):
        raise ProfileError(
            "compiled header dependency set differs from the pinned Ubuntu "
            f"6.8.0-31 tree: sha256={dep_sha}, count={dep_count}")
    header_structs = to_structs(values)
    raw_btf = btf_path.read_bytes()
    try:
        parsed = Btf(elf_btf_section(raw_btf), 8)
        btf_structs = extract_layout(parsed)
    except BtfError as error:
        raise ProfileError(f"cannot extract comparison layouts from BTF: {error}")
    differences = {}
    for struct_name in header_structs:
        left = header_structs[struct_name]
        right = btf_structs.get(struct_name)
        if left != right:
            differences[struct_name] = {"headers": left, "btf": right}

    btf_sha = hashlib.sha256(raw_btf).hexdigest()
    profile = {
        "schema": "os-linux-pci-headers-layout-v1",
        "profile_id": PROFILE_ID,
        "target": {
            "distribution": "Ubuntu 24.04",
            "kernel_release": "6.8.0-31-generic",
            "architecture": "x86_64",
            "vermagic": VERMAGIC,
            "config_sha256": config_sha,
            "module_symvers_sha256": symvers_sha,
        },
        "inputs": {
            "generic_headers_package": {
                "filename": generic_pkg.name, "sha256": generic_pkg_sha},
            "common_headers_package": {
                "filename": common_pkg.name, "sha256": common_pkg_sha},
            "compiled_header_dependencies_sha256": dep_sha,
            "compiled_header_dependency_count": dep_count,
            "probe_source_sha256": sha256_file(args.probe_source.resolve()),
        },
        "measurement": {
            "method": "freestanding clang compile; llvm-nm symbol size minus one",
            "compiler": compiler,
            "target": "x86_64-linux-gnu",
            "structs": header_structs,
        },
        "btf_cross_check": {
            "authority": "corroboration_only",
            "vmlinux_sha256": btf_sha,
            "match": not differences,
            "differences": differences,
        },
    }
    compatible = {
        "schema": "os-linux-pci-layout-v1",
        "profile_id": PROFILE_ID,
        "vermagic": VERMAGIC,
        "source_btf_sha256": btf_sha,
        "structs": header_structs,
    }
    if differences and not args.allow_btf_diff:
        raise ProfileError("headers/BTF layout mismatch; see --allow-btf-diff to "
                           "write an evidence profile with explicit differences")
    return profile, compatible


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generic-package", type=Path, required=True)
    parser.add_argument("--common-package", type=Path, required=True)
    parser.add_argument("--generic-headers", type=Path, required=True)
    parser.add_argument("--common-headers", type=Path, required=True)
    parser.add_argument("--kernel-config", type=Path, required=True)
    parser.add_argument("--module-symvers", type=Path, required=True)
    parser.add_argument("--kernel-btf", type=Path, required=True)
    parser.add_argument("--clang", type=Path, required=True)
    parser.add_argument("--llvm-nm", type=Path, required=True)
    parser.add_argument("--probe-source", type=Path,
                        default=Path("scripts/linux_pci_layout_probe.c"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--compatible-output", type=Path)
    parser.add_argument("--allow-btf-diff", action="store_true")
    args = parser.parse_args()
    try:
        profile, compatible = build_profile(args)
        rendered = json.dumps(profile, indent=2) + "\n"
        profile_sha = hashlib.sha256(rendered.encode()).hexdigest()
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered, encoding="utf-8", newline="\n")
        if args.compatible_output:
            args.compatible_output.parent.mkdir(parents=True, exist_ok=True)
            args.compatible_output.write_text(
                json.dumps(compatible, indent=2) + "\n",
                encoding="utf-8", newline="\n")
        print(f"wrote header-authoritative profile {args.output}")
        print(f"header profile sha256 {profile_sha}")
        print("BTF cross-check: " +
              ("MATCH" if profile["btf_cross_check"]["match"] else "DIFFERENCES"))
        if not profile["btf_cross_check"]["match"]:
            print(json.dumps(profile["btf_cross_check"]["differences"], indent=2))
        return 0
    except (OSError, subprocess.SubprocessError, ProfileError) as error:
        print(f"linux_headers_pci_layout_profile.py: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
