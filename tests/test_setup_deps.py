import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "tools" / "setup_deps.py"
SPEC = importlib.util.spec_from_file_location("setup_deps", MODULE_PATH)
setup_deps = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
sys.modules[SPEC.name] = setup_deps
SPEC.loader.exec_module(setup_deps)


COMMIT = "cf1c15da9c802e2c7c7b602b8a739883a8027b7c"


class SetupDepsTests(unittest.TestCase):
    def test_dependency_config_schema_and_pin(self):
        config = setup_deps.load_config()
        self.assertEqual(config["schema"], 1)
        self.assertEqual(config["ps4recomp"]["url"], "https://github.com/aignis/PS4Recomp.git")
        self.assertEqual(config["ps4recomp"]["branch"], "main")
        self.assertEqual(config["ps4recomp"]["commit"], COMMIT)
        self.assertEqual(config["ps4recomp"]["default_path"], "deps/PS4Recomp")

    def test_checkout_is_idempotent_when_already_pinned(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td) / "PS4Recomp"
            (dest / ".git").mkdir(parents=True)
            calls = []

            def run(args, **kwargs):
                calls.append(args)
                return mock.Mock(returncode=0, stdout=COMMIT + "\n", stderr="")

            ok, message = setup_deps.install_ps4recomp(dest, setup_deps.load_config()["ps4recomp"], run=run)
            self.assertTrue(ok)
            self.assertIn("already at pinned commit", message)
            self.assertEqual(len(calls), 1)
            self.assertEqual(calls[0][-2:], ["rev-parse", "HEAD"])

    def test_fresh_clone_checks_out_exact_commit(self):
        with tempfile.TemporaryDirectory() as td:
            dest = Path(td) / "deps" / "PS4Recomp"
            calls = []

            def run(args, **kwargs):
                calls.append(args)
                if args[1] == "clone":
                    (dest / ".git").mkdir(parents=True)
                return mock.Mock(returncode=0, stdout="", stderr="")

            ok, message = setup_deps.install_ps4recomp(dest, setup_deps.load_config()["ps4recomp"], run=run)
            self.assertTrue(ok)
            self.assertIn(COMMIT, message)
            self.assertEqual(calls[0][1:4], ["clone", "--branch", "main"])
            self.assertEqual(calls[1][-3:], ["checkout", "--detach", COMMIT])

    def test_check_only_json_structure(self):
        prerequisites = {name: True for name in ("git", "python", "Pillow", "go", "wsl", "devkitA64", "elf2nro", "nacptool", "ps4recomp")}
        stdout = io.StringIO()
        with mock.patch.object(setup_deps, "check_prerequisites", return_value=prerequisites), \
             mock.patch.object(setup_deps, "install_ps4recomp") as install, \
             mock.patch("sys.stdout", stdout):
            result = setup_deps.main(["--check-only", "--json"])
        payload = json.loads(stdout.getvalue())
        self.assertEqual(result, 0)
        self.assertEqual(payload["schema"], 1)
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["missing"], [])
        self.assertEqual(payload["prerequisites"], prerequisites)
        self.assertIn("destination", payload)
        install.assert_not_called()


if __name__ == "__main__":
    unittest.main()
