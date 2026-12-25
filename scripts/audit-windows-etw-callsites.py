#!/usr/bin/env python3
"""Static audit of ETW import call sites in real AMD64 Native .sys images.

Read-only PE parsing + llvm-objdump disassembly on host. Never loads or runs
drivers on the host kernel. Return-value dependence classification is a static
heuristic over the instructions following each IAT/thunk call and is reported
together with verbatim instruction snippets for review.
"""

import argparse
import collections
import json
import pathlib
import re
import struct
import subprocess


ETW_SYMBOLS = (
    "EtwRegister",
    "EtwUnregister",
    "EtwWriteTransfer",
    "EtwSetInformation",
)


def parse_sections_and_imports(data, symbols=ETW_SYMBOLS):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not PE")
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    if struct.unpack_from("<H", data, opt)[0] != 0x20B:
        raise ValueError("not PE32+")
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    imp_rva, imp_size = struct.unpack_from("<II", data, opt + 112 + 8)
    secs = []
    so = opt + optsz
    for _ in range(nsec):
        vsz, va, rsz, roff = struct.unpack_from("<IIII", data, so + 8)
        chars = struct.unpack_from("<I", data, so + 36)[0]
        secs.append((va, max(vsz, rsz), roff, rsz, chars))
        so += 40

    def r2o(rva):
        for va, sz, roff, rsz, _ in secs:
            if va <= rva < va + sz:
                return roff + (rva - va)
        raise ValueError(f"rva out of sections: {rva:x}")

    iat = {}
    if imp_rva:
        d = r2o(imp_rva)
        while True:
            oft, _ts, _fc, _nrva, ft = struct.unpack_from("<IIIII", data, d)
            if oft == 0 and ft == 0:
                break
            lookup = oft or ft
            i = 0
            while True:
                val = struct.unpack_from("<Q", data, r2o(lookup) + i * 8)[0]
                if val == 0:
                    break
                if not (val & (1 << 63)):
                    noff = r2o(val & 0x7FFFFFFF)
                    nm = data[noff + 2:data.index(b"\0", noff + 2)].decode("ascii", errors="replace")
                    if nm in symbols:
                        iat.setdefault(nm, []).append(ft + i * 8)
                i += 1
            d += 20
    return image_base, secs, iat


INSN_RE = re.compile(r"^\s*([0-9a-f]+):\s+(\S+)(?:\s+(.*))?$")


def load_instructions(path, objdump, image_base):
    out = subprocess.check_output(
        [objdump, "-d", "--no-show-raw-insn", str(path)],
        encoding="utf-8", errors="replace")
    insns = []
    for line in out.splitlines():
        m = INSN_RE.match(line)
        if m:
            va = int(m.group(1), 16)
            mnem = m.group(2)
            ops = (m.group(3) or "").strip()
            insns.append((va - image_base, mnem, ops))
    return insns


def classify_after(insns, index_by_addr, call_addr):
    idx = index_by_addr.get(call_addr)
    if idx is None:
        return "unparsed_site"
    tested = False
    saved_reg = False
    saved_mem = False
    for k in range(idx + 1, min(len(insns), idx + 12)):
        _addr, mnem, ops = insns[k]
        if mnem.startswith("nop") or mnem.startswith("data16") or mnem.startswith("endbr"):
            continue
        if mnem.startswith("j"):
            return "branches_on_status" if tested else "return_ignored_or_clobbered"
        if mnem.startswith("ret") or mnem.startswith("call"):
            break
        if mnem.startswith("test") and ("%eax" in ops or "%rax" in ops):
            tested = True
            continue
        if mnem.startswith("cmp") and ("%eax" in ops or "%rax" in ops):
            tested = True
            continue
        if tested and (mnem.startswith("set") or mnem.startswith("cmov")):
            return "branches_on_status"
        if mnem.startswith("mov") and ops.startswith(("%eax,", "%rax,")) and "," in ops:
            dst = ops.split(",", 1)[1].strip()
            if dst.startswith("%") and "(" not in dst:
                saved_reg = True
            else:
                saved_mem = True
            continue
        # Any other instruction defining or consuming eax/rax ends the clean window.
        if "%eax" in ops or "%rax" in ops or mnem.startswith("pop"):
            break
    if tested:
        return "tests_status_without_branch_in_window"
    if saved_mem:
        return "stores_status_memory"
    if saved_reg:
        return "stores_status_register"
    return "return_ignored_or_clobbered"


def find_sites_from_insns(insns, base, slot_rvas):
    slot_vas = {base + r for r in slot_rvas}
    thunks = set()
    direct_sites = set()
    imm_comment_re = re.compile(r"#\s*0x([0-9a-fA-F]+)")
    imm_direct_re = re.compile(r"^0x([0-9a-fA-F]+)")
    for addr, mnem, ops in insns:
        if mnem.startswith("call") or mnem.startswith("jmp"):
            mc = imm_comment_re.search(ops)
            if mc and (int(mc.group(1), 16) in slot_vas):
                if mnem.startswith("jmp"):
                    thunks.add(addr)
                else:
                    direct_sites.add(addr)
                continue
            md = imm_direct_re.match(ops)
            if md and mnem.startswith("call") and int(md.group(1), 16) - base in thunks:
                pass
    # second pass after collecting all thunks (thunks may appear after callers)
    for addr, mnem, ops in insns:
        if mnem.startswith("call"):
            md = imm_direct_re.match(ops)
            if md and (int(md.group(1), 16) - base) in thunks:
                direct_sites.add(addr)
    return direct_sites


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--driver-dir", default="C:/Windows/System32/drivers")
    ap.add_argument("--objdump", default="C:/Program Files/LLVM/bin/llvm-objdump.exe")
    ap.add_argument("--output", required=True, type=pathlib.Path)
    ap.add_argument("--max-drivers", type=int, default=0, help="0 = all matching importers")
    ap.add_argument("--symbols", default=",".join(ETW_SYMBOLS), help="comma-separated import symbols")
    args = ap.parse_args()

    symbols = tuple(x.strip() for x in args.symbols.split(",") if x.strip())
    totals = {s: collections.Counter() for s in symbols}
    drivers_out = []
    driver_dir = pathlib.Path(args.driver_dir)
    candidates = []
    for p in sorted(driver_dir.glob("*.sys")):
        try:
            data = p.read_bytes()
            _base, _secs, iat = parse_sections_and_imports(data, symbols)
        except Exception:
            continue
        if iat:
            candidates.append((p, data, _base, _secs, iat))
    if args.max_drivers:
        candidates = candidates[:args.max_drivers]

    for idx, (p, data, base, secs, iat) in enumerate(candidates, 1):
        try:
            insns = load_instructions(p, args.objdump, base)
        except Exception as exc:
            drivers_out.append({"file": p.name, "error": str(exc)})
            continue
        index_by_addr = {a: i for i, (a, _m, _o) in enumerate(insns)}
        drv_rec = {"file": p.name, "symbols": {}}
        for sym in symbols:
            slots = iat.get(sym, [])
            if not slots:
                continue
            sites = find_sites_from_insns(insns, base, slots)
            counts = collections.Counter()
            samples = []
            for call_rva in sorted(sites):
                cls = classify_after(insns, index_by_addr, call_rva)
                counts[cls] += 1
                totals[sym][cls] += 1
                if len(samples) < 2:
                    ci = index_by_addr.get(call_rva)
                    snippet = []
                    if ci is not None:
                        lo = max(0, ci - 3)
                        hi = min(len(insns), ci + 8)
                        for a, m, o in insns[lo:hi]:
                            prefix = ">" if a == call_rva else " "
                            snippet.append(f"{prefix} {a:x}: {m} {o}")
                    samples.append({"call_rva": hex(call_rva), "class": cls, "snippet": snippet})
            drv_rec["symbols"][sym] = {
                "sites": len(sites),
                "classes": dict(counts),
                "samples": samples,
            }
        drivers_out.append(drv_rec)
        if idx % 40 == 0:
            print(f"processed {idx}/{len(candidates)} matching drivers", flush=True)

    summary = {
        "note": "Static call-site return-value heuristic only. Not OS runtime evidence and not a proof of driver behavior.",
        "drivers_with_etw_imports_scanned": len(candidates),
        "per_symbol_totals": {s: dict(c) for s, c in totals.items()},
        "drivers": drivers_out,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(summary, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")
    print("summary:", json.dumps(summary["per_symbol_totals"], sort_keys=True))
    print(f"wrote {args.output}")


if __name__ == "__main__":
    main()
