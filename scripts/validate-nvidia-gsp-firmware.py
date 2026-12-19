#!/usr/bin/env python3
"""Revalidate a staged Ada GSP image before it enters the boot image."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import sys


PACKAGER_PATH = Path(__file__).with_name("package-nvidia-linux-driver.py")
SPEC = importlib.util.spec_from_file_location("nvidia_linux_packager", PACKAGER_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot load NVIDIA packager validator: {PACKAGER_PATH}")
PACKAGER = importlib.util.module_from_spec(SPEC)
sys.path.insert(0, str(PACKAGER_PATH.parent))
SPEC.loader.exec_module(PACKAGER)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--release", required=True)
    parser.add_argument("--ucodes", type=Path,
                        help="paired ucodes_ga10x.bin from the same explicit release")
    parser.add_argument("--ucodes-release",
                        help="release that supplied --ucodes; must equal --release")
    parser.add_argument("--ada-boot-assets", type=Path,
                        help=("upstream Nouveau extractor nvidia/ad102/gsp directory "
                              "selected by the upstream nvidia/ad107 -> ad102 alias"))
    parser.add_argument("--ada-boot-release",
                        help="release that supplied the AD102-family bootloader and booter files")
    parser.add_argument("--json", action="store_true",
                        help="emit the validated firmware section sizes as JSON")
    args = parser.parse_args()
    if not re.fullmatch(r"[0-9]+\.[0-9]+(?:\.[0-9]+){0,2}", args.release):
        parser.error("--release must be an explicit NVIDIA release ID")
    if bool(args.ucodes) != bool(args.ucodes_release):
        parser.error("--ucodes and --ucodes-release must be provided together")
    if args.ucodes_release is not None and not re.fullmatch(
            r"[0-9]+\.[0-9]+(?:\.[0-9]+){0,2}", args.ucodes_release):
        parser.error("--ucodes-release must be an explicit NVIDIA release ID")
    if args.ucodes_release is not None and args.ucodes_release != args.release:
        parser.error("GSP --release and UCODES --ucodes-release must match exactly")
    if bool(args.ada_boot_assets) != bool(args.ada_boot_release):
        parser.error("--ada-boot-assets and --ada-boot-release must be provided together")
    if args.ada_boot_release is not None and not re.fullmatch(
            r"[0-9]+\.[0-9]+(?:\.[0-9]+){0,2}", args.ada_boot_release):
        parser.error("--ada-boot-release must be an explicit NVIDIA release ID")
    if args.ada_boot_release is not None and args.ada_boot_release != args.release:
        parser.error("GSP --release and --ada-boot-release must match exactly")
    try:
        firmware_path, firmware = PACKAGER.read_bounded_file(
            args.firmware, "GSP firmware", PACKAGER.MAX_FIRMWARE_BYTES)
        image_size, signature_size, release = \
            PACKAGER.validate_ada_gsp_firmware_elf(firmware, args.release)
        gsp_sections = PACKAGER.describe_ada_gsp_sections(firmware)
        ucodes_data = None
        ucodes_size = None
        ucodes_sha256 = None
        ada_boot_assets = None
        if args.ucodes is not None:
            ucodes_path = args.ucodes.resolve(strict=True)
            if not ucodes_path.is_file() or ucodes_path.name != "ucodes_ga10x.bin":
                raise RuntimeError(
                    "paired UCODES input must be the upstream regular file ucodes_ga10x.bin")
            if firmware_path.parent.resolve(strict=True) != \
                    ucodes_path.parent.resolve(strict=True):
                raise RuntimeError(
                    "GSP and UCODES inputs must come from the same extracted firmware directory")
            ucodes_path, ucodes_data = PACKAGER.read_bounded_file(
                ucodes_path, "paired UCODES input", PACKAGER.MAX_FIRMWARE_BYTES)
            if not 1 <= len(ucodes_data) <= PACKAGER.MAX_FIRMWARE_BYTES:
                raise RuntimeError("UCODES firmware must contain 1 through 64 MiB")
            ucodes_size = len(ucodes_data)
            ucodes_sha256 = hashlib.sha256(ucodes_data).hexdigest()
        if args.ada_boot_assets is not None:
            ada_boot_assets = PACKAGER.validate_ada_boot_asset_directory(
                args.ada_boot_assets, args.ada_boot_release)
        ad107_profile = PACKAGER.validate_ad107_gsp_pair(
            firmware, ucodes_data, args.release)
    except (OSError, RuntimeError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps({
            "firmware_size_bytes": len(firmware),
            "firmware_sha256": hashlib.sha256(firmware).hexdigest(),
            "fwimage_size_bytes": image_size,
            "signature_size_bytes": signature_size,
            "gsp_sections": gsp_sections,
            "release": release,
            "ucodes_size_bytes": ucodes_size,
            "ucodes_sha256": ucodes_sha256,
            "ucodes_source_release": args.ucodes_release,
            "ucodes_format": "opaque-unparsed-upstream-external-bindata",
            "ad107_profile": ad107_profile,
            "ada_boot_assets": ada_boot_assets,
        }, sort_keys=True))
    else:
        print("Validated staged Ada GSP ELF: "
              f".fwimage={image_size} bytes, "
              f".fwsignature_ad10x={signature_size} bytes, release={release}")
        print("Matched exact 10de:28a0 / AD107 GSP profile: "
              f"sha256={ad107_profile['exact_asset_sha256']['gsp']}")
        if args.ucodes is not None:
            print("Validated paired UCODES input identity: "
                  f"size={ucodes_size} bytes, sha256={ucodes_sha256}, "
                  f"declared release={args.ucodes_release}; format remains opaque")
        if ada_boot_assets is not None:
            print("Validated exact AD102-family boot assets selected by the upstream "
                  f"nvidia/ad107 -> ad102 alias for declared release={args.ada_boot_release}; "
                  "GSP boot readiness is not claimed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
