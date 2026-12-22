from __future__ import annotations

import importlib.util
from pathlib import Path
import struct
import sys
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
SPEC = importlib.util.spec_from_file_location(
    "audit_linux_driver_module",
    ROOT / "scripts" / "audit-linux-driver-module.py")
assert SPEC and SPEC.loader
AUDIT = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = AUDIT
SPEC.loader.exec_module(AUDIT)


def relocation_fixture(symbol_type: int):
    sections = [
        AUDIT.Section(0, 0, AUDIT.SHT_NULL, 0, 0, 0, 0, 0, 0, 0),
        AUDIT.Section(1, 0, AUDIT.SHT_PROGBITS,
                      AUDIT.SHF_ALLOC | AUDIT.SHF_EXECINSTR,
                      24, 8, 0, 0, 1, 0, ".text"),
        AUDIT.Section(2, 0, AUDIT.SHT_RELA, 0,
                      0, AUDIT.ELF_RELA.size, 3, 1, 8,
                      AUDIT.ELF_RELA.size, ".rela.text"),
        AUDIT.Section(3, 0, AUDIT.SHT_SYMTAB, 0,
                      24, 48, 4, 0, 8, AUDIT.ELF_SYMBOL.size, ".symtab"),
        AUDIT.Section(4, 0, AUDIT.SHT_STRTAB, 0,
                      72, 1, 0, 0, 1, 0, ".strtab"),
    ]
    symbols = [
        AUDIT.Symbol("", 0, AUDIT.STT_NOTYPE, AUDIT.SHN_UNDEF, 0, 0),
        AUDIT.Symbol("target", AUDIT.STB_GLOBAL, symbol_type, 1, 0, 4),
    ]
    rela = AUDIT.ELF_RELA.pack(0, (1 << 32) | 2, -4)
    return rela + bytes(49), sections, {3: symbols}


class LinuxRelocationSymbolTests(unittest.TestCase):
    def test_percpu_gs_instruction_validation(self):
        section = AUDIT.Section(
            1, 0, AUDIT.SHT_PROGBITS, AUDIT.SHF_ALLOC | AUDIT.SHF_EXECINSTR,
            0, 8, 0, 0, 1, 0, ".text")
        cases = (
            ("pcpu_hot", b"\x65\xff\x05", 4),
            ("pcpu_hot", b"\x65\xff\x0d", 4),
            ("pcpu_hot", b"\x65\x8b\x1d", 8),
            ("softnet_data", b"\x65\x8a\x05", 0x76),
        )
        for name, opcode, addend in cases:
            with self.subTest(name=name, opcode=opcode):
                data = opcode + bytes(4) + b"\xc3"
                self.assertTrue(AUDIT.valid_percpu_relocation(
                    data, section, 3, 2, addend, name, AUDIT.STT_NOTYPE))
                self.assertFalse(AUDIT.valid_percpu_relocation(
                    data, section, 3, 2, addend + 1, name, AUDIT.STT_NOTYPE))
                self.assertFalse(AUDIT.valid_percpu_relocation(
                    data, section, 3, 2, addend, "other", AUDIT.STT_NOTYPE))
                self.assertFalse(AUDIT.valid_percpu_relocation(
                    opcode + b"\x01" + bytes(4), section, 3, 2, addend,
                    name, AUDIT.STT_NOTYPE))

    def test_rejects_tls_and_ifunc_as_ordinary_relocation_symbols(self):
        for unsupported in (6, 10):
            with self.subTest(symbol_type=unsupported):
                data, sections, symbol_tables = relocation_fixture(unsupported)
                _imports, errors, _counts = AUDIT.extract_imports(
                    data, sections, symbol_tables)
                self.assertTrue(any("unsupported ELF symbol type" in error
                                    for error in errors))

    def test_accepts_section_symbol_relocations(self):
        data, sections, symbol_tables = relocation_fixture(AUDIT.STT_SECTION)
        _imports, errors, _counts = AUDIT.extract_imports(
            data, sections, symbol_tables)
        self.assertEqual(errors, [])

    def test_rejects_non_default_visibility_on_undefined_imports(self):
        data, sections, symbol_tables = relocation_fixture(AUDIT.STT_NOTYPE)
        symbol_tables[3][1] = AUDIT.Symbol(
            "kernel_target", AUDIT.STB_GLOBAL, AUDIT.STT_NOTYPE,
            AUDIT.SHN_UNDEF, 0, 0, visibility=1)
        _imports, errors, _counts = AUDIT.extract_imports(
            data, sections, symbol_tables)
        self.assertTrue(any("non-default visibility" in error
                            for error in errors))

    def test_accepts_default_visibility_on_undefined_imports(self):
        data, sections, symbol_tables = relocation_fixture(AUDIT.STT_NOTYPE)
        symbol_tables[3][1] = AUDIT.Symbol(
            "kernel_target", AUDIT.STB_GLOBAL, AUDIT.STT_NOTYPE,
            AUDIT.SHN_UNDEF, 0, 0)
        _imports, errors, _counts = AUDIT.extract_imports(
            data, sections, symbol_tables)
        self.assertEqual(errors, [])


if __name__ == "__main__":
    unittest.main()
