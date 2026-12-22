"""Pruebas unitarias para T5819: pid repetido entre pasadas y estado.txt vacio a los 10s."""

import contextlib
import hashlib
import io
import json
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


class TestTandaT5819(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.tmp_path = Path(self.tmpdir.name)
        self.spec = _make_spec(self.tmp_path)

    def tearDown(self):
        self.tmpdir.cleanup()

    def _run_two_passes(self, *, status_sequence: list[str]):
        reloj = 0.0
        remote_files: dict[str, str] = {}
        fake_ftp = _FakeFTP(remote_files)
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{self.spec.build_id}"
        runs: dict[str, dict[str, int]] = {}
        status_idx = 0
        pass_seen = 0
        events: list[str] = []

        def next_status(*_a, **_kw) -> str:
            nonlocal status_idx
            val = status_sequence[min(status_idx, len(status_sequence) - 1)]
            status_idx += 1
            events.append(f"status:{val}")
            return val

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos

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

        def fake_recover(**_kw):
            events.append(f"recover@{reloj}")
            return True

        def fake_esperar(**kw):
            nonlocal pass_seen
            pass_seen += 1
            sid = f"run_{pass_seen:03d}"
            runs[sid] = {"fps.jsonl": 100}
            events.append(f"esperar_pass_{pass_seen}")
            return {
                "finished": True,
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
                "progress": {"completed": 1, "finished": True, "run_lines": [], "estado": "COMPLETED"},
                "seen_sessions": {self.spec.build_id: {sid}},
            }

        sw2 = SimpleNamespace(
            ftp_connect=lambda *_a, **_kw: contextlib.nullcontext(fake_ftp),
            directory_entries=listar,
        )
        out_dir = self.tmp_path / "out"
        meta = {
            "tanda": "t_t5819",
            "lista": [self.spec.remote_path, self.spec.remote_path],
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
            mock.patch.object(tanda.plugin_ctl, "status", side_effect=next_status),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "esperar", side_effect=fake_esperar),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.ejecutar_con_restore(
                meta=meta,
                specs=[self.spec],
                out_dir=out_dir,
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=5.0,
                use_plugin_recover=True,
                restore_save=False,
            )
        state = json.loads((out_dir / "tanda-estado.json").read_text(encoding="utf-8"))
        return res, meta, state, events

    def test_same_pid_as_previous_pass_forces_recover(self):
        # T5835: _run_plugin_recover siempre se ejecuta antes de cada go.flag,
        # sin depender de last_pass_end_pid.
        res, meta, state, events = self._run_two_passes(
            status_sequence=[
                "OK status app=1 pid=100 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=77 tid=0x010000000000100d ro=1 rc=0x00000000",
            ]
        )
        self.assertTrue(res["finished"])
        self.assertIsNone(state.get("last_pass_end_pid"))
        self.assertIsNone(meta.get("last_pass_end_pid"))
        rec_idxs = [i for i, e in enumerate(events) if e.startswith("recover@")]
        self.assertEqual(len(rec_idxs), 2)
        p1_idx = events.index("esperar_pass_1")
        p2_idx = events.index("esperar_pass_2")
        self.assertTrue(rec_idxs[0] < p1_idx < rec_idxs[1] < p2_idx)

    def test_different_pid_after_previous_pass_skips_recover(self):
        # T5835: incluso con pid distinto, _run_plugin_recover siempre se ejecuta
        # antes de cada go.flag y no se guarda last_pass_end_pid.
        res, meta, state, events = self._run_two_passes(
            status_sequence=[
                "OK status app=1 pid=100 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=42 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=99 tid=0x010000000000100d ro=1 rc=0x00000000",
                "OK status app=1 pid=101 tid=0x010000000000100d ro=1 rc=0x00000000",
            ]
        )
        self.assertTrue(res["finished"])
        self.assertIsNone(state.get("last_pass_end_pid"))
        self.assertIsNone(meta.get("last_pass_end_pid"))
        rec_idxs = [i for i, e in enumerate(events) if e.startswith("recover@")]
        self.assertEqual(len(rec_idxs), 2)
        p1_idx = events.index("esperar_pass_1")
        p2_idx = events.index("esperar_pass_2")
        self.assertTrue(rec_idxs[0] < p1_idx < rec_idxs[1] < p2_idx)

    def test_empty_estado_at_10s_triggers_immediate_recover_even_with_75s_ack_timeout(self):
        reloj = 0.0
        recover_times: list[float] = []
        recovered_once = False
        remote_files: dict[str, str] = {}
        fake_ftp = _FakeFTP(remote_files)
        build_dir = f"{tanda.REMOTE_RUNS_ROOT}/{self.spec.build_id}"
        runs: dict[str, dict[str, int]] = {}

        def dormir(segundos: float):
            nonlocal reloj
            reloj += segundos
            self.assertLess(reloj, 60.0, "No debe esperar 75s cuando estado.txt sigue vacio")

        def listar(_ftp, ruta: str):
            if ruta == build_dir:
                return [{"name": sid, "directory": True} for sid in sorted(runs)]
            if ruta.startswith(build_dir + "/"):
                sid = ruta.rsplit("/", 1)[-1]
                return [{"name": k, "bytes": v, "directory": False} for k, v in runs.get(sid, {}).items()]
            return []

        def fake_fetch(_ftp, ruta: str) -> str:
            if not recovered_once:
                return ""
            if ruta == tanda.REMOTE_RESUMEN:
                if reloj >= 15.0:
                    runs["run_001"] = {"fps.jsonl": 100}
                    return f"LAUNCH [1/1] {self.spec.remote_path}\nDONE [1/1] {self.spec.remote_path} last_rc=0x0\n"
                return f"LAUNCH [1/1] {self.spec.remote_path}\n"
            if ruta == tanda.REMOTE_ESTADO:
                if reloj >= 15.0:
                    return "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                return f"INDEX=0\nCURRENT={self.spec.remote_path}\nSTATUS=RUNNING\n"
            return ""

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
            "tanda": "t_t5819_estado",
            "lista": [self.spec.remote_path],
            "go_flag": True,
            "defer_per_run": True,
            "pre_sessions": {},
        }
        with (
            mock.patch.object(tanda, "load_sw2_ftp", return_value=sw2),
            mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
            mock.patch.object(tanda.plugin_ctl, "_ensure_remote_dir"),
            mock.patch.object(tanda, "_run_plugin_recover", side_effect=fake_recover),
            mock.patch.object(tanda, "_fetch_remote_text", side_effect=fake_fetch),
            mock.patch.object(tanda.time, "monotonic", side_effect=lambda: reloj),
            mock.patch.object(tanda.time, "sleep", side_effect=dormir),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            res = tanda.esperar(
                meta=meta,
                specs=[self.spec],
                host="127.0.0.1",
                port=5000,
                timeout=5.0,
                poll_interval_s=5.0,
                use_plugin_recover=True,
                launch_ack_timeout_s=tanda.LAUNCH_ACK_TIMEOUT_S,
            )
        self.assertTrue(res["finished"])
        self.assertEqual(recover_times, [10.0])
        self.assertEqual(reloj, 15.0)


if __name__ == "__main__":
    unittest.main()
