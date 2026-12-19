import unittest
from pathlib import Path
import struct
import sys
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import linux_weak_absence_manifest as manifest


def make_weak_import_module():
    image = bytearray(1400)
    section_offset = 128
    text_offset = 640
    rela_offset = 656
    symtab_offset = 688
    strtab_offset = 760
    modinfo_offset = 800
    shstrtab_offset = 832
    strings = b"\0optional_hook\0init_module\0"
    modinfo = b"license=GPL\0vermagic=test\0"
    section_names = b"\0.text\0.rela.text\0.symtab\0.strtab\0.modinfo\0.shstrtab\0"
    ident = b"\x7fELF\x02\x01\x01\x00" + bytes(8)
    struct.pack_into("<16sHHIQQQIHHHHHH", image, 0, ident, 1, 62, 1, 0,
                     0, section_offset, 0, 64, 0, 0, 64, 7, 6)
    image[text_offset:text_offset + 8] = b"\x48\x31\xc0\xc3\x90\x90\x90\x90"
    struct.pack_into("<QQq", image, rela_offset, 0, (1 << 32) | 1, 0)
    # Undefined weak optional_hook, followed by a defined init_module entry.
    struct.pack_into("<IBBHQQ", image, symtab_offset + 24, 1, 0x20, 0, 0, 0, 0)
    struct.pack_into("<IBBHQQ", image, symtab_offset + 48,
                     15, 0x12, 0, 1, 1, 0)
    image[strtab_offset:strtab_offset + len(strings)] = strings
    image[modinfo_offset:modinfo_offset + len(modinfo)] = modinfo
    image[shstrtab_offset:shstrtab_offset + len(section_names)] = section_names

    def section(index, name, kind, flags, offset, size, link, info, align, entsize):
        struct.pack_into("<IIQQQQIIQQ", image,
                         section_offset + index * 64, name, kind, flags, 0,
                         offset, size, link, info, align, entsize)

    section(0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    section(1, 1, 1, 6, text_offset, 8, 0, 0, 16, 0)
    section(2, 7, 4, 0, rela_offset, 24, 3, 1, 8, 24)
    section(3, 18, 2, 0, symtab_offset, 72, 4, 0, 8, 24)
    section(4, 26, 3, 0, strtab_offset, len(strings), 0, 0, 1, 0)
    section(5, 34, 1, 0, modinfo_offset, len(modinfo), 0, 0, 1, 0)
    section(6, 43, 3, 0, shstrtab_offset, len(section_names), 0, 0, 1, 0)
    return bytes(image)


class WeakAbsenceManifestTests(unittest.TestCase):
    def test_only_absent_from_complete_export_set_is_recorded(self):
        document = manifest.create_manifest(
            b"exact-module", b"exact-full-Module.symvers",
            {"missing_weak", "known_but_not_allowlisted"},
            {"known_but_not_allowlisted", "other_export"},
        )
        self.assertEqual(document["absent_weak_symbols"], ["missing_weak"])
        self.assertEqual(document["module_sha256"],
                         manifest.sha256_bytes(b"exact-module"))
        self.assertEqual(document["module_symvers_sha256"],
                         manifest.sha256_bytes(b"exact-full-Module.symvers"))

    def test_full_symvers_exports_are_used_even_when_profile_would_filter(self):
        complete = (
            b"0x12345678\tordinary_export\tvmlinux\tEXPORT_SYMBOL\t\n"
            b"0x23456789\tlimited_export\tvmlinux\tEXPORT_SYMBOL_GPL\tNS\n"
        )
        self.assertEqual(manifest.parse_symvers_exports(complete),
                         {"ordinary_export", "limited_export"})
        self.assertEqual(manifest.create_manifest(
            b"module", complete, {"limited_export"},
            manifest.parse_symvers_exports(complete))["absent_weak_symbols"],
            [])

    def test_malformed_or_incomplete_symvers_fails_closed(self):
        with self.assertRaises(ValueError):
            manifest.parse_symvers_exports(b"0x12\tbroken\n")
        with self.assertRaises(ValueError):
            manifest.parse_symvers_exports(b"")

    def test_actual_elf_weak_import_is_bound_to_full_exports(self):
        module_bytes = make_weak_import_module()
        symvers_bytes = (
            b"0x12345678\tmodule_layout\tvmlinux\tEXPORT_SYMBOL\t\n"
            b"0x23456789\tknown_export\tvmlinux\tEXPORT_SYMBOL_GPL\tNS\n"
        )
        weak, exports = manifest._parse_inputs(module_bytes, symvers_bytes)
        self.assertEqual(weak, {"optional_hook"})
        self.assertEqual(exports, {"module_layout", "known_export"})
        document = manifest.create_manifest(module_bytes, symvers_bytes,
                                            weak, exports)
        self.assertEqual(document["absent_weak_symbols"], ["optional_hook"])
        manifest.verify_manifest(document, module_bytes, symvers_bytes)
        with self.assertRaises(ValueError):
            manifest.verify_manifest(document, module_bytes + b"tamper",
                                     symvers_bytes)

    def test_manifest_is_bound_to_module_and_full_symvers_hashes(self):
        module_bytes = b"module"
        symvers_bytes = b"symvers"
        weak = {"missing"}
        exports = {"known"}
        valid = manifest.create_manifest(module_bytes, symvers_bytes,
                                         weak, exports)
        with patch.object(manifest, "_parse_inputs", return_value=(weak, exports)):
            manifest.verify_manifest(valid, module_bytes, symvers_bytes)
            for field, value in (("module_sha256", "0" * 64),
                                 ("module_symvers_sha256", "1" * 64),
                                 ("absent_weak_symbols", ["known"])):
                stale = dict(valid)
                stale[field] = value
                with self.subTest(field=field), self.assertRaises(ValueError):
                    manifest.verify_manifest(stale, module_bytes, symvers_bytes)

    def test_unexpected_manifest_fields_are_rejected(self):
        document = manifest.create_manifest(b"m", b"s", set(), {"known"})
        document["reason"] = "trust me"
        with patch.object(manifest, "_parse_inputs", return_value=(set(), {"known"})):
            with self.assertRaises(ValueError):
                manifest.verify_manifest(document, b"m", b"s")

    def test_generated_profile_contains_hashes_and_sorted_absence_entries(self):
        document = {
            "schema": "os.linux-weak-absence.v1",
            "module_sha256": "12" * 32,
            "module_symvers_sha256": "ab" * 32,
            "absent_weak_symbols": ["missing_a", "missing_b"],
        }
        defines = manifest.render_profile_defines(document)
        joined = "\n".join(defines)
        self.assertIn("OS_LINUX_DRIVER_MODULE_SHA256_INITIALIZER", joined)
        self.assertIn("OS_LINUX_DRIVER_MODULE_SYMVERS_SHA256_INITIALIZER", joined)
        self.assertIn("OS_LINUX_DRIVER_WEAK_ABSENT_SYMBOL_COUNT 2U", joined)
        self.assertIn('{"missing_a",9U}', joined)
        self.assertIn('{"missing_b",9U}', joined)
        document["absent_weak_symbols"] = ["missing_b", "missing_a"]
        with self.assertRaises(ValueError):
            manifest.render_profile_defines(document)


if __name__ == "__main__":
    unittest.main()
