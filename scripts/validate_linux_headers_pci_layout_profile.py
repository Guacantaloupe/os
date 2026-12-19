#!/usr/bin/env python3
"""Recompile and validate the pinned Ubuntu PCI layout evidence profile."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

import linux_headers_pci_layout_profile as profile_builder


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--compatible-profile", type=Path)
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
    args = parser.parse_args()
    try:
        expected, compatible = profile_builder.build_profile(args)
        actual = json.loads(args.profile.read_text(encoding="utf-8"))
        if actual != expected:
            print("profile content differs from fresh exact-header compilation",
                  file=sys.stderr)
            print("expected layout:", json.dumps(
                expected["measurement"]["structs"], indent=2), file=sys.stderr)
            print("actual layout:", json.dumps(
                actual.get("measurement", {}).get("structs"), indent=2),
                  file=sys.stderr)
            return 1
        if args.compatible_profile:
            actual_compatible = json.loads(
                args.compatible_profile.read_text(encoding="utf-8"))
            if actual_compatible != compatible:
                raise profile_builder.ProfileError(
                    "os-linux-pci-layout-v1 conversion does not match header profile")
        print("header compile profile: MATCH")
        print("BTF cross-check: " +
              ("MATCH" if expected["btf_cross_check"]["match"]
               else "DIFFERENCES"))
        if not expected["btf_cross_check"]["match"]:
            print(json.dumps(expected["btf_cross_check"]["differences"], indent=2))
            return 2
        print("validated exact package, config, Module.symvers, header dependencies, "
              "compiled layouts, and compatible schema")
        return 0
    except (OSError, json.JSONDecodeError, profile_builder.ProfileError) as error:
        print(f"validate_linux_headers_pci_layout_profile.py: {error}",
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
