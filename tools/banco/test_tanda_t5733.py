"""Pruebas unitarias para T5733: evitar recover preventivo si app=1 ro=1 con ack rapido <=10s."""

import contextlib
import hashlib
import io
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import tanda


class _FakeFTP:
    def __init__(self, remote_files: dict[str, str]):
        self.remote_files = remote_files
        self.stor_calls: list[str] = []
        self.deletes: list[str] = []

    def delete(self, path: str):
        self.deletes.append(path)
        self.remote_files.pop(path, None)
        return "250 Deleted"

    def storbinary(self, cmd: str, fp):
        path = cmd.split(" ", 1)[1]
        data = fp.read()
        self.stor_calls.append(path)
        self.remote_files[path] = data.decode("utf-8", errors="replace")
        return "226 Transfer complete"

    def retrbinary(self, cmd: str, cb):
        path = cmd.split(" ", 1)[1]
        if path not in self.remote_files:
            raise tanda.ftplib.error_perm("550 Not found")
        cb(self.remote_files[path].encode("utf-8"))


def _make_spec(tmpdir: Path) -> tanda.NroSpec:
    nro_path = tmpdir / "CTRL.nro"
    data = b"NRO0" + b"\x00" * 64
    nro_path.write_bytes(data)
    return tanda.NroSpec(
        local_path=nro_path,
        remote_name="CTRL.nro",
        remote_path="/switch/CTRL.nro",
        build_id="da7b0000",
        sha256=hashlib.sha256(data).hexdigest(),
        size=len(data),
        is_control=True,
    )


class TestTandaT5733(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.tmp_path = Path(self.tmpdir.name)
        self.spec = _make_spec(self.tmp_path)

    def tearDown(self):
        self.tmpdir.cleanup()

    def _run_sim(self, *, ack_at_s: float | None, recover_ack_at_s: float | None = None):
        reloj = 0.0
        recover_times: list[float] = []
        remote_files: dict[str, str] = {}
        fake_ftp = _FakeFTP(remote_files)
        recovered_once = False
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{self.spec.build_id}"
        runs: dict[str, dict[str, int]] = {}

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos
            self.assertLess(reloj, 60.0, "No debe esperar 75s de LAUNCH_ACK_TIMEOUT_S")

        def listar(_ftp, ruta: str):
            if ruta == build_dir:
                return [{"name": sid, "directory": True} for sid in sorted(runs)]
            if ruta.startswith(build_dir + "/"):
                sid = ruta.rsplit("/", 1)[-1]
                return [{"name": k, "bytes": v, "directory": False} for k, v in runs.get(sid, {}).items()]
            return []

        def fake_run_sw2_ftp(args, *_a, **_kw):
            if args[0] == "put":
                local_path, remote_path = args[1], args[2]
                remote_files[remote_path] = Path(local_path).read_text(encoding="utf-8")
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def fake_fetch(_ftp, ruta: str) -> str:
            if ruta == tanda.REMOTE_RESUMEN:
                if not recovered_once and ack_at_s is not None and reloj >= ack_at_s:
                    if reloj >= ack_at_s + 5.0:
                        runs["run_001"] = {"fps.jsonl": 100}
                        return f"LAUNCH [1/1] {self.spec.remote_path}\nDONE [1/1] {self.spec.remote_path} last_rc=0x0\n"
                    return f"LAUNCH [1/1] {self.spec.remote_path}\n"
                if recovered_once and recover_ack_at_s is not None and reloj >= recover_ack_at_s:
                    if reloj >= recover_ack_at_s + 5.0:
                        runs["run_001"] = {"fps.jsonl": 100}
                        return f"LAUNCH [1/1] {self.spec.remote_path}\nDONE [1/1] {self.spec.remote_path} last_rc=0x0\n"
                    return f"LAUNCH [1/1] {self.spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                if not recovered_once and ack_at_s is not None and reloj >= ack_at_s:
                    if reloj >= ack_at_s + 5.0:
                        return "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                    return f"INDEX=0\nCURRENT={self.spec.remote_path}\nSTATUS=RUNNING\n"
                if recovered_once and recover_ack_at_s is not None and reloj >= recover_ack_at_s:
                    if reloj >= recover_ack_at_s + 5.0:
                        return "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                    return f"INDEX=0\nCURRENT={self.spec.remote_path}\nSTATUS=RUNNING\n"
            return remote_files.get(ruta, "")

        def fake_recover(**_kw):
            nonlocal recovered_once
            recover_times.append(reloj)
            recovered_once = True
            return True

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=listar,
        )
        meta = {
            "tanda": "t_t5733",
            "lista": [self.spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
            "savedata_backup": {"status": "skipped"},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "run_sw2_ftp", side_effect=fake_run_sw2_ftp),
            mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"active": False, "expired": False}),
            mock.patch.object(tanda, "_set_walk_flag"),
            mock.patch.object(tanda, "_ensure_go_flag_deleted"),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda.plugin_ctl, "_ensure_remote_dir"),
            mock.patch.object(
                tanda.plugin_ctl,
                "status",
                return_value="OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
            ),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[self.spec],
                out_dir=self.tmp_path / "out",
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )
        return res, recover_times, reloj

    def test_app1_ro1_healthy_launcher_acks_within_10s_without_recover(self):
        # T5835: _run_plugin_recover siempre se ejecuta antes de go.flag (t=0.0).
        res, recover_times, reloj = self._run_sim(ack_at_s=5.0, recover_ack_at_s=5.0)
        self.assertTrue(res["finished"])
        self.assertEqual(recover_times, [0.0])
        self.assertEqual(reloj, 10.0)

    def test_app1_ro1_unresponsive_launcher_recovers_at_10s_without_waiting_75s(self):
        # T5835: recover preventivo en t=0.0 + recover por estado vacio a los 10.0s.
        res, recover_times, reloj = self._run_sim(ack_at_s=None, recover_ack_at_s=15.0)
        self.assertTrue(res["finished"])
        self.assertEqual(recover_times, [0.0, 10.0])
        self.assertEqual(reloj, 20.0)


if __name__ == "__main__":
    unittest.main()
