import hashlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).parent))
import o2o_wizard as wizard


class WizardValidationTests(unittest.TestCase):
    def profile(self, root: Path, digest: str | None = None) -> wizard.GameProfile:
        return wizard.GameProfile(
            config_path=root / "build-config.json", game_root=root, game="me1", game_tag="ME1",
            title="ME1", author="test", version="1", corpus_count=None,
            orbis_ounce_dir=root, patch_manifest=None, icon_extractor=None,
            dump_required_paths=["ME1/BioGame"], dump_elf_candidates=["ME1/LTCG-BioGame.elf"],
            dump_elf_sha256=digest,
        )

    def test_pinned_elf_and_required_data_pass(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            elf = root / "ME1/LTCG-BioGame.elf"
            elf.parent.mkdir(parents=True)
            data = elf.parent / "BioGame"
            data.mkdir()
            (data / "Core.xxx").write_bytes(b"data")
            elf.write_bytes(b"valid pinned elf")
            profile = self.profile(root, hashlib.sha256(elf.read_bytes()).hexdigest())
            self.assertTrue(wizard.validate_dump(profile, root)[0])

    def test_launcher_and_wrong_hash_are_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "ME1/BioGame").mkdir(parents=True)
            (root / "eboot.bin").write_bytes(b"launcher")
            profile = self.profile(root, "0" * 64)
            ok, _, errs, elf = wizard.validate_dump(profile, root)
            self.assertFalse(ok)
            self.assertIsNone(elf)
            self.assertTrue(any("ME1/LTCG-BioGame.elf" in e for e in errs))

            elf_path = root / "ME1/LTCG-BioGame.elf"
            elf_path.write_bytes(b"wrong elf")
            ok, _, errs, _ = wizard.validate_dump(profile, root)
            self.assertFalse(ok)
            self.assertTrue(any("SHA-256 mismatch" in e for e in errs))

    def test_empty_required_data_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "ME1/BioGame").mkdir(parents=True)
            (root / "ME1/LTCG-BioGame.elf").write_bytes(b"elf")
            profile = self.profile(root, hashlib.sha256(b"elf").hexdigest())
            self.assertFalse(wizard.validate_dump(profile, root)[0])

    @patch.object(wizard, "detect_toolchain", return_value={"fake": True})
    def test_non_check_only_without_build_dir_fails(self, _tc):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            profile = self.profile(root)
            logs = []
            rc = wizard.run_pipeline(profile, None, root / "out", log=logs.append)
            self.assertNotEqual(rc, 0)
            self.assertTrue(any("no NRO was generated" in line for line in logs))


    def test_stale_output_is_never_reused_or_overwritten(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            profile = self.profile(root)
            output = root / "out"
            output.mkdir()
            old = output / "O2O-ME1-v1.nro"
            old.write_bytes(b"previous")
            current = output / "current"
            current.mkdir()
            with patch.object(wizard, "validate_dump", return_value=(True, [], [], root / "app.elf")), \
                 patch.object(wizard, "extract_icon", return_value=(True, "")), \
                 patch.object(wizard, "detect_toolchain", return_value={"fake": True}), \
                 patch.object(wizard, "build_nacp", return_value=True), \
                 patch.object(wizard, "run_build_nro", return_value=(0, current)):
                for create_invalid in (False, True):
                    if create_invalid:
                        (current / "control.nro").write_bytes(b"invalid")
                        (root / "scripts").mkdir()
                        (root / "scripts/check_nro.py").write_text("raise SystemExit(1)")
                    self.assertNotEqual(wizard.run_pipeline(profile, root, output, build_dir=root, log=lambda _: None), 0)
                    self.assertEqual(old.read_bytes(), b"previous")


if __name__ == "__main__":
    unittest.main()
