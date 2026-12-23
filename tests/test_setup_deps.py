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
    def test_tool_lookup_checks_default_directories(self):
        with mock.patch.object(setup_deps.shutil, "which", side_effect=[None, "/usr/local/go/bin/go"]) as which:
            self.assertTrue(setup_deps._find_tool("go", Path("/usr/local/go/bin")))
        self.assertEqual(which.call_args_list, [
            mock.call("go"),
            mock.call("go", path=str(Path("/usr/local/go/bin"))),
        ])

    def test_devkitpro_env_directory_is_checked_first(self):
        with mock.patch.dict("os.environ", {"DEVKITPRO": "/custom/devkitpro"}):
            dirs = setup_deps._devkitpro_dirs("tools", "bin")
        self.assertEqual(dirs, [Path("/custom/devkitpro/tools/bin"), Path("/opt/devkitpro/tools/bin")])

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

    def test_libouncevk_config_pin(self):
        config = setup_deps.load_config()
        vk = config["libouncevk"]
        self.assertEqual(vk["url"], "https://github.com/aignis/ouncevk/releases/download/o2o-63a8982/libouncevk.a")
        self.assertEqual(vk["sha256"], "5c1406181c27b6abc25d54c26acc05edd13ade85d721557f148623bdb012e6bb")
        self.assertEqual(vk["commit"], "63a89822e7b2c4ea9100a9363c7993984dbe27a0")
        self.assertEqual(vk["default_path"], "providers/libouncevk.a")

    def test_libouncevk_override_and_sha_check(self):
        import hashlib
        with tempfile.TemporaryDirectory() as td:
            payload = b"fake-ouncevk-archive"
            digest = hashlib.sha256(payload).hexdigest()
            src = Path(td) / "src.a"
            dst = Path(td) / "providers" / "libouncevk.a"
            src.write_bytes(payload)
            cfg = {"url": "https://example.invalid/libouncevk.a", "sha256": digest, "commit": "deadbeef"}
            ok, msg = setup_deps.install_libouncevk(dst, cfg, source_path=src)
            self.assertTrue(ok, msg)
            self.assertEqual(dst.read_bytes(), payload)
            # Wrong SHA must fail
            bad_cfg = {"url": cfg["url"], "sha256": "0" * 64, "commit": "deadbeef"}
            ok_bad, msg_bad = setup_deps.install_libouncevk(dst, bad_cfg, source_path=src)
            self.assertFalse(ok_bad)
            self.assertIn("SHA-256 mismatch", msg_bad)

    def test_libouncevk_404_mentions_release_url(self):
        import urllib.error
        with tempfile.TemporaryDirectory() as td:
            dst = Path(td) / "providers" / "libouncevk.a"
            cfg = setup_deps.load_config()["libouncevk"]

            def fail_404(url, timeout=60):
                raise urllib.error.HTTPError(url, 404, "Not Found", {}, None)

            ok, msg = setup_deps.install_libouncevk(dst, cfg, opener=fail_404)
            self.assertFalse(ok)
            self.assertIn(cfg["url"], msg)
            self.assertIn(cfg["sha256"], msg)


if __name__ == "__main__":
    unittest.main()
