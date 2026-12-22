import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


@unittest.skipUnless(shutil.which("node"), "Node.js is required")
class Aarch64DriverImageManifestTests(unittest.TestCase):
    def compile_manifest(self, resources):
        config = {
            "id": 65000, "name": "test", "image_module": "driver:test",
            "entry": 0x400000, "user_stack": 0x80000000,
            "resources": resources,
        }
        script = Path(__file__).resolve().parents[1] / "scripts/make-driver-manifest.js"
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "manifest.json"
            output = Path(directory) / "manifest.bin"
            source.write_text(json.dumps(config), encoding="utf-8")
            result = subprocess.run(
                ["node", str(script), "--arch", "aarch64", str(source), str(output)],
                capture_output=True, text=True, check=False,
            )
            return result, output.read_bytes() if output.exists() else b""

    def test_software_driver_image_and_authority_limits(self):
        digest = "a" * 64
        broker = {"type": "mem_broker", "rights": ["write"], "arg0": 10}
        endpoint = {"type": "endpoint_private", "rights": ["read", "write"],
                    "arg0": 1}
        image = {"type": "driver_module_image", "rights": ["read"],
                 "module_id": 65000, "size": 4, "sha256": digest,
                 "file": f"driver-module-0000fde8-{digest}.sys"}
        result, wire = self.compile_manifest([broker, endpoint, image])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(wire[176 + 2 * 32], 14)
        for resources in (
            [broker, endpoint, image, image],
            [broker, endpoint, {**image, "rights": ["read", "write"]}],
            [broker, endpoint, {**image, "module_id": 123}],
            [broker, endpoint, image,
             {"type": "endpoint_private", "rights": ["read"], "arg0": 2}],
        ):
            result, _ = self.compile_manifest(resources)
            self.assertNotEqual(result.returncode, 0, resources)


if __name__ == "__main__":
    unittest.main()
