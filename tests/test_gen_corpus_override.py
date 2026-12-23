import hashlib
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path


MODULE_PATH = Path(__file__).resolve().parents[1] / "tools" / "gen_corpus_override.py"
SPEC = importlib.util.spec_from_file_location("gen_corpus_override", MODULE_PATH)
generator = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(generator)


class CorpusOverrideTests(unittest.TestCase):
    def test_generates_exact_schema_and_hashes(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lift = root / "lift"
            lift.mkdir()
            base = root / "corpus.json"
            base_objects = {f"corpus/code_{i:03}.o": "0" * 64 for i in range(465)}
            reference = "a" * 64
            base.write_text(json.dumps({"reference_sha256": reference, "objects": base_objects}), encoding="utf-8")
            expected = {}
            for i in range(465):
                path = lift / f"code_{i:03}.o"
                path.write_bytes(f"object {i}".encode())
                expected[str(path.resolve())] = hashlib.sha256(path.read_bytes()).hexdigest()
            output = root / "out" / "corpus-override.json"
            manifest = generator.generate(lift, output, base, False, "aarch64-none-elf-gcc")
            self.assertEqual(set(manifest), {"reference_sha256", "objects"})
            self.assertEqual(manifest["reference_sha256"], reference)
            self.assertEqual(manifest["objects"], expected)
            self.assertEqual(json.loads(output.read_text(encoding="utf-8")), manifest)

    def test_empty_directory_has_clear_error(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lift = root / "lift"
            lift.mkdir()
            base = root / "corpus.json"
            base.write_text(json.dumps({
                "reference_sha256": "a" * 64,
                "objects": {f"corpus/code_{i:03}.o": "0" * 64 for i in range(465)},
            }), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "no code_\\*.o corpus objects"):
                generator.generate(lift, root / "override.json", base, False, "cc")

    def test_includes_extra_emitted_chunks_and_synth(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lift = root / "lift"
            lift.mkdir()
            base = root / "corpus.json"
            base_objects = {f"corpus/code_{i:03}.o": "0" * 64 for i in range(465)}
            base.write_text(json.dumps({"reference_sha256": "a" * 64, "objects": base_objects}), encoding="utf-8")
            for i in range(494):
                (lift / f"code_{i:03}.o").write_bytes(f"object {i}".encode())
            (lift / "guest_modules_synth.o").write_bytes(b"synth")
            output = root / "out" / "corpus-override.json"
            manifest = generator.generate(lift, output, base, False, "aarch64-none-elf-gcc")
            self.assertEqual(len(manifest["objects"]), 495)
            names = {Path(p).name for p in manifest["objects"]}
            self.assertIn("code_465.o", names)
            self.assertIn("code_493.o", names)
            self.assertIn("guest_modules_synth.o", names)


if __name__ == "__main__":
    unittest.main()
