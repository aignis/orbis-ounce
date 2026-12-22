import json
import sys
import tempfile
import unittest
from pathlib import Path

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import tanda


def _write_fps_jsonl(run_dir: Path, records: list[dict]) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    lines = [json.dumps(r) for r in records]
    (run_dir / "fps.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")


class TestTandaResumen(unittest.TestCase):
    def test_window_60_to_110_weighted_by_frames(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            run_dir = Path(tmp) / "r1"
            # Primer timestamp en t_s=10.0 -> ventana [70.0, 120.0]
            # En ventana: (10*20.0 + 30*40.0) / (10+30) = 1400 / 40 = 35.0
            # (media simple seria 30.0)
            _write_fps_jsonl(
                run_dir,
                [
                    {"t_s": 10.0, "frames": 15, "ms_pub": 50.0},
                    {"t_s": 20.0, "frames": 20, "ms_pub": 50.0},
                    {"t_s": 70.0, "frames": 10, "ms_pub": 20.0},
                    {"t_s": 120.0, "frames": 30, "ms_pub": 40.0},
                    {"t_s": 130.0, "frames": 50, "ms_pub": 100.0},
                ],
            )
            ms_pub = tanda.compute_fps_window_ms_pub(run_dir / "fps.jsonl")
            self.assertEqual(ms_pub, 35.0)

    def test_summarize_writes_resultado_txt_and_json_and_excludes_unexpected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            meta = {
                "nros": [
                    {"name": "C", "build_id": "bid_c", "is_control": True, "remote": "/switch/c.nro"},
                    {"name": "P", "build_id": "bid_p", "is_control": False, "remote": "/switch/p.nro"},
                ],
                "run_sessions": [
                    {"run_index": 1, "remote": "/switch/c.nro", "sessions": ["run1"]},
                    {"run_index": 2, "remote": "/switch/c.nro", "sessions": ["run2"]},
                    {"run_index": 3, "remote": "/switch/p.nro", "sessions": ["run1"]},
                    {"run_index": 4, "remote": "/switch/p.nro", "sessions": ["run2"]},
                ],
                "unexpected_runs": [
                    {
                        "build_id": "bid_c",
                        "run": "extra_remote_run",
                        "hora": "2026-12-17 14:10:00",
                        "remote": "/me1/runs/bid_c/extra_remote_run",
                    }
                ],
            }
            _write_fps_jsonl(
                base / "bid_c" / "run1",
                [
                    {"t_s": 0.0, "frames": 25, "ms_pub": 40.0},
                    {"t_s": 60.0, "frames": 25, "ms_pub": 40.0},
                    {"t_s": 110.0, "frames": 25, "ms_pub": 40.0},
                ],
            )
            _write_fps_jsonl(
                base / "bid_c" / "run2",
                [
                    {"t_s": 5.0, "frames": 24, "ms_pub": 42.0},
                    {"t_s": 65.0, "frames": 24, "ms_pub": 42.0},
                    {"t_s": 115.0, "frames": 24, "ms_pub": 42.0},
                ],
            )
            # Run extra en local no lanzado por esta tanda: debe quedar fuera de la media
            _write_fps_jsonl(
                base / "bid_c" / "extra_local_run",
                [
                    {"t_s": 0.0, "frames": 10, "ms_pub": 99.0},
                    {"t_s": 60.0, "frames": 10, "ms_pub": 99.0},
                ],
            )
            _write_fps_jsonl(
                base / "bid_p" / "run1",
                [
                    {"t_s": 0.0, "frames": 33, "ms_pub": 30.0},
                    {"t_s": 60.0, "frames": 33, "ms_pub": 30.0},
                    {"t_s": 110.0, "frames": 33, "ms_pub": 30.0},
                ],
            )
            (base / "bid_p" / "run2").mkdir(parents=True, exist_ok=True)

            info, txt_path, json_path = tanda.summarize_tanda_results(base, meta=meta)
            self.assertEqual(txt_path.name, "resultado.txt")
            self.assertEqual(json_path.name, "resultado.json")
            self.assertTrue(txt_path.is_file())
            self.assertTrue(json_path.is_file())
            self.assertFalse((base / "resumen.txt").exists())

            text = txt_path.read_text(encoding="utf-8")
            self.assertIn("P #2 (run2): SIN_FPS", text)
            self.assertIn("extra_remote_run (hora=2026-12-17 14:10:00)", text)
            self.assertIn("extra_local_run", text)

            json_data = json.loads(json_path.read_text(encoding="utf-8"))
            by_var = {v["variant"]: v for v in json_data["variants"]}
            self.assertAlmostEqual(by_var["C"]["mean_ms_pub"], 41.0, places=3)
            self.assertEqual(by_var["C"]["total_passes"], 2)
            self.assertAlmostEqual(by_var["P"]["mean_ms_pub"], 30.0, places=3)
            self.assertEqual(by_var["P"]["valid_passes"], 1)
            self.assertEqual(by_var["P"]["total_passes"], 2)
            self.assertAlmostEqual(by_var["P"]["diff_vs_control_ms"], -11.0, places=3)
            self.assertEqual(len(json_data["unexpected_runs"]), 2)

    def test_simulated_console_ccpp_recovers_missing_pass_no_kill_while_writing_and_writes_tanda_log(self) -> None:
        import contextlib
        import re
        from unittest import mock

        class _FakeFtp:
            def __init__(self, sim):
                self.sim = sim

            def retrbinary(self, cmd: str, callback) -> None:
                remote_path = cmd.split(" ", 1)[1]
                callback(self.sim.download_to_bytes(remote_path))

        class _FakeSw2:
            def __init__(self, sim):
                self.sim = sim

            @contextlib.contextmanager
            def ftp_connect(self, _host, _port, _timeout):
                yield _FakeFtp(self.sim)

            def directory_entries(self, _ftp, remote_dir: str):
                return self.sim.directory_entries(remote_dir)

            def download_to_bytes(self, _ftp, remote_path: str) -> bytes:
                return self.sim.download_to_bytes(remote_path)

        class _ConsoleSim:
            def __init__(self):
                # Secuencia real en consola: C, C(desfase), P, P, C
                self.launch_script = [
                    ("bid_c", "run1", "/switch/c.nro"),
                    ("bid_c", "run2", "/switch/c.nro"),
                    ("bid_p", "run1", "/switch/p.nro"),
                    ("bid_p", "run2", "/switch/p.nro"),
                    ("bid_c", "run3", "/switch/c.nro"),
                ]
                self.launch_idx = -1
                self.runs: dict[str, dict[str, dict[str, int]]] = {"bid_c": {}, "bid_p": {}}
                self.resumen = ""
                self.estado = ""
                self.app_running = 0
                self.poll_step = 0
                self.active_bid: str | None = None
                self.active_sess: str | None = None
                self.active_remote: str | None = None
                self.go_flag_pending = False
                self.kill_calls: list[str] = []
                self.recover_calls: list[str] = []

            def on_go_flag(self):
                self.launch_idx += 1
                bid, sess, remote = self.launch_script[self.launch_idx]
                self.active_bid = bid
                self.active_sess = sess
                self.active_remote = remote
                self.app_running = 1
                self.poll_step = 0
                self.runs[bid][sess] = {"fps.jsonl": 100}
                self.resumen = f"INICIO total=1 self=/switch/tanda_launcher.nro\nLAUNCH [1/1] {remote}\n"
                self.estado = f"INDEX=0\nCURRENT={remote}\nSTATUS=RUNNING\n"

            def _advance(self):
                if self.active_bid is None or self.active_sess is None:
                    return
                self.poll_step += 1
                if self.poll_step == 1:
                    self.runs[self.active_bid][self.active_sess]["fps.jsonl"] += 250
                elif self.poll_step >= 2:
                    self.runs[self.active_bid][self.active_sess]["fps.jsonl"] += 250
                    self.resumen += f"DONE [1/1] {self.active_remote} last_rc=0x0\nTANDA_COMPLETADA total=1\n"
                    self.estado = "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                    self.app_running = 0
                    self.active_bid = None
                    self.active_sess = None

            def directory_entries(self, remote_dir: str):
                if remote_dir == tanda.REMOTE_RUNS_ROOT:
                    return [{"name": b, "directory": True, "bytes": 0} for b in self.runs]
                for bid, sess_map in self.runs.items():
                    if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/{bid}":
                        return [
                            {"name": s, "directory": True, "bytes": 0, "mtime": f"2026121715000{i}"}
                            for i, s in enumerate(sess_map)
                        ]
                    for sess, files in sess_map.items():
                        if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/{bid}/{sess}":
                            return [
                                {"name": fname, "directory": False, "bytes": sz}
                                for fname, sz in files.items()
                            ]
                return []

            def download_to_bytes(self, remote_path: str) -> bytes:
                if remote_path == tanda.REMOTE_RESUMEN:
                    self._advance()
                    return self.resumen.encode("utf-8")
                if remote_path == tanda.REMOTE_ESTADO:
                    return self.estado.encode("utf-8")
                return b""

        sim = _ConsoleSim()
        fake_sw2 = _FakeSw2(sim)

        def _fake_run_sw2_ftp(cli_args, _host, _port, _timeout):
            if len(cli_args) >= 3 and cli_args[0] == "put":
                remote = cli_args[2]
                if remote == tanda.REMOTE_RESUMEN:
                    sim.resumen = ""
                elif remote == tanda.REMOTE_ESTADO:
                    sim.estado = ""
                elif remote == tanda.REMOTE_GO_FLAG:
                    # T5884: go.flag se sube antes de recover-launcher; el lanzador lo lee al arrancar.
                    sim.go_flag_pending = True
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def _fake_status(*_args, **_kwargs):
            return f"OK status app={sim.app_running} pid=123 tid=0x100 ro=1 rc=0x0"

        def _fake_kill(*_args, **_kwargs):
            sim.kill_calls.append("kill")
            sim.app_running = 0
            return "OK"

        def _fake_recover(*_args, **_kwargs):
            sim.recover_calls.append("recover")
            sim.app_running = 1
            if sim.go_flag_pending:
                sim.go_flag_pending = False
                sim.on_go_flag()
            return "OK"

        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "p433_sim"
            specs = [
                tanda.NroSpec(
                    local_path=Path(tmp) / "c.nro",
                    remote_name="c.nro",
                    remote_path="/switch/c.nro",
                    build_id="bid_c",
                    sha256="aa",
                    size=10,
                    is_control=True,
                ),
                tanda.NroSpec(
                    local_path=Path(tmp) / "p.nro",
                    remote_name="p.nro",
                    remote_path="/switch/p.nro",
                    build_id="bid_p",
                    sha256="bb",
                    size=10,
                    is_control=False,
                ),
            ]
            meta = {
                "tanda": "p433_sim",
                "lista": ["/switch/c.nro", "/switch/p.nro", "/switch/p.nro", "/switch/c.nro"],
                "pre_sessions": {"bid_c": [], "bid_p": []},
                "defer_per_run": True,
                "go_flag": True,
                "savedata_backup": {"status": "skipped"},
            }
            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=fake_sw2),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=_fake_run_sw2_ftp),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda, "asegurar_lanzador"),
                mock.patch.object(tanda.plugin_ctl, "status", side_effect=_fake_status),
                mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=_fake_kill),
                mock.patch.object(tanda.plugin_ctl, "recover_launcher", side_effect=_fake_recover),
                mock.patch.object(tanda.time, "sleep"),
            ):
                res = tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=specs,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    poll_interval_s=0.0,
                    use_plugin_recover=True,
                    restore_save=False,
                )
                # Comprobar punto b): si hay un run escribiendo, _run_plugin_recover nunca llama kill_app/recover_launcher
                sim.runs["bid_p"]["run_writing"] = {"fps.jsonl": 10}
                sim.app_running = 1

                def _grow_on_second_snap(_ftp, remote_dir: str):
                    entries = sim.directory_entries(remote_dir)
                    if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/bid_p/run_writing":
                        sim.runs["bid_p"]["run_writing"]["fps.jsonl"] += 50
                    return entries

                with mock.patch.object(fake_sw2, "directory_entries", side_effect=_grow_on_second_snap):
                    rec_ok = tanda._run_plugin_recover(
                        host="127.0.0.1",
                        port=5000,
                        timeout=5.0,
                        build_ids=["bid_c", "bid_p"],
                        writing_probe_s=0.0,
                    )
                self.assertFalse(rec_ok)

            self.assertTrue(res["finished"])
            self.assertEqual(
                [(r["remote"], r["sessions"]) for r in res["run_sessions"]],
                [
                    ("/switch/c.nro", ["run1"]),
                    ("/switch/p.nro", ["run1"]),
                    ("/switch/p.nro", ["run2"]),
                    ("/switch/c.nro", ["run3"]),
                ],
            )
            self.assertEqual(len(meta["unexpected_runs"]), 1)
            self.assertEqual(meta["unexpected_runs"][0]["build_id"], "bid_c")
            self.assertEqual(meta["unexpected_runs"][0]["run"], "run2")
            self.assertEqual(sim.kill_calls, [])
            self.assertEqual(len(sim.recover_calls), 5)

            log_path = out_dir / "tanda.log"
            self.assertTrue(log_path.is_file())
            log_lines = [ln for ln in log_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
            self.assertTrue(all(re.match(r"^\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\] ", ln) for ln in log_lines))
            log_text = "\n".join(log_lines)
            self.assertIn("AVISO DESFASE", log_text)
            self.assertIn("PASADA 4/4 COMPLETADA bid_c run3", log_text)

    def test_use_plugin_recover_uploads_lista_before_recover_and_go_flag_after(self):
        from unittest import mock

        events: list[str] = []
        remote_files: dict[str, str] = {
            tanda.REMOTE_LISTA: "/switch/OLD-STALE.nro\n",
            tanda.REMOTE_ESTADO: "INDEX=0\nCURRENT=/switch/OLD-STALE.nro\nSTATUS=RUNNING\n",
            tanda.REMOTE_RESUMEN: "LAUNCH [1/1] /switch/OLD-STALE.nro\n",
        }
        runs: dict[str, dict[str, dict[str, int]]] = {"bid_p": {}, "bid_c": {}}
        counters = {"bid_p": 0, "bid_c": 0}
        by_remote = {"/switch/p.nro": "bid_p", "/switch/c.nro": "bid_c"}

        class _FakeFtp:
            def retrbinary(self, cmd: str, callback):
                remote_path = cmd.split(" ", 1)[1].strip()
                callback(remote_files.get(remote_path, "").encode("utf-8"))

        class _FakeSw2:
            def ftp_connect(self, _host, _port, _timeout):
                class _Ctx:
                    def __enter__(self_inner):
                        return _FakeFtp()
                    def __exit__(self_inner, *_a):
                        return False
                return _Ctx()

            def download_bytes(self, _ftp, remote_path: str) -> bytes:
                return remote_files.get(remote_path, "").encode("utf-8")

            def list_dirs(self, _ftp, remote_dir: str) -> list[str]:
                if remote_dir == tanda.REMOTE_RUNS_ROOT:
                    return ["bid_p", "bid_c"]
                for bid, bmap in runs.items():
                    if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/{bid}":
                        return sorted(bmap.keys())
                return []

            def list_entries(self, ftp, remote_dir: str) -> list[str]:
                return self.list_dirs(ftp, remote_dir)

            def directory_entries(self, _ftp, remote_dir: str):
                if remote_dir == tanda.REMOTE_RUNS_ROOT:
                    return [{"name": b, "directory": True, "bytes": 0} for b in runs]
                for bid, bmap in runs.items():
                    if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/{bid}":
                        return [
                            {"name": s, "directory": True, "bytes": 0, "mtime": f"2026121716000{i}"}
                            for i, s in enumerate(sorted(bmap.keys()))
                        ]
                    prefix = f"{tanda.REMOTE_RUNS_ROOT}/{bid}/"
                    if remote_dir.startswith(prefix):
                        sid = remote_dir[len(prefix):]
                        return [
                            {"name": fname, "directory": False, "bytes": sz}
                            for fname, sz in bmap.get(sid, {}).items()
                        ]
                return []

        def _fake_run_sw2_ftp(args, *_a, **_kw):
            if args[0] == "put":
                local_path, remote_path = args[1], args[2]
                events.append(f"put:{remote_path}")
                remote_files[remote_path] = Path(local_path).read_text(encoding="utf-8")
                if remote_path == tanda.REMOTE_GO_FLAG:
                    nro = remote_files.get(tanda.REMOTE_LISTA, "").strip().splitlines()[0]
                    bid = by_remote.get(nro, "bid_stale")
                    counters[bid] = counters.get(bid, 0) + 1
                    sid = f"run{counters[bid]}"
                    runs.setdefault(bid, {})[sid] = {"fps.jsonl": 100, "t8-telemetry.log": 20}
                    remote_files[tanda.REMOTE_ESTADO] = "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                    remote_files[tanda.REMOTE_RESUMEN] = f"LAUNCH [1/1] {nro}\nDONE [1/1] {nro} last_rc=0x0\n"
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def _fake_recover(*_a, **_kw):
            before = _kw.get("before_recover")
            if before is not None and not before():
                return False
            nro_seen = remote_files.get(tanda.REMOTE_LISTA, "").strip().splitlines()[0]
            events.append(f"recover:{nro_seen}")
            return True

        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "p436_sim"
            specs = [
                tanda.NroSpec(
                    local_path=Path(tmp) / "p.nro",
                    remote_name="p.nro",
                    remote_path="/switch/p.nro",
                    build_id="bid_p",
                    sha256="bb",
                    size=10,
                    is_control=False,
                ),
                tanda.NroSpec(
                    local_path=Path(tmp) / "c.nro",
                    remote_name="c.nro",
                    remote_path="/switch/c.nro",
                    build_id="bid_c",
                    sha256="aa",
                    size=10,
                    is_control=True,
                ),
            ]
            meta = {
                "tanda": "p436_sim",
                "lista": ["/switch/p.nro", "/switch/c.nro", "/switch/c.nro", "/switch/p.nro"],
                "pre_sessions": {"bid_p": [], "bid_c": []},
                "defer_per_run": True,
                "go_flag": True,
                "savedata_backup": {"status": "skipped"},
            }
            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2()),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=_fake_run_sw2_ftp),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(
                    tanda.plugin_ctl,
                    "status",
                    return_value="OK status app=0 pid=0 tid=0x0 ro=0 rc=0x0",
                ),
                mock.patch.object(tanda, "_run_plugin_recover", side_effect=_fake_recover),
                mock.patch.object(tanda.time, "sleep"),
            ):
                res = tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=specs,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    poll_interval_s=0.0,
                    use_plugin_recover=True,
                    restore_save=False,
                )

        self.assertTrue(res["finished"])
        self.assertEqual(meta["unexpected_runs"], [])
        self.assertEqual(
            [(r["remote"], r["sessions"]) for r in res["run_sessions"]],
            [
                ("/switch/p.nro", ["run1"]),
                ("/switch/c.nro", ["run1"]),
                ("/switch/c.nro", ["run2"]),
                ("/switch/p.nro", ["run2"]),
            ],
        )
        self.assertEqual(
            events,
            [
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover:/switch/p.nro",
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover:/switch/c.nro",
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover:/switch/c.nro",
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover:/switch/p.nro",
            ],
        )

    def test_use_plugin_recover_skips_recover_when_launcher_active(self):
        from unittest import mock

        statuses = iter([
            "OK status app=1 pid=42 tid=0x100 ro=1 rc=0x0",
            "OK status app=1 pid=42 tid=0x100 ro=0 rc=0x0",
        ])
        events: list[str] = []
        remote_files: dict[str, str] = {}
        runs: dict[str, dict[str, dict[str, int]]] = {"bid_c": {}}
        counters = {"bid_c": 0}

        class _FakeFtp:
            def retrbinary(self, cmd: str, callback):
                remote_path = cmd.split(" ", 1)[1].strip()
                callback(remote_files.get(remote_path, "").encode("utf-8"))

        class _FakeSw2:
            def ftp_connect(self, _host, _port, _timeout):
                class _Ctx:
                    def __enter__(self_inner):
                        return _FakeFtp()
                    def __exit__(self_inner, *_a):
                        return False
                return _Ctx()

            def download_bytes(self, _ftp, remote_path: str) -> bytes:
                return remote_files.get(remote_path, "").encode("utf-8")

            def list_dirs(self, _ftp, remote_dir: str) -> list[str]:
                if remote_dir == tanda.REMOTE_RUNS_ROOT:
                    return ["bid_c"]
                if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/bid_c":
                    return sorted(runs["bid_c"].keys())
                return []

            def list_entries(self, ftp, remote_dir: str) -> list[str]:
                return self.list_dirs(ftp, remote_dir)

            def directory_entries(self, _ftp, remote_dir: str):
                if remote_dir == tanda.REMOTE_RUNS_ROOT:
                    return [{"name": "bid_c", "directory": True, "bytes": 0}]
                if remote_dir == f"{tanda.REMOTE_RUNS_ROOT}/bid_c":
                    return [
                        {"name": s, "directory": True, "bytes": 0, "mtime": f"2026121716000{i}"}
                        for i, s in enumerate(sorted(runs["bid_c"].keys()))
                    ]
                prefix = f"{tanda.REMOTE_RUNS_ROOT}/bid_c/"
                if remote_dir.startswith(prefix):
                    sid = remote_dir[len(prefix):]
                    return [
                        {"name": fname, "directory": False, "bytes": sz}
                        for fname, sz in runs["bid_c"].get(sid, {}).items()
                    ]
                return []

        def _fake_run_sw2_ftp(args, *_a, **_kw):
            if args[0] == "put":
                local_path, remote_path = args[1], args[2]
                events.append(f"put:{remote_path}")
                remote_files[remote_path] = Path(local_path).read_text(encoding="utf-8")
                if remote_path == tanda.REMOTE_GO_FLAG:
                    counters["bid_c"] += 1
                    sid = f"run{counters['bid_c']}"
                    runs["bid_c"][sid] = {"fps.jsonl": 100, "t8-telemetry.log": 20}
                    remote_files[tanda.REMOTE_ESTADO] = "INDEX=1\nCURRENT=\nSTATUS=COMPLETED\n"
                    remote_files[tanda.REMOTE_RESUMEN] = "LAUNCH [1/1] /switch/c.nro\nDONE [1/1] /switch/c.nro last_rc=0x0\n"
            return mock.MagicMock(returncode=0, stdout="", stderr="")

        def _fake_recover(*_a, **_kw):
            before = _kw.get("before_recover")
            if before is not None and not before():
                return False
            events.append("recover")
            return True

        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "t5650_sim"
            specs = [
                tanda.NroSpec(
                    local_path=Path(tmp) / "c.nro",
                    remote_name="c.nro",
                    remote_path="/switch/c.nro",
                    build_id="bid_c",
                    sha256="aa",
                    size=10,
                    is_control=True,
                ),
            ]
            meta = {
                "tanda": "t5650_sim",
                "lista": ["/switch/c.nro", "/switch/c.nro"],
                "pre_sessions": {"bid_c": []},
                "defer_per_run": True,
                "go_flag": True,
                "savedata_backup": {"status": "skipped"},
            }
            with (
                mock.patch.object(tanda, "load_sw2_ftp", return_value=_FakeSw2()),
                mock.patch.object(tanda, "run_sw2_ftp", side_effect=_fake_run_sw2_ftp),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda.plugin_ctl, "status", side_effect=lambda **_kw: next(statuses)),
                mock.patch.object(tanda.plugin_ctl, "kill_app", side_effect=AssertionError("no kill_app")) as mock_kill,
                mock.patch.object(tanda, "_run_plugin_recover", side_effect=_fake_recover),
                mock.patch.object(tanda.time, "sleep"),
            ):
                res = tanda.ejecutar_con_restore(
                    meta=meta,
                    specs=specs,
                    out_dir=out_dir,
                    host="127.0.0.1",
                    port=5000,
                    timeout=5.0,
                    poll_interval_s=0.0,
                    use_plugin_recover=True,
                    restore_save=False,
                )
            mock_kill.assert_not_called()

        self.assertTrue(res["finished"])
        # T5887: lista/estado/resumen/go.flag se suben desde before_recover (tras app=0) y antes de recover-launcher.
        self.assertEqual(
            events,
            [
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover",
                f"put:{tanda.REMOTE_LISTA}",
                f"put:{tanda.REMOTE_ESTADO}",
                f"put:{tanda.REMOTE_RESUMEN}",
                f"put:{tanda.REMOTE_GO_FLAG}",
                "recover",
            ],
        )


if __name__ == "__main__":
    unittest.main()
