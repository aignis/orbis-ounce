#!/usr/bin/env python3
"""Offline deterministic SPIR-V shader reflection catalog builder for NativePassVkBackend (L1).

Reads compiled SPIR-V (.spv) modules emitted by the GCN->SPIR-V translator,
extracts shader stage, entry point, descriptor sets/bindings/types, push
constant ranges, and vertex inputs, and emits:
  1) Deterministic catalog.json
  2) Optional self-contained C++20 constexpr header for NativePassVkBackend

Supports two reflection backends:
  - spirv-reflect: invokes KhronosGroup/SPIRV-Reflect CLI (`spirv-reflect -y -v 0`)
    when available on PATH or via --spirv-reflect-bin.
  - python: autonomous pure-Python SPIR-V binary parser (zero external dependencies).
Default `--backend auto` prefers `spirv-reflect` when installed and falls back
to `python`.

Attribution & License Notice (Decision #849):
  - Optional CLI integration with KhronosGroup/SPIRV-Reflect
    (https://github.com/KhronosGroup/SPIRV-Reflect, Copyright 2017-2022 Google Inc.,
    licensed under the Apache License, Version 2.0).
  - Pure-Python binary parser follows the Khronos SPIR-V Specification
    (https://registry.khronos.org/SPIR-V/).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

SCHEMA_VERSION = 1
SPIRV_MAGIC = 0x07230203

# SPIR-V opcodes needed for reflection
OP_NAME = 5
OP_MEMBER_NAME = 6
OP_ENTRY_POINT = 15
OP_TYPE_VOID = 19
OP_TYPE_BOOL = 20
OP_TYPE_INT = 21
OP_TYPE_FLOAT = 22
OP_TYPE_VECTOR = 23
OP_TYPE_MATRIX = 24
OP_TYPE_IMAGE = 25
OP_TYPE_SAMPLER = 26
OP_TYPE_SAMPLED_IMAGE = 27
OP_TYPE_ARRAY = 28
OP_TYPE_RUNTIME_ARRAY = 29
OP_TYPE_STRUCT = 30
OP_TYPE_POINTER = 32
OP_CONSTANT = 43
OP_VARIABLE = 59
OP_DECORATE = 71
OP_MEMBER_DECORATE = 72

# SPIR-V ExecutionModel
EXEC_MODEL_TO_STAGE = {
    0: "vertex",
    1: "tess_control",
    2: "tess_eval",
    3: "geometry",
    4: "fragment",
    5: "compute",
}

STAGE_TO_VK_BIT = {
    "vertex": 0x00000001,
    "tess_control": 0x00000002,
    "tess_eval": 0x00000004,
    "geometry": 0x00000008,
    "fragment": 0x00000010,
    "compute": 0x00000020,
}

SPV_REFLECT_STAGE_TO_STAGE = {
    "VERTEX": "vertex",
    "TESSELLATION_CONTROL": "tess_control",
    "TESSELLATION_EVALUATION": "tess_eval",
    "GEOMETRY": "geometry",
    "FRAGMENT": "fragment",
    "COMPUTE": "compute",
    "VK_SHADER_STAGE_VERTEX_BIT": "vertex",
    "VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT": "tess_control",
    "VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT": "tess_eval",
    "VK_SHADER_STAGE_GEOMETRY_BIT": "geometry",
    "VK_SHADER_STAGE_FRAGMENT_BIT": "fragment",
    "VK_SHADER_STAGE_COMPUTE_BIT": "compute",
}

# SPIR-V StorageClass
SC_UNIFORM_CONSTANT = 0
SC_INPUT = 1
SC_UNIFORM = 2
SC_OUTPUT = 3
SC_PUSH_CONSTANT = 9
SC_STORAGE_BUFFER = 12

# SPIR-V Decorations
DEC_BLOCK = 2
DEC_BUFFER_BLOCK = 3
DEC_ROW_MAJOR = 4
DEC_COL_MAJOR = 5
DEC_ARRAY_STRIDE = 6
DEC_MATRIX_STRIDE = 7
DEC_BUILTIN = 11
DEC_LOCATION = 30
DEC_BINDING = 33
DEC_DESCRIPTOR_SET = 34
DEC_OFFSET = 35

# Vulkan VkDescriptorType numeric values (Vulkan 1.3 spec)
VK_DESCRIPTOR_TYPE_VALUES = {
    "VK_DESCRIPTOR_TYPE_SAMPLER": 0,
    "VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER": 1,
    "VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE": 2,
    "VK_DESCRIPTOR_TYPE_STORAGE_IMAGE": 3,
    "VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER": 4,
    "VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER": 5,
    "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER": 6,
    "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER": 7,
    "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC": 8,
    "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC": 9,
    "VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT": 10,
}

# SPIRV-Reflect YAML enum suffix -> VkDescriptorType
SPV_REFLECT_DESC_TYPE_MAP = {
    "SAMPLER": "VK_DESCRIPTOR_TYPE_SAMPLER",
    "COMBINED_IMAGE_SAMPLER": "VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER",
    "SAMPLED_IMAGE": "VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE",
    "STORAGE_IMAGE": "VK_DESCRIPTOR_TYPE_STORAGE_IMAGE",
    "UNIFORM_TEXEL_BUFFER": "VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER",
    "STORAGE_TEXEL_BUFFER": "VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER",
    "UNIFORM_BUFFER": "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER",
    "STORAGE_BUFFER": "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER",
    "UNIFORM_BUFFER_DYNAMIC": "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC",
    "STORAGE_BUFFER_DYNAMIC": "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC",
    "INPUT_ATTACHMENT": "VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT",
}

VK_FORMAT_TO_INPUT_INFO: Dict[str, Tuple[int, int, str]] = {
    "VK_FORMAT_R32_SFLOAT": (1, 32, "float"),
    "VK_FORMAT_R32G32_SFLOAT": (2, 32, "float"),
    "VK_FORMAT_R32G32B32_SFLOAT": (3, 32, "float"),
    "VK_FORMAT_R32G32B32A32_SFLOAT": (4, 32, "float"),
    "VK_FORMAT_R32_UINT": (1, 32, "uint"),
    "VK_FORMAT_R32G32_UINT": (2, 32, "uint"),
    "VK_FORMAT_R32G32B32_UINT": (3, 32, "uint"),
    "VK_FORMAT_R32G32B32A32_UINT": (4, 32, "uint"),
    "VK_FORMAT_R32_SINT": (1, 32, "sint"),
    "VK_FORMAT_R32G32_SINT": (2, 32, "sint"),
    "VK_FORMAT_R32G32B32_SINT": (3, 32, "sint"),
    "VK_FORMAT_R32G32B32A32_SINT": (4, 32, "sint"),
    "VK_FORMAT_R16_SFLOAT": (1, 16, "float"),
    "VK_FORMAT_R16G16_SFLOAT": (2, 16, "float"),
    "VK_FORMAT_R16G16B16_SFLOAT": (3, 16, "float"),
    "VK_FORMAT_R16G16B16A16_SFLOAT": (4, 16, "float"),
    "VK_FORMAT_R64_SFLOAT": (1, 64, "float"),
    "VK_FORMAT_R64G64_SFLOAT": (2, 64, "float"),
    "VK_FORMAT_R64G64B64_SFLOAT": (3, 64, "float"),
    "VK_FORMAT_R64G64B64A64_SFLOAT": (4, 64, "float"),
}


def _decode_spv_string(words: Sequence[int]) -> Tuple[str, int]:
    """Decode a NUL-terminated UTF-8 string packed in 32-bit SPIR-V words."""
    raw = bytearray()
    consumed = 0
    for w in words:
        consumed += 1
        chunk = struct.pack("<I", w)
        nul = chunk.find(0)
        if nul != -1:
            raw.extend(chunk[:nul])
            break
        raw.extend(chunk)
    return raw.decode("utf-8", errors="replace"), consumed


def _format_hint(components: int, component_bits: int, numeric_type: str) -> str:
    prefix = {"float": "f", "uint": "u", "sint": "i"}.get(numeric_type, "x")
    if components == 1:
        return f"{prefix}{component_bits}"
    return f"vec{components}_{prefix}{component_bits}"


def _fnv1a_64(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def compute_layout_hash(
    descriptor_sets: List[Dict[str, Any]],
    push_constants: List[Dict[str, Any]],
    stage: str,
) -> int:
    """Deterministic 64-bit hash of descriptor sets + push constant ranges + stage."""
    canonical = {
        "stage": stage,
        "descriptor_sets": [
            {
                "set": ds["set"],
                "bindings": [
                    {
                        "binding": b["binding"],
                        "descriptor_type": b["descriptor_type"],
                        "count": b["count"],
                    }
                    for b in ds["bindings"]
                ],
            }
            for ds in descriptor_sets
        ],
        "push_constants": [
            {"offset": pc["offset"], "size": pc["size"]} for pc in push_constants
        ],
    }
    blob = json.dumps(canonical, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return _fnv1a_64(blob)


def parse_spirv_header(data: bytes) -> Tuple[str, int, List[int]]:
    """Validate SPIR-V binary header and return (version_str, bound, words)."""
    if len(data) < 20 or (len(data) % 4) != 0:
        raise ValueError(f"Invalid SPIR-V byte length: {len(data)}")
    magic = struct.unpack_from("<I", data, 0)[0]
    if magic == SPIRV_MAGIC:
        endian = "<"
    elif struct.unpack_from(">I", data, 0)[0] == SPIRV_MAGIC:
        endian = ">"
    else:
        raise ValueError(f"Invalid SPIR-V magic: 0x{magic:08x}")
    word_count = len(data) // 4
    words = list(struct.unpack(f"{endian}{word_count}I", data))
    version_word = words[1]
    major = (version_word >> 16) & 0xFF
    minor = (version_word >> 8) & 0xFF
    bound = words[3]
    return f"{major}.{minor}", bound, words


def reflect_spirv_python(data: bytes) -> Dict[str, Any]:
    """Pure-Python SPIR-V binary reflection parser."""
    spirv_version, _bound, words = parse_spirv_header(data)

    names: Dict[int, str] = {}
    decorations: Dict[int, Dict[int, Tuple[int, ...]]] = {}
    member_decorations: Dict[Tuple[int, int], Dict[int, Tuple[int, ...]]] = {}
    types: Dict[int, Tuple[str, Any]] = {}
    constants: Dict[int, int] = {}
    variables: Dict[int, Tuple[int, int]] = {}  # var_id -> (ptr_type_id, storage_class)
    entry_points: List[Tuple[int, int, str, List[int]]] = []

    idx = 5
    n_words = len(words)
    while idx < n_words:
        header = words[idx]
        inst_len = header >> 16
        opcode = header & 0xFFFF
        if inst_len == 0 or idx + inst_len > n_words:
            raise ValueError(f"Corrupt SPIR-V instruction at word {idx}")
        ops = words[idx + 1 : idx + inst_len]
        idx += inst_len

        if opcode == OP_NAME and len(ops) >= 2:
            s, _ = _decode_spv_string(ops[1:])
            names[ops[0]] = s
        elif opcode == OP_ENTRY_POINT and len(ops) >= 3:
            exec_model = ops[0]
            ep_id = ops[1]
            ep_name, str_words = _decode_spv_string(ops[2:])
            iface_ids = ops[2 + str_words :]
            entry_points.append((exec_model, ep_id, ep_name, iface_ids))
        elif opcode == OP_DECORATE and len(ops) >= 2:
            decorations.setdefault(ops[0], {})[ops[1]] = tuple(ops[2:])
        elif opcode == OP_MEMBER_DECORATE and len(ops) >= 3:
            member_decorations.setdefault((ops[0], ops[1]), {})[ops[2]] = tuple(ops[3:])
        elif opcode == OP_TYPE_VOID and len(ops) >= 1:
            types[ops[0]] = ("void", None)
        elif opcode == OP_TYPE_BOOL and len(ops) >= 1:
            types[ops[0]] = ("bool", None)
        elif opcode == OP_TYPE_INT and len(ops) >= 3:
            types[ops[0]] = ("int", (ops[1], ops[2]))
        elif opcode == OP_TYPE_FLOAT and len(ops) >= 2:
            types[ops[0]] = ("float", ops[1])
        elif opcode == OP_TYPE_VECTOR and len(ops) >= 3:
            types[ops[0]] = ("vector", (ops[1], ops[2]))
        elif opcode == OP_TYPE_MATRIX and len(ops) >= 3:
            types[ops[0]] = ("matrix", (ops[1], ops[2]))
        elif opcode == OP_TYPE_IMAGE and len(ops) >= 8:
            # (sampled_type, dim, depth, arrayed, ms, sampled, format)
            types[ops[0]] = ("image", (ops[1], ops[2], ops[3], ops[4], ops[5], ops[6], ops[7]))
        elif opcode == OP_TYPE_SAMPLER and len(ops) >= 1:
            types[ops[0]] = ("sampler", None)
        elif opcode == OP_TYPE_SAMPLED_IMAGE and len(ops) >= 2:
            types[ops[0]] = ("sampled_image", ops[1])
        elif opcode == OP_TYPE_ARRAY and len(ops) >= 3:
            types[ops[0]] = ("array", (ops[1], ops[2]))
        elif opcode == OP_TYPE_RUNTIME_ARRAY and len(ops) >= 2:
            types[ops[0]] = ("runtime_array", ops[1])
        elif opcode == OP_TYPE_STRUCT and len(ops) >= 1:
            types[ops[0]] = ("struct", tuple(ops[1:]))
        elif opcode == OP_TYPE_POINTER and len(ops) >= 3:
            types[ops[0]] = ("pointer", (ops[1], ops[2]))
        elif opcode == OP_CONSTANT and len(ops) >= 3:
            constants[ops[1]] = ops[2]
        elif opcode == OP_VARIABLE and len(ops) >= 3:
            variables[ops[1]] = (ops[0], ops[2])

    if not entry_points:
        raise ValueError("SPIR-V module has no OpEntryPoint")

    exec_model, _ep_id, entry_point_name, iface_ids = entry_points[0]
    stage = EXEC_MODEL_TO_STAGE.get(exec_model, f"unknown_{exec_model}")
    iface_set = set(iface_ids)

    def type_byte_size(tid: int, member_dec: Optional[Dict[int, Tuple[int, ...]]] = None) -> int:
        t = types.get(tid)
        if not t:
            return 0
        kind, payload = t
        if kind == "bool":
            return 4
        if kind == "int":
            return payload[0] // 8
        if kind == "float":
            return payload // 8
        if kind == "vector":
            comp_tid, count = payload
            return type_byte_size(comp_tid) * count
        if kind == "matrix":
            col_tid, cols = payload
            mat_stride = None
            row_major = False
            if member_dec:
                if DEC_MATRIX_STRIDE in member_dec and member_dec[DEC_MATRIX_STRIDE]:
                    mat_stride = member_dec[DEC_MATRIX_STRIDE][0]
                if DEC_ROW_MAJOR in member_dec:
                    row_major = True
            col_type = types.get(col_tid)
            if row_major and col_type and col_type[0] == "vector":
                elem_tid, rows = col_type[1]
                stride = mat_stride if mat_stride is not None else type_byte_size(elem_tid) * cols
                return stride * rows
            stride = mat_stride if mat_stride is not None else type_byte_size(col_tid)
            return stride * cols
        if kind == "array":
            elem_tid, len_const_id = payload
            count = constants.get(len_const_id, 0)
            arr_dec = decorations.get(tid, {})
            stride = arr_dec[DEC_ARRAY_STRIDE][0] if (DEC_ARRAY_STRIDE in arr_dec and arr_dec[DEC_ARRAY_STRIDE]) else type_byte_size(elem_tid)
            return stride * count
        if kind == "struct":
            members = payload
            max_end = 0
            cur = 0
            for m_idx, m_tid in enumerate(members):
                m_dec = member_decorations.get((tid, m_idx), {})
                off = m_dec[DEC_OFFSET][0] if (DEC_OFFSET in m_dec and m_dec[DEC_OFFSET]) else cur
                sz = type_byte_size(m_tid, m_dec)
                if off + sz > max_end:
                    max_end = off + sz
                cur = off + sz
            return max_end
        return 0

    def unwrap_arrays(tid: int) -> Tuple[int, int]:
        """Return (base_type_id, descriptor_count); count=0 means runtime array."""
        count = 1
        cur = tid
        while cur in types:
            kind, payload = types[cur]
            if kind == "array":
                elem_tid, len_const_id = payload
                arr_len = constants.get(len_const_id, 1)
                count = 0 if count == 0 else count * arr_len
                cur = elem_tid
            elif kind == "runtime_array":
                count = 0
                cur = payload
            else:
                break
        return cur, count

    def classify_descriptor(storage_class: int, base_tid: int) -> Optional[str]:
        base = types.get(base_tid)
        if not base:
            return None
        kind, payload = base
        base_dec = decorations.get(base_tid, {})
        if storage_class == SC_UNIFORM:
            if DEC_BUFFER_BLOCK in base_dec:
                return "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER"
            return "VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER"
        if storage_class == SC_STORAGE_BUFFER:
            return "VK_DESCRIPTOR_TYPE_STORAGE_BUFFER"
        if storage_class == SC_UNIFORM_CONSTANT:
            if kind == "sampler":
                return "VK_DESCRIPTOR_TYPE_SAMPLER"
            if kind == "sampled_image":
                return "VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER"
            if kind == "image":
                dim = payload[1]
                sampled = payload[5]
                if dim == 6:  # SubpassData
                    return "VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT"
                if dim == 5:  # Buffer
                    return (
                        "VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER"
                        if sampled == 2
                        else "VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER"
                    )
                return (
                    "VK_DESCRIPTOR_TYPE_STORAGE_IMAGE"
                    if sampled == 2
                    else "VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE"
                )
        return None

    def input_type_info(tid: int) -> Tuple[int, int, str]:
        t = types.get(tid)
        if not t:
            return (1, 32, "unknown")
        kind, payload = t
        if kind == "float":
            return (1, payload, "float")
        if kind == "int":
            return (1, payload[0], "sint" if payload[1] == 1 else "uint")
        if kind == "vector":
            comp_tid, count = payload
            _, bits, num = input_type_info(comp_tid)
            return (count, bits, num)
        return (1, 32, "unknown")

    sets_map: Dict[int, List[Dict[str, Any]]] = {}
    push_constants: List[Dict[str, Any]] = []
    vertex_inputs: List[Dict[str, Any]] = []

    for var_id, (ptr_tid, storage_class) in variables.items():
        ptr_type = types.get(ptr_tid)
        if not ptr_type or ptr_type[0] != "pointer":
            continue
        pointee_tid = ptr_type[1][1]
        var_dec = decorations.get(var_id, {})
        var_name = names.get(var_id, "")

        if storage_class in (SC_UNIFORM, SC_STORAGE_BUFFER, SC_UNIFORM_CONSTANT):
            if DEC_BINDING not in var_dec:
                continue
            binding_num = var_dec[DEC_BINDING][0]
            set_num = var_dec[DEC_DESCRIPTOR_SET][0] if DEC_DESCRIPTOR_SET in var_dec else 0
            base_tid, count = unwrap_arrays(pointee_tid)
            desc_type = classify_descriptor(storage_class, base_tid)
            if not desc_type:
                continue
            sets_map.setdefault(set_num, []).append(
                {
                    "binding": binding_num,
                    "descriptor_type": desc_type,
                    "count": count,
                    "name": var_name,
                }
            )
        elif storage_class == SC_PUSH_CONSTANT:
            pt = types.get(pointee_tid)
            if pt and pt[0] == "struct":
                members = pt[1]
                offsets = []
                max_end = 0
                cur = 0
                for m_idx, m_tid in enumerate(members):
                    m_dec = member_decorations.get((pointee_tid, m_idx), {})
                    off = m_dec[DEC_OFFSET][0] if (DEC_OFFSET in m_dec and m_dec[DEC_OFFSET]) else cur
                    sz = type_byte_size(m_tid, m_dec)
                    offsets.append(off)
                    if off + sz > max_end:
                        max_end = off + sz
                    cur = off + sz
                pc_offset = min(offsets) if offsets else 0
                pc_size = max(0, max_end - pc_offset)
            else:
                pc_offset = 0
                pc_size = type_byte_size(pointee_tid)
            push_constants.append(
                {
                    "offset": pc_offset,
                    "size": pc_size,
                    "name": var_name,
                }
            )
        elif storage_class == SC_INPUT and stage == "vertex":
            if DEC_BUILTIN in var_dec:
                continue
            if iface_set and var_id not in iface_set:
                continue
            if DEC_LOCATION not in var_dec:
                continue
            loc = var_dec[DEC_LOCATION][0]
            comps, bits, num_type = input_type_info(pointee_tid)
            vertex_inputs.append(
                {
                    "location": loc,
                    "components": comps,
                    "component_bits": bits,
                    "numeric_type": num_type,
                    "format_hint": _format_hint(comps, bits, num_type),
                    "name": var_name,
                }
            )

    descriptor_sets = []
    for set_num in sorted(sets_map.keys()):
        bindings = sorted(sets_map[set_num], key=lambda b: (b["binding"], b["descriptor_type"], b["name"]))
        descriptor_sets.append({"set": set_num, "bindings": bindings})

    push_constants.sort(key=lambda p: (p["offset"], p["size"], p["name"]))
    vertex_inputs.sort(key=lambda v: (v["location"], v["name"]))

    return {
        "spirv_version": spirv_version,
        "stage": stage,
        "entry_point": entry_point_name,
        "descriptor_sets": descriptor_sets,
        "push_constants": push_constants,
        "vertex_inputs": vertex_inputs,
    }


def _strip_yaml_quotes(val: str) -> str:
    v = val.strip()
    if len(v) >= 2 and ((v[0] == '"' and v[-1] == '"') or (v[0] == "'" and v[-1] == "'")):
        return v[1:-1]
    return v


def _parse_spirv_reflect_yaml(yaml_text: str, spirv_version: str) -> Dict[str, Any]:
    """Parse `spirv-reflect -y -v 0` YAML output without requiring PyYAML."""
    stage = "unknown"
    entry_point = "main"
    descriptor_sets_map: Dict[int, List[Dict[str, Any]]] = {}
    push_constants: List[Dict[str, Any]] = []
    vertex_inputs: List[Dict[str, Any]] = []

    block_vars_by_anchor: Dict[str, Dict[str, Any]] = {}
    iface_vars_by_anchor: Dict[str, Dict[str, Any]] = {}
    desc_bindings_by_anchor: Dict[str, Dict[str, Any]] = {}
    module_pc_refs: List[str] = []
    module_in_refs: List[str] = []
    module_desc_refs: List[str] = []

    section = ""
    current_anchor = ""
    in_module = False
    module_sub = ""

    for raw_line in yaml_text.splitlines():
        if not raw_line.strip() or raw_line.lstrip().startswith("#") or raw_line.strip() in ("%YAML 1.1", "---", "..."):
            continue
        indent = len(raw_line) - len(raw_line.lstrip(" "))
        stripped = raw_line.strip()

        if indent == 0:
            key = stripped.split(":", 1)[0].strip()
            in_module = key == "module"
            module_sub = ""
            current_anchor = ""
            section = key
            continue

        if in_module:
            if indent == 2:
                m_kv = re.match(r"^([a-zA-Z0-9_]+):\s*(.*)$", stripped)
                if m_kv:
                    k, v = m_kv.group(1), m_kv.group(2).strip()
                    module_sub = k
                    v_nocomment = v.split("#", 1)[0].strip().rstrip(",")
                    if k == "entry_point_name" and v_nocomment:
                        entry_point = _strip_yaml_quotes(v_nocomment)
                    elif k == "spirv_execution_model" and v_nocomment.isdigit():
                        stage = EXEC_MODEL_TO_STAGE.get(int(v_nocomment), stage)
                    elif k == "shader_stage" and stage == "unknown" and v:
                        m_st = re.search(
                            r"(VK_SHADER_STAGE_[A-Z_]+_BIT|VERTEX|FRAGMENT|COMPUTE|GEOMETRY|TESSELLATION_CONTROL|TESSELLATION_EVALUATION)",
                            v,
                        )
                        if m_st:
                            stage = SPV_REFLECT_STAGE_TO_STAGE.get(m_st.group(1), stage)
                    elif v_nocomment == "[]":
                        module_sub = ""
            elif indent == 4 and stripped.startswith("- "):
                ref = stripped[2:].split("#", 1)[0].strip()
                if ref.startswith("*"):
                    ref_name = ref[1:].strip()
                    if module_sub == "push_constants":
                        module_pc_refs.append(ref_name)
                    elif module_sub == "input_variables":
                        module_in_refs.append(ref_name)
                    elif module_sub == "descriptor_bindings":
                        module_desc_refs.append(ref_name)
            continue

        if section in ("all_block_variables", "all_interface_variables", "all_descriptor_bindings"):
            target_map = {
                "all_block_variables": block_vars_by_anchor,
                "all_interface_variables": iface_vars_by_anchor,
                "all_descriptor_bindings": desc_bindings_by_anchor,
            }[section]
            if indent == 2 and stripped.startswith("- "):
                m_anc = re.match(r"^-\s*&([A-Za-z0-9_]+)", stripped)
                current_anchor = m_anc.group(1) if m_anc else ""
                if current_anchor:
                    target_map[current_anchor] = {}
                continue
            if not current_anchor:
                continue
            rec = target_map[current_anchor]
            if indent == 4:
                m_kv = re.match(r"^([a-zA-Z0-9_]+):\s*(.*)$", stripped)
                if m_kv:
                    k, v = m_kv.group(1), m_kv.group(2).strip()
                    if k == "array" and v.startswith("{"):
                        m_dc = re.search(r"dims_count:\s*(\d+)", v)
                        m_dims = re.search(r"dims:\s*\[([^\]]*)\]", v)
                        if m_dc:
                            rec["_array_dims_count"] = int(m_dc.group(1))
                        if m_dims:
                            rec["_array_dims"] = [int(x) for x in re.findall(r"\d+", m_dims.group(1))]
                    elif k not in ("members", "numeric"):
                        rec[k] = v

    def _clean_scalar(val: str) -> str:
        return _strip_yaml_quotes(val.split("#", 1)[0].strip().rstrip(","))

    # Materialize anchored records referenced by module
    for ref in module_desc_refs:
        rec = desc_bindings_by_anchor.get(ref)
        if not rec:
            continue
        set_num = int(_clean_scalar(rec.get("set", "0")))
        binding_num = int(_clean_scalar(rec.get("binding", "0")))
        raw_dt = rec.get("descriptor_type", "")
        m_vk = re.search(r"(VK_DESCRIPTOR_TYPE_[A-Z0-9_]+)", raw_dt)
        if m_vk:
            desc_type = m_vk.group(1)
        else:
            suffix = _clean_scalar(raw_dt).replace("SPV_REFLECT_DESCRIPTOR_TYPE_", "").strip()
            desc_type = SPV_REFLECT_DESC_TYPE_MAP.get(suffix, raw_dt)
        raw_cnt = _clean_scalar(rec.get("count", ""))
        if raw_cnt.isdigit():
            count = int(raw_cnt)
        else:
            dc = rec.get("_array_dims_count", 0)
            dims = rec.get("_array_dims", [])
            if dc > 0 and dims:
                count = 1
                for d in dims[:dc]:
                    count = 0 if d == 0 else count * d
            else:
                count = 1
        descriptor_sets_map.setdefault(set_num, []).append(
            {
                "binding": binding_num,
                "descriptor_type": desc_type,
                "count": count,
                "name": _clean_scalar(rec.get("name", "")),
            }
        )

    for ref in module_pc_refs:
        rec = block_vars_by_anchor.get(ref)
        if not rec:
            continue
        pc_off = int(_clean_scalar(rec.get("offset", "0")))
        raw_sz = int(_clean_scalar(rec.get("size", "0")))
        # Note: SPIRV-Reflect reports SpvReflectBlockVariable.size as total span
        # from 0 (end_offset), whereas VkPushConstantRange.size is (end - offset).
        pc_sz = (raw_sz - pc_off) if (pc_off > 0 and raw_sz >= pc_off) else raw_sz
        push_constants.append(
            {
                "offset": pc_off,
                "size": pc_sz,
                "name": _clean_scalar(rec.get("name", "")),
            }
        )

    if stage == "vertex":
        for ref in module_in_refs:
            rec = iface_vars_by_anchor.get(ref)
            if not rec:
                continue
            built_in = _clean_scalar(rec.get("built_in", "-1"))
            loc_raw = _clean_scalar(rec.get("location", ""))
            if (built_in in ("-1", "", "4294967295")) and loc_raw.isdigit():
                fmt = rec.get("format", "")
                m_fmt = re.search(r"(VK_FORMAT_[A-Z0-9_]+)", fmt)
                fmt_key = m_fmt.group(1) if m_fmt else ""
                comps, bits, num_type = VK_FORMAT_TO_INPUT_INFO.get(fmt_key, (1, 32, "unknown"))
                vertex_inputs.append(
                    {
                        "location": int(loc_raw),
                        "components": comps,
                        "component_bits": bits,
                        "numeric_type": num_type,
                        "format_hint": _format_hint(comps, bits, num_type),
                        "name": _clean_scalar(rec.get("name", "")),
                    }
                )

    descriptor_sets = []
    for set_num in sorted(descriptor_sets_map.keys()):
        bindings = sorted(
            descriptor_sets_map[set_num],
            key=lambda b: (b["binding"], b["descriptor_type"], b["name"]),
        )
        descriptor_sets.append({"set": set_num, "bindings": bindings})

    push_constants.sort(key=lambda p: (p["offset"], p["size"], p["name"]))
    vertex_inputs.sort(key=lambda v: (v["location"], v["name"]))

    return {
        "spirv_version": spirv_version,
        "stage": stage,
        "entry_point": entry_point,
        "descriptor_sets": descriptor_sets,
        "push_constants": push_constants,
        "vertex_inputs": vertex_inputs,
    }


def reflect_spirv_cli(spv_path: Path, data: bytes, cli_bin: str) -> Dict[str, Any]:
    """Invoke KhronosGroup/SPIRV-Reflect CLI (`spirv-reflect -y -v 0`)."""
    spirv_version, _, _ = parse_spirv_header(data)
    proc = subprocess.run(
        [cli_bin, "-y", "-v", "0", str(spv_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"spirv-reflect failed on {spv_path} (rc={proc.returncode}): {proc.stderr.strip()}"
        )
    return _parse_spirv_reflect_yaml(proc.stdout, spirv_version)


def find_spirv_reflect_bin(explicit: Optional[str] = None) -> Optional[str]:
    if explicit:
        return explicit if Path(explicit).is_file() else shutil.which(explicit)
    return shutil.which("spirv-reflect")


def reflect_file(
    spv_path: Path,
    root_dir: Path,
    backend: str = "auto",
    spirv_reflect_bin: Optional[str] = None,
) -> Tuple[Dict[str, Any], str]:
    """Reflect a single .spv file and return (entry_dict, backend_used)."""
    data = spv_path.read_bytes()
    sha256_hex = hashlib.sha256(data).hexdigest()
    shader_id = int(sha256_hex[:16], 16)

    cli = find_spirv_reflect_bin(spirv_reflect_bin) if backend in ("auto", "spirv-reflect") else None
    if backend == "spirv-reflect" and not cli:
        raise RuntimeError("spirv-reflect backend requested, but spirv-reflect binary was not found")

    if cli and backend in ("auto", "spirv-reflect"):
        info = reflect_spirv_cli(spv_path, data, cli)
        used = "spirv-reflect"
    else:
        info = reflect_spirv_python(data)
        used = "python"

    try:
        rel_path = spv_path.resolve().relative_to(root_dir.resolve()).as_posix()
    except ValueError:
        rel_path = spv_path.name

    layout_hash = compute_layout_hash(
        info["descriptor_sets"], info["push_constants"], info["stage"]
    )
    entry = {
        "shader_id": f"0x{shader_id:016x}",
        "shader_id_u64": shader_id,
        "path": rel_path,
        "sha256": sha256_hex,
        "size_bytes": len(data),
        "spirv_version": info["spirv_version"],
        "stage": info["stage"],
        "stage_bit": STAGE_TO_VK_BIT.get(info["stage"], 0),
        "entry_point": info["entry_point"],
        "layout_hash": f"0x{layout_hash:016x}",
        "layout_hash_u64": layout_hash,
        "descriptor_sets": info["descriptor_sets"],
        "push_constants": info["push_constants"],
        "vertex_inputs": info["vertex_inputs"],
    }
    return entry, used


def collect_spv_files(inputs: Sequence[Path]) -> Tuple[List[Path], Path]:
    files: List[Path] = []
    for p in inputs:
        if p.is_dir():
            files.extend(sorted(p.rglob("*.spv")))
        elif p.is_file():
            files.append(p)
        else:
            raise FileNotFoundError(f"Input path does not exist: {p}")
    # Deduplicate and sort deterministically by normalized path
    uniq = sorted({f.resolve() for f in files}, key=lambda x: x.as_posix().lower())
    if len(inputs) == 1 and inputs[0].is_dir():
        root = inputs[0].resolve()
    elif uniq:
        root = Path(os.path.commonpath([str(p.parent) for p in uniq]))
    else:
        root = Path.cwd()
    return uniq, root


def build_catalog(
    inputs: Sequence[Path],
    backend: str = "auto",
    spirv_reflect_bin: Optional[str] = None,
) -> Dict[str, Any]:
    spv_files, root_dir = collect_spv_files(inputs)
    entries: List[Dict[str, Any]] = []
    backends_used = set()

    for spv in spv_files:
        entry, used = reflect_file(spv, root_dir, backend=backend, spirv_reflect_bin=spirv_reflect_bin)
        entries.append(entry)
        backends_used.add(used)

    # Sort deterministically by (path, sha256)
    entries.sort(key=lambda e: (e["path"], e["sha256"]))

    # Deduplicated layout signatures for descriptor set / pipeline layout cache
    layouts_by_hash: Dict[str, Dict[str, Any]] = {}
    for e in entries:
        lh = e["layout_hash"]
        if lh not in layouts_by_hash:
            layouts_by_hash[lh] = {
                "layout_hash": lh,
                "stage": e["stage"],
                "stage_bit": e["stage_bit"],
                "descriptor_sets": e["descriptor_sets"],
                "push_constants": e["push_constants"],
            }

    layout_signatures = [layouts_by_hash[k] for k in sorted(layouts_by_hash.keys())]

    return {
        "schema_version": SCHEMA_VERSION,
        "backend": ",".join(sorted(backends_used)) if backends_used else backend,
        "shader_count": len(entries),
        "layout_signature_count": len(layout_signatures),
        "shaders": entries,
        "layout_signatures": layout_signatures,
    }


def render_cpp_header(catalog: Dict[str, Any], namespace: str = "native_pass::catalog") -> str:
    """Render a deterministic, self-contained C++ constexpr header for NativePassVkBackend."""
    bindings_flat: List[Tuple[int, int, int, int, int]] = []
    pcs_flat: List[Tuple[int, int, int]] = []
    vinputs_flat: List[Tuple[int, int, int]] = []
    shader_rows: List[Tuple[int, int, int, int, int, int, int, int, int]] = []

    for s in catalog["shaders"]:
        stage_bit = int(s["stage_bit"])
        b_off = len(bindings_flat)
        for ds in s["descriptor_sets"]:
            set_num = int(ds["set"])
            for b in ds["bindings"]:
                dt_val = VK_DESCRIPTOR_TYPE_VALUES.get(b["descriptor_type"], 0)
                bindings_flat.append((set_num, int(b["binding"]), dt_val, int(b["count"]), stage_bit))
        b_cnt = len(bindings_flat) - b_off

        pc_off = len(pcs_flat)
        for pc in s["push_constants"]:
            pcs_flat.append((int(pc["offset"]), int(pc["size"]), stage_bit))
        pc_cnt = len(pcs_flat) - pc_off

        vi_off = len(vinputs_flat)
        for vi in s["vertex_inputs"]:
            vinputs_flat.append((int(vi["location"]), int(vi["components"]), int(vi["component_bits"])))
        vi_cnt = len(vinputs_flat) - vi_off

        shader_rows.append(
            (
                int(s["shader_id_u64"]),
                stage_bit,
                b_off,
                b_cnt,
                pc_off,
                pc_cnt,
                vi_off,
                vi_cnt,
                int(s["layout_hash_u64"]),
            )
        )

    lines: List[str] = [
        "// Auto-generated by tools/native_pass/build_catalog.py (DO NOT EDIT).",
        "// Offline SPIR-V reflection catalog for NativePassVkBackend (L1).",
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        f"namespace {namespace} {{",
        "",
        f"inline constexpr std::uint32_t kSchemaVersion = {catalog['schema_version']}u;",
        "",
        "struct DescriptorBindingDesc {",
        "    std::uint32_t set;",
        "    std::uint32_t binding;",
        "    std::uint32_t vk_descriptor_type;",
        "    std::uint32_t count;",
        "    std::uint32_t stage_flags;",
        "};",
        "",
        "struct PushConstantRangeDesc {",
        "    std::uint32_t offset;",
        "    std::uint32_t size;",
        "    std::uint32_t stage_flags;",
        "};",
        "",
        "struct VertexInputDesc {",
        "    std::uint32_t location;",
        "    std::uint32_t components;",
        "    std::uint32_t component_bits;",
        "};",
        "",
        "struct ShaderCatalogEntry {",
        "    std::uint64_t shader_id;",
        "    std::uint32_t stage_flag;",
        "    std::uint32_t binding_offset;",
        "    std::uint32_t binding_count;",
        "    std::uint32_t push_constant_offset;",
        "    std::uint32_t push_constant_count;",
        "    std::uint32_t vertex_input_offset;",
        "    std::uint32_t vertex_input_count;",
        "    std::uint64_t layout_hash;",
        "};",
        "",
    ]

    def emit_array(type_name: str, var_name: str, rows: Sequence[Tuple[Any, ...]], fmt_fn) -> None:
        if not rows:
            lines.append(f"inline constexpr std::size_t {var_name}Count = 0u;")
            lines.append(f"inline constexpr {type_name}* {var_name} = nullptr;")
            lines.append("")
            return
        lines.append(f"inline constexpr std::size_t {var_name}Count = {len(rows)}u;")
        lines.append(f"inline constexpr std::array<{type_name}, {len(rows)}> {var_name} = {{{{")
        for r in rows:
            lines.append(f"    {fmt_fn(r)},")
        lines.append("}};")
        lines.append("")

    emit_array(
        "DescriptorBindingDesc",
        "kBindings",
        bindings_flat,
        lambda r: f"{{{r[0]}u, {r[1]}u, {r[2]}u, {r[3]}u, 0x{r[4]:x}u}}",
    )
    emit_array(
        "PushConstantRangeDesc",
        "kPushConstants",
        pcs_flat,
        lambda r: f"{{{r[0]}u, {r[1]}u, 0x{r[2]:x}u}}",
    )
    emit_array(
        "VertexInputDesc",
        "kVertexInputs",
        vinputs_flat,
        lambda r: f"{{{r[0]}u, {r[1]}u, {r[2]}u}}",
    )
    emit_array(
        "ShaderCatalogEntry",
        "kShaders",
        shader_rows,
        lambda r: (
            f"{{0x{r[0]:016x}ull, 0x{r[1]:x}u, {r[2]}u, {r[3]}u, "
            f"{r[4]}u, {r[5]}u, {r[6]}u, {r[7]}u, 0x{r[8]:016x}ull}}"
        ),
    )

    lines.extend(
        [
            "inline constexpr const ShaderCatalogEntry* FindShaderById(std::uint64_t shader_id) noexcept {",
            "    for (std::size_t i = 0; i < kShadersCount; ++i) {",
            "        if (kShaders[i].shader_id == shader_id) {",
            "            return &kShaders[i];",
            "        }",
            "    }",
            "    return nullptr;",
            "}",
            "",
            f"}}  // namespace {namespace}",
            "",
        ]
    )
    return "\n".join(lines)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build deterministic offline SPIR-V reflection catalog for NativePassVkBackend."
    )
    parser.add_argument(
        "inputs",
        nargs="+",
        type=Path,
        help="One or more .spv files or directories containing .spv files.",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        required=True,
        help="Output catalog.json path.",
    )
    parser.add_argument(
        "--cpp-header",
        type=Path,
        default=None,
        help="Optional output C++ header path for NativePassVkBackend.",
    )
    parser.add_argument(
        "--backend",
        choices=("auto", "spirv-reflect", "python"),
        default="auto",
        help="Reflection backend (default: auto).",
    )
    parser.add_argument(
        "--spirv-reflect-bin",
        type=str,
        default=None,
        help="Explicit path to spirv-reflect executable.",
    )
    args = parser.parse_args(argv)

    catalog = build_catalog(
        args.inputs,
        backend=args.backend,
        spirv_reflect_bin=args.spirv_reflect_bin,
    )

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(catalog, indent=2, sort_keys=False) + "\n",
        encoding="utf-8",
        newline="\n",
    )

    if args.cpp_header is not None:
        args.cpp_header.parent.mkdir(parents=True, exist_ok=True)
        args.cpp_header.write_text(
            render_cpp_header(catalog),
            encoding="utf-8",
            newline="\n",
        )

    print(
        f"catalog ok: shaders={catalog['shader_count']} "
        f"layouts={catalog['layout_signature_count']} backend={catalog['backend']}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
