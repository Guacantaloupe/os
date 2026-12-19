from __future__ import annotations

import importlib.util
from pathlib import Path
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "linux_module_symvers_to_header",
    ROOT / "scripts" / "linux_module_symvers_to_header.py")
assert SPEC and SPEC.loader
MODULE = importlib.util.module_from_spec(SPEC)
import sys
sys.path.insert(0, str(ROOT / "scripts"))
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)


class SystemMapPerCpuTests(unittest.TestCase):
    def parse(self, content: str, names: set[str]):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "System.map"
            path.write_text(content, encoding="ascii")
            rows = [(name, 0x1234, 0, "", 0xFFFFFFFF)
                    for name in names]
            return MODULE.parse_system_map(path, rows, names)

    def test_ignores_conflicts_unrelated_to_percpu_profile(self):
        mapped, size, _digest = self.parse(
            "00000000 D __per_cpu_start\n"
            "00001000 D __per_cpu_end\n"
            "00000010 D softnet_data\n"
            "00000020 T __pfx_event_show\n"
            "00000030 T __pfx_event_show\n", {"softnet_data"})
        self.assertEqual(size, 0x1000)
        self.assertEqual(mapped[0][4], 0x10)

    def test_rejects_conflict_for_allowlisted_percpu_symbol(self):
        with self.assertRaises(MODULE.SymversError):
            self.parse(
                "00000000 D __per_cpu_start\n"
                "00001000 D __per_cpu_end\n"
                "00000010 D softnet_data\n"
                "00000020 D softnet_data\n", {"softnet_data"})

    def test_rejects_conflicting_percpu_boundaries(self):
        with self.assertRaises(MODULE.SymversError):
            self.parse(
                "00000000 D __per_cpu_start\n"
                "00000001 D __per_cpu_start\n"
                "00001000 D __per_cpu_end\n"
                "00000010 D softnet_data\n", {"softnet_data"})


if __name__ == "__main__":
    unittest.main()
