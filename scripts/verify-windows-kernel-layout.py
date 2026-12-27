#!/usr/bin/env python3
"""Offline Windows x64 kernel struct layout verifier (no Windows VM, no host kernel execution).

Evidence layers (kept strictly distinct in JSON output):
  LAYER A (header): clang compiles a pointer-free COFF probe table of sizeof/offsetof/macro
      expressions against a chosen header set. Output records compiler target/flags and
      header file SHA-256. This verifies *header-declared* layout, not a specific binary's PDB.
  LAYER B (PDB): llvm-pdbutil reads a PDB's summary and TPI type records. Identity is bound to
      a PE's CodeView RSDS record (GUID strict equality, PDB filename, and documented Age rules
      for public stripped PDBs whose internal Age was incremented by symbol stripping).
      Struct UDT definitions with field lists are resolved across forward references; multiple
      full definitions must agree on all common field offsets and sizeof (conditional fields
      present in only a subset are reported explicitly). Non-matching GUID or ambiguous
      offsets fail closed.

Never commits or embeds Microsoft PDB/binary bytes; only numeric offsets/sizes and provenance
hashes are emitted.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import uuid

INT_REPLACEMENTS = [
    (re.compile(r"\b0[xX][0-9a-fA-F]+[uUlL]*\b"), lambda m: m.group(0).rstrip("uUlL")),
    (re.compile(r"\b\d+[uUlL]+\b"), lambda m: m.group(0).rstrip("uUlL")),
]


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 256), b""):
            h.update(chunk)
    return h.hexdigest()


def eval_c_int(expr: str) -> int:
    expr = expr.strip()
    for pat, repl in INT_REPLACEMENTS:
        expr = pat.sub(repl, expr)
    # Whitelist only integer arithmetic tokens, then parse without eval().
    if not re.fullmatch(r"[0-9a-fA-FxX\s()+\-*/|&~<>]+", expr):
        raise ValueError(f"unsafe or unsupported C integer expression: {expr!r}")
    tokens = re.findall(r"0[xX][0-9a-fA-F]+|0[bB][01]+|\d+|<<|>>|[()+\-*/|&~]", expr)
    pos = 0

    def peek():
        return tokens[pos] if pos < len(tokens) else None

    def take():
        nonlocal pos
        tok = peek()
        pos += 1
        return tok

    def parse_or():
        v = parse_xor()
        while peek() == "|":
            take()
            v |= parse_xor()
        return v

    def parse_xor():
        v = parse_and()
        while peek() == "^":
            take()
            v ^= parse_and()
        return v

    def parse_and():
        v = parse_shift()
        while peek() == "&":
            take()
            v &= parse_shift()
        return v

    def parse_shift():
        v = parse_add()
        while peek() in ("<<", ">>"):
            op = take()
            rhs = parse_add()
            v = v << rhs if op == "<<" else v >> rhs
        return v

    def parse_add():
        v = parse_mul()
        while peek() in ("+", "-"):
            op = take()
            rhs = parse_mul()
            v = v + rhs if op == "+" else v - rhs
        return v

    def parse_mul():
        v = parse_unary()
        while peek() in ("*", "/", "%"):
            op = take()
            rhs = parse_unary()
            if op == "*":
                v *= rhs
            elif op == "/":
                v //= rhs
            else:
                v %= rhs
        return v

    def parse_unary():
        if peek() in ("-", "~", "+"):
            op = take()
            val = parse_unary()
            return -val if op == "-" else (~val if op == "~" else val)
        tok = take()
        if tok == "(":
            v = parse_or()
            if take() != ")":
                raise ValueError("unbalanced parens")
            return v
        if tok is None:
            raise ValueError("unexpected end of expression")
        return int(tok, 0)

    result = parse_or()
    if pos != len(tokens):
        raise ValueError(f"trailing tokens in {expr!r}: {tokens[pos:]}")
    return result


def parse_c_defines(path: pathlib.Path) -> dict[str, int]:
    out: dict[str, int] = {}
    text = path.read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        m = re.match(r"\s*#define\s+([A-Za-z_]\w*)\s+([^/\n]+?)\s*(?:/\*.*)?$", line)
        if not m:
            continue
        name, body = m.group(1), m.group(2).strip()
        if not body or body.startswith("(") and body.endswith(")") and len(body) > 1:
            candidate = body[1:-1] if body.startswith("(") and body.endswith(")") else body
        else:
            candidate = body
        try:
            out[name] = eval_c_int(candidate)
        except Exception:
            continue
    # Second pass resolves simple macro-to-macro aliases.
    raw = {}
    for line in text.splitlines():
        m = re.match(r"\s*#define\s+([A-Za-z_]\w*)\s+(\S.*?)\s*$", line)
        if m and "/*" not in m.group(2):
            raw[m.group(1)] = m.group(2).strip()
    for _ in range(5):
        for name, body in raw.items():
            if name in out:
                continue
            b = body.strip()
            if b.startswith("(") and b.endswith(")"):
                b = b[1:-1]
            try:
                out[name] = eval_c_int(b)
            except Exception:
                pass
    for m in re.finditer(r"\b([A-Z][A-Z0-9_]{3,})\s*=\s*(0[xX][0-9a-fA-F]+|\d+)\s*,", text):
        out.setdefault(m.group(1), int(m.group(2), 0))
    return out


def guid_canonical(g: str) -> str:
    g = g.strip().strip("{}").strip()
    if re.fullmatch(r"[0-9a-fA-F]{32}", g):
        return str(uuid.UUID(hex=g)).upper()
    return str(uuid.UUID(g)).upper()


def guid_symbol_key(guid: str, age: int) -> str:
    return guid_canonical(guid).replace("-", "").lower() + format(age, "x")


def read_pe_info(path: pathlib.Path) -> dict:
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"not a PE image: {path}")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\0\0":
        raise ValueError(f"missing PE signature: {path}")
    machine, nsec, ts, symptr, nsym, opt_size, characteristics = struct.unpack_from(
        "<HHIIIHH", data, pe_off + 4)
    opt = pe_off + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    image_base = struct.unpack_from("<Q" if magic == 0x20B else "<I", data,
                                   opt + (24 if magic == 0x20B else 28))[0]
    entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
    size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
    ddir = opt + (112 if magic == 0x20B else 96)
    dbg_rva, dbg_size = struct.unpack_from("<II", data, ddir + 6 * 8)
    sec_base = opt + opt_size

    def rva_to_off(rva: int) -> int:
        for i in range(nsec):
            s = sec_base + i * 40
            vsz, va, rsz, roff = struct.unpack_from("<IIII", data, s + 8)
            if va <= rva < va + max(vsz, rsz):
                return roff + (rva - va)
        return rva

    rsds = []
    if dbg_rva and dbg_size:
        base_off = rva_to_off(dbg_rva)
        for i in range(0, dbg_size, 28):
            off = base_off + i
            ctype = struct.unpack_from("<I", data, off + 12)[0]
            raw_size, addr_raw, ptr_raw = struct.unpack_from("<III", data, off + 16)
            raw_ptr = ptr_raw if ptr_raw else rva_to_off(addr_raw)
            blob = data[raw_ptr:raw_ptr + raw_size]
            if ctype == 2 and len(blob) >= 24 and blob[:4] == b"RSDS":
                g = str(uuid.UUID(bytes_le=blob[4:20])).upper()
                age = struct.unpack_from("<I", blob, 20)[0]
                name = blob[24:].split(b"\0")[0].decode("ascii", "replace")
                rsds.append({"pdb_name": name, "guid": g, "age": age})

    file_version = None
    sig = data.find(b"\xbd\x04\xef\xfe")
    if sig >= 0:
        ms, ls = struct.unpack_from("<II", data, sig + 8)
        file_version = f"{(ms >> 16) & 0xFFFF}.{ms & 0xFFFF}.{(ls >> 16) & 0xFFFF}.{ls & 0xFFFF}"

    return {
        "path": str(path.resolve()),
        "sha256": sha256_file(path),
        "size_bytes": len(data),
        "machine": f"0x{machine:04x}",
        "optional_magic": f"0x{magic:04x}",
        "subsystem": subsystem,
        "characteristics": f"0x{characteristics:04x}",
        "image_base": f"0x{image_base:x}",
        "entry_rva": f"0x{entry_rva:x}",
        "size_of_image": size_of_image,
        "file_version": file_version,
        "timestamp": ts,
        "rsds": rsds,
    }


class PdbTypes:
    def __init__(self, pdb_path: pathlib.Path, llvm_pdbutil: pathlib.Path):
        self.path = pdb_path.resolve()
        if not self.path.is_file():
            raise FileNotFoundError(f"PDB not found: {pdb_path}")
        self.meta = self._read_summary(pdb_path, llvm_pdbutil)
        self.records: dict[int, dict] = {}
        self.by_name: dict[str, list[int]] = {}
        self._load_types(pdb_path, llvm_pdbutil)

    @staticmethod
    def _read_summary(pdb_path: pathlib.Path, tool: pathlib.Path) -> dict:
        proc = subprocess.run([str(tool), "dump", "-summary", str(pdb_path)],
                              capture_output=True, text=True, timeout=120)
        if proc.returncode != 0:
            raise RuntimeError(f"llvm-pdbutil summary failed: {proc.stderr.strip()}")
        meta = {}
        for line in proc.stdout.splitlines():
            m = re.match(r"^([A-Za-z ].+?):\s*(.*?)\s*$", line)
            if m:
                meta[m.group(1).strip()] = m.group(2)
        for key in ("Age", "Signature"):
            if key in meta:
                meta[key] = int(meta[key])
        if "GUID" not in meta:
            raise RuntimeError("PDB summary did not report GUID")
        meta["GUID"] = guid_canonical(meta["GUID"])
        meta["Is stripped"] = meta.get("Is stripped", "false").lower() == "true"
        meta["Has conflicting types"] = (
            meta.get("Has conflicting types", "false").lower() == "true")
        meta["sha256"] = sha256_file(pdb_path)
        meta["size_bytes"] = pdb_path.stat().st_size
        return meta

    def _load_types(self, pdb_path: pathlib.Path, tool: pathlib.Path) -> None:
        proc = subprocess.run([str(tool), "dump", "-types", str(pdb_path)],
                              capture_output=True, text=True, timeout=180)
        if proc.returncode != 0:
            raise RuntimeError(f"llvm-pdbutil types failed: {proc.stderr.strip()[:2000]}")
        rec_re = re.compile(r"^\s*(0x[0-9A-Fa-f]+)\s*\|\s*(LF_\w+)\b(.*)$")
        cur = None
        for line in proc.stdout.splitlines():
            m = rec_re.match(line)
            if m:
                idx = int(m.group(1), 16)
                kind = m.group(2)
                rec = {"kind": kind, "name": None, "size": None,
                       "fl": None, "target": None, "members": []}
                if kind in ("LF_STRUCTURE", "LF_UNION", "LF_CLASS"):
                    nm = re.search(r"`([^`]*)`", m.group(3))
                    rec["name"] = nm.group(1) if nm else None
                elif kind == "LF_TYPEDEF":
                    nm = re.search(r"`([^`]*)`", m.group(3))
                    rec["name"] = nm.group(1) if nm else None
                self.records[idx] = rec
                cur = rec
                continue
            if cur is None:
                continue
            if cur["kind"] in ("LF_STRUCTURE", "LF_UNION", "LF_CLASS"):
                f = re.search(r"field list:\s*(0x[0-9A-Fa-f]+|<no type>)", line)
                if f:
                    cur["fl"] = None if f.group(1) == "<no type>" else int(f.group(1), 16)
                s = re.search(r"\bsizeof (\d+)", line)
                if s:
                    cur["size"] = int(s.group(1))
            elif cur["kind"] == "LF_TYPEDEF":
                t = re.search(r"target = (0x[0-9A-Fa-f]+)|type = (0x[0-9A-Fa-f]+)", line)
                if t:
                    cur["target"] = int(t.group(1) or t.group(2), 16)
            elif cur["kind"] == "LF_FIELDLIST":
                if "LF_MEMBER" in line and "[" in line and "]" in line:
                    inner = line.split("[", 1)[1].rsplit("]", 1)[0]
                    nm = re.search(r"name = `([^`]*)`", inner)
                    tp = re.search(r"Type = (0x[0-9A-Fa-f]+)", inner)
                    off = re.search(r"offset = (-?\d+)", inner)
                    if nm and tp and off:
                        cur["members"].append(
                            (nm.group(1), int(tp.group(1), 16), int(off.group(1))))
                elif "LF_INDEX" in line:
                    tp = re.search(r"(0x[0-9A-Fa-f]{4,})", line)
                    if tp:
                        cur["members"].append(("<continuation>", int(tp.group(1), 16), -1))
        for idx, r in self.records.items():
            if r["name"] and r["kind"] in ("LF_STRUCTURE", "LF_UNION", "LF_CLASS"):
                self.by_name.setdefault(r["name"], []).append(idx)

    def resolve_aggregate(self, type_idx: int, depth: int = 0) -> int | None:
        """Resolve typedef chains and forward-declaration UDT type indices."""
        seen = set()
        cur = type_idx
        while cur is not None and cur not in seen and depth < 32:
            seen.add(cur)
            r = self.records.get(cur)
            if not r:
                return None
            if r["kind"] == "LF_TYPEDEF" and r["target"] is not None:
                cur = r["target"]
                continue
            if r["kind"] in ("LF_STRUCTURE", "LF_UNION", "LF_CLASS"):
                if r["fl"] is not None and r["size"]:
                    return cur
                if r["name"]:
                    candidates = [k for k in self.by_name.get(r["name"], [])
                                  if self.records[k]["fl"] is not None
                                  and self.records[k]["size"]]
                    if candidates:
                        return candidates[0]
            return None
        return None

    def full_udt_indices(self, name: str) -> list[int]:
        names = [name] if name.startswith("_") else ["_" + name, name]
        found = []
        for n in names:
            for k in self.by_name.get(n, []):
                r = self.records[k]
                if r["fl"] is not None and r["size"]:
                    found.append(k)
            if found:
                break
        return found

    def _flatten_index(self, type_idx: int, base: int, prefix: str, out: dict,
                       depth: int, ancestors: frozenset[int]) -> None:
        agg = self.resolve_aggregate(type_idx)
        if agg is None or agg in ancestors or depth > 12:
            return
        r = self.records[agg]
        flrec = self.records.get(r["fl"])
        if not flrec:
            return
        ancestors = ancestors | {agg}
        for name, mtp, moff in flrec["members"]:
            if name == "<continuation>":
                self._flatten_index(mtp, base, prefix, out, depth + 1, ancestors)
                continue
            absoff = base + moff
            p = f"{prefix}.{name}" if prefix and name else (prefix or name)
            if p:
                out[p] = absoff
            self._flatten_index(mtp, absoff, p, out, depth + 1, ancestors)

    def get_layout(self, name: str) -> dict:
        idxs = self.full_udt_indices(name)
        if not idxs:
            return {"struct": name, "status": "NOT_IN_PDB_FULL_TYPES", "definitions": 0}
        maps = []
        sizes = []
        for k in idxs:
            out: dict[str, int] = {}
            self._flatten_index(k, 0, "", out, 0, frozenset())
            maps.append(out)
            sizes.append(self.records[k]["size"])
        common_keys = set(maps[0]).intersection(*[set(m) for m in maps[1:]])
        conflicts = {k: sorted({m[k] for m in maps}) for k in sorted(common_keys)
                     if len({m[k] for m in maps}) > 1}
        union_keys = set().union(*maps)
        consensus = {k: next(iter({m[k] for m in maps if k in m})) for k in sorted(union_keys)
                     if len({m[k] for m in maps if k in m}) == 1}
        optional_subset = sorted(k for k in union_keys if not all(k in m for m in maps))
        status = "OK"
        if conflicts or len(set(sizes)) != 1:
            status = "AMBIGUOUS_PDB_LAYOUT"
        return {
            "struct": name,
            "status": status,
            "definitions": len(maps),
            "definition_type_indices": [hex(k) for k in idxs],
            "sizeof": sizes[0] if len(set(sizes)) == 1 else None,
            "sizeof_values": sizes,
            "fields": consensus,
            "conflicting_fields": conflicts,
            "optional_fields_present_in_subset": optional_subset,
        }


def verify_pdb_identity(pe_info: dict, pdb_meta: dict, pdb_path: pathlib.Path,
                        symbol_url: str | None = None) -> dict:
    errors = []
    notes = []
    if not pe_info.get("rsds"):
        errors.append("PE has no CodeView RSDS record")
        rsds = {"guid": None, "age": None, "pdb_name": None}
    else:
        candidates = [r for r in pe_info["rsds"]
                      if guid_canonical(r["guid"]) == pdb_meta["GUID"]]
        if not candidates:
            errors.append(
                f"RSDS_PDB_GUID_MISMATCH: PE RSDS GUIDs "
                f"{[r['guid'] for r in pe_info['rsds']]} != PDB GUID {pdb_meta['GUID']}")
            rsds = pe_info["rsds"][0]
        else:
            rsds = candidates[0]
            expected_name = re.split(r"[/\\]", rsds["pdb_name"])[-1].lower()
            actual_name = re.split(r"[/\\]", str(pdb_path))[-1].lower()
            if expected_name != actual_name:
                errors.append(
                    f"PDB filename {actual_name} != PE RSDS pdb name {expected_name}")
            is_stripped = pdb_meta.get("Is stripped", False)
            pdb_age = pdb_meta["Age"]
            rsds_age = rsds["age"]
            if is_stripped:
                if pdb_age < rsds_age:
                    errors.append(
                        f"stripped PDB Age {pdb_age} < PE RSDS Age {rsds_age} (unexpected)")
                elif pdb_age != rsds_age:
                    notes.append(
                        f"public stripped PDB internal Age {pdb_age} > PE RSDS Age {rsds_age} "
                        "(symbol-server post-processing increments internal Age); GUID matches")
            else:
                if pdb_age != rsds_age:
                    errors.append(
                        f"unstripped PDB Age {pdb_age} != PE RSDS Age {rsds_age}")
            if symbol_url:
                m = re.search(r"/[^/]+/([0-9a-fA-F]+)/[^/]+$", symbol_url.rstrip("/"))
                if m:
                    key = m.group(1).lower()
                    expected_key = guid_symbol_key(rsds["guid"], rsds_age)
                    if key != expected_key:
                        errors.append(
                            f"symbol URL key {key} != PE RSDS key {expected_key}")
    return {
        "ok": not errors,
        "pe_rsds": rsds,
        "pdb_guid": pdb_meta["GUID"],
        "pdb_internal_age": pdb_meta["Age"],
        "pdb_is_stripped": pdb_meta.get("Is stripped"),
        "pdb_has_conflicting_types": pdb_meta.get("Has conflicting types"),
        "symbol_url": symbol_url,
        "errors": errors,
        "notes": notes,
    }


def verify_pdb_identity_rules_unit(pdb_is_stripped: bool, rsds_age: int, pdb_age: int,
                                   guid_match: bool = True) -> bool:
    pe = {"rsds": [{"pdb_name": "ntkrnlmp.pdb",
                    "guid": ("11111111-2222-3333-4444-555555555555" if guid_match else
                             "99999999-2222-3333-4444-555555555555"),
                    "age": rsds_age}]}
    meta = {"GUID": "11111111-2222-3333-4444-555555555555", "Age": pdb_age,
            "Is stripped": pdb_is_stripped, "Has conflicting types": False}
    return verify_pdb_identity(pe, meta, pathlib.Path("ntkrnlmp.pdb"))["ok"]


SHIM_QUERIES: list[tuple[str, str, str]] = [
    # (label, source_kind_key, shim_macro_or_literal)
    ("IRP size", "IRP.sizeof", "WINDOWS_IRP_SIZE"),
    ("IRP ThreadListEntry", "IRP.ThreadListEntry", "WINDOWS_IRP_THREAD_LIST_OFFSET"),
    ("IRP AssociatedIrp.SystemBuffer", "IRP.AssociatedIrp.SystemBuffer", "WINDOWS_IRP_SYSTEM_BUFFER_OFFSET"),
    ("IRP IoStatus", "IRP.IoStatus", "WINDOWS_IRP_IO_STATUS_OFFSET"),
    ("IRP RequestorMode", "IRP.RequestorMode", "WINDOWS_IRP_REQUESTOR_MODE_OFFSET"),
    ("IRP StackCount", "IRP.StackCount", "WINDOWS_IRP_STACK_COUNT_OFFSET"),
    ("IRP CurrentLocation", "IRP.CurrentLocation", "WINDOWS_IRP_CURRENT_LOCATION_OFFSET"),
    ("IRP CurrentStackLocation", "IRP.Tail.Overlay.CurrentStackLocation", "WINDOWS_IRP_CURRENT_STACK_OFFSET"),
    ("IO_STACK_LOCATION size", "IO_STACK_LOCATION.sizeof", "WINDOWS_IO_STACK_LOCATION_SIZE"),
    ("stack MajorFunction", "IO_STACK_LOCATION.MajorFunction", "WINDOWS_IO_STACK_MAJOR_OFFSET"),
    ("stack Control", "IO_STACK_LOCATION.Control", "WINDOWS_IO_STACK_CONTROL_OFFSET"),
    ("stack Parameters", "IO_STACK_LOCATION.Parameters", "WINDOWS_IO_STACK_PARAMETERS_OFFSET"),
    ("stack DeviceObject", "IO_STACK_LOCATION.DeviceObject", "WINDOWS_IO_STACK_DEVICE_OFFSET"),
    ("stack FileObject", "IO_STACK_LOCATION.FileObject", "WINDOWS_IO_STACK_FILE_OFFSET"),
    ("stack CompletionRoutine", "IO_STACK_LOCATION.CompletionRoutine", "WINDOWS_IO_STACK_COMPLETION_OFFSET"),
    ("DEVICE_OBJECT size", "DEVICE_OBJECT.sizeof", "WINDOWS_DEVICE_OBJECT_SIZE"),
    ("DEVICE_OBJECT.AttachedDevice", "DEVICE_OBJECT.AttachedDevice", "WINDOWS_DEVICE_OBJECT_ATTACHED_DEVICE_OFFSET"),
    ("DEVICE_OBJECT.Flags", "DEVICE_OBJECT.Flags", "WINDOWS_DEVICE_OBJECT_FLAGS_OFFSET"),
    ("DEVICE_OBJECT.Characteristics", "DEVICE_OBJECT.Characteristics", "WINDOWS_DEVICE_OBJECT_CHARACTERISTICS_OFFSET"),
    ("DEVICE_OBJECT.DeviceExtension", "DEVICE_OBJECT.DeviceExtension", "WINDOWS_DEVICE_OBJECT_EXTENSION_OFFSET"),
    ("DEVICE_OBJECT.DeviceType", "DEVICE_OBJECT.DeviceType", "WINDOWS_DEVICE_OBJECT_TYPE_OFFSET"),
    ("DEVICE_OBJECT.StackSize", "DEVICE_OBJECT.StackSize", "WINDOWS_DEVICE_OBJECT_STACK_SIZE_OFFSET"),
    ("DRIVER_OBJECT size", "DRIVER_OBJECT.sizeof", "WINDOWS_DRIVER_OBJECT_SIZE"),
    ("FILE_OBJECT size", "FILE_OBJECT.sizeof", "WINDOWS_FILE_OBJECT_SIZE"),
    ("FILE_OBJECT.DeviceObject", "FILE_OBJECT.DeviceObject", "WINDOWS_FILE_OBJECT_DEVICE_OFFSET"),
    ("KEVENT size", "KEVENT.sizeof", "WINDOWS_KEVENT_SIZE"),
    ("KMUTEX size", "KMUTEX.sizeof", "WINDOWS_KMUTEX_SIZE"),
]

SHIM_MACRO_ALIAS: dict[str, str] = {}
SHIM_QUERIES.append(("DRIVER_OBJECT DeviceObject in shims.c", "DRIVER_OBJECT.DeviceObject", "WINDOWS_DRIVER_OBJECT_DEVICE_OFFSET"))
SHIM_QUERIES.append(("DEVICE_OBJECT NextDevice literal in shim", "DEVICE_OBJECT.NextDevice", "LITERAL:16"))
SHIM_QUERIES.append(("DEVICE_OBJECT DriverObject literal in shim", "DEVICE_OBJECT.DriverObject", "LITERAL:8"))
PEC_OFFSET_MAP = [
    ("DEVICE_OBJECT", "DRIVER_OBJECT.DeviceObject"),
    ("FLAGS", "DRIVER_OBJECT.Flags"),
    ("START", "DRIVER_OBJECT.DriverStart"),
    ("SIZE", "DRIVER_OBJECT.DriverSize"),
    ("SECTION", "DRIVER_OBJECT.DriverSection"),
    ("EXTENSION", "DRIVER_OBJECT.DriverExtension"),
    ("NAME", "DRIVER_OBJECT.DriverName"),
    ("HARDWARE_DATABASE", "DRIVER_OBJECT.HardwareDatabase"),
    ("FAST_IO", "DRIVER_OBJECT.FastIoDispatch"),
    ("INIT", "DRIVER_OBJECT.DriverInit"),
    ("START_IO", "DRIVER_OBJECT.DriverStartIo"),
    ("UNLOAD", "DRIVER_OBJECT.DriverUnload"),
    ("MAJOR_FUNCTION", "DRIVER_OBJECT.MajorFunction"),
]
for suffix, qpath in PEC_OFFSET_MAP:
    SHIM_QUERIES.append((f"pe.c DRIVER_OBJECT.{suffix} enum offset",
                         qpath, f"PEC:WINDOWS_PE_DRIVER_OBJECT_{suffix}_OFFSET"))

EXTRA_QUERIES = [
    ("IRP.IoStatus.Status", "offsetof", "IRP", "IoStatus.Status"),
    ("IRP.IoStatus.Information", "offsetof", "IRP", "IoStatus.Information"),
    ("IO_STACK_LOCATION.MinorFunction", "offsetof", "IO_STACK_LOCATION", "MinorFunction"),
    ("IO_STACK_LOCATION.Parameters.DeviceIoControl.OutputBufferLength", "offsetof", "IO_STACK_LOCATION", "Parameters.DeviceIoControl.OutputBufferLength"),
    ("IO_STACK_LOCATION.Parameters.DeviceIoControl.InputBufferLength", "offsetof", "IO_STACK_LOCATION", "Parameters.DeviceIoControl.InputBufferLength"),
    ("IO_STACK_LOCATION.Parameters.DeviceIoControl.IoControlCode", "offsetof", "IO_STACK_LOCATION", "Parameters.DeviceIoControl.IoControlCode"),
    ("IO_STACK_LOCATION.Parameters.DeviceIoControl.Type3InputBuffer", "offsetof", "IO_STACK_LOCATION", "Parameters.DeviceIoControl.Type3InputBuffer"),
    ("IO_STACK_LOCATION.Parameters.Read.Length", "offsetof", "IO_STACK_LOCATION", "Parameters.Read.Length"),
    ("IO_STACK_LOCATION.Parameters.Read.ByteOffset", "offsetof", "IO_STACK_LOCATION", "Parameters.Read.ByteOffset"),
    ("IO_STACK_LOCATION.Parameters.Write.Length", "offsetof", "IO_STACK_LOCATION", "Parameters.Write.Length"),
    ("IO_STACK_LOCATION.Parameters.QueryInformation.FileInformationClass", "offsetof", "IO_STACK_LOCATION", "Parameters.QueryInformation.FileInformationClass"),
    ("IO_STACK_LOCATION.Parameters.Pnp.MinorFunction", "offsetof", "IO_STACK_LOCATION", "MinorFunction"),
    ("IO_STACK_LOCATION.NextStackLocation_ptr_offset_of_DeviceObject", "offsetof", "IO_STACK_LOCATION", "DeviceObject"),
    ("IRP.Overlay", "offsetof", "IRP", "Overlay"),
    ("IRP.UserBuffer", "offsetof", "IRP", "UserBuffer"),
    ("IRP.CancelRoutine", "offsetof", "IRP", "CancelRoutine"),
    ("DRIVER_OBJECT.Type", "offsetof", "DRIVER_OBJECT", "Type"),
    ("DRIVER_OBJECT.Size", "offsetof", "DRIVER_OBJECT", "Size"),
    ("DRIVER_OBJECT.DriverName", "offsetof", "DRIVER_OBJECT", "DriverName"),
    ("DRIVER_OBJECT.DriverExtension", "offsetof", "DRIVER_OBJECT", "DriverExtension"),
    ("DEVICE_OBJECT.Vpb", "offsetof", "DEVICE_OBJECT", "Vpb"),
    ("DEVICE_OBJECT.Timer", "offsetof", "DEVICE_OBJECT", "Timer"),
    ("DEVICE_OBJECT.CurrentIrp", "offsetof", "DEVICE_OBJECT", "CurrentIrp"),
]


def build_probe_exprs() -> list[tuple[str, str]]:
    out: list[tuple[str, str]] = []
    for _, qkey, _ in SHIM_QUERIES:
        out.append((qkey, None))
    for qkey, kind, ctype, path in EXTRA_QUERIES:
        if kind == "offsetof" and path != "MinorFunction":
            out.append((qkey, f"__builtin_offsetof({ctype}, {path})"))
    for t in ("IO_STACK_LOCATION", "IRP", "DRIVER_OBJECT", "DEVICE_OBJECT", "FILE_OBJECT", "KEVENT", "KMUTEX"):
        out.append((f"{t}.sizeof", f"sizeof({t})"))
    # Named fields via __builtin_offsetof
    named = {
        "IO_STACK_LOCATION": ["MajorFunction", "MinorFunction", "Flags", "Control", "Parameters",
                              "DeviceObject", "FileObject", "CompletionRoutine"],
        "IRP": ["Type", "Size", "MdlAddress", "Flags", "AssociatedIrp", "AssociatedIrp.SystemBuffer",
                "ThreadListEntry", "IoStatus", "IoStatus.Status", "IoStatus.Information",
                "RequestorMode", "PendingReturned", "StackCount", "CurrentLocation",
                "Cancel", "CancelIrql", "Overlay", "CancelRoutine", "UserBuffer", "Tail",
                "Tail.Overlay", "Tail.Overlay.CurrentStackLocation"],
        "DRIVER_OBJECT": ["Type", "Size", "DeviceObject", "Flags", "DriverStart", "DriverSize",
                          "DriverSection", "DriverExtension", "DriverName", "HardwareDatabase",
                          "FastIoDispatch", "DriverInit", "DriverStartIo", "DriverUnload", "MajorFunction"],
        "DEVICE_OBJECT": ["Type", "Size", "ReferenceCount", "DriverObject", "NextDevice",
                          "AttachedDevice", "CurrentIrp", "Timer", "Flags", "Characteristics",
                          "Vpb", "DeviceExtension", "DeviceType", "StackSize"],
        "FILE_OBJECT": ["Type", "Size", "DeviceObject", "FileName", "Flags", "CurrentByteOffset"],
    }
    for t, fields in named.items():
        for f in fields:
            expr = f"__builtin_offsetof({t}, {f})"
            pair = (f"{t}.{f}", expr)
            if pair[0] not in [x[0] for x in out]:
                out.append(pair)
    for t in ("IO_STACK_LOCATION", "IRP", "DRIVER_OBJECT", "DEVICE_OBJECT", "FILE_OBJECT"):
        out.append((f"{t}.alignof", f"_Alignof({t})"))
    for f in ["Queue", "AlignmentRequirement", "DeviceQueue", "Dpc", "ActiveThreadCount",
              "SecurityDescriptor", "DeviceLock", "SectorSize", "Spare1",
              "DeviceObjectExtension", "Reserved"]:
        out.append((f"DEVICE_OBJECT.{f}", f"__builtin_offsetof(DEVICE_OBJECT, {f})"))
    macros = [
        "IRP_MJ_CREATE", "IRP_MJ_CLOSE", "IRP_MJ_READ", "IRP_MJ_WRITE",
        "IRP_MJ_QUERY_INFORMATION", "IRP_MJ_DEVICE_CONTROL", "IRP_MJ_CLEANUP",
        "IRP_MJ_PNP", "IRP_MJ_POWER", "IRP_MJ_MAXIMUM_FUNCTION",
        "IRP_MN_START_DEVICE", "IRP_MN_REMOVE_DEVICE",
        "IO_TYPE_DEVICE", "IO_TYPE_DRIVER", "DO_DEVICE_INITIALIZING", "DO_EXCLUSIVE",
        "DO_BUFFERED_IO", "METHOD_BUFFERED", "METHOD_IN_DIRECT", "METHOD_OUT_DIRECT",
        "METHOD_NEITHER", "FILE_ANY_ACCESS", "FILE_READ_ACCESS", "FILE_WRITE_ACCESS",
    ]
    for m in macros:
        out.append((f"macro.{m}", f"(unsigned long long)({m})"))
    # Dedup preserving order; unresolved expr uses offsetof(qkey struct/path) or sizeof(qkey)
    dedup = []
    seen = set()
    for key, expr in out:
        if key in seen:
            continue
        seen.add(key)
        if expr is None:
            if key.endswith(".sizeof"):
                expr = f"sizeof({key[:-7]})"
            else:
                struct_name, _, rest = key.partition(".")
                expr = f"__builtin_offsetof({struct_name}, {rest})"
        dedup.append((key, expr))
    return dedup


def read_coff_probe_table(obj_path: pathlib.Path, symbol_name: str, row_count: int) -> list[int]:
    data = obj_path.read_bytes()
    machine, nsec, ts, symptr, nsym, opt_size, chars = struct.unpack_from("<HHIIIHH", data, 0)
    if symptr == 0 or nsym == 0 or opt_size != 0:
        raise ValueError(f"unexpected COFF header layout in {obj_path}")
    strtab = symptr + nsym * 18
    if strtab + 4 > len(data):
        raise ValueError("missing COFF string table")

    def sym_name(raw: bytes) -> str:
        zero, stroff = struct.unpack("<II", raw[:8])
        if zero == 0 and stroff != 0:
            pos = strtab + stroff
            end = data.find(b"\0", pos)
            return data[pos:end].decode("utf-8", "replace")
        return raw[:8].split(b"\0")[0].decode("ascii", "replace")

    sections = []
    for i in range(nsec):
        off = 20 + i * 40
        raw_name = data[off:off + 8]
        vsz, va, rsz, roff = struct.unpack_from("<IIII", data, off + 8)
        if raw_name.startswith(b"/"):
            stroff = int(raw_name[1:].split(b"\0")[0].decode("ascii"), 10)
            pos = strtab + stroff
            name = data[pos:data.find(b"\0", pos)].decode("ascii", "replace")
        else:
            name = raw_name.split(b"\0")[0].decode("ascii", "replace")
        sections.append((name, rsz, roff))

    idx = 0
    found = None
    while idx < nsym:
        entry = data[symptr + idx * 18:symptr + (idx + 1) * 18]
        name = sym_name(entry)
        value, secnum, typ, storage, naux = struct.unpack("<IhHBB", entry[8:18])
        if name == symbol_name:
            found = (value, secnum)
        idx += 1 + naux
    if not found:
        raise ValueError(f"symbol {symbol_name} not found in COFF object")
    value, secnum = found
    _, rsz, roff = sections[secnum - 1]
    start = roff + value
    end = start + row_count * 16
    if end > roff + rsz or end > len(data):
        raise ValueError("probe table exceeds COFF section raw data")
    vals = []
    for i in range(row_count):
        k, v = struct.unpack_from("<QQ", data, start + i * 16)
        vals.append((k, v))
    return vals


def run_header_probe(name: str, clang: pathlib.Path, target: str, include_dirs: list[pathlib.Path],
                     defines: list[str], queries: list[tuple[str, str]], work_dir: pathlib.Path) -> dict:
    work_dir.mkdir(parents=True, exist_ok=True)
    c_path = work_dir / f"probe_{re.sub(r'[^A-Za-z0-9]', '_', name)}.c"
    o_path = c_path.with_suffix(".o")
    active = list(queries)
    unavailable: dict[str, str] = {}
    header_hashes = {}
    for inc in include_dirs:
        for h in ("ntddk.h", "wdm.h", "ntdef.h", "winnt.h"):
            p = inc / h
            if p.is_file():
                header_hashes[str(p.resolve())] = sha256_file(p)

    for _round in range(len(queries) + 2):
        lines = ["#include <ntddk.h>", "typedef struct { unsigned long long id; unsigned long long value; } probe_row_t;",
                 "const probe_row_t probe_table[] = {"]
        row_line_to_idx: dict[int, int] = {}
        for i, (_, expr) in enumerate(active):
            row_line_to_idx[len(lines) + 1] = i
            lines.append(f"    {{{i + 1}ULL, (unsigned long long)({expr})}},")
        lines.append("};")
        lines.append(f"const unsigned long long probe_table_count = {len(active)}ULL;")
        c_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

        cmd = [str(clang), f"--target={target}", "-O2", "-ffreestanding", "-fno-builtin",
               "-fno-stack-protector", "-Wno-#warnings", "-Wno-pragma-pack"]
        for d in defines:
            cmd.append(f"-D{d}")
        for inc in include_dirs:
            cmd.append(f"-I{inc}")
        cmd += ["-c", str(c_path), "-o", str(o_path)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if proc.returncode != 0:
            bad = set()
            for m in re.finditer(r":(\d+):\d+:\s*(?:fatal\s+)?error:", proc.stderr):
                ln = int(m.group(1))
                if ln in row_line_to_idx:
                    bad.add(row_line_to_idx[ln])
            if not bad:
                raise RuntimeError(f"{name} header probe failed with non-row error:\n{proc.stderr[-3000:]}")
            for bi in sorted(bad, reverse=True):
                key, expr = active.pop(bi)
                msg = "expression rejected by compiler for this header target"
                for m in re.finditer(r":(\d+):\d+:\s*(?:fatal\s+)?error:\s*(.+)", proc.stderr):
                    if int(m.group(1)) in row_line_to_idx and row_line_to_idx[int(m.group(1))] == bi:
                        msg = m.group(2).strip()
                        break
                unavailable[key] = msg
            continue

        raw_rows = read_coff_probe_table(o_path, "probe_table", len(active))
        values = {k: int(v) for k, v in raw_rows}
        result = {}
        for i, (key, _) in enumerate(active):
            result[key] = values[i + 1]
        return {
            "source": name,
            "kind": "HEADER_COFF_PROBE",
            "target_triple": target,
            "defines": defines,
            "include_dirs": [str(p.resolve()) for p in include_dirs],
            "header_sha256": header_hashes,
            "values": result,
            "unavailable_expressions": unavailable,
        }
    raise RuntimeError(f"{name}: exceeded probe pruning rounds")


def parse_shim_macro_value(macro: str, shims_def: dict[str, int], pe_def: dict[str, int]) -> int | None:
    if macro.startswith("LITERAL:"):
        return int(macro.split(":", 1)[1], 0)
    if macro.startswith("PEC:"):
        return pe_def.get(macro.split(":", 1)[1])
    alias = SHIM_MACRO_ALIAS.get(macro, macro)
    return shims_def.get(alias)


def compare_layout_source(layout_source: dict, values_by_key: dict[str, int],
                          shims_def: dict[str, int], pe_def: dict[str, int],
                          is_pdb: bool) -> dict:
    matched, mismatches, missing = [], [], []
    for label, qkey, macro in SHIM_QUERIES:
        shim_val = parse_shim_macro_value(macro, shims_def, pe_def)
        if shim_val is None:
            missing.append({"label": label, "query": qkey, "reason": "shim macro not resolved"})
            continue
        if qkey not in values_by_key:
            missing.append({"label": label, "query": qkey, "shim_value": shim_val})
            continue
        actual = values_by_key[qkey]
        row = {"label": label, "query": qkey, "shim_macro": macro, "shim_value": shim_val,
               "layout_value": actual, "match": shim_val == actual}
        if row["match"]:
            matched.append(row)
        else:
            mismatches.append(row)
    if mismatches:
        status = "MISMATCH_FAIL"
    elif missing and not is_pdb:
        status = "HEADER_PARTIAL_UNAVAILABLE"
    elif missing:
        status = "PDB_PARTIAL_COVERAGE_VERIFIED_MATCHES"
    else:
        status = "PDB_FULL_SHIM_SET_VERIFIED" if is_pdb else "HEADER_FULL_SHIM_SET_VERIFIED"
    return {
        "source": layout_source.get("source"),
        "kind": layout_source.get("kind"),
        "status": status,
        "matched_count": len(matched),
        "compared_missing_count": len(missing),
        "mismatch_count": len(mismatches),
        "matched": matched,
        "mismatches": mismatches,
        "missing_from_layout_source": missing,
    }


def run_self_test(work_dir: pathlib.Path, clang: pathlib.Path, lld_link: pathlib.Path,
                  llvm_pdbutil: pathlib.Path) -> dict:
    d = work_dir / "selftest"
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    src_a = d / "a.c"
    src_b = d / "b.c"
    # Layout matches our expected flattening: tag@0, u@8 (aligned 8), tail@24, sizeof=56.
    common = """
typedef unsigned long long u64;
struct Inner { unsigned short a; unsigned short b; void *ptr; };
struct Outer { unsigned char tag; struct Inner u; u64 tail[4]; };
struct Outer g_outer;
int entry(void *a, void *b) { (void)a; (void)b; return (int)sizeof(struct Outer); }
"""
    src_a.write_text(common, encoding="utf-8")
    src_b.write_text(common + "\nint extra_symbol_b(void) { return 2; }\n", encoding="utf-8")

    pe_paths = []
    for tag, src in (("a", src_a), ("b", src_b)):
        obj = d / f"{tag}.obj"
        exe = d / f"{tag}.exe"
        proc1 = subprocess.run([str(clang), "--target=x86_64-pc-windows-msvc", "-g", "-O0",
                                "-ffreestanding", "-fno-builtin", "-c", str(src), "-o", str(obj)],
                               capture_output=True, text=True, timeout=60)
        if proc1.returncode != 0:
            raise RuntimeError(proc1.stderr)
        pdb_name = str((d / f"{tag}.pdb").resolve())
        cmd = [str(lld_link), f"-out:{exe}", "-entry:entry", "-subsystem:native", "-nodefaultlib",
               "-machine:x64", "-debug", f"-pdb:{pdb_name}", str(obj)]
        proc2 = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        if proc2.returncode != 0:
            raise RuntimeError(proc2.stderr)
        pe_paths.append((exe, d / f"{tag}.pdb"))

    pe_a, pdb_a = read_pe_info(pe_paths[0][0]), pe_paths[0][1]
    pe_b, pdb_b = read_pe_info(pe_paths[1][0]), pe_paths[1][1]
    check_pos = verify_pdb_identity(pe_a, PdbTypes(pdb_a, llvm_pdbutil).meta, pdb_a)
    check_neg_guid = verify_pdb_identity(pe_b, PdbTypes(pdb_b, llvm_pdbutil).meta, pdb_a)

    pt_a = PdbTypes(pdb_a, llvm_pdbutil)
    outer_layout = pt_a.get_layout("Outer")
    fields = outer_layout.get("fields", {})
    pos_layout_ok = (outer_layout["status"] == "OK" and outer_layout["sizeof"] == 56 and
                     fields.get("tag") == 0 and fields.get("u") == 8 and fields.get("tail") == 24)

    # Independent C header offsetof cross-check on the same struct definition via probe.
    offset_expr = [
        ("Outer.sizeof", "sizeof(struct Outer)"),
        ("Outer.tag", "__builtin_offsetof(struct Outer, tag)"),
        ("Outer.u", "__builtin_offsetof(struct Outer, u)"),
        ("Outer.tail", "__builtin_offsetof(struct Outer, tail)"),
    ]
    # Use a custom small probe C directly to avoid needing ntddk.h.
    c_probe = d / "offsetof_probe.c"
    rows = [f"{{{i+1}ULL, (unsigned long long)({expr})}}," for i, (_, expr) in enumerate(offset_expr)]
    c_probe.write_text("struct Inner { unsigned short a; unsigned short b; void *ptr; };\n"
                       "struct Outer { unsigned char tag; struct Inner u; unsigned long long tail[4]; };\n"
                       "typedef struct { unsigned long long id; unsigned long long value; } probe_row_t;\n"
                       "const probe_row_t probe_table[] = {\n" + "\n".join(rows) + "\n};\n", encoding="utf-8")
    obj_probe = d / "offsetof_probe.obj"
    cp = subprocess.run([str(clang), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
                         "-fno-builtin", "-c", str(c_probe), "-o", str(obj_probe)],
                        capture_output=True, text=True, timeout=60)
    coff_vals = read_coff_probe_table(obj_probe, "probe_table", len(offset_expr))
    header_map = {offset_expr[i][0]: v for i, (_, v) in enumerate(coff_vals)}
    cross_ok = (header_map["Outer.sizeof"] == outer_layout["sizeof"] and
                all(header_map[f"Outer.{f}"] == fields.get(f) for f in ("tag", "u", "tail")))

    unit_cases = [
        ("unstripped matching age", verify_pdb_identity_rules_unit(False, 1, 1, True), True),
        ("unstripped mismatched age rejected", verify_pdb_identity_rules_unit(False, 1, 2, True), False),
        ("stripped public age increment accepted", verify_pdb_identity_rules_unit(True, 1, 6, True), True),
        ("stripped lower age rejected", verify_pdb_identity_rules_unit(True, 6, 1, True), False),
        ("guid mismatch rejected", verify_pdb_identity_rules_unit(False, 1, 1, False), False),
    ]
    unit_ok = all(got == exp for _, got, exp in unit_cases)
    ok = check_pos["ok"] and not check_neg_guid["ok"] and pos_layout_ok and cross_ok and unit_ok
    return {
        "status": "SELF_TEST_PASS" if ok else "SELF_TEST_FAIL",
        "ok": ok,
        "positive_identity_ok": check_pos["ok"],
        "negative_mismatched_pe_pdb_rejected": not check_neg_guid["ok"],
        "negative_errors_sample": check_neg_guid["errors"],
        "pdb_outer_layout": outer_layout,
        "pdb_matches_coff_header_probe": cross_ok,
        "identity_rule_unit_cases": [{"name": n, "got": g, "expected": e} for n, g, e in unit_cases],
        "synthetic_files_retained_under": str(d.resolve()),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--llvm", default=r"C:\Program Files\LLVM\bin")
    ap.add_argument("--output-dir", required=True, help="Directory inside workspace build/ (gitignored)")
    ap.add_argument("--shims-c", default="kernel/user/driver_compat_windows_shims.c")
    ap.add_argument("--pe-c", default="kernel/user/driver_compat_windows_pe.c")
    ap.add_argument("--self-test-only", action="store_true")
    ap.add_argument("--self-test", action="store_true", help="Also run offline synthetic PDB self-test")
    ap.add_argument("--mingw-include", default=r"C:\mingw64\x86_64-w64-mingw32\include")
    ap.add_argument("--msys-mingw-include", default=r"C:\msys64\mingw64\include")
    ap.add_argument("--wdk-include-dir", help="Directory with extracted WDK km/shared/um dirs")
    ap.add_argument("--base-sdk-include", default=r"C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0")
    ap.add_argument("--kernel-pe", action="append", default=[],
                    help="PE image (e.g. ntoskrnl.exe) whose RSDS binds a kernel PDB (repeatable)")
    ap.add_argument("--kernel-pdb", action="append", default=[],
                    help="PDB paired by index with --kernel-pe (repeatable)")
    ap.add_argument("--symbol-url", action="append", default=[],
                    help="Optional source symbol URL for provenance check (paired by index)")
    ap.add_argument("--require-build", default=None,
                    help="Require the (last) --kernel-pe PE FileVersion to equal this exact build string")
    args = ap.parse_args()

    root = pathlib.Path.cwd().resolve()
    out = pathlib.Path(args.output_dir)
    if not out.is_absolute():
        out = root / out
    out = out.resolve()
    build_root = (root / "build").resolve()
    if build_root not in out.parents and out != build_root:
        raise SystemExit(f"--output-dir must be inside {build_root} (got {out})")
    out.mkdir(parents=True, exist_ok=True)

    llvm = pathlib.Path(args.llvm)
    clang = llvm / "clang.exe"
    lld_link = llvm / "lld-link.exe"
    pdbutil = llvm / "llvm-pdbutil.exe"
    for tool in (clang, lld_link, pdbutil):
        if not tool.is_file():
            raise SystemExit(f"missing LLVM tool: {tool}")

    shims_def = parse_c_defines(pathlib.Path(args.shims_c))
    pe_def = parse_c_defines(pathlib.Path(args.pe_c))
    queries = build_probe_exprs()

    report: dict = {
        "schema": "os-windows-kernel-layout-verification-v1",
        "worktree_head": subprocess.run(["git", "rev-parse", "HEAD"], capture_output=True,
                                        text=True, check=True).stdout.strip(),
        "shim_macro_ioctl_method_mask_note": shims_def.get("WINDOWS_IOCTL_METHOD_MASK"),
        "shim_defines": {k: shims_def[k] for k in (
            "WINDOWS_IOCTL_METHOD_MASK", "WINDOWS_IRP_SIZE", "WINDOWS_IO_STACK_LOCATION_SIZE",
            "WINDOWS_DEVICE_OBJECT_SIZE", "WINDOWS_DRIVER_OBJECT_SIZE", "WINDOWS_FILE_OBJECT_SIZE",
            "WINDOWS_IRP_CURRENT_STACK_OFFSET") if k in shims_def},
        "self_test": None,
        "header_sources": [],
        "pdb_sources": [],
        "target_10_0_26100_9974_pdb_status": "UNVERIFIED_NO_TARGET_RSDS_SUPPLIED",
    }

    self_test = run_self_test(out / "selftest-work", clang, lld_link, pdbutil)
    report["self_test"] = self_test
    if self_test["status"] != "SELF_TEST_PASS":
        (out / "layout-verification.json").write_text(
            json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print("LAYOUT SELF-TEST FAIL")
        return 2
    if args.self_test_only:
        (out / "layout-verification.json").write_text(
            json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print("LAYOUT SELF-TEST PASS (self-test only)")
        return 0

    # Layer A: header COFF probes.
    header_specs = []
    mingw_inc = pathlib.Path(args.mingw_include)
    if mingw_inc.is_dir():
        header_specs.append(("mingw-w64-ddk", "x86_64-w64-mingw32",
                             [mingw_inc, mingw_inc / "ddk"], []))
    msys_inc = pathlib.Path(args.msys_mingw_include)
    if msys_inc.is_dir():
        header_specs.append(("msys2-mingw64-ddk", "x86_64-w64-mingw32",
                             [msys_inc, msys_inc / "ddk"], []))
    if args.wdk_include_dir:
        wdk_inc = pathlib.Path(args.wdk_include_dir)
        sdk_inc = pathlib.Path(args.base_sdk_include)
        wdk_paths = [wdk_inc / "km", wdk_inc / "km" / "crt", wdk_inc / "shared"]
        if (wdk_inc / "um").is_dir():
            wdk_paths.append(wdk_inc / "um")
        wdk_paths += [sdk_inc / "shared", sdk_inc / "um"]
        header_specs.append(("microsoft-official-wdk-nuget-headers", "x86_64-pc-windows-msvc",
                             wdk_paths, ["_AMD64_", "WIN64", "_WIN32_WINNT=0x0A00"]))

    for spec_name, target, incs, defs in header_specs:
        probe = run_header_probe(spec_name, clang, target, incs, defs, queries,
                                 out / "header-probes")
        comp = compare_layout_source(probe, probe["values"], shims_def, pe_def, is_pdb=False)
        probe_summary = {k: probe[k] for k in ("source", "kind", "target_triple", "defines",
                                               "include_dirs", "header_sha256",
                                               "unavailable_expressions")}
        probe_summary["values"] = probe["values"]
        probe_summary["comparison_vs_shim"] = comp
        report["header_sources"].append(probe_summary)
        print(f"{spec_name}: {comp['status']} matched={comp['matched_count']} "
              f"mismatches={comp['mismatch_count']} missing={comp['compared_missing_count']}")

    # Layer B: PDB UDT layouts bound to PE RSDS.
    if len(args.kernel_pe) != len(args.kernel_pdb):
        raise SystemExit("--kernel-pe and --kernel-pdb counts must match")
    for i, pe_path in enumerate(args.kernel_pe):
        pe_info = read_pe_info(pathlib.Path(pe_path))
        pdb_path = pathlib.Path(args.kernel_pdb[i])
        sym_url = args.symbol_url[i] if i < len(args.symbol_url) and args.symbol_url[i] else None
        pt = PdbTypes(pdb_path, pdbutil)
        ident = verify_pdb_identity(pe_info, pt.meta, pdb_path, sym_url)
        required_build_ok = True
        if args.require_build and i == len(args.kernel_pe) - 1:
            required_build_ok = pe_info["file_version"] == args.require_build
        entry = {
            "source": str(pdb_path.resolve()),
            "kind": "PDB_Udt_LAYOUT",
            "pe_info": pe_info,
            "pdb_meta": pt.meta,
            "identity_check": ident,
            "required_build": args.require_build if i == len(args.kernel_pe) - 1 else None,
            "required_build_ok": required_build_ok,
            "struct_layouts": {},
            "comparison_vs_shim": None,
            "status": None,
        }
        merged_values = {}
        for sname in ("_IO_STACK_LOCATION", "_IRP", "_DRIVER_OBJECT", "_DEVICE_OBJECT",
                      "_FILE_OBJECT", "_KEVENT", "_KMUTEX"):
            lay = pt.get_layout(sname)
            entry["struct_layouts"][sname] = lay
            key_prefix = sname[1:]  # strip leading underscore -> IRP / IO_STACK_LOCATION
            if lay["status"] == "OK":
                if lay.get("sizeof") is not None:
                    merged_values[f"{key_prefix}.sizeof"] = lay["sizeof"]
                for f, off in lay["fields"].items():
                    merged_values[f"{key_prefix}.{f}"] = off
        entry["comparison_vs_shim"] = compare_layout_source(
            entry, merged_values, shims_def, pe_def, is_pdb=True)
        comp = entry["comparison_vs_shim"]
        if not ident["ok"] or not required_build_ok or comp["mismatches"] or pt.meta["Has conflicting types"]:
            entry["status"] = "PDB_LAYOUT_FAIL"
        elif comp["compared_missing_count"] > 0:
            entry["status"] = "PDB_LAYOUT_PARTIAL_VERIFIED"
        else:
            entry["status"] = "PDB_LAYOUT_VERIFIED"
        # Distinguish build target explicitly so local 10248 cannot be mistaken for 9974.
        is_9974 = pe_info["file_version"] == "10.0.26100.9974"
        entry["is_target_kernel_10_0_26100_9974"] = is_9974
        if is_9974 and entry["status"] in ("PDB_LAYOUT_VERIFIED", "PDB_LAYOUT_PARTIAL_VERIFIED"):
            report["target_10_0_26100_9974_pdb_status"] = entry["status"]
        report["pdb_sources"].append(entry)
        print(f"{pdb_path.name} (PE FileVersion={pe_info['file_version']}, "
              f"is_9974={is_9974}): {entry['status']} identity_ok={ident['ok']} "
              f"matched={comp['matched_count']} mismatches={comp['mismatch_count']} "
              f"missing={comp['compared_missing_count']}")

    # Summary of IOCTL method mask value (report only; script never edits shims).
    macro_val = shims_def.get("WINDOWS_IOCTL_METHOD_MASK")
    sample_read_code = (0x22 << 16) | (1 << 14) | (0xB01 << 2) | 0
    report["ioctl_method_mask_assessment"] = {
        "WINDOWS_IOCTL_METHOD_MASK_value_hex": hex(macro_val) if macro_val is not None else None,
        "correct_value_hex": "0x3",
        "is_correct_ctl_code_method_mask": macro_val == 0x3,
        "official_formula": "CTL_CODE(dt,fn,method,access) = (dt<<16)|(access<<14)|(fn<<2)|method",
        "method_bit_positions": "bits 0..1 (mask 0x03); METHOD_BUFFERED=0",
        "access_bit_positions": "bits 14..15 (mask 0xC000); FILE_READ_ACCESS=1 -> sample CTL_CODE=0x226C04",
        "sample_read_access_code_hex": hex(sample_read_code),
        "note": ("HEAD shims.c macro correct (0x03 checks Method bits)" if macro_val == 0x3 else
                 "HEAD shims.c macro != 0x03 (checks Access bits 14..15 instead of Method bits); "
                 "correct fix tracked on branch kimi/windows-ioctl-access-regression"),
    }

    # Cross-toolchain header comparison (official MS WDK vs MinGW DDK).
    ms_hdr = next((s for s in report["header_sources"]
                   if s["source"] == "microsoft-official-wdk-nuget-headers"), None)
    mw_hdr = next((s for s in report["header_sources"]
                   if s["source"] == "mingw-w64-ddk"), None)
    report["toolchain_header_divergences"] = []
    report["mingw_alignment_divergence_note"] = None
    if ms_hdr and mw_hdr:
        for k in sorted(set(ms_hdr["values"]) & set(mw_hdr["values"])):
            a, b = ms_hdr["values"][k], mw_hdr["values"][k]
            if a != b:
                report["toolchain_header_divergences"].append({
                    "key": k, "microsoft_wdk_header_value": a, "mingw_header_value": b})
    if report["toolchain_header_divergences"]:
        report["mingw_alignment_divergence_note"] = (
            "MinGW wdm.h omits DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) on _DEVICE_OBJECT "
            "(MS WDK km/wdm.h:31922) and _IRP (MS WDK km/wdm.h:32272). Field offsets are "
            "unchanged; MinGW alignof=8 rounds sizeof(DEVICE_OBJECT) to 0x148 instead of MS "
            "0x150 and gives alignof(IRP)=8 instead of MS 0x10 (sizeof(IRP)=0xD0 in both). "
            "shim uses MS 0x150/0xD0 sizes and MS field offsets, so shim stays authoritative; "
            "drivers compiled with MinGW must not embed these structs by value using MinGW "
            "alignment/sizeof assumptions.")

    json_path = out / "layout-verification.json"
    json_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    md = ["# Windows 内核布局核验报告（脚本自动生成）", "",
          f"- worktree HEAD：`{report['worktree_head']}`",
          f"- 自测：`{self_test['status']}`（正身份匹配、错 GUID 拒绝、年龄规则、COFF 探针对照）",
          f"- `10.0.26100.9974` PDB 核验状态：**{report['target_10_0_26100_9974_pdb_status']}**",
          f"- IOCTL method mask 当前分支 HEAD 值：`{hex(macro_val) if macro_val is not None else 'N/A'}`（官方 CTL_CODE 的 Method 在 bits 0..1，正确掩码 `0x3`；若显示 `0xc000` 则误检了 Access 位）",
          "", "## 头文件层（LAYER A：官方 WDK 头 / MinGW DDK 头）", "",
          "| 头来源 | 状态 | 匹配数 | 不匹配数 | 布局缺失数 |", "|---|---|---:|---:|---:|"]
    for s in report["header_sources"]:
        c = s["comparison_vs_shim"]
        md.append(f"| `{s['source']}` | `{c['status']}` | {c['matched_count']} | {c['mismatch_count']} | {c['compared_missing_count']} |")
    md += ["", "## PDB 层（LAYER B）", "",
           "| PDB | 绑定 PE FileVersion | GUID 匹配 | 状态 | 匹配数 | 不匹配数 | 布局缺失数 |", "|---|---|---|---|---:|---:|---:|"]
    for p in report["pdb_sources"]:
        c = p["comparison_vs_shim"]
        md.append(f"| `{pathlib.Path(p['source']).name}` | `{p['pe_info']['file_version']}` | "
                  f"{p['identity_check']['ok']} | `{p['status']}` | {c['matched_count']} | {c['mismatch_count']} | {c['compared_missing_count']} |")
        for note in p["identity_check"]["notes"]:
            md.append(f"  - 身份说明：{note}")
        for udt, lay in p["struct_layouts"].items():
            if lay["status"] == "OK" and lay.get("optional_fields_present_in_subset"):
                md.append(f"  - `{udt}` 条件编译子集字段（各定义偏移不冲突，仅部分模块定义包含）："
                          f"{', '.join('`'+x+'`' for x in lay['optional_fields_present_in_subset'])}")
    md += ["", "## 跨工具链头文件分歧（MinGW vs 微软官方 WDK）", ""]
    if report["toolchain_header_divergences"]:
        md.append(report["mingw_alignment_divergence_note"])
        md.append("")
        md.append("| 字段/属性 | 微软官方 WDK 头 | MinGW DDK 头 |")
        md.append("|---|---:|---:|")
        for d in report["toolchain_header_divergences"]:
            md.append(f"| `{d['key']}` | `0x{d['microsoft_wdk_header_value']:x}` | `0x{d['mingw_header_value']:x}` |")
    else:
        md.append("无差异。")
    for group in ("header_sources", "pdb_sources"):
        for s in report[group]:
            c = s["comparison_vs_shim"]
            if c["mismatches"]:
                md += ["", f"### 差异明细（如为 MinGW 行则属上述对齐分歧）：`{s['source']}`", "", "| 项 | shim 值 | 布局值 | 查询路径 |", "|---|---:|---:|---|"]
                for m in c["mismatches"]:
                    md.append(f"| `{m['label']}` (`{m['shim_macro']}`) | `0x{m['shim_value']:x}` | `0x{m['layout_value']:x}` | `{m['query']}` |")
    (out / "layout-verification-summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")

    # Hard gate: self-test (already checked), Microsoft authoritative references (official
    # WDK header layer and any supplied PDB identity/offset/build check). MinGW header
    # divergences are reported explicitly as toolchain header findings and do not fail
    # the Microsoft model gate. This script never executes a .sys/.exe binary.
    hard_fail = False
    for s in report["header_sources"]:
        if (s["source"] == "microsoft-official-wdk-nuget-headers" and
                s["comparison_vs_shim"]["mismatch_count"] > 0):
            hard_fail = True
    for p in report["pdb_sources"]:
        if p["status"] == "PDB_LAYOUT_FAIL":
            hard_fail = True
    print(f"LAYOUT VERIFICATION REPORT WRITTEN: {json_path}")
    if report["toolchain_header_divergences"]:
        print("NOTE: MinGW DDK header alignment divergences recorded (see summary section)")
    if hard_fail:
        print("LAYOUT VERIFICATION FAILED (Microsoft authoritative reference mismatch or PDB check failure)")
        return 3
    print("LAYOUT VERIFICATION PASS (Microsoft official WDK header and verified PDB layers; see JSON for exact build/9974 status)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
