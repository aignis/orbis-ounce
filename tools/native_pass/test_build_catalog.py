#!/usr/bin/env python3
"""Unit tests for tools/native_pass/build_catalog.py.

Generates valid binary SPIR-V 1.3 modules (VS + FS with UBO, SSBO, combined
image sampler, separate sampler + sampled image, push constants, and vertex
inputs including a BuiltIn that must be excluded) and tests:
  1) Pure-Python SPIR-V binary reflection backend.
  2) KhronosGroup/SPIRV-Reflect CLI backend (when installed) and exact parity
     between both backends.
  3) Deterministic catalog.json and C++ header generation regardless of input order.
  4) Error handling on corrupt SPIR-V inputs.
  5) Reflection of a real workspace .spv file if one exists.
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from typing import List, Sequence

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_catalog as bc  # noqa: E402


def _encode_str(s: str) -> List[int]:
    raw = s.encode("utf-8") + b"\x00"
    while len(raw) % 4 != 0:
        raw += b"\x00"
    return list(struct.unpack(f"<{len(raw) // 4}I", raw))


def _inst(opcode: int, *operands: int) -> List[int]:
    word_count = 1 + len(operands)
    return [(word_count << 16) | opcode, *operands]


def _assemble_spv(bound: int, body: Sequence[List[int]], version: int = 0x00010300) -> bytes:
    words = [bc.SPIRV_MAGIC, version, 0, bound, 0]
    for ins in body:
        words.extend(ins)
    return struct.pack(f"<{len(words)}I", *words)


def build_test_vertex_spv() -> bytes:
    """Valid SPIR-V 1.3 Vertex Shader:
    - Inputs: loc 0 vec3 in_pos, loc 1 vec2 in_uv, BuiltIn VertexIndex gl_VertexIndex
    - Output: loc 0 vec2 out_uv
    - Set 0 Binding 0: UBO (CameraUBO: mat4)
    - Set 1 Binding 2: SSBO (InstanceSSBO: vec4)
    - PushConstant: DrawPC (mat4 @ 0, vec4 @ 64 -> offset=0, size=80)
    """
    # IDs
    t_void = 1
    t_fn = 2
    t_f32 = 3
    t_u32 = 4
    t_vec2 = 5
    t_vec3 = 6
    t_vec4 = 7
    t_mat4 = 8

    t_ptr_in_vec3 = 9
    t_ptr_in_vec2 = 10
    t_ptr_in_u32 = 11
    t_ptr_out_vec2 = 12

    t_ubo_struct = 13
    t_ptr_ubo = 14
    t_ssbo_struct = 15
    t_ptr_ssbo = 16
    t_pc_struct = 17
    t_ptr_pc = 18

    v_in_pos = 19
    v_in_uv = 20
    v_vert_idx = 21
    v_out_uv = 22
    v_ubo = 23
    v_ssbo = 24
    v_pc = 25

    fn_main = 26
    lbl_entry = 27
    bound = 28

    body = [
        _inst(17, 1),  # OpCapability Shader
        _inst(14, 0, 1),  # OpMemoryModel Logical GLSL450
        _inst(15, 0, fn_main, *_encode_str("main"), v_in_pos, v_in_uv, v_vert_idx, v_out_uv),
        # Debug names
        _inst(5, fn_main, *_encode_str("main")),
        _inst(5, v_in_pos, *_encode_str("in_pos")),
        _inst(5, v_in_uv, *_encode_str("in_uv")),
        _inst(5, v_vert_idx, *_encode_str("gl_VertexIndex")),
        _inst(5, v_out_uv, *_encode_str("out_uv")),
        _inst(5, v_ubo, *_encode_str("camera_ubo")),
        _inst(5, v_ssbo, *_encode_str("instance_ssbo")),
        _inst(5, v_pc, *_encode_str("draw_pc")),
        # Decorations: inputs / outputs
        _inst(71, v_in_pos, 30, 0),  # Location 0
        _inst(71, v_in_uv, 30, 1),  # Location 1
        _inst(71, v_vert_idx, 11, 42),  # BuiltIn VertexIndex (42)
        _inst(71, v_out_uv, 30, 0),  # Location 0
        # UBO struct & var
        _inst(71, t_ubo_struct, 2),  # Block
        _inst(72, t_ubo_struct, 0, 35, 0),  # Offset 0
        _inst(72, t_ubo_struct, 0, 5),  # ColMajor
        _inst(72, t_ubo_struct, 0, 7, 16),  # MatrixStride 16
        _inst(71, v_ubo, 34, 0),  # DescriptorSet 0
        _inst(71, v_ubo, 33, 0),  # Binding 0
        # SSBO struct & var
        _inst(71, t_ssbo_struct, 2),  # Block (with StorageBuffer storage class)
        _inst(72, t_ssbo_struct, 0, 35, 0),  # Offset 0
        _inst(71, v_ssbo, 34, 1),  # DescriptorSet 1
        _inst(71, v_ssbo, 33, 2),  # Binding 2
        # Push constant struct & var
        _inst(71, t_pc_struct, 2),  # Block
        _inst(72, t_pc_struct, 0, 35, 0),  # Offset 0
        _inst(72, t_pc_struct, 0, 5),  # ColMajor
        _inst(72, t_pc_struct, 0, 7, 16),  # MatrixStride 16
        _inst(72, t_pc_struct, 1, 35, 64),  # Offset 64
        # Types
        _inst(19, t_void),
        _inst(33, t_fn, t_void),
        _inst(22, t_f32, 32),
        _inst(21, t_u32, 32, 0),
        _inst(23, t_vec2, t_f32, 2),
        _inst(23, t_vec3, t_f32, 3),
        _inst(23, t_vec4, t_f32, 4),
        _inst(24, t_mat4, t_vec4, 4),
        _inst(32, t_ptr_in_vec3, 1, t_vec3),
        _inst(32, t_ptr_in_vec2, 1, t_vec2),
        _inst(32, t_ptr_in_u32, 1, t_u32),
        _inst(32, t_ptr_out_vec2, 3, t_vec2),
        _inst(30, t_ubo_struct, t_mat4),
        _inst(32, t_ptr_ubo, 2, t_ubo_struct),  # Uniform
        _inst(30, t_ssbo_struct, t_vec4),
        _inst(32, t_ptr_ssbo, 12, t_ssbo_struct),  # StorageBuffer
        _inst(30, t_pc_struct, t_mat4, t_vec4),
        _inst(32, t_ptr_pc, 9, t_pc_struct),  # PushConstant
        # Variables
        _inst(59, t_ptr_in_vec3, v_in_pos, 1),
        _inst(59, t_ptr_in_vec2, v_in_uv, 1),
        _inst(59, t_ptr_in_u32, v_vert_idx, 1),
        _inst(59, t_ptr_out_vec2, v_out_uv, 3),
        _inst(59, t_ptr_ubo, v_ubo, 2),
        _inst(59, t_ptr_ssbo, v_ssbo, 12),
        _inst(59, t_ptr_pc, v_pc, 9),
        # Entry function
        _inst(54, t_void, fn_main, 0, t_fn),
        _inst(248, lbl_entry),
        _inst(253),  # OpReturn
        _inst(56),  # OpFunctionEnd
    ]
    return _assemble_spv(bound, body)


def build_test_fragment_spv() -> bytes:
    """Valid SPIR-V 1.3 Fragment Shader:
    - Set 0 Binding 0: UBO (material_ubo: vec4)
    - Set 0 Binding 1: Combined Image Sampler (albedo_tex)
    - Set 1 Binding 0: Separate Sampler (linear_sampler)
    - Set 1 Binding 1: Sampled Image (normal_map)
    - PushConstant: frag_pc (vec4 @ offset 64 -> offset=64, size=16)
    """
    t_void = 1
    t_fn = 2
    t_f32 = 3
    t_vec2 = 4
    t_vec4 = 5
    t_ptr_in_vec2 = 6
    t_ptr_out_vec4 = 7
    t_ubo_struct = 8
    t_ptr_ubo = 9
    t_img2d = 10
    t_sampled_img2d = 11
    t_ptr_sampled_img = 12
    t_sampler = 13
    t_ptr_sampler = 14
    t_ptr_img2d = 15
    t_pc_struct = 16
    t_ptr_pc = 17

    v_in_uv = 18
    v_out_color = 19
    v_ubo = 20
    v_albedo = 21
    v_sampler = 22
    v_normal = 23
    v_pc = 24

    fn_main = 25
    lbl_entry = 26
    bound = 27

    body = [
        _inst(17, 1),  # OpCapability Shader
        _inst(14, 0, 1),  # OpMemoryModel Logical GLSL450
        _inst(15, 4, fn_main, *_encode_str("main"), v_in_uv, v_out_color),
        _inst(16, fn_main, 7),  # OpExecutionMode OriginUpperLeft
        # Names
        _inst(5, fn_main, *_encode_str("main")),
        _inst(5, v_in_uv, *_encode_str("in_uv")),
        _inst(5, v_out_color, *_encode_str("out_color")),
        _inst(5, v_ubo, *_encode_str("material_ubo")),
        _inst(5, v_albedo, *_encode_str("albedo_tex")),
        _inst(5, v_sampler, *_encode_str("linear_sampler")),
        _inst(5, v_normal, *_encode_str("normal_map")),
        _inst(5, v_pc, *_encode_str("frag_pc")),
        # Decorations
        _inst(71, v_in_uv, 30, 0),
        _inst(71, v_out_color, 30, 0),
        _inst(71, t_ubo_struct, 2),
        _inst(72, t_ubo_struct, 0, 35, 0),
        _inst(71, v_ubo, 34, 0),
        _inst(71, v_ubo, 33, 0),
        _inst(71, v_albedo, 34, 0),
        _inst(71, v_albedo, 33, 1),
        _inst(71, v_sampler, 34, 1),
        _inst(71, v_sampler, 33, 0),
        _inst(71, v_normal, 34, 1),
        _inst(71, v_normal, 33, 1),
        _inst(71, t_pc_struct, 2),
        _inst(72, t_pc_struct, 0, 35, 64),  # Offset 64
        # Types
        _inst(19, t_void),
        _inst(33, t_fn, t_void),
        _inst(22, t_f32, 32),
        _inst(23, t_vec2, t_f32, 2),
        _inst(23, t_vec4, t_f32, 4),
        _inst(32, t_ptr_in_vec2, 1, t_vec2),
        _inst(32, t_ptr_out_vec4, 3, t_vec4),
        _inst(30, t_ubo_struct, t_vec4),
        _inst(32, t_ptr_ubo, 2, t_ubo_struct),
        _inst(25, t_img2d, t_f32, 1, 0, 0, 0, 1, 0),  # Dim=2D, Sampled=1
        _inst(27, t_sampled_img2d, t_img2d),
        _inst(32, t_ptr_sampled_img, 0, t_sampled_img2d),
        _inst(26, t_sampler),
        _inst(32, t_ptr_sampler, 0, t_sampler),
        _inst(32, t_ptr_img2d, 0, t_img2d),
        _inst(30, t_pc_struct, t_vec4),
        _inst(32, t_ptr_pc, 9, t_pc_struct),
        # Variables
        _inst(59, t_ptr_in_vec2, v_in_uv, 1),
        _inst(59, t_ptr_out_vec4, v_out_color, 3),
        _inst(59, t_ptr_ubo, v_ubo, 2),
        _inst(59, t_ptr_sampled_img, v_albedo, 0),
        _inst(59, t_ptr_sampler, v_sampler, 0),
        _inst(59, t_ptr_img2d, v_normal, 0),
        _inst(59, t_ptr_pc, v_pc, 9),
        # Entry function
        _inst(54, t_void, fn_main, 0, t_fn),
        _inst(248, lbl_entry),
        _inst(253),
        _inst(56),
    ]
    return _assemble_spv(bound, body)


class TestBuildCatalog(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.vs_path = self.root / "01_test_vs.spv"
        self.fs_path = self.root / "02_test_fs.spv"
        self.vs_path.write_bytes(build_test_vertex_spv())
        self.fs_path.write_bytes(build_test_fragment_spv())

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def _assert_expected_catalog(self, cat: dict) -> None:
        self.assertEqual(cat["schema_version"], bc.SCHEMA_VERSION)
        self.assertEqual(cat["shader_count"], 2)
        self.assertEqual(cat["layout_signature_count"], 2)

        vs, fs = cat["shaders"]
        self.assertEqual(vs["stage"], "vertex")
        self.assertEqual(vs["entry_point"], "main")
        self.assertEqual(vs["spirv_version"], "1.3")
        self.assertEqual(
            vs["descriptor_sets"],
            [
                {
                    "set": 0,
                    "bindings": [
                        {
                            "binding": 0,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER",
                            "count": 1,
                            "name": "camera_ubo",
                        }
                    ],
                },
                {
                    "set": 1,
                    "bindings": [
                        {
                            "binding": 2,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER",
                            "count": 1,
                            "name": "instance_ssbo",
                        }
                    ],
                },
            ],
        )
        self.assertEqual(
            vs["push_constants"],
            [{"offset": 0, "size": 80, "name": "draw_pc"}],
        )
        # BuiltIn VertexIndex must NOT appear in vertex_inputs
        self.assertEqual(
            vs["vertex_inputs"],
            [
                {
                    "location": 0,
                    "components": 3,
                    "component_bits": 32,
                    "numeric_type": "float",
                    "format_hint": "vec3_f32",
                    "name": "in_pos",
                },
                {
                    "location": 1,
                    "components": 2,
                    "component_bits": 32,
                    "numeric_type": "float",
                    "format_hint": "vec2_f32",
                    "name": "in_uv",
                },
            ],
        )

        self.assertEqual(fs["stage"], "fragment")
        self.assertEqual(fs["entry_point"], "main")
        self.assertEqual(fs["vertex_inputs"], [])
        self.assertEqual(
            fs["descriptor_sets"],
            [
                {
                    "set": 0,
                    "bindings": [
                        {
                            "binding": 0,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER",
                            "count": 1,
                            "name": "material_ubo",
                        },
                        {
                            "binding": 1,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER",
                            "count": 1,
                            "name": "albedo_tex",
                        },
                    ],
                },
                {
                    "set": 1,
                    "bindings": [
                        {
                            "binding": 0,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_SAMPLER",
                            "count": 1,
                            "name": "linear_sampler",
                        },
                        {
                            "binding": 1,
                            "descriptor_type": "VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE",
                            "count": 1,
                            "name": "normal_map",
                        },
                    ],
                },
            ],
        )
        self.assertEqual(
            fs["push_constants"],
            [{"offset": 64, "size": 16, "name": "frag_pc"}],
        )

    def test_python_backend_vs_fs(self) -> None:
        cat = bc.build_catalog([self.root], backend="python")
        self.assertEqual(cat["backend"], "python")
        self._assert_expected_catalog(cat)

    def test_spirv_reflect_backend_parity(self) -> None:
        cli = bc.find_spirv_reflect_bin()
        if not cli:
            self.skipTest("spirv-reflect executable not installed on PATH")
        cat_py = bc.build_catalog([self.root], backend="python")
        cat_sr = bc.build_catalog([self.root], backend="spirv-reflect", spirv_reflect_bin=cli)
        self.assertEqual(cat_sr["backend"], "spirv-reflect")
        self._assert_expected_catalog(cat_sr)
        # Exact parity across all reflected shader metadata and layout signatures
        self.assertEqual(cat_py["shaders"], cat_sr["shaders"])
        self.assertEqual(cat_py["layout_signatures"], cat_sr["layout_signatures"])

    def test_determinism_and_cpp_header(self) -> None:
        out_json_a = self.root / "a.json"
        out_hdr_a = self.root / "a.h"
        out_json_b = self.root / "b.json"
        out_hdr_b = self.root / "b.h"

        rc_a = bc.main(
            [str(self.vs_path), str(self.fs_path), "-o", str(out_json_a), "--cpp-header", str(out_hdr_a), "--backend", "python"]
        )
        rc_b = bc.main(
            [str(self.fs_path), str(self.vs_path), "-o", str(out_json_b), "--cpp-header", str(out_hdr_b), "--backend", "python"]
        )
        self.assertEqual(rc_a, 0)
        self.assertEqual(rc_b, 0)
        self.assertEqual(out_json_a.read_text(encoding="utf-8"), out_json_b.read_text(encoding="utf-8"))
        self.assertEqual(out_hdr_a.read_text(encoding="utf-8"), out_hdr_b.read_text(encoding="utf-8"))

        hdr = out_hdr_a.read_text(encoding="utf-8")
        self.assertIn("namespace native_pass::catalog", hdr)
        self.assertIn("kBindingsCount = 6u;", hdr)
        self.assertIn("kPushConstantsCount = 2u;", hdr)
        self.assertIn("kVertexInputsCount = 2u;", hdr)
        self.assertIn("kShadersCount = 2u;", hdr)
        self.assertIn("FindShaderById", hdr)

    def test_invalid_spirv_rejected(self) -> None:
        bad = self.root / "bad.spv"
        bad.write_bytes(b"NOT_A_SPIRV_FILE_1234")
        with self.assertRaises(ValueError):
            bc.build_catalog([bad], backend="python")

    def test_real_workspace_spv_if_present(self) -> None:
        repo_root = Path(__file__).resolve().parents[2]
        found = []
        for candidate_dir in (repo_root / "out", repo_root / "renderer"):
            if candidate_dir.is_dir():
                for spv in candidate_dir.rglob("*.spv"):
                    found.append(spv)
                    break
            if found:
                break
        if not found:
            # Workspace currently has no loose .spv files (shaders are stored in .me1req/.me1spk).
            return
        cat_py = bc.build_catalog([found[0]], backend="python")
        self.assertEqual(cat_py["shader_count"], 1)
        cli = bc.find_spirv_reflect_bin()
        if cli:
            cat_sr = bc.build_catalog([found[0]], backend="spirv-reflect", spirv_reflect_bin=cli)
            self.assertEqual(cat_py["shaders"], cat_sr["shaders"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
