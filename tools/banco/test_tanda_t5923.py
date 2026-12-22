from __future__ import annotations

import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tanda


def _make_spec(
    name: str,
    *,
    base_commit: str = "base_1",
    shader_cache_key: str = "sc-v1-same",
    draw_pipe: bool = False,
    fixed_cores: bool = True,
    duration_s: int = 100,
    variant_name: str = "control",
) -> tanda.NroSpec:
    return tanda.NroSpec(
        local_path=Path(f"/tmp/{name}"),
        remote_name=name,
        remote_path=f"/switch/{name}",
        build_id=f"bid-{name}",
        sha256=f"sha-{name}",
        size=1024,
        is_control=(name == "ctrl.nro"),
        batch_meta={
            "draw_pipe": draw_pipe,
            "fixed_cores": fixed_cores,
            "shader_cache_key": shader_cache_key,
            "base_commit": base_commit,
            "duration_s": duration_s,
            "variant_name": variant_name,
            "variant_options": {"async_present": "ON"},
        },
    )


class TestGuardiaBaseCommitT5923(unittest.TestCase):
    def test_distinto_base_commit_y_misma_clave_lanza_con_aviso(self) -> None:
        c = _make_spec("ctrl.nro", base_commit="030d32b0", variant_name="noche-2-telem-ram")
        p = _make_spec("cand.nro", base_commit="bb6a0fe5", variant_name="indirect-tls-vc")
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            res = tanda.validate_batch_compatibility([c, p], comparar_controles=False)
        self.assertIsNotNone(res)
        self.assertIn("bid-ctrl.nro", res)
        self.assertIn("bid-cand.nro", res)
        out = buf.getvalue()
        self.assertIn("base_commit difiere", out)
        self.assertIn("variant_name difiere", out)

    def test_distinta_shader_cache_key_aborta(self) -> None:
        c = _make_spec("ctrl.nro", shader_cache_key="sc-v1-a")
        p = _make_spec("cand.nro", shader_cache_key="sc-v1-b")
        with self.assertRaises(ValueError) as ctx:
            tanda.validate_batch_compatibility([c, p], comparar_controles=False)
        self.assertIn("shader_cache_key difiere", str(ctx.exception))

    def test_distinto_flag_entorno_o_duracion_aborta(self) -> None:
        c = _make_spec("ctrl.nro", fixed_cores=True, duration_s=100)
        p_cores = _make_spec("cand.nro", fixed_cores=False, duration_s=100)
        with self.assertRaises(ValueError) as ctx1:
            tanda.validate_batch_compatibility([c, p_cores], comparar_controles=False)
        self.assertIn("fixed_cores difiere", str(ctx1.exception))

        p_dur = _make_spec("cand.nro", fixed_cores=True, duration_s=60)
        with self.assertRaises(ValueError) as ctx2:
            tanda.validate_batch_compatibility([c, p_dur], comparar_controles=False)
        self.assertIn("duration_s difiere", str(ctx2.exception))


if __name__ == "__main__":
    unittest.main()
