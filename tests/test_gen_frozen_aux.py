import hashlib
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "tools" / "gen_frozen_aux.py"
SPEC = importlib.util.spec_from_file_location("gen_frozen_aux", MODULE_PATH)
gen_frozen_aux = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(gen_frozen_aux)


class GenFrozenAuxTests(unittest.TestCase):
    def test_write_cal_layout_stub_zero_and_hash(self):
        with tempfile.TemporaryDirectory() as td:
            hdr = Path(td) / "calibration" / "cal_layout.h"
            gen_frozen_aux.write_cal_layout_stub(hdr)
            text = hdr.read_text(encoding="utf-8")
            self.assertIn("cal_layout", text)
            self.assertIn("cal_anchors", text)
            self.assertIn(".image_size = 0u", text)

            digest = hashlib.sha256(b"guest").hexdigest()
            gen_frozen_aux.write_cal_layout_stub(hdr, image_size=1234, image_sha_hex=digest)
            text2 = hdr.read_text(encoding="utf-8")
            self.assertIn(".image_size = 1234u", text2)
            self.assertIn(f"0x{digest[:2]}", text2)

            with self.assertRaises(ValueError):
                gen_frozen_aux.write_cal_layout_stub(hdr, image_sha_hex="abcd")

    def test_generate_frozen_aux_emits_all_required_files(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            elf = root / "game.elf"
            elf.write_bytes(b"\x7fELFdummy")
            lift = root / "lift"
            lift.mkdir()
            (lift / "code_000.s").write_text(".globl _fn_0x100\n_fn_0x100:\n", encoding="utf-8")
            game_root = root / "ME1"
            (game_root / "BioGame").mkdir(parents=True)
            (game_root / "BioGame" / "Core.xxx").write_bytes(b"data")
            out = root / "frozen_aux"

            def fake_manifest(_elf, out_manifest):
                out_manifest.write_text(
                    json.dumps(
                        {
                            "format": "me1-sw2.guest-image",
                            "version": 1,
                            "source_sha256": hashlib.sha256(elf.read_bytes()).hexdigest(),
                            "image": {"sha256": hashlib.sha256(elf.read_bytes()).hexdigest()},
                            "imports": [],
                        }
                    ),
                    encoding="utf-8",
                )

            def fake_run(cmd, *, allowed_rcs=(0,)):
                script = Path(cmd[1]).name
                if script == "gen_shims.py":
                    d = Path(cmd[3])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "shims_gen.c").write_text("/* shims */\n", encoding="utf-8")
                elif script == "build_import_map.py":
                    d = Path(cmd[cmd.index("--out") + 1])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "import_map.c").write_text("/* map */\n", encoding="utf-8")
                    (d / "import_map.json").write_text('{"entries":[],"object_slots":[]}\n', encoding="utf-8")
                elif script == "gen_imports.py":
                    d = Path(cmd[4])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "imports_gen.c").write_text("/* imports */\n", encoding="utf-8")
                    (d / "import_ids.c").write_text("/* ids */\n", encoding="utf-8")
                    (d / "import_names.c").write_text("/* names */\n", encoding="utf-8")
                elif script == "gen_objects.py":
                    d = Path(cmd[3])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "objects_gen.c").write_text("/* objects */\n", encoding="utf-8")
                elif script == "gen_dispatch_table.py":
                    d = Path(cmd[3])
                    d.mkdir(parents=True, exist_ok=True)
                    (d / "dispatch_gen.c").write_text("/* dispatch */\n", encoding="utf-8")
                elif script == "gen_filelist.py":
                    p = Path(cmd[3])
                    p.parent.mkdir(parents=True, exist_ok=True)
                    p.write_text("BioGame/Core.xxx\t4\n\0", encoding="utf-8")
                else:
                    raise AssertionError(f"unexpected script: {script}")

            with patch.object(gen_frozen_aux, "build_guest_manifest", side_effect=fake_manifest), \
                 patch.object(gen_frozen_aux, "_run", side_effect=fake_run):
                produced = gen_frozen_aux.generate_frozen_aux(elf, lift, game_root, out)

            self.assertEqual(len(produced), len(gen_frozen_aux.REQUIRED_FILES))
            for rel in gen_frozen_aux.REQUIRED_FILES:
                self.assertTrue((out / rel).is_file(), f"missing {rel}")


if __name__ == "__main__":
    unittest.main()
