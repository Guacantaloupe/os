#!/usr/bin/env python3
"""Host-path detection tests for scripts/clean-elf-rpaths.py."""

import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "clean_elf_rpaths", ROOT / "scripts" / "clean-elf-rpaths.py")
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def main():
    check(MODULE.split_search_path("C:/x/y:C:/z/w") ==
          ["C:/x/y", "C:/z/w"],
          "Windows drive-letter colons must not split a search path")
    check(MODULE.split_search_path("/lib:/usr/lib") ==
          ["/lib", "/usr/lib"],
          "target search paths must split on their separators")
    check(MODULE.clean_search_path(b"C:/Users/x/usr/lib") ==
          b"/lib:/usr/lib",
          "a host-only search path must become target-valid")
    check(MODULE.clean_search_path(b"/lib:C:/Users/x/usr/lib") ==
          b"/lib:/usr/lib",
          "a /lib prefix must be retained and deduplicated")
    check(MODULE.clean_search_path(
              b"/lib:C:\\Users\\x\\usr\\lib") == b"/lib:/usr/lib",
          "Windows backslash host paths must be removed")
    check(MODULE.clean_search_path(b"$ORIGIN") is None,
          "$ORIGIN must be retained without a rewrite")
    check(MODULE.clean_search_path(b"$ORIGIN\\") is None,
          "a target-relative backslash must not be treated as a host path")
    check(MODULE.clean_search_path(b"/lib:/usr/lib") is None,
          "an already target-valid search path must be untouched")
    check(MODULE.clean_search_path(
              b"$ORIGIN:C:/Users/x/usr/lib") ==
          b"$ORIGIN:/lib:/usr/lib",
          "$ORIGIN must survive beside a removed host path")
    check(MODULE.clean_search_path(
              b"/custom/lib:C:/Users/x/usr/lib") ==
          b"/custom/lib:/lib:/usr/lib",
          "target segments must survive beside a removed host path")
    print("PASS clean-elf-rpaths host-path detection and target rewriting")


if __name__ == "__main__":
    main()
