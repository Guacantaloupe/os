import json
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import linux_module_group_profile as group


class DependencyTests(unittest.TestCase):
    def audit(self, imports, exports, infos=None, versions=None):
        modules = [{"role": f"m{i}", "bytes": i, "sections": [],
                    "symbol_tables": {}} for i in range(len(imports))]
        infos = infos or [{} for _ in modules]
        versions = versions or [{} for _ in modules]
        with patch.object(group._AUDIT, "extract_imports",
                          side_effect=lambda data, *_: (imports[data], [], {})), \
             patch.object(group._AUDIT, "parse_versions",
                          side_effect=lambda data, *_: (versions[data], [])), \
             patch.object(group, "parse_module_info",
                          side_effect=lambda data, *_: infos[data]):
            return group.audit_dependencies(modules, exports)

    @staticmethod
    def export(name, provider, **kwargs):
        return {"name": name, "provider": provider, "symbol_type": group.STT_FUNC,
                "gpl_only": False, "namespace": "", "crc": 7, **kwargs}

    def test_order_and_external_imports(self):
        report = self.audit([{}, {"f": {"type": 2}, "kernel": {"type": 0}}],
                            [self.export("f", 0)])
        self.assertTrue(report["profile_order_valid"])
        self.assertEqual(report["modules"][1]["providers"], ["m0"])
        self.assertEqual(report["modules"][1]["external_imports"], ["kernel"])
        report = self.audit([{"f": {"type": 0}}, {}], [self.export("f", 1)])
        self.assertEqual(report["load_order"], ["m1", "m0"])
        self.assertFalse(report["profile_order_valid"])

    def test_cycle_and_self_import(self):
        with self.assertRaisesRegex(group.GroupProfileError, "circular"):
            self.audit([{"b": {"type": 2}}, {"a": {"type": 2}}],
                       [self.export("a", 0), self.export("b", 1)])
        with self.assertRaisesRegex(group.GroupProfileError, "own export"):
            self.audit([{"a": {"type": 2}}], [self.export("a", 0)])

    def test_metadata_checks(self):
        imports = [{}, {"f": {"type": 2}}]
        export = self.export("f", 0, gpl_only=True, namespace="NS")
        with self.assertRaisesRegex(group.GroupProfileError, "GPL-only"):
            self.audit(imports, [export])
        with self.assertRaisesRegex(group.GroupProfileError, "namespace"):
            self.audit(imports, [export], [{}, {"license": ["GPL"]}])
        info = [{}, {"license": ["GPL"], "import_ns": ["NS"]}]
        with self.assertRaisesRegex(group.GroupProfileError, "CRC"):
            self.audit(imports, [export], info, [{}, {"f": 8}])
        self.assertTrue(self.audit(imports, [export], info,
                                   [{}, {"f": 7}])["profile_order_valid"])
        with self.assertRaisesRegex(group.GroupProfileError, "type mismatch"):
            self.audit([{}, {"f": {"type": 1}}], [self.export("f", 0)])

    def test_packaging_remains_disabled(self):
        with self.assertRaisesRegex(group.GroupProfileError, "disabled"):
            group.prepare(Path("missing-profile.json"))


class ElfAuditTests(unittest.TestCase):
    def test_real_elf_profile_cli(self):
        clang = (shutil.which("clang") or
                 str(Path(os.environ.get("LLVM", r"C:\Program Files\LLVM\bin")) /
                     "clang.exe"))
        if not Path(clang).is_file():
            self.skipTest("clang is required for ELF fixture compilation")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            sources = {
                "provider": ".text\n.globl init_module\n.type init_module,@function\n"
                            "init_module: ret\n.globl exported_fn\n"
                            ".type exported_fn,@function\nexported_fn: ret\n"
                            ".data\n.p2align 2\n.globl shared_value\n"
                            ".type shared_value,@object\n.size shared_value,4\n"
                            "shared_value: .long 7\n"
                            ".section .modinfo,\"a\"\n.asciz \"license=GPL\"\n",
                "consumer": ".text\n.globl init_module\n.type init_module,@function\n"
                            "init_module: call exported_fn\nmovl shared_value(%rip),%eax\nret\n"
                            ".type exported_fn,@function\n"
                            ".type shared_value,@object\n"
                            ".section .modinfo,\"a\"\n.asciz \"license=GPL\"\n",
            }
            for name, source in sources.items():
                (root / f"{name}.s").write_text(source, encoding="ascii")
                subprocess.run([clang, "--target=x86_64-unknown-linux-gnu", "-c",
                                str(root / f"{name}.s"), "-o", str(root / f"{name}.ko")],
                               check=True, capture_output=True)
            profile = {"schema": group.SCHEMA, "group_id": 1,
                       "modules": [{"role": name, "file": f"{name}.ko",
                                    "image_max": 65536, "version": ""}
                                   for name in sources],
                       "exports": [{"name": "exported_fn", "provider": 0,
                                    "crc": "0x7", "gpl_only": True,
                                    "namespace": ""},
                                   {"name": "shared_value", "provider": 0,
                                    "crc": "0x8", "gpl_only": False,
                                    "namespace": "", "type": "object", "size": 4,
                                    "shared_data_offset": 0, "shared_data_alignment": 4,
                                    "permissions": "rw"}]}
            path = root / "profile.json"
            path.write_text(json.dumps(profile), encoding="utf-8")
            command = [sys.executable, str(ROOT / "scripts/linux_module_group_profile.py"),
                       str(path), "--audit-only"]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(result.stdout)
            self.assertEqual(report["modules"][1]["providers"], ["provider"])
            result = subprocess.run(command + ["--bundle-output", str(root / "out")],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse((root / "out").exists())
            profile["modules"].reverse()
            for export in profile["exports"]:
                export["provider"] = 1
            path.write_text(json.dumps(profile), encoding="utf-8")
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertEqual(json.loads(result.stdout)["load_order"],
                             ["provider", "consumer"])


if __name__ == "__main__":
    unittest.main()
