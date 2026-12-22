#!/usr/bin/env python3
"""Resolve the DT_NEEDED closure of Linux target ELF files.

The closure is resolved against an ordered list of library search directories.
Libraries that the OS provides in its immutable /lib module VFS can be excluded
with --base-lib. Output is JSON so build scripts can consume the selected files
directly.
"""

import argparse
import json
import os
import re
import subprocess
import sys

NEEDED_RE = re.compile(r"NEEDED\s+Shared library: \[(.+?)\]")
SONAME_RE = re.compile(r"SONAME\s+Library soname: \[(.+?)\]")


def needed_libraries(readobj, path):
    result = subprocess.run(
        [readobj, "-d", path],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if result.returncode != 0:
        raise RuntimeError(
            f"llvm-readobj failed for {path}: {result.stderr.strip()}"
        )
    return NEEDED_RE.findall(result.stdout)


def library_soname(readobj, path):
    result = subprocess.run(
        [readobj, "-d", path], capture_output=True, text=True,
        encoding="utf-8", errors="replace",
    )
    if result.returncode != 0:
        raise RuntimeError(f"llvm-readobj failed for {path}: {result.stderr.strip()}")
    match = SONAME_RE.search(result.stdout)
    return match.group(1) if match else None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", action="append", default=[],
                        help="root ELF whose closure should be resolved")
    parser.add_argument("--root-list", action="append", default=[],
                        help="file containing one root ELF per line")
    parser.add_argument("--search-dir", action="append", required=True,
                        help="ordered library search directory")
    parser.add_argument("--base-lib", action="append", default=[],
                        help="soname provided by the immutable /lib module VFS")
    parser.add_argument("--library-override", action="append", default=[],
                        metavar="SONAME=PATH",
                        help="prefer this ELF for a soname and resolve its dependencies")
    parser.add_argument(
        "--llvm-readobj",
        default=os.path.join(
            os.environ.get("LLVM", r"C:\Program Files\LLVM\bin"),
            "llvm-readobj.exe",
        ),
    )
    args = parser.parse_args()

    readobj = args.llvm_readobj
    if not os.path.isfile(readobj):
        raise SystemExit(f"llvm-readobj not found: {readobj}")

    overrides = {}
    for entry in args.library_override:
        name, separator, path = entry.partition("=")
        path = os.path.abspath(path)
        if not separator or not name or os.path.basename(name) != name or not os.path.isfile(path):
            raise SystemExit(f"invalid library override: {entry}")
        if name in overrides or library_soname(readobj, path) != name:
            raise SystemExit(f"duplicate override or ELF soname mismatch: {entry}")
        overrides[name] = path

    search_dirs = []
    for directory in args.search_dir:
        absolute = os.path.abspath(directory)
        if not os.path.isdir(absolute):
            raise SystemExit(f"search directory missing: {absolute}")
        if absolute not in search_dirs:
            search_dirs.append(absolute)

    roots = []
    root_inputs = list(args.root)
    for root_list in args.root_list:
        try:
            with open(root_list, "r", encoding="utf-8") as stream:
                root_inputs.extend(
                    line.strip() for line in stream
                    if line.strip() and not line.lstrip().startswith("#")
                )
        except OSError as error:
            raise SystemExit(f"root list unreadable: {root_list}: {error}")
    for root in root_inputs:
        absolute = os.path.abspath(root)
        if not os.path.isfile(absolute):
            raise SystemExit(f"root ELF missing: {absolute}")
        roots.append(absolute)
    roots = list(dict.fromkeys(roots))
    if not roots:
        raise SystemExit("no root ELFs supplied")

    base_libs = set(args.base_lib)
    closure = {}
    pending = list(roots)
    scanned = set()
    unresolved = set()

    while pending:
        path = pending.pop()
        if path in scanned:
            continue
        scanned.add(path)
        for name in needed_libraries(readobj, path):
            if name in base_libs:
                continue
            if name in closure or name in unresolved:
                continue
            resolved = overrides.get(name)
            if resolved is None:
                for directory in search_dirs:
                    candidate = os.path.join(directory, name)
                    if os.path.isfile(candidate):
                        resolved = candidate
                        break
            if not resolved:
                unresolved.add(name)
                continue
            closure[name] = resolved
            pending.append(resolved)

    libraries = []
    for name in sorted(closure):
        path = closure[name]
        libraries.append({
            "name": name,
            "path": path,
            "size": os.path.getsize(path),
        })

    duplicates = {}
    for name in sorted(closure):
        candidates = [
            os.path.join(directory, name)
            for directory in search_dirs
            if os.path.isfile(os.path.join(directory, name))
        ]
        if len(candidates) > 1:
            duplicates[name] = candidates

    output = {
        "roots": roots,
        "search_dirs": search_dirs,
        "base_libs": sorted(base_libs),
        "libraries": libraries,
        "unresolved": sorted(unresolved),
        "duplicates": duplicates,
    }
    json.dump(output, sys.stdout, indent=2)
    sys.stdout.write("\n")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:  # keep stdout clean for JSON consumers
        print(f"closure resolution failed: {error}", file=sys.stderr)
        sys.exit(1)
