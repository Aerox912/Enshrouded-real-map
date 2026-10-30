import json
from pathlib import Path
import shutil
import tempfile
import unittest
from package_hd_map import package, payload


class PackageContract(unittest.TestCase):
    def test_exact_package_and_fail_closed_inputs(self):
        original = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "source"
            shutil.copytree(original / "mods", root / "mods")
            shutil.copyfile(original / "HD-MAP-RELEASE-PROVENANCE.md", root / "HD-MAP-RELEASE-PROVENANCE.md")
            first = package(root, Path(directory) / "first")
            second = package(root, Path(directory) / "second")
            self.assertEqual(first["sha256"], second["sha256"])
            self.assertEqual(len(first["files"]), 11)
            with self.assertRaises(FileExistsError):
                package(root, Path(directory) / "first")
            extra = root / "mods/esm-real-map/unbound.lua"
            extra.write_text("unbound")
            with self.assertRaises(ValueError):
                payload(root)
            extra.unlink()
            path = root / "mods/esm-real-map/SOURCE-MANIFEST.json"
            saved = path.read_bytes()
            manifest = json.loads(saved)
            manifest["includedSourceFiles"][0]["path"] = "mods/esm-real-map/../../escape"
            path.write_text(json.dumps(manifest))
            with self.assertRaises(ValueError):
                payload(root)
            path.write_bytes(saved)
            (root / "mods/esm-real-map/src/mod.lua").write_text("tampered")
            refused = Path(directory) / "refused"
            with self.assertRaises(ValueError):
                package(root, refused)
            self.assertFalse(refused.exists())


if __name__ == "__main__":
    unittest.main()
