import importlib.util
import io
import json
import struct
import tempfile
import unittest
import sys
from pathlib import Path
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "tools" / "o2o_wizard.py"
SPEC = importlib.util.spec_from_file_location("o2o_wizard", MODULE_PATH)
wizard = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
sys.modules[SPEC.name] = wizard
SPEC.loader.exec_module(wizard)


def profile(root: Path) -> wizard.GameProfile:
    repo = root / "repo"
    repo.mkdir(exist_ok=True)
    return wizard.GameProfile(
        config_path=root / "config.json", game_root=root, game="demo", game_tag="DEMO",
        title="Demo", author="Test", version="1.0", corpus_count=None,
        orbis_ounce_dir=repo, patch_manifest=None, icon_extractor=None,
    )


class WizardTests(unittest.TestCase):
    def test_detect_catalog_entries_and_launcher(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "sce_sys").mkdir()
            # Minimal valid PSF containing TITLE_ID, TITLE, and APP_VER strings.
            entries = [("TITLE_ID", "CUSA12345"), ("TITLE", "Mass Effect Legendary Edition"), ("APP_VER", "1.02")]
            key_table = bytearray(); data_table = bytearray(); rows = []
            for key, value in entries:
                key_off = len(key_table); key_table += key.encode() + b"\0"
                value_off = len(data_table); encoded = value.encode() + b"\0"; data_table += encoded
                rows.append((key_off, 0x0204, len(encoded), len(encoded), value_off))
            key_start = 20 + len(rows) * 16; data_start = key_start + len(key_table)
            sfo = bytearray(struct.pack("<4sIIII", b"\0PSF", 0x101, key_start, data_start, len(rows)))
            for row in rows:
                sfo += struct.pack("<HHIII", *row)
            sfo += key_table + data_table
            (root / "sce_sys" / "param.sfo").write_bytes(sfo)
            (root / "sce_sys" / "icon0.png").write_bytes(b"png")
            hashes = {}
            for game in ("Alpha", "Beta", "Gamma"):
                folder = root / game; folder.mkdir()
                executable = folder / "game.elf"
                executable.write_bytes(game.encode())
                hashes[game] = wizard._file_sha256(executable)
            (root / "eboot.bin").write_bytes(b"launcher")
            catalog = root / "catalog.json"
            catalog.write_text(json.dumps({"schema": 1, "entries": [
                {"id": "alpha", "name": "Alpha", "elf_relpath": "Alpha/game.elf", "status": "Supported", "expected_sha256": hashes["Alpha"], "notes_en": "Verified"},
                {"id": "beta", "name": "Beta", "elf_relpath": "Beta/game.elf", "status": "Experimental"},
                {"id": "gamma", "name": "Gamma", "elf_relpath": "Gamma/game.elf", "status": "Not yet supported"},
                {"id": "launcher", "name": "Collection Launcher", "elf_relpath": "eboot.bin", "is_launcher": True, "status": "Unknown"},
            ]}), encoding="utf-8")
            games = wizard.detect_games(root, catalog)
            self.assertEqual([g.id for g in games], ["alpha", "beta", "gamma", "launcher"])
            self.assertEqual([g.status for g in games], ["Supported", "Experimental", "Not yet supported", "Unknown"])
            self.assertTrue(all(g.title_id == "CUSA12345" and g.version == "1.02" for g in games))
            self.assertTrue(all(g.has_icon for g in games))

    def test_detect_generic_single_game_dump(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); (root / "eboot.bin").write_bytes(b"game")
            games = wizard.detect_games(root)
            self.assertEqual(len(games), 1)
            self.assertEqual(games[0].status, "Unknown")
            self.assertEqual(games[0].elf_path.name, "eboot.bin")

    def test_generic_detection_uses_profile_expected_hash(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            executable = root / "arbitrary.elf"
            executable.write_bytes(b"generic")
            p = profile(root)
            p.dump_elf_sha256 = wizard._file_sha256(executable)
            games = wizard.detect_games(root, profile=p)
            self.assertEqual(len(games), 1)
            self.assertEqual(games[0].status, "Supported")

    def test_detect_empty_or_invalid_folder(self):
        with tempfile.TemporaryDirectory() as td:
            self.assertEqual(wizard.detect_games(Path(td)), [])
            self.assertEqual(wizard.detect_games(Path(td) / "missing"), [])

    def test_cli_detect_json(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); (root / "eboot.bin").write_bytes(b"game")
            stdout = io.StringIO()
            with mock.patch("sys.stdout", stdout):
                rc = wizard.main(["--detect", str(root), "--json"])
            self.assertEqual(rc, 0)
            payload = json.loads(stdout.getvalue())
            self.assertEqual(payload[0]["status"], "Unknown")
            self.assertEqual(payload[0]["size_bytes"], 4)

    def test_cli_detect_catalog_json(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "data.elf").write_bytes(b"catalog elf")
            catalog = root / "catalog.json"
            catalog.write_text(json.dumps({"schema": 1, "entries": [
                {"id": "catalog-game", "name": "Catalog Game", "elf_relpath": "data.elf", "status": "Experimental"}
            ]}), encoding="utf-8")
            stdout = io.StringIO()
            with mock.patch("sys.stdout", stdout):
                rc = wizard.main(["--detect", str(root), "--catalog", str(catalog), "--json"])
            self.assertEqual(rc, 0)
            payload = json.loads(stdout.getvalue())
            self.assertEqual(payload[0]["id"], "catalog-game")
            self.assertEqual(payload[0]["status"], "Experimental")

    def test_build_command_passes_corpus_override(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); p = profile(root); script = p.orbis_ounce_dir / "build" / "build_nro.py"
            script.parent.mkdir(); script.touch()
            override = root / "override.json"; override.touch()
            class Proc:
                stdout = iter([])
                def wait(self): return 0
                def communicate(self, timeout=None): return "", None
                returncode = 0
            def popen(cmd, **kw):
                full = " ".join(map(str, cmd))
                self.assertIn("--corpus-override", full)
                self.assertIn(wizard._to_wsl_path(override), full)
                return Proc()
            with mock.patch.object(wizard.subprocess, "Popen", side_effect=popen):
                rc, run_out = wizard.run_build_nro(p, root, root / "out", root / "x.nacp", None, lambda _: None, override)
            self.assertEqual(rc, 0)
            self.assertEqual(run_out.parent, root / "out")

    def test_pipeline_propagates_corpus_option(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); p = profile(root); dump = root / "dump"; dump.mkdir()
            exe = dump / "eboot.bin"; exe.write_bytes(b"elf")
            override = root / "out" / "lift" / "corpus-override.json"
            override.parent.mkdir(parents=True); override.touch()
            run_out = root / "out" / "run"; run_out.mkdir(); (run_out / "game.nro").write_bytes(b"nro")
            p.orbis_ounce_dir.joinpath("scripts").mkdir(); p.orbis_ounce_dir.joinpath("scripts", "check_nro.py").touch()
            with mock.patch.object(wizard, "validate_dump", return_value=(True, [], [], exe)), \
                 mock.patch.object(wizard, "extract_icon", return_value=(True, "ok")), \
                 mock.patch.object(wizard, "build_nacp", return_value=True), \
                 mock.patch.object(wizard, "run_corpus_ps4recomp", return_value=0) as corpus, \
                 mock.patch.object(wizard, "generate_corpus_override", side_effect=lambda _lift, path, *_args: (path.parent.mkdir(parents=True, exist_ok=True), path.touch(), 0)[-1]) as generate, \
                 mock.patch.object(wizard, "generate_frozen_aux", return_value=0) as gen_aux, \
                 mock.patch.object(wizard, "run_build_nro", return_value=(0, run_out)) as build, \
                 mock.patch.object(wizard.subprocess, "run", return_value=mock.Mock(returncode=0, stdout="PASS", stderr="")):
                rc = wizard.run_pipeline(p, dump, root / "out", build_dir=root, run_corpus=True, log=lambda _: None)
            self.assertEqual(rc, 0)
            corpus.assert_called_once()
            self.assertEqual(build.call_args.kwargs["corpus_override"], override)
            self.assertEqual(build.call_args.kwargs["frozen_aux_dir"], root / "out" / "frozen_aux")
            generate.assert_called_once()
            gen_aux.assert_called_once()
            self.assertTrue((root / "out" / "O2O-DEMO-v1.0.nro").is_file())

    def test_pipeline_refuses_missing_nro(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); p = profile(root); dump = root / "dump"; dump.mkdir(); exe = dump / "eboot.bin"; exe.touch()
            with mock.patch.object(wizard, "validate_dump", return_value=(True, [], [], exe)), \
                 mock.patch.object(wizard, "extract_icon", return_value=(True, "ok")), \
                 mock.patch.object(wizard, "build_nacp", return_value=True), \
                 mock.patch.object(wizard, "run_build_nro", return_value=(0, root / "missing")), \
                 mock.patch.object(wizard, "run_corpus_ps4recomp", return_value=0):
                rc = wizard.run_pipeline(p, dump, root / "out", build_dir=root, log=lambda _: None)
            self.assertNotEqual(rc, 0)

    def test_pipeline_refuses_failed_nro_check(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); p = profile(root); dump = root / "dump"; dump.mkdir(); exe = dump / "eboot.bin"; exe.touch()
            run_out = root / "run"; run_out.mkdir(); (run_out / "game.nro").write_bytes(b"nro")
            checker = p.orbis_ounce_dir / "scripts" / "check_nro.py"; checker.parent.mkdir(); checker.touch()
            with mock.patch.object(wizard, "validate_dump", return_value=(True, [], [], exe)), \
                 mock.patch.object(wizard, "extract_icon", return_value=(True, "ok")), \
                 mock.patch.object(wizard, "build_nacp", return_value=True), \
                 mock.patch.object(wizard, "run_build_nro", return_value=(0, run_out)), \
                 mock.patch.object(wizard, "run_corpus_ps4recomp", return_value=0), \
                 mock.patch.object(wizard.subprocess, "run", return_value=mock.Mock(returncode=2, stdout="", stderr="bad")):
                rc = wizard.run_pipeline(p, dump, root / "out", build_dir=root, log=lambda _: None)
            self.assertEqual(rc, 2)

    def test_sd_structure_is_created_in_selected_folder(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td); p = profile(root); sd = root / "sd"
            dest = wizard.prepare_sd_structure(p, sd)
            self.assertTrue((dest / "SD_SETUP.txt").is_file())
            self.assertFalse((root / "dump").exists())


if __name__ == "__main__":
    unittest.main()
