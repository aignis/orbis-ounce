"""Tests unitarios para asegurar_lanzador() y recuperacion LANZADOR_NO_ACTIVO en tanda.py."""

import contextlib
import ftplib
import hashlib
import io
import posixpath
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tanda  # noqa: E402


class FakeLauncherFTP:
    """Servidor FTP simulado en memoria con soporte SIZE, RETR, STOR, MKD, NLST y RNFR/RNTO."""

    def __init__(self, files: dict[str, bytes] | None = None, dirs: set[str] | None = None):
        self.files: dict[str, bytes] = dict(files or {})
        self.dirs: set[str] = {"/", "/switch", "/switch/tanda", "/switch/old"}
        if dirs:
            self.dirs.update(dirs)
        self.cwd_path = "/"
        self.renames: list[tuple[str, str]] = []
        self.uploads: list[str] = []
        self.deletes: list[str] = []

    def _norm(self, path: str) -> str:
        return posixpath.normpath("/" + path.lstrip("/"))

    def voidcmd(self, cmd: str) -> str:
        if cmd == "TYPE I":
            return "200 Type set to I"
        raise ftplib.error_perm(f"500 Unsupported: {cmd}")

    def pwd(self) -> str:
        return self.cwd_path

    def cwd(self, path: str) -> str:
        target = self._norm(path if path.startswith("/") else posixpath.join(self.cwd_path, path))
        if target not in self.dirs:
            raise ftplib.error_perm(f"550 Directory not found: {target}")
        self.cwd_path = target
        return "250 Directory changed"

    def mkd(self, path: str) -> str:
        target = self._norm(path)
        self.dirs.add(target)
        return f'257 "{target}" created'

    def size(self, path: str) -> int:
        target = self._norm(path)
        if target not in self.files:
            raise ftplib.error_perm(f"550 File not found: {target}")
        return len(self.files[target])

    def retrbinary(self, cmd: str, callback) -> str:
        if not cmd.startswith("RETR "):
            raise ftplib.error_perm(f"500 Unsupported: {cmd}")
        target = self._norm(cmd[5:].strip())
        if target not in self.files:
            raise ftplib.error_perm(f"550 File not found: {target}")
        callback(self.files[target])
        return "226 Transfer complete"

    def storbinary(self, cmd: str, fp) -> str:
        if not cmd.startswith("STOR "):
            raise ftplib.error_perm(f"500 Unsupported: {cmd}")
        target = self._norm(cmd[5:].strip())
        parent = posixpath.dirname(target)
        if parent not in self.dirs:
            raise ftplib.error_perm(f"550 Parent directory missing: {parent}")
        self.files[target] = fp.read()
        self.uploads.append(target)
        return "226 Transfer complete"

    def rename(self, fromname: str, toname: str) -> str:
        src = self._norm(fromname)
        dst = self._norm(toname)
        if src not in self.files:
            raise ftplib.error_perm(f"550 Source not found: {src}")
        dst_parent = posixpath.dirname(dst)
        if dst_parent not in self.dirs:
            raise ftplib.error_perm(f"550 Dest directory missing: {dst_parent}")
        self.files[dst] = self.files.pop(src)
        self.renames.append((src, dst))
        return "250 Rename successful"

    def delete(self, path: str) -> str:
        target = self._norm(path)
        if target not in self.files:
            raise ftplib.error_perm(f"550 File not found: {target}")
        del self.files[target]
        self.deletes.append(target)
        return "250 Deleted"

    def nlst(self) -> list[str]:
        prefix = "/" if self.cwd_path == "/" else self.cwd_path + "/"
        out = set()
        for fpath in self.files:
            if fpath.startswith(prefix):
                rest = fpath[len(prefix):]
                if "/" not in rest and rest:
                    out.add(rest)
        return sorted(out)


class TestAsegurarLanzador(unittest.TestCase):
    def setUp(self) -> None:
        self.tmpdir = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmpdir.cleanup)
        root = Path(self.tmpdir.name)
        self.stub_bytes = b"STUB_HBMENU_" * 10
        self.launcher_bytes = b"TANDA_LAUNCHER_" * 12
        self.real_bytes = b"REAL_HBMENU_" * 15

        self.stub_path = root / "hbmenu_stub.nro"
        self.launcher_path = root / "TANDA-LAUNCHER.nro"
        self.real_path = root / "hbmenu_real.nro.bak"
        self.stub_path.write_bytes(self.stub_bytes)
        self.launcher_path.write_bytes(self.launcher_bytes)
        self.real_path.write_bytes(self.real_bytes)

        self.specs = (
            ("/hbmenu.nro", len(self.stub_bytes), ("stub",)),
            ("/switch/tanda_launcher.nro", len(self.launcher_bytes), ("launcher",)),
            ("/switch/hbmenu_real.nro", len(self.real_bytes), ("real",)),
        )
        self.ref_map = {
            ("stub",): self.stub_path,
            ("launcher",): self.launcher_path,
            ("real",): self.real_path,
        }

    def _mock_sw2(self, fake_ftp: FakeLauncherFTP):
        real_sw2 = tanda.load_sw2_ftp()
        sw2 = mock.MagicMock()
        sw2.DEFAULT_HOST = "127.0.0.1"
        sw2.DEFAULT_PORT = 5000
        sw2.DEFAULT_TIMEOUT = 5.0
        sw2.sha256_file.side_effect = real_sw2.sha256_file
        sw2.ftp_size.side_effect = real_sw2.ftp_size
        sw2.verify_remote_sha256.side_effect = real_sw2.verify_remote_sha256
        sw2.list_entries.side_effect = real_sw2.list_entries

        @contextlib.contextmanager
        def _connect(host, port, timeout):
            yield fake_ftp

        sw2.ftp_connect.side_effect = _connect
        return sw2

    def _run_asegurar(self, fake_ftp: FakeLauncherFTP) -> tuple[dict, str]:
        buf = io.StringIO()
        with (
            mock.patch.object(tanda, "LAUNCHER_NRO_SPECS", self.specs),
            mock.patch.object(
                tanda, "_resolve_launcher_ref_path", side_effect=lambda c: self.ref_map[c]
            ),
            mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake_ftp)),
            contextlib.redirect_stdout(buf),
        ):
            res = tanda.asegurar_lanzador(host="127.0.0.1", port=5000, timeout=5.0, tanda_name="t_test")
        return res, buf.getvalue()

    def test_all_ok_no_repair(self):
        fake = FakeLauncherFTP({
            "/hbmenu.nro": self.stub_bytes,
            "/switch/tanda_launcher.nro": self.launcher_bytes,
            "/switch/hbmenu_real.nro": self.real_bytes,
            "/switch/tanda/auto.flag": b"tanda=t_test\n",
        })
        res, out = self._run_asegurar(fake)
        self.assertTrue(res["ok"])
        self.assertEqual(res["repaired"], [])
        self.assertNotIn("LANZADOR_REPARADO", out)
        self.assertEqual(fake.renames, [])
        self.assertEqual(fake.uploads, [])
        self.assertEqual(fake.deletes, [])

    def test_launcher_restored_from_switch_old(self):
        fake = FakeLauncherFTP({
            "/hbmenu.nro": self.stub_bytes,
            "/switch/old/tanda_launcher.nro": self.launcher_bytes,
            "/switch/hbmenu_real.nro": self.real_bytes,
            "/switch/tanda/auto.flag": b"tanda=t_test\n",
        })
        res, out = self._run_asegurar(fake)
        self.assertTrue(res["ok"])
        self.assertIn("LANZADOR_REPARADO", out)
        self.assertEqual(fake.files["/switch/tanda_launcher.nro"], self.launcher_bytes)
        self.assertNotIn("/switch/old/tanda_launcher.nro", fake.files)
        self.assertEqual(
            fake.renames, [("/switch/old/tanda_launcher.nro", "/switch/tanda_launcher.nro")]
        )
        self.assertEqual(fake.uploads, [])
        self.assertEqual(fake.deletes, [])

    def test_stub_replaced_by_other_menu_archived_and_uploaded(self):
        other_menu = b"OTHER_MENU_BINARY_" * 15
        fake = FakeLauncherFTP({
            "/hbmenu.nro": other_menu,
            "/switch/tanda_launcher.nro": self.launcher_bytes,
            "/switch/hbmenu_real.nro": self.real_bytes,
            "/switch/tanda/auto.flag": b"tanda=t_test\n",
        })
        res, out = self._run_asegurar(fake)
        self.assertTrue(res["ok"])
        self.assertIn("LANZADOR_REPARADO", out)
        self.assertEqual(fake.files["/hbmenu.nro"], self.stub_bytes)
        self.assertEqual(fake.uploads, ["/hbmenu.nro.partial"])
        self.assertEqual(fake.deletes, [])
        archived_paths = [dst for src, dst in fake.renames if src == "/hbmenu.nro"]
        self.assertEqual(len(archived_paths), 1)
        self.assertTrue(archived_paths[0].startswith("/switch/old/"))
        self.assertEqual(fake.files[archived_paths[0]], other_menu)
        self.assertIn(("/hbmenu.nro.partial", "/hbmenu.nro"), fake.renames)

    def test_lanzador_no_activo_retries_once_then_fails(self):
        fake = FakeLauncherFTP({
            "/switch/tanda/resumen.txt": b"",
            "/switch/tanda/estado.txt": b"",
            "/switch/tanda/go.flag": b"tanda=t_test\n",
        })
        clock_vals = [0.0, 151.0, 151.0, 151.0, 302.0, 302.0, 302.0]
        clock_idx = {"i": 0}

        def fake_monotonic():
            i = clock_idx["i"]
            clock_idx["i"] = min(i + 1, len(clock_vals) - 1)
            return clock_vals[i]
        meta = {
            "tanda": "t_test",
            "lista": ["/switch/CTRL.nro"],
            "go_flag": True,
            "defer_per_run": False,
            "pre_sessions": {},
        }
        spec = tanda.NroSpec(
            local_path=self.stub_path,
            remote_name="CTRL.nro",
            remote_path="/switch/CTRL.nro",
            build_id="deadbeef",
            sha256=hashlib.sha256(self.stub_bytes).hexdigest(),
            size=len(self.stub_bytes),
            is_control=True,
        )
        def fake_recover(**kw):
            before_recover = kw.get("before_recover")
            if before_recover is not None:
                return bool(before_recover())
            return True

        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake)),
            mock.patch.object(tanda, "asegurar_lanzador", return_value={"ok": True, "repaired": []}) as m_aseg,
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover) as m_rec,
            mock.patch.object(tanda.time, "monotonic", side_effect=fake_monotonic),
            mock.patch.object(tanda.time, "sleep", return_value=None),
        ):
            res = tanda.esperar(
                meta=meta,
                specs=[spec],
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=0.1,
            )

        self.assertFalse(res["finished"])
        self.assertTrue(res["launcher_not_active"])
        self.assertEqual(res["recover_failure"], "LANZADOR_NO_ACTIVO")
        m_aseg.assert_not_called()
        m_rec.assert_called_once()
        self.assertIn("/switch/tanda/go.flag", fake.uploads)

    def test_lanzador_no_activo_detects_running_or_launch_and_waits_completed(self):
        cases = (
            (
                "estado_running",
                b"STATUS=RUNNING\n",
                b"",
            ),
            (
                "resumen_launch",
                b"",
                b"LAUNCH [1/1] /switch/CTRL.nro\n",
            ),
        )
        for name, alive_estado, alive_resumen in cases:
            with self.subTest(case=name):
                fake = FakeLauncherFTP({
                    "/switch/tanda/resumen.txt": b"",
                    "/switch/tanda/estado.txt": b"",
                    "/switch/tanda/go.flag": b"tanda=t_test\n",
                })
                sw2 = self._mock_sw2(fake)
                orig_connect = sw2.ftp_connect.side_effect
                connect_calls = 0

                @contextlib.contextmanager
                def _stepped_connect(host, port, timeout):
                    nonlocal connect_calls
                    connect_calls += 1
                    # 1: poll inicial vacio; 2: re-lectura previa a LANZADOR_NO_ACTIVO;
                    # >=3: siguiente poll ya completado.
                    if connect_calls == 2:
                        fake.files["/switch/tanda/estado.txt"] = alive_estado
                        fake.files["/switch/tanda/resumen.txt"] = alive_resumen
                    elif connect_calls >= 3:
                        fake.files["/switch/tanda/estado.txt"] = b"STATUS=COMPLETED\n"
                        fake.files["/switch/tanda/resumen.txt"] = (
                            b"DONE [1/1] /switch/CTRL.nro\nTANDA_COMPLETADA\n"
                        )
                    with orig_connect(host, port, timeout) as ftp:
                        yield ftp

                sw2.ftp_connect.side_effect = _stepped_connect
                clock_vals = [0.0, 151.0, 151.0, 152.0, 152.0, 152.0]
                clock_idx = {"i": 0}

                def fake_monotonic():
                    i = clock_idx["i"]
                    clock_idx["i"] = min(i + 1, len(clock_vals) - 1)
                    return clock_vals[i]

                meta = {
                    "tanda": "t_test",
                    "lista": ["/switch/CTRL.nro"],
                    "go_flag": True,
                    "defer_per_run": False,
                    "pre_sessions": {},
                }
                spec = tanda.NroSpec(
                    local_path=self.stub_path,
                    remote_name="CTRL.nro",
                    remote_path="/switch/CTRL.nro",
                    build_id="deadbeef",
                    sha256=hashlib.sha256(self.stub_bytes).hexdigest(),
                    size=len(self.stub_bytes),
                    is_control=True,
                )
                with (
                    mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
                    mock.patch.object(tanda, "_run_plugin_recover") as m_rec,
                    mock.patch.object(tanda.time, "monotonic", side_effect=fake_monotonic),
                    mock.patch.object(tanda.time, "sleep", return_value=None),
                ):
                    res = tanda.esperar(
                        meta=meta,
                        specs=[spec],
                        host="127.0.0.1",
                        port=5000,
                        timeout=5.0,
                        poll_interval_s=0.1,
                    )

                self.assertEqual(tanda.LAUNCH_ACK_TIMEOUT_S, 75.0)
                self.assertTrue(res["finished"])
                self.assertFalse(res.get("launcher_not_active", False))
                m_rec.assert_not_called()
                self.assertIn("/switch/tanda/go.flag", fake.deletes)

    def test_network_drop_on_read_retries_and_raises_lanzador_no_comprobado(self):
        other_menu = b"EXISTING_HBMENU_" * 10
        fake = FakeLauncherFTP({
            "/hbmenu.nro": other_menu,
            "/switch/tanda_launcher.nro": self.launcher_bytes,
            "/switch/hbmenu_real.nro": self.real_bytes,
            "/switch/tanda/auto.flag": b"tanda=t_test\n",
        })
        sw2 = self._mock_sw2(fake)
        connect_calls = 0

        @contextlib.contextmanager
        def _counting_connect(host, port, timeout):
            nonlocal connect_calls
            connect_calls += 1
            yield fake

        sw2.ftp_connect.side_effect = _counting_connect
        with (
            mock.patch.object(fake, "size", side_effect=OSError("corte de red al leer")),
            mock.patch.object(tanda, "LAUNCHER_NRO_SPECS", self.specs),
            mock.patch.object(
                tanda, "_resolve_launcher_ref_path", side_effect=lambda c: self.ref_map[c]
            ),
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
        ):
            with self.assertRaises(RuntimeError) as ctx:
                tanda.asegurar_lanzador(host="127.0.0.1", port=5000, timeout=5.0, tanda_name="t_test")

        self.assertIn("LANZADOR_NO_COMPROBADO", str(ctx.exception))
        self.assertEqual(connect_calls, 4)
        self.assertEqual(fake.renames, [])
        self.assertEqual(fake.uploads, [])
        self.assertEqual(fake.deletes, [])
        self.assertEqual(fake.files["/hbmenu.nro"], other_menu)

    def test_network_drop_on_upload_leaves_target_intact(self):
        other_menu = b"OTHER_MENU_BINARY_" * 15
        fake = FakeLauncherFTP({
            "/hbmenu.nro": other_menu,
            "/switch/tanda_launcher.nro": self.launcher_bytes,
            "/switch/hbmenu_real.nro": self.real_bytes,
            "/switch/tanda/auto.flag": b"tanda=t_test\n",
        })
        with (
            mock.patch.object(fake, "storbinary", side_effect=EOFError("corte al subir")),
            mock.patch.object(tanda, "LAUNCHER_NRO_SPECS", self.specs),
            mock.patch.object(
                tanda, "_resolve_launcher_ref_path", side_effect=lambda c: self.ref_map[c]
            ),
            mock.patch.object(tanda, "load_sw2_ftp", return_value=self._mock_sw2(fake)),
        ):
            with self.assertRaises(EOFError):
                tanda.asegurar_lanzador(host="127.0.0.1", port=5000, timeout=5.0, tanda_name="t_test")

        self.assertEqual(fake.files["/hbmenu.nro"], other_menu)
        self.assertEqual(fake.renames, [])
        self.assertEqual(fake.uploads, [])
        self.assertEqual(fake.deletes, [])

    def test_run_plugin_recover_catches_runtime_and_value_error(self):
        for exc in (RuntimeError("LANZADOR_NO_COMPROBADO"), ValueError("hash invalido")):
            with self.subTest(exc=type(exc).__name__):
                with mock.patch.object(tanda, "asegurar_lanzador", side_effect=exc):
                    buf = io.StringIO()
                    with contextlib.redirect_stderr(buf):
                        ok = tanda._run_plugin_recover("127.0.0.1", 5000, 5.0)
                    self.assertFalse(ok)
                    self.assertIn(str(exc), buf.getvalue())

    def test_lanzador_no_contesta_a_la_primera_reintenta_y_completa(self):
        fake = FakeLauncherFTP({
            "/switch/tanda/resumen.txt": b"",
            "/switch/tanda/estado.txt": b"",
            "/switch/tanda/go.flag": b"tanda=t_test\n",
        })
        sw2 = self._mock_sw2(fake)
        orig_connect = sw2.ftp_connect.side_effect
        connect_calls = 0

        @contextlib.contextmanager
        def _stepped_connect(host, port, timeout):
            nonlocal connect_calls
            connect_calls += 1
            # 1: poll inicial vacio; 2: re-lectura antes de REINTENTO 1/1;
            # 3: borrado de go.flag; 4: reenvio go.flag; >=5: LAUNCH + COMPLETED.
            if connect_calls >= 5:
                fake.files["/switch/tanda/estado.txt"] = b"STATUS=COMPLETED\n"
                fake.files["/switch/tanda/resumen.txt"] = (
                    b"LAUNCH [1/1] /switch/CTRL.nro\n"
                    b"DONE [1/1] /switch/CTRL.nro\nTANDA_COMPLETADA\n"
                )
            with orig_connect(host, port, timeout) as ftp:
                yield ftp

        sw2.ftp_connect.side_effect = _stepped_connect
        clock_vals = [0.0, 76.0, 76.0, 76.0, 77.0, 77.0]
        clock_idx = {"i": 0}

        def fake_monotonic():
            i = clock_idx["i"]
            clock_idx["i"] = min(i + 1, len(clock_vals) - 1)
            return clock_vals[i]

        meta = {
            "tanda": "t_test",
            "lista": ["/switch/CTRL.nro"],
            "go_flag": True,
            "defer_per_run": False,
            "pre_sessions": {},
        }
        spec = tanda.NroSpec(
            local_path=self.stub_path,
            remote_name="CTRL.nro",
            remote_path="/switch/CTRL.nro",
            build_id="deadbeef",
            sha256=hashlib.sha256(self.stub_bytes).hexdigest(),
            size=len(self.stub_bytes),
            is_control=True,
        )
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_run_plugin_recover", return_value=True) as m_rec,
            mock.patch.object(tanda.time, "monotonic", side_effect=fake_monotonic),
            mock.patch.object(tanda.time, "sleep", return_value=None),
            contextlib.redirect_stdout(out_buf),
            contextlib.redirect_stderr(err_buf),
        ):
            res = tanda.esperar(
                meta=meta,
                specs=[spec],
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=0.1,
            )

        self.assertTrue(res["finished"])
        self.assertFalse(res.get("launcher_not_active", False))
        m_rec.assert_called_once()
        self.assertIn("REINTENTO 1/1 (normal, la tanda sigue)", err_buf.getvalue())
        self.assertNotIn("LANZADOR_NO_ACTIVO", err_buf.getvalue())
        self.assertNotIn("/switch/tanda/go.flag", fake.files)
        self.assertIn("PASADA 1/1 COMPLETADA deadbeef", out_buf.getvalue())

    def test_go_flag_sobrante_se_borra_antes_de_pasada_y_falla_si_persiste(self):
        fake = FakeLauncherFTP({
            "/switch/tanda/go.flag": b"stale=1\n",
        })
        sw2 = self._mock_sw2(fake)
        events: list[str] = []

        orig_delete = fake.delete

        def tracked_delete(path):
            events.append(f"delete:{path}")
            return orig_delete(path)

        def fake_recover(**kw):
            self.assertNotIn("/switch/tanda/go.flag", fake.files)
            before_recover = kw.get("before_recover")
            if before_recover is not None:
                self.assertTrue(before_recover())
            events.append("recover")
            return True

        def fake_upload(tmp_dir, lines, tanda_name, host, port, timeout, send_go_flag, go_extra=""):
            events.append(f"upload:go={send_go_flag}")

        spec = tanda.NroSpec(
            local_path=self.stub_path,
            remote_name="CTRL.nro",
            remote_path="/switch/CTRL.nro",
            build_id="deadbeef",
            sha256=hashlib.sha256(self.stub_bytes).hexdigest(),
            size=len(self.stub_bytes),
            is_control=True,
        )
        meta = {
            "tanda": "t_test",
            "lista": ["/switch/CTRL.nro"],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        out_dir = Path(self.tmpdir.name) / "out_go"
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with (
            mock.patch.object(fake, "delete", side_effect=tracked_delete),
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_upload_tanda_run_files", side_effect=fake_upload),
            mock.patch.object(
                tanda,
                "esperar",
                return_value={
                    "finished": True,
                    "hung_builds": [],
                    "recovered_builds": [],
                    "recoveries": [],
                    "seen_sessions": {"deadbeef": ["run_001"]},
                    "progress": {"completed": 1, "finished": True, "run_lines": [], "estado": "STATUS=COMPLETED"},
                },
            ),
            contextlib.redirect_stdout(out_buf),
            contextlib.redirect_stderr(err_buf),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[spec],
                out_dir=out_dir,
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )

        self.assertTrue(res["finished"])
        self.assertEqual(
            events,
            ["delete:/switch/tanda/go.flag", "upload:go=True", "recover"],
        )
        self.assertIn("PASADA 1/1 COMPLETADA deadbeef run_001", out_buf.getvalue())
        self.assertIn("/switch/tanda/go.flag borrado", err_buf.getvalue())

        # Si no se puede borrar go.flag, debe parar con error claro antes de recover/upload.
        fake_stuck = FakeLauncherFTP({"/switch/tanda/go.flag": b"stuck=1\n"})
        sw2_stuck = self._mock_sw2(fake_stuck)
        with (
            mock.patch.object(fake_stuck, "delete", return_value="250 Ignored"),
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2_stuck),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_run_plugin_recover") as m_rec,
            mock.patch.object(tanda, "_upload_tanda_run_files") as m_up,
        ):
            with self.assertRaises(RuntimeError) as ctx:
                tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=[spec],
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    use_plugin_recover=True,
                    restore_save=False,
                )
        self.assertIn("No se pudo borrar /switch/tanda/go.flag", str(ctx.exception))
        m_rec.assert_not_called()
        m_up.assert_not_called()

    def test_tanda_interrumpida_borra_go_flag_en_finally(self):
        fake = FakeLauncherFTP({})
        sw2 = self._mock_sw2(fake)
        spec = tanda.NroSpec(
            local_path=self.stub_path,
            remote_name="CTRL.nro",
            remote_path="/switch/CTRL.nro",
            build_id="deadbeef",
            sha256=hashlib.sha256(self.stub_bytes).hexdigest(),
            size=len(self.stub_bytes),
            is_control=True,
        )
        meta = {
            "tanda": "t_test",
            "lista": ["/switch/CTRL.nro"],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        out_dir = Path(self.tmpdir.name) / "out_intr"

        def fake_upload(*_args, **_kwargs):
            fake.files["/switch/tanda/go.flag"] = b"tanda=t_test\n"

        def fake_recover(**kw):
            before_recover = kw.get("before_recover")
            if before_recover is not None:
                return bool(before_recover())
            return True

        err_buf = io.StringIO()
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_upload_tanda_run_files", side_effect=fake_upload),
            mock.patch.object(tanda, "esperar", side_effect=KeyboardInterrupt()),
            contextlib.redirect_stderr(err_buf),
        ):
            with self.assertRaises(KeyboardInterrupt):
                tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=[spec],
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    use_plugin_recover=True,
                    restore_save=False,
                )

        self.assertNotIn("/switch/tanda/go.flag", fake.files)
        self.assertIn("/switch/tanda/go.flag", fake.deletes)
        self.assertIn("borrado (fin/interrupcion de pasada)", err_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
