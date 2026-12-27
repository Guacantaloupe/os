#!/usr/bin/env python3
"""Static PE import gap scan for real AMD64 Native .sys files.

Uses only repository PE parsing (audit-windows-driver-imports.py); never loads
or executes drivers on the host. Results are static import coverage, not OS
runtime compatibility evidence.
"""

import argparse
import collections
import importlib.util
import json
from pathlib import Path


def load_auditor(repo_root: Path):
    script = repo_root / "scripts" / "audit-windows-driver-imports.py"
    spec = importlib.util.spec_from_file_location("win_import_audit", script)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver-dir", default="C:/Windows/System32/drivers")
    parser.add_argument("--profile", default="nt_io_device_10_0_26100_9974")
    parser.add_argument("--shim-source",
                        default="kernel/user/driver_compat_windows_shims.c")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    auditor = load_auditor(repo_root)
    table_exports = auditor.profile_export_names(
        Path(args.shim_source), args.profile)
    exports = {k.lower(): v for k, v in table_exports.items()}
    nt_exports = exports["ntoskrnl.exe"]

    scanned = 0
    skipped = 0
    zero_missing = []
    symlink_importers = 0
    min_missing_symlink = None
    nt_missing_hist = collections.Counter()
    lowest_gaps = []

    for path in sorted(Path(args.driver_dir).glob("*.sys")):
        try:
            entries = auditor.parse_pe_imports(path.read_bytes())
        except Exception:
            skipped += 1
            continue
        scanned += 1
        names = {e["symbol"] for e in entries if e.get("symbol")}
        missing_nt = sorted({
            e["symbol"] for e in entries
            if (e.get("module") or "").lower() == "ntoskrnl.exe"
            and e.get("symbol")
            and e["symbol"].lower() not in nt_exports
        })
        for s in missing_nt:
            nt_missing_hist[s] += 1
        ordinal_missing = sum(1 for e in entries if e.get("ordinal") is not None)
        other_missing = 0
        non_nt_modules = set()
        for e in entries:
            mod = (e.get("module") or "").lower()
            if mod == "ntoskrnl.exe":
                if e.get("symbol") is None:
                    other_missing += 1
                continue
            non_nt_modules.add(mod)
            m_exp = exports.get(mod, set())
            if e.get("symbol") is None or e["symbol"].lower() not in m_exp:
                other_missing += 1

        rec = {
            "file": path.name,
            "import_count": len(entries),
            "missing_ntoskrnl": missing_nt,
            "other_module_missing_count": other_missing,
            "non_nt_modules": sorted(non_nt_modules),
            "ordinal_missing_count": ordinal_missing,
        }
        if (not missing_nt and not other_missing
                and not ordinal_missing and non_nt_modules == set()):
            zero_missing.append(rec)
        if "IoCreateSymbolicLink" in names:
            symlink_importers += 1
            key = (len(missing_nt), other_missing, len(non_nt_modules))
            if min_missing_symlink is None or key < min_missing_symlink[0]:
                min_missing_symlink = (key, rec)
        if not other_missing and not ordinal_missing and missing_nt:
            lowest_gaps.append(rec)

    lowest_gaps.sort(key=lambda r: (len(r["missing_ntoskrnl"]), r["file"]))
    zero_missing.sort(key=lambda r: r["file"])
    result = {
        "note": "Static import coverage only; not OS runtime execution evidence.",
        "driver_dir": str(Path(args.driver_dir)),
        "profile": args.profile,
        "scanned_amd64_native_sys": scanned,
        "skipped_non_matching_or_unparsed": skipped,
        "ntoskrnl_only_zero_missing_drivers": zero_missing,
        "symlink_importing_driver_count": symlink_importers,
        "smallest_missing_import_symlink_importer": min_missing_symlink[1] if min_missing_symlink else None,
        "lowest_ntoskrnl_only_gaps": lowest_gaps[:12],
        "top_missing_ntoskrnl_symbols": [
            {"symbol": s, "driver_count": c}
            for s, c in nt_missing_hist.most_common(40)
        ],
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, ensure_ascii=True) + "\n",
                           encoding="utf-8")
    print(f"scanned={scanned} zero_missing_nt_only={len(zero_missing)} "
          f"symlink_importers={symlink_importers}")
    print(f"wrote {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
