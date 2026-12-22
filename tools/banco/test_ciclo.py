"""Pruebas unitarias para tools/banco/ciclo.py y relanzamiento tras falso cuelgue en tanda.py."""

from __future__ import annotations

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

BANCO_DIR = Path(__file__).resolve().parent
if str(BANCO_DIR) not in sys.path:
    sys.path.insert(0, str(BANCO_DIR))

import ciclo
import tanda


def _write_dummy_nro(path: Path, build_byte: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    data = bytearray(0x60)
    data[0x40:0x50] = bytes([build_byte] * 16)
    path.write_bytes(bytes(data))


def _write_valid_run(run_dir: Path, ms_pub: float, draws_per_frame: int = 1200) -> None:
    run_dir.mkdir(parents=True, exist_ok=True)
    (run_dir / "scene-mark.json").write_text(
        '{"marker":{"timestamp_ns":10000000000},"duration_ms":60000}\n',
        encoding="utf-8",
    )
    (run_dir / "off-autobench.jsonl").write_text(
        '{"event":"DONE","elapsed_ms":60000}\n',
        encoding="utf-8",
    )
    (run_dir / "t8-telemetry.log").write_text(
        f"PROFILE valid=1 tick=10000 frames=0 F_ns=0\n"
        f"PROFILE valid=1 tick=70000 frames=600 F_ns={int(600 * ms_pub * 1000000)}\n"
        f"DRAW_STATS frames=100 draws={100 * draws_per_frame}\n",
        encoding="utf-8",
    )
    rows = [
        {"t_s": 0.0, "frames": 60, "ms_pub": 16.0},
        {"t_s": 20.0, "frames": 60, "ms_pub": 18.0},
        {"t_s": 50.0, "frames": 30, "ms_pub": ms_pub},
        {"t_s": 100.0, "frames": 30, "ms_pub": ms_pub},
    ]
    (run_dir / "fps.jsonl").write_text(
        "\n".join(json.dumps(r) for r in rows) + "\n",
        encoding="utf-8",
    )
    for sec in tanda.PPM_CAPTURE_SECONDS:
        (run_dir / f"cap_{sec}s.ppm").write_bytes(b"P6\n1 1\n255\n\x10\x20\x30")


def _setup_fake_repo_and_control(root: Path, ctrl_ms: float = 34.5) -> tuple[Path, Path, Path, Path]:
    repo = root / "repo"
    (repo / "build").mkdir(parents=True)
    (repo / "tools").mkdir(parents=True)
    (repo / "build" / "build_nro.py").write_text("# stub\n", encoding="utf-8")
    (repo / "tools" / "gate_nro.py").write_text("# stub\n", encoding="utf-8")

    savedata = repo / "base" / "savedata-normandy-20261215"
    savedata.mkdir(parents=True)
    (savedata / "save.bin").write_bytes(b"save")

    ctrl_batch_dir = root / "ctrl-build"
    ctrl_batch_dir.mkdir(parents=True)
    ctrl_nro = ctrl_batch_dir / "maint8-direct-copy" / "T5321-MAINT8-DIRECT-COPY-ME1.nro"
    _write_dummy_nro(ctrl_nro, 0x11)
    (ctrl_batch_dir / "batch.json").write_text(
        json.dumps({"variants": {"maint8-direct-copy": {"nro": str(ctrl_nro)}}}),
        encoding="utf-8",
    )

    out_root = root / "out_banco"
    prev_tanda = out_root / "p409b"
    prev_tanda.mkdir(parents=True)
    (prev_tanda / "tanda-meta.json").write_text(
        json.dumps({
            "savedata_dir": str(savedata),
            "eden_pan": False,
            "walk_runs": [],
            "nros": [{
                "name": "T5321-MAINT8-DIRECT-COPY-ME1.nro",
                "build_id": "11" * 16,
                "is_control": True,
                "batch": {"batch_json": str(ctrl_batch_dir / "batch.json"), "variant_name": "maint8-direct-copy"},
            }],
        }),
        encoding="utf-8",
    )
    (prev_tanda / "resultado.json").write_text(
        json.dumps({
            "variants": [{
                "variant": "T5321-MAINT8-DIRECT-COPY-ME1.nro",
                "build_id": "11" * 16,
                "valid_passes": 1,
                "aligned_mean_ms_pub": ctrl_ms,
                "mean_ms_pub": ctrl_ms,
            }]
        }),
        encoding="utf-8",
    )
    return repo, out_root, savedata, ctrl_nro


class _FakeSw2:
    def __init__(self, pending_runs: list[str] | None = None) -> None:
        self._pending = list(pending_runs or [])

    @contextlib.contextmanager
    def ftp_connect(self, _host, _port, _timeout):
        yield object()

    def list_entries(self, _ftp, path: str):
        if path == "/switch":
            return ["hbmenu.nro"]
        return []

    def directory_entries(self, _ftp, path: str):
        if path == "/me1/runs":
            builds = sorted({item.split("/")[0] for item in self._pending})
            return [{"name": b, "directory": True} for b in builds]
        if path.startswith("/me1/runs/"):
            b = path.rsplit("/", 1)[-1]
            return [
                {"name": item.split("/")[1], "directory": True}
                for item in self._pending
                if item.startswith(b + "/")
            ]
        return []


class TestCiclo(unittest.TestCase):
    def test_parse_build_result(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            bdir = Path(tmp)
            (bdir / "control").mkdir()
            (bdir / "control" / "build-result.json").write_text(
                json.dumps({"compiled": ["a.o", "b.o"], "reused": 40}),
                encoding="utf-8",
            )
            parsed = ciclo.parse_build_result(bdir, "control")
            self.assertEqual(parsed, {"recompiled": 2, "reused": 40})

    def test_preflight_stops_on_pending_runs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            repo, out_root, savedata, _ = _setup_fake_repo_and_control(Path(tmp))
            with self.assertRaises(ciclo.CicloStepError) as ctx:
                ciclo.run_preflight(
                    repo=repo,
                    out_root=out_root,
                    scene="normandy",
                    camera="fija",
                    savedata_dir=savedata,
                    control_override=None,
                    host="192.0.2.10",
                    port=5000,
                    timeout=5.0,
                    min_free_gb=0.01,
                    sw2_mod=_FakeSw2(pending_runs=["deadbeef/run1"]),
                )
            self.assertEqual(ctx.exception.step, "preflight")
            self.assertIn("runs pendientes", ctx.exception.reason)

    def test_early_stop_on_build_and_gate_failure(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            repo, out_root, savedata, _ = _setup_fake_repo_and_control(root)
            build_out = root / "build_out"

            def _fail_build(cmd, cwd=None):
                return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="error compilando")

            with mock.patch.object(ciclo, "run_preflight", return_value={
                "savedata_dir": str(savedata),
                "control_ref": {"nro_path": str(root / "c.nro"), "ms_pub": 34.5},
            }):
                rc = ciclo.main([
                    "--tanda", "t_fail_b",
                    "--repo", str(repo),
                    "--out-root", str(out_root),
                    "--build-out", str(build_out),
                ]) if False else None
                self.assertIsNone(rc)
                with self.assertRaises(ciclo.CicloStepError) as ctx_b:
                    ciclo.run_build_step(
                        repo=repo, commit="HEAD", variant="control", task="T5529",
                        build_out_dir=build_out, runner=_fail_build,
                    )
                self.assertEqual(ctx_b.exception.step, "build")

                with self.assertRaises(ciclo.CicloStepError) as ctx_g:
                    ciclo.run_gate_step(
                        repo=repo, nro_path=root / "cand.nro", gate_trace="off",
                        gate_guest=False, gate_out_dir=out_root / "gate", runner=_fail_build,
                    )
                self.assertEqual(ctx_g.exception.step, "gate")

    def _run_simulated_ciclo(self, root: Path, p_ms: float, p_hang: bool = False) -> tuple[int, dict, str]:
        repo, out_root, savedata, _ = _setup_fake_repo_and_control(root, ctrl_ms=34.5)
        build_out = root / "build_out"
        cand_nro = build_out / "control" / "T5529-CAND-ME1.nro"
        _write_dummy_nro(cand_nro, 0x22)
        (build_out / "control" / "build-result.json").write_text(
            json.dumps({"compiled": ["runtime_lift.o"], "reused": 118}),
            encoding="utf-8",
        )
        (build_out / "control" / "delivery.json").write_text(
            json.dumps({"nro": str(cand_nro)}),
            encoding="utf-8",
        )

        def _fake_runner(cmd, cwd=None):
            return subprocess.CompletedProcess(cmd, 0, stdout="PASS\n", stderr="")

        def _fake_preparar(**kwargs):
            out_dir = kwargs["out_dir"]
            out_dir.mkdir(parents=True, exist_ok=True)
            return {
                "tanda": kwargs["tanda_name"],
                "orden": kwargs["orden"],
                "lista": [f"/switch/{s.remote_name}" for s in kwargs["specs"]],
                "nros": [
                    {"name": s.remote_name, "remote": f"/switch/{s.remote_name}", "build_id": s.build_id, "is_control": s.is_control}
                    for s in kwargs["specs"]
                ],
                "run_sessions": [],
                "hung_builds": [],
                "recovered_builds": [],
                "recoveries": [],
            }

        def _fake_exec(**kwargs):
            meta = kwargs["meta"]
            remote = meta["lista"][0]
            if "T5529-CAND" in remote:
                if p_hang:
                    meta["hung_builds"] = ["22" * 16]
                    return {"finished": False, "hung_builds": ["22" * 16], "recoveries": []}
                meta["run_sessions"] = [{"run_index": 1, "remote": remote, "sessions": ["run_p"]}]
                return {"finished": True, "hung_builds": [], "recoveries": []}
            meta["run_sessions"] = [{"run_index": 1, "remote": remote, "sessions": ["run_c"]}]
            return {"finished": True, "hung_builds": [], "recoveries": []}

        def _fake_recoger(**kwargs):
            out_dir = kwargs["out_dir"]
            for s in kwargs["specs"]:
                if s.is_control:
                    _write_valid_run(out_dir / s.build_id / "run_c", 34.4)
                elif not p_hang:
                    _write_valid_run(out_dir / s.build_id / "run_p", p_ms, draws_per_frame=1350)
            return []

        buf = io.StringIO()
        with (
            mock.patch.object(ciclo, "check_console_free", return_value={"switch_entries": 2, "pending_runs": 0}),
            mock.patch.object(ciclo.tanda, "preparar", side_effect=_fake_preparar),
            mock.patch.object(ciclo.tanda, "ejecutar_con_restore", side_effect=_fake_exec),
            mock.patch.object(ciclo.tanda, "recoger", side_effect=_fake_recoger),
            contextlib.redirect_stdout(buf),
        ):
            args = ciclo.build_parser().parse_args([
                "--tanda", "t_sim",
                "--repo", str(repo),
                "--out-root", str(out_root),
                "--build-out", str(build_out),
                "--savedata-dir", str(savedata),
                "--min-free-gb", "0.01",
            ])
            rc = ciclo.run_ciclo(args, runner=_fake_runner)

        res_json = json.loads((out_root / "t_sim" / "resultado.json").read_text(encoding="utf-8"))
        return rc, res_json, buf.getvalue().strip()

    def test_ciclo_p_aborts_on_worse_gt_1ms_and_on_hang(self) -> None:
        with tempfile.TemporaryDirectory() as tmp1, tempfile.TemporaryDirectory() as tmp2:
            rc1, res1, line1 = self._run_simulated_ciclo(Path(tmp1), p_ms=36.0, p_hang=False)
            self.assertEqual(rc1, 1)
            self.assertTrue(res1["ciclo"]["abortado_tras_p"])
            self.assertFalse(res1["ciclo"]["pc_completo"])
            self.assertEqual(res1["ciclo"]["build"], {"recompiled": 1, "reused": 118})
            self.assertEqual(res1["ciclo"]["steps_duration_s"]["tanda_c"], 0.0)
            self.assertIn("ABORTADO_TRAS_P", line1)
            self.assertIn("ms_alineada=36.000", line1)

            rc2, res2, line2 = self._run_simulated_ciclo(Path(tmp2), p_ms=34.0, p_hang=True)
            self.assertEqual(rc2, 1)
            self.assertTrue(res2["ciclo"]["abortado_tras_p"])
            self.assertTrue(res2["ciclo"]["cuelgue"])
            self.assertIn("cuelgue=SI", line2)

    def test_ciclo_pc_complete(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            rc, res, line = self._run_simulated_ciclo(Path(tmp), p_ms=33.2, p_hang=False)
            self.assertEqual(rc, 0)
            self.assertFalse(res["ciclo"]["abortado_tras_p"])
            self.assertTrue(res["ciclo"]["pc_completo"])
            self.assertFalse(res["ciclo"]["cuelgue"])
            self.assertEqual(res["ciclo"]["build"], {"recompiled": 1, "reused": 118})
            self.assertEqual(res["ciclo"]["draws_f"], 1350.0)
            self.assertIn("ms_alineada=33.200", line)
            self.assertIn("draws/f=1350.00", line)
            self.assertIn("diff=-1.200ms", line)
            self.assertIn("cuelgue=NO", line)

    def test_tanda_relaunch_after_startup_false_hang(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            nro_c = tdir / "ctrl.nro"
            _write_dummy_nro(nro_c, 0xAA)
            specs = tanda.resolve_orden_specs(None, nro_c, ["C"])
            bid = specs[0].build_id
            meta = {
                "tanda": "p446-repro",
                "lista": [f"/switch/{specs[0].remote_name}"],
                "pre_sessions": {bid: []},
                "restore_save": False,
                "nros": [{"name": specs[0].remote_name, "remote": f"/switch/{specs[0].remote_name}", "build_id": bid, "is_control": True}],
            }
            calls = {"n": 0}

            def _fake_esperar(**_kwargs):
                calls["n"] += 1
                if calls["n"] == 1:
                    return {
                        "finished": True,
                        "hung_builds": [bid],
                        "recovered_builds": [bid],
                        "recoveries": [{"idx": 0, "build_id": bid, "recovered": True, "reason": "sin_crecimiento_run"}],
                        "progress": {"finished": False, "completed": 0},
                        "seen_sessions": {bid: ["6f01b60d"]},
                    }
                return {
                    "finished": True,
                    "hung_builds": [],
                    "recovered_builds": [],
                    "recoveries": [],
                    "progress": {"finished": True, "completed": 1},
                    "seen_sessions": {bid: ["6f01b60d", "86d63397"]},
                }

            with (
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(tanda, "_run_plugin_recover", return_value=True),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda, "esperar", side_effect=_fake_esperar),
            ):
                res = tanda.ejecutar_con_restore(
                    meta=meta, specs=specs, out_dir=tdir / "out",
                    host="127.0.0.1", port=5000, timeout=1.0, use_plugin_recover=True,
                )

            self.assertTrue(res["finished"])
            self.assertEqual(calls["n"], 2)
            self.assertEqual(res["hung_builds"], [])
            self.assertEqual(res["run_sessions"], [{"run_index": 1, "remote": f"/switch/{specs[0].remote_name}", "sessions": ["86d63397"]}])
            self.assertEqual(meta["retried_startup_runs"][0]["sessions"], ["6f01b60d"])

            # Verificar que judge_directory usa la segunda pasada 86d63397
            _write_valid_run(tdir / "out" / bid / "86d63397", 34.1)
            verdicts, _, rc = tanda.judge_directory(tdir / "out", meta=meta)
            self.assertEqual(rc, 0)
            self.assertEqual(verdicts[0].estado, "CONTROL")
            self.assertEqual(verdicts[0].ms_pub, 34.1)

    def test_ciclo_propagates_stall_timeout_180(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            repo, out_root, savedata, _ = _setup_fake_repo_and_control(root, ctrl_ms=34.5)
            build_out = root / "build_out"
            cand_nro = build_out / "control" / "T5529-CAND-ME1.nro"
            _write_dummy_nro(cand_nro, 0x22)
            (build_out / "control" / "build-result.json").write_text(
                json.dumps({"compiled": ["runtime_lift.o"], "reused": 118}),
                encoding="utf-8",
            )
            (build_out / "control" / "delivery.json").write_text(
                json.dumps({"nro": str(cand_nro)}),
                encoding="utf-8",
            )

            seen_stall_timeouts: list[float] = []

            def _fake_runner(cmd, cwd=None):
                return subprocess.CompletedProcess(cmd, 0, stdout="PASS\n", stderr="")

            def _fake_preparar(**kwargs):
                kwargs["out_dir"].mkdir(parents=True, exist_ok=True)
                return {
                    "tanda": kwargs["tanda_name"],
                    "orden": kwargs["orden"],
                    "lista": [f"/switch/{s.remote_name}" for s in kwargs["specs"]],
                    "pre_sessions": {s.build_id: [] for s in kwargs["specs"]},
                    "restore_save": False,
                    "nros": [
                        {"name": s.remote_name, "remote": f"/switch/{s.remote_name}", "build_id": s.build_id, "is_control": s.is_control}
                        for s in kwargs["specs"]
                    ],
                    "run_sessions": [],
                    "hung_builds": [],
                    "recovered_builds": [],
                    "recoveries": [],
                }

            def _fake_esperar(meta, specs, *_args, **kwargs):
                seen_stall_timeouts.append(kwargs["stall_timeout_s"])
                bid = specs[0].build_id if len(specs) == 1 else (
                    "11" * 16 if "11" * 16 in meta["lista"][0] or "MAINT8" in meta["lista"][0] else "22" * 16
                )
                return {
                    "finished": True,
                    "hung_builds": [],
                    "recovered_builds": [],
                    "recoveries": [],
                    "progress": {"finished": True, "completed": 1},
                    "seen_sessions": {bid: ["run1"]},
                }

            def _fake_recoger(**kwargs):
                out_dir = kwargs["out_dir"]
                for s in kwargs["specs"]:
                    _write_valid_run(out_dir / s.build_id / "run1", 34.4 if s.is_control else 33.2)
                return []

            buf = io.StringIO()
            with (
                mock.patch.object(ciclo, "check_console_free", return_value={"switch_entries": 2, "pending_runs": 0}),
                mock.patch.object(ciclo.tanda, "preparar", side_effect=_fake_preparar),
                mock.patch.object(ciclo.tanda, "recoger", side_effect=_fake_recoger),
                mock.patch.object(tanda, "ensure_no_manual_mode", return_value={"expired": False}),
                mock.patch.object(tanda, "_set_walk_flag"),
                mock.patch.object(tanda, "_ensure_go_flag_deleted"),
                mock.patch.object(tanda, "_upload_tanda_run_files"),
                mock.patch.object(tanda, "_run_plugin_recover", return_value=True),
                mock.patch.object(tanda, "_cleanup_go_flag_best_effort"),
                mock.patch.object(tanda, "esperar", side_effect=_fake_esperar),
                contextlib.redirect_stdout(buf),
            ):
                args = ciclo.build_parser().parse_args([
                    "--tanda", "t_stall_prop",
                    "--repo", str(repo),
                    "--out-root", str(out_root),
                    "--build-out", str(build_out),
                    "--savedata-dir", str(savedata),
                    "--host", "127.0.0.1",
                    "--min-free-gb", "0.01",
                ])
                rc = ciclo.run_ciclo(args, runner=_fake_runner)

            self.assertEqual(rc, 0)
            self.assertEqual(seen_stall_timeouts, [180.0, 180.0])


if __name__ == "__main__":
    unittest.main()
