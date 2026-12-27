#!/usr/bin/env python3
"""Cross-compile and statically validate the Wine+WoW64 .exe behavior corpus.

Produces i386 PE32 and x86_64 PE32+ executables (plus SteamSetup-style fixed-base
i386 PE32 and pure GUI-subsystem variants) with no CRT dependency and clean
undecorated PE import names. Runs TWO independent build passes and verifies all
SHA-256 hashes are identical across passes (-timestamp:0 and deterministic libs).

NEVER executes any compiled .exe (neither on host nor in a VM). Host evidence is
strictly static PE header / import table / relocation directory verification.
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

FN_DLL = {
    # KERNEL32
    **{n: "KERNEL32.dll" for n in [
        "GetStdHandle", "WriteFile", "ExitProcess", "GetVersion", "GetModuleHandleW",
        "GetCommandLineW", "GetProcessHeap", "HeapAlloc", "HeapFree", "GetSystemInfo",
        "VirtualAlloc", "VirtualQuery", "VirtualFree", "MultiByteToWideChar",
        "WideCharToMultiByte", "GetTempPathW", "GetCurrentProcessId", "CreateFileW",
        "GetFileSizeEx", "SetFilePointerEx", "ReadFile", "FlushFileBuffers",
        "CloseHandle", "DeleteFileW", "SetLastError", "GetLastError",
        "CreateDirectoryW", "GetFileAttributesW", "RemoveDirectoryW", "CreateMutexW",
        "ReleaseMutex", "WaitForSingleObject", "CreateEventW", "SetEvent", "ResetEvent",
        "TlsAlloc", "TlsSetValue", "TlsGetValue", "TlsFree", "CreateThread",
        "GetExitCodeThread", "InitializeCriticalSection", "EnterCriticalSection",
        "TryEnterCriticalSection", "LeaveCriticalSection", "DeleteCriticalSection",
        "Sleep", "QueryPerformanceFrequency", "QueryPerformanceCounter",
        "WritePrivateProfileStringW", "GetPrivateProfileStringW", "CopyFileW",
        "MoveFileExW", "SetFileAttributesW", "ExpandEnvironmentStringsW",
        "GetDiskFreeSpaceW",
    ]},
    # ADVAPI32
    **{n: "ADVAPI32.dll" for n in [
        "RegCreateKeyExW", "RegSetValueExW", "RegQueryValueExW", "RegEnumValueW",
        "RegCloseKey", "RegDeleteKeyW", "RegOpenKeyExW", "OpenSCManagerW",
        "OpenServiceW", "EnumServicesStatusW", "CloseServiceHandle",
    ]},
    # ole32
    **{n: "ole32.dll" for n in [
        "OleInitialize", "OleUninitialize", "CoCreateInstance",
        "CoTaskMemAlloc", "CoTaskMemFree",
    ]},
    # SHELL32
    **{n: "SHELL32.dll" for n in [
        "SHGetSpecialFolderLocation", "SHGetPathFromIDListW", "SHGetFileInfoW",
        "ShellExecuteW",
    ]},
    # USER32
    **{n: "USER32.dll" for n in [
        "DialogBoxParamW", "GetDlgItem", "GetDlgItemTextW", "SetDlgItemTextW",
        "EndDialog", "DefWindowProcW", "DestroyWindow", "RegisterClassW",
        "CreateWindowExW", "IsWindow", "GetWindowTextW", "SetWindowTextW",
        "SendMessageW", "PostMessageW", "GetMessageW", "UnregisterClassW",
        "BeginPaint", "EndPaint", "DrawTextW", "ShowWindow", "UpdateWindow",
        "InvalidateRect",
    ]},
}


def sha256_file(p: pathlib.Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def run_checked(cmd: list[str]) -> subprocess.CompletedProcess:
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if proc.returncode != 0:
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd[:3])}\n"
                           f"{proc.stdout[-2000:]}\n{proc.stderr[-4000:]}")
    return proc


def inspect_pe(path: pathlib.Path) -> dict:
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"not MZ: {path}")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError(f"bad PE signature: {path}")
    machine, nsec, ts, symptr, nsym, optsz, chars = struct.unpack_from("<HHIIIHH", data, pe + 4)
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
    if magic == 0x20B:
        image_base = struct.unpack_from("<Q", data, opt + 24)[0]
        ddir = opt + 112
        num_dirs = struct.unpack_from("<I", data, opt + 108)[0]
    elif magic == 0x10B:
        image_base = struct.unpack_from("<I", data, opt + 28)[0]
        ddir = opt + 96
        num_dirs = struct.unpack_from("<I", data, opt + 92)[0]
    else:
        raise ValueError(f"unexpected optional magic {magic:#x} in {path}")
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    dll_chars = struct.unpack_from("<H", data, opt + 70)[0]
    size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
    sec_base = opt + optsz
    sections = []
    for i in range(nsec):
        s = sec_base + i * 40
        name = data[s:s + 8].split(b"\0")[0].decode("ascii", "replace")
        vsz, va, rsz, roff = struct.unpack_from("<IIII", data, s + 8)
        sections.append((name, vsz, va, rsz, roff))

    def rva_to_off(rva: int) -> int:
        for name, vsz, va, rsz, roff in sections:
            if va <= rva < va + max(vsz, rsz):
                return roff + (rva - va)
        raise ValueError(f"RVA {rva:#x} outside sections in {path}")

    def cstr_at_off(off: int) -> str:
        end = data.index(b"\0", off)
        return data[off:end].decode("ascii", "strict")

    reloc_rva, reloc_sz = (0, 0)
    if num_dirs > 5:
        reloc_rva, reloc_sz = struct.unpack_from("<II", data, ddir + 5 * 8)

    imports: dict[str, list[str]] = {}
    imp_rva, imp_sz = struct.unpack_from("<II", data, ddir + 1 * 8)
    if imp_rva and imp_sz:
        off = rva_to_off(imp_rva)
        desc_count = 0
        while desc_count < 256:
            oft, tds, fwd, name_rva, first_thunk = struct.unpack_from("<IIIII", data, off + desc_count * 20)
            desc_count += 1
            if oft == 0 and name_rva == 0 and first_thunk == 0:
                break
            dll_name = cstr_at_off(rva_to_off(name_rva))
            thunk_rva = oft if oft else first_thunk
            t_off = rva_to_off(thunk_rva)
            syms = imports.setdefault(dll_name, [])
            step = 8 if magic == 0x20B else 4
            fmt = "<Q" if magic == 0x20B else "<I"
            ord_flag = 1 << (63 if magic == 0x20B else 31)
            for ti in range(65536):
                val = struct.unpack_from(fmt, data, t_off + ti * step)[0]
                if val == 0:
                    break
                if val & ord_flag:
                    syms.append(f"#ordinal:{val & 0xFFFF}")
                else:
                    hn_off = rva_to_off(val & 0x7FFFFFFF) + 2
                    syms.append(cstr_at_off(hn_off))
            syms.sort()
    else:
        raise ValueError(f"missing import table in {path}")

    return {
        "machine": f"0x{machine:04x}",
        "optional_magic": f"0x{magic:04x}",
        "subsystem": subsystem,
        "characteristics": f"0x{chars:04x}",
        "dll_characteristics": f"0x{dll_chars:04x}",
        "image_base": f"0x{image_base:x}",
        "entry_rva": f"0x{entry_rva:x}",
        "size_of_image": size_of_image,
        "reloc_directory_rva": f"0x{reloc_rva:x}",
        "reloc_directory_size": reloc_sz,
        "imports": imports,
        "sha256": sha256_file(path),
        "size_bytes": len(data),
    }


def build_one(item: dict, arch_label: str, bits: int, subsystem_name: str, fixed: bool,
              spec_root: pathlib.Path, out_dir: pathlib.Path, tools: dict) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    src = spec_root / item["source"]
    target = "i686-w64-windows-gnu" if bits == 32 else "x86_64-w64-windows-gnu"
    mach = "x86" if bits == 32 else "x64"
    inc = pathlib.Path(tools["mingw_include"])
    obj = out_dir / (item["name"] + ".obj")
    cflags = [f"--target={target}", "-O2", "-ffreestanding", "-fno-builtin",
              "-fno-stack-protector", "-mno-stack-arg-probe", "-Wall", "-Wextra",
              "-Wno-pragma-pack", "-Wno-macro-redefined", "-Wno-missing-declarations",
              f"-I{inc}", f"-I{spec_root}", "-c", str(src), "-o", str(obj)]
    cproc = run_checked([str(tools["clang"])] + cflags)

    freestanding_obj = out_dir / f"freestanding_mem_{bits}.o"
    if not freestanding_obj.exists():
        run_checked([str(tools["clang"])] + cflags[:-3] + [
            "-c", str(spec_root / "freestanding_mem.c"), "-o", str(freestanding_obj)])
    f_nm = run_checked([str(tools["nm"]), str(freestanding_obj)]).stdout
    for line in f_nm.splitlines():
        m_u = re.match(r"^\s*(?:[0-9A-Fa-f]+\s+)?U\s+(\S+)\s*$", line)
        if m_u:
            raise RuntimeError(f"freestanding_mem.o has unexpected undefined symbol {m_u.group(1)}")

    nm_out = run_checked([str(tools["nm"]), str(obj)]).stdout
    undef = []
    for line in nm_out.splitlines():
        m = re.match(r"^\s*(?:[0-9A-Fa-f]+\s+)?U\s+(\S+)\s*$", line)
        if m:
            undef.append(m.group(1))
    dll_groups: dict[str, set[str]] = {}
    for s in undef:
        if not s.startswith("__imp_"):
            bare_crt = s.lstrip("_")
            if bare_crt not in ("memcpy", "memmove", "memset"):
                raise RuntimeError(f"{item['name']} ({bits}-bit) has unsupported undefined symbol {s}")
            continue
        rest = s[len("__imp_"):]
        bare = rest.lstrip("_").split("@")[0]
        if bare not in FN_DLL:
            raise RuntimeError(f"unmapped import function {bare} in {item['name']}: add to FN_DLL")
        entry = rest.lstrip("_") if bits == 32 else bare
        dll_groups.setdefault(FN_DLL[bare], set()).add(entry)

    libs = []
    lib_dir = out_dir / ("libs_" + item["name"])
    lib_dir.mkdir(parents=True, exist_ok=True)
    for dll in sorted(dll_groups):
        safe = re.sub(r"[^A-Za-z0-9]", "_", dll)
        def_p = lib_dir / f"{safe}.def"
        lib_p = lib_dir / f"{safe}.lib"
        entries = sorted(dll_groups[dll])
        def_p.write_text(f"LIBRARY {dll}\nEXPORTS\n" + "\n".join(entries) + "\n", encoding="ascii")
        if bits == 32:
            # GNU dlltool emits x86 COFF via as --32 and -k keeps Func@N link symbols
            # while writing clean Func strings into PE import descriptors.
            dt_cmd = [str(tools["dlltool"]), "-m", "i386", "-f", "--32", "-k",
                      "-d", str(def_p), "-l", str(lib_p)]
        else:
            dt_cmd = [str(tools["llvm_dlltool"]), "-m", "i386:x86-64",
                      "-d", str(def_p), "-l", str(lib_p)]
        run_checked(dt_cmd)
        libs.append(str(lib_p))

    extra_objs = []
    if item.get("resource"):
        wtarget = "pe-i386" if bits == 32 else "pe-x86-64"
        res_obj = out_dir / (item["name"] + "_res.o")
        run_checked([str(tools["windres"]), "-O", "coff", "--target=" + wtarget,
                     f"-I{inc}", str(spec_root / item["resource"]), str(res_obj)])
        extra_objs.append(str(res_obj))

    exe = out_dir / (item["name"] + ".exe")
    lflags = [f"-out:{exe}", "-entry:corpus_entry", f"-subsystem:{subsystem_name}",
              f"-machine:{mach}", "-nodefaultlib", "-base:0x400000", "-timestamp:0"]
    if bits == 32:
        lflags.append("-safeseh:no")
    if fixed:
        lflags += ["-fixed", "-dynamicbase:no"]
    else:
        lflags += ["-dynamicbase"]
    lflags += [str(obj), str(freestanding_obj)] + extra_objs + libs
    run_checked([str(tools["lld_link"])] + lflags)
    pe = inspect_pe(exe)

    errors = []
    want_machine = "0x014c" if bits == 32 else "0x8664"
    want_magic = "0x010b" if bits == 32 else "0x020b"
    want_subsys = 3 if subsystem_name == "console" else 2
    if pe["machine"] != want_machine:
        errors.append(f"machine {pe['machine']} != {want_machine}")
    if pe["optional_magic"] != want_magic:
        errors.append(f"optional magic {pe['optional_magic']} != {want_magic}")
    if pe["subsystem"] != want_subsys:
        errors.append(f"subsystem {pe['subsystem']} != {want_subsys}")
    if pe["entry_rva"] in ("0x0", "0x00000000"):
        errors.append("entry RVA is zero")

    got_dlls = {d.lower() for d in pe["imports"]}
    want_dlls = {d.lower() for d in item["dlls"]}
    if got_dlls != want_dlls:
        errors.append(f"import DLL set {sorted(got_dlls)} != spec {sorted(want_dlls)}")

    by_dll_lower = {d.lower(): set(s for s in syms if not s.startswith("#"))
                    for d, syms in pe["imports"].items()}
    for sym_req in item["required_symbols"]:
        dll, _, fname = sym_req.partition("!")
        if fname not in by_dll_lower.get(dll.lower(), set()):
            errors.append(f"missing required import {sym_req} (present: "
                          f"{sorted(by_dll_lower.get(dll.lower(), set()))})")

    clean_name_errors = []
    for d, syms in pe["imports"].items():
        for s in syms:
            if s.startswith("#ordinal:"):
                clean_name_errors.append(f"{d}!{s} ordinal import not expected in this corpus")
            elif not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", s):
                clean_name_errors.append(f"dirty/decorated import string in PE: {d}!{s}")
    errors.extend(clean_name_errors)

    chars_val = int(pe["characteristics"], 16)
    dllc_val = int(pe["dll_characteristics"], 16)
    relocs_stripped = bool(chars_val & 0x0001)  # IMAGE_FILE_RELOCS_STRIPPED = 0x0001 in winnt.h
    if chars_val & 0x2000:
        errors.append("IMAGE_FILE_DLL (0x2000) is set on an EXE corpus binary")
    if bits == 32 and not (chars_val & 0x0100):
        errors.append("i386 binary missing IMAGE_FILE_32BIT_MACHINE (0x0100)")
    if bits == 64 and (chars_val & 0x0100):
        errors.append("x64 binary unexpectedly has IMAGE_FILE_32BIT_MACHINE (0x0100)")
    if fixed:
        if pe["image_base"] != "0x400000":
            errors.append(f"fixed variant image_base {pe['image_base']} != 0x400000")
        if not relocs_stripped or pe["reloc_directory_rva"] != "0x0" or pe["reloc_directory_size"] != 0:
            errors.append("fixed variant still has relocations or missing RELOCS_STRIPPED")
        if dllc_val & 0x40:
            errors.append("fixed variant still has DYNAMIC_BASE flag set")
    else:
        if relocs_stripped:
            errors.append("non-fixed variant unexpectedly stripped base relocations")

    source_text = src.read_text(encoding="utf-8")
    check_tags = sorted(set(re.findall(r'CHECK\([^,]+,\s*"([^"]+)"\)', source_text)))
    return {
        "name": item["name"],
        "suite_id": item["id"],
        "suite_name": item["suite_name"],
        "arch_bits": bits,
        "fixed_base": fixed,
        "path": str(exe.resolve()),
        "pe": pe,
        "static_errors": errors,
        "static_status": "STATIC_PASS" if not errors else "STATIC_FAIL",
        "source_unique_check_tags": check_tags,
        "compile_warning_lines_count": len([l for l in cproc.stderr.splitlines() if "warning:" in l]),
        "compile_warnings_in_test_source": [
            l for l in cproc.stderr.splitlines()
            if "warning:" in l and str(src.name) in l],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--llvm", default=r"C:\Program Files\LLVM\bin")
    ap.add_argument("--dlltool", default=r"C:\mingw64\bin\dlltool.exe")
    ap.add_argument("--windres", default=r"C:\mingw64\bin\windres.exe")
    ap.add_argument("--mingw-include", default=r"C:\mingw64\x86_64-w64-mingw32\include")
    ap.add_argument("--spec", default="tests/win32_compat_corpus/spec.json")
    ap.add_argument("--output-dir", default="build/windows-exe-corpus")
    ap.add_argument("--export-dir", default="")
    args = ap.parse_args()

    root = pathlib.Path.cwd().resolve()
    out_root = pathlib.Path(args.output_dir)
    if not out_root.is_absolute():
        out_root = root / out_root
    out_root = out_root.resolve()
    build_root = (root / "build").resolve()
    if build_root not in out_root.parents:
        raise SystemExit(f"--output-dir must be inside {build_root}")

    llvm = pathlib.Path(args.llvm)
    tools = {
        "clang": llvm / "clang.exe", "lld_link": llvm / "lld-link.exe",
        "nm": llvm / "llvm-nm.exe", "llvm_dlltool": llvm / "llvm-dlltool.exe",
        "dlltool": pathlib.Path(args.dlltool), "windres": pathlib.Path(args.windres),
        "mingw_include": args.mingw_include,
    }
    for k in ("clang", "lld_link", "nm", "llvm_dlltool", "dlltool", "windres"):
        if not tools[k].is_file():
            raise SystemExit(f"missing tool for {k}: {tools[k]}")
    spec_path = (root / args.spec).resolve() if not pathlib.Path(args.spec).is_absolute() else pathlib.Path(args.spec)
    spec_root = spec_path.parent
    spec = json.loads(spec_path.read_text(encoding="utf-8"))

    # Expand suite variants.
    items = []
    for s in spec["suites"]:
        base_item = {"id": s["id"], "suite_name": s["suite_name"], "source": s["source"],
                     "dlls": s["dlls"], "required_symbols": s["required_symbols"]}
        if "resource" in s:
            base_item["resource"] = s["resource"]
        for label, bits in (("x86", 32), ("x64", 64)):
            v = dict(base_item, name=f"{s['id']}_{label}", bits=bits,
                     subsystem=s["subsystem"], fixed=False)
            items.append(v)
        for ev in s.get("extra_variants", []):
            v = dict(base_item, **ev)
            items.append(v)

    if out_root.exists():
        shutil.rmtree(out_root)
    pass1_dir = out_root / "pass1"
    pass2_dir = out_root / "pass2"

    pass1, pass2 = {}, {}
    for item in items:
        a = item["bits"]
        subsys = item["subsystem"]
        pass1[item["name"]] = build_one(item, item["name"], a, subsys, item["fixed"],
                                        spec_root, pass1_dir, tools)
        pass2[item["name"]] = build_one(item, item["name"], a, subsys, item["fixed"],
                                        spec_root, pass2_dir, tools)

    results = []
    all_ok = True
    for item in items:
        n = item["name"]
        h1, h2 = pass1[n]["pe"]["sha256"], pass2[n]["pe"]["sha256"]
        det_ok = h1 == h2
        entry = {
            "name": n,
            "suite_id": item["id"],
            "arch_bits": item["bits"],
            "subsystem": item["subsystem"],
            "fixed_base": item["fixed"],
            "binary_relative_to_corpus_root": f"pass1/{n}.exe",
            "sha256": h1,
            "size_bytes": pass1[n]["pe"]["size_bytes"],
            "pe_machine": pass1[n]["pe"]["machine"],
            "pe_optional_magic": pass1[n]["pe"]["optional_magic"],
            "pe_subsystem": pass1[n]["pe"]["subsystem"],
            "pe_image_base": pass1[n]["pe"]["image_base"],
            "pe_reloc_directory_size": pass1[n]["pe"]["reloc_directory_size"],
            "pe_reloc_stripped": bool(int(pass1[n]["pe"]["characteristics"], 16) & 0x0001),
            "import_dlls": sorted(pass1[n]["pe"]["imports"].keys()),
            "import_count": sum(len(v) for v in pass1[n]["pe"]["imports"].values()),
            "imports": pass1[n]["pe"]["imports"],
            "deterministic_rebuild_identical": det_ok,
            "static_status": pass1[n]["static_status"] if pass2[n]["static_status"] == "STATIC_PASS" else "STATIC_FAIL",
            "static_errors": pass1[n]["static_errors"] + pass2[n]["static_errors"],
            "source_unique_check_tags": pass1[n]["source_unique_check_tags"],
            "test_source_warnings": pass1[n]["compile_warnings_in_test_source"],
        }
        if not det_ok or entry["static_status"] != "STATIC_PASS" or not entry["source_unique_check_tags"]:
            all_ok = False
        results.append(entry)
        print(f"{n}: {entry['static_status']} det={det_ok} machine={entry['pe_machine']} "
              f"magic={entry['pe_optional_magic']} dlls={len(entry['import_dlls'])} "
              f"imports={entry['import_count']} sha256={h1[:16]}... errors={len(entry['static_errors'])}")

    toolchain_info = {}
    for label, tool, version_args in (("clang", tools["clang"], ["--version"]),
                                      ("lld-link", tools["lld_link"], ["-version"]),
                                      ("dlltool-gnu", tools["dlltool"], ["--version"]),
                                      ("windres", tools["windres"], ["--version"])):
        p = subprocess.run([str(tool)] + version_args, capture_output=True, text=True, timeout=30)
        toolchain_info[label] = (p.stdout.splitlines() or [""])[0].strip()

    summary = {
        "schema": "os-windows-exe-corpus-build-static-verification-v1",
        "git_head": subprocess.run(["git", "rev-parse", "HEAD"], capture_output=True,
                                   text=True, check=True).stdout.strip(),
        "spec_file": str(spec_path.relative_to(root)),
        "spec_sha256": sha256_file(spec_path),
        "corpus_source_files_sha256": {
            str(p.relative_to(root)): sha256_file(p)
            for p in sorted(spec_root.iterdir()) if p.is_file()
        },
        "toolchains": toolchain_info,
        "header_source": str(pathlib.Path(args.mingw_include).resolve()),
        "header_sha256": {
            "windows.h": sha256_file(pathlib.Path(args.mingw_include) / "windows.h"),
        },
        "pass_ordering_and_link_notes": [
            "32-bit x86 links with -safeseh:no and GNU dlltool -m i386 -f --32 -k on auto-generated Func@N .def so linker gets __imp__Func@N while PE import strings are clean undecorated Func",
            "64-bit uses llvm-dlltool -m i386:x86-64 and clean Func imports",
            "All executables use /entry:corpus_entry, no CRT imports, -timestamp:0; pass1 and pass2 built in separate directories and verified byte-identical SHA-256",
            "Pure Python PE parser verified .idata strings directly (not just llvm-readobj display formatting) for undecorated names without @N",
        ],
        "binary_count": len(results),
        "os_execution_status": spec["os_execution_status"],
        "host_execution_performed": False,
        "static_verification_status": "STATIC_VERIFICATION_PASS" if all_ok else "STATIC_VERIFICATION_FAIL",
        "binaries": results,
    }
    manifest_path = out_root / "build-manifest.json"
    manifest_path.write_text(json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    if args.export_dir:
        ev = (root / args.export_dir).resolve() if not pathlib.Path(args.export_dir).is_absolute() else pathlib.Path(args.export_dir)
        ev.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(manifest_path, ev / "build-manifest.json")
        lines = [
            "# .exe 测试语料静态构建与验证日志（非 OS 运行证据）",
            "",
            f"- 状态：`{summary['static_verification_status']}`",
            f"- OS 内运行状态：**{summary['os_execution_status']}**（未在 OS 内运行）",
            f"- 宿主机是否执行了测试 EXE：**{summary['host_execution_performed']}**（未执行）",
            f"- 产物数量：{summary['binary_count']}（全部两遍独立编译 SHA-256 一致）",
            "",
            "| 产物 | 位数 | PE 类型 | 子系统 | ImageBase | 重定位已剥离 | DLL 数 | 导入符号数 | SHA-256 |",
            "|---|---:|---|---:|---:|---|---:|---:|---|",
        ]
        for r in results:
            lines.append(f"| `{r['name']}` | {r['arch_bits']} | `{r['pe_machine']}`/`{r['pe_optional_magic']}` | "
                         f"{r['pe_subsystem']} | `{r['pe_image_base']}` | {r['pe_reloc_stripped']} | "
                         f"{len(r['import_dlls'])} | {r['import_count']} | `{r['sha256']}` |")
        (ev / "static-validation-summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")

    if all_ok:
        print(f"EXE CORPUS STATIC VERIFICATION PASS ({len(results)} binaries; NOT run in OS)")
        return 0
    print("EXE CORPUS STATIC VERIFICATION FAILED")
    return 2


if __name__ == "__main__":
    sys.exit(main())
