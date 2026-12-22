#!/usr/bin/env python3
"""Re-lift, diff-verify, assemble, and link F2b corpus variants into a Switch 2 NRO."""

from __future__ import annotations

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
import difflib
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from audit_isa import flagm2_counts
from rewrite_flagm2 import rewrite

DEVKIT_AS = "/opt/devkitpro/devkitA64/bin/aarch64-none-elf-as"
ELF2NRO = "/opt/devkitpro/tools/bin/elf2nro"
WIN_GO = Path("/mnt/c/Program Files/Go/bin/go.exe")

_HOSTCTX_OLD_RE = [
    re.compile(r"^\s*stp\s+x16,\s*x30,\s*\[sp,\s*#-16\]!\s*$"),
    re.compile(r"^\s*bl\s+_recomp_guest_context_v2\s*$"),
    re.compile(r"^\s*mov\s+(x\d+),\s*x16\s*$"),
    re.compile(r"^\s*ldp\s+x16,\s*x30,\s*\[sp\],\s*#16\s*$"),
]
_HOSTCTX_OLD_X16_RE = [
    re.compile(r"^\s*str\s+x30,\s*\[sp,\s*#-16\]!\s*$"),
    re.compile(r"^\s*bl\s+_recomp_guest_context_v2\s*$"),
    re.compile(r"^\s*ldr\s+x30,\s*\[sp\],\s*#16\s*$"),
]
_Q_STACK_RE = re.compile(
    r"^\s*(?:str|ldr)\s+q(?:1[6-9]|2\d|3[01]),\s*(?:\[sp(?:,\s*#-?16)?\]!?|\[sp\],\s*#16)\s*$"
    r"|^\s*(?:stp|ldp)\s+q(?:1[6-9]|2\d|3[01]),\s*q(?:1[6-9]|2\d|3[01]),\s*(?:\[sp(?:,\s*#-?32)?\]!?|\[sp\],\s*#32)\s*$"
)
_SCRATCH_REG_RE = re.compile(r"\b([bhsqdv])(1[6-9]|2\d|3[01])\b")
_SYMBOL_RE = re.compile(r"^(?:\.globl\s+\S+|_fn_0x[0-9a-f]+:|L_fn_0x[0-9a-f]+_loc_0x[0-9a-f]+:)$")
_GUEST_INST_RE = re.compile(r"^    // 0x[0-9a-f]+: ")
_Q_PAIR_SAVE_RE = re.compile(r"^    stp q(1[6-9]|2\d|3[01]), q(1[6-9]|2\d|3[01]), \[sp, #-32\]!$")
_Q_SINGLE_SAVE_RE = re.compile(r"^    str q(1[6-9]|2\d|3[01]), \[sp, #-16\]!$")


def run_cmd(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    proc = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)
    if proc.returncode != 0:
        raise RuntimeError(
            f"command failed ({proc.returncode}): {' '.join(cmd)}\n"
            f"stdout:\n{proc.stdout[-2000:]}\nstderr:\n{proc.stderr[-2000:]}"
        )


def build_relifter(ps4recomp_dir: Path, bin_path: Path) -> Path:
    bin_path.parent.mkdir(parents=True, exist_ok=True)
    go_bin = shutil.which("go")
    if go_bin:
        env = os.environ.copy()
        env["GOOS"] = "linux"
        env["GOARCH"] = "amd64"
        run_cmd([go_bin, "build", "-o", str(bin_path), "./cmd/t2213"], cwd=ps4recomp_dir, env=env)
        return bin_path
    if WIN_GO.exists():
        win_dir = subprocess.check_output(["wslpath", "-w", str(ps4recomp_dir)], text=True).strip()
        with tempfile.NamedTemporaryFile(prefix="t2213_f2b_", delete=False) as tf:
            tmp_path = Path(tf.name)
        win_tmp = subprocess.check_output(["wslpath", "-w", str(tmp_path)], text=True).strip()
        env = os.environ.copy()
        env["GOOS"] = "linux"
        env["GOARCH"] = "amd64"
        env["WSLENV"] = "GOOS:GOARCH"
        try:
            run_cmd([str(WIN_GO), "-C", win_dir, "build", "-o", win_tmp, "./cmd/t2213"], env=env)
            shutil.copy2(tmp_path, bin_path)
            bin_path.chmod(0o755)
        finally:
            tmp_path.unlink(missing_ok=True)
        return bin_path
    raise RuntimeError("neither 'go' nor '/mnt/c/Program Files/Go/bin/go.exe' found")


def _match_hostctx_block(old_lines: list[str], oi: int, new_lines: list[str], ni: int) -> tuple[int, int] | None:
    if ni + 11 > len(new_lines):
        return None
    old_consumed = 0
    reg = None
    if oi + 4 <= len(old_lines) and all(_HOSTCTX_OLD_RE[k].match(old_lines[oi + k]) for k in range(4)):
        reg = _HOSTCTX_OLD_RE[2].match(old_lines[oi + 2]).group(1)
        old_consumed = 4
    elif oi + 3 <= len(old_lines) and all(_HOSTCTX_OLD_X16_RE[k].match(old_lines[oi + k]) for k in range(3)):
        reg = "x16"
        old_consumed = 3
    else:
        return None
    expected_new = [
        re.compile(rf"^\s*mrs\s+{reg},\s*tpidrro_el0\s*$"),
        re.compile(rf"^\s*ldr\s+{reg},\s*\[{reg},\s*#504\]\s*$"),
        re.compile(rf"^\s*add\s+{reg},\s*{reg},\s*#:tprel_hi12:lift_host_active_context_v2\s*$"),
        re.compile(rf"^\s*add\s+{reg},\s*{reg},\s*#:tprel_lo12_nc:lift_host_active_context_v2\s*$"),
        re.compile(rf"^\s*ldr\s+{reg},\s*\[{reg}\]\s*$"),
        re.compile(rf"^\s*cbnz\s+{reg},\s*(L_hostctx_ok_\d+)\s*$"),
        re.compile(rf"^\s*mrs\s+{reg},\s*tpidrro_el0\s*$"),
        re.compile(rf"^\s*ldr\s+{reg},\s*\[{reg},\s*#504\]\s*$"),
        re.compile(rf"^\s*add\s+{reg},\s*{reg},\s*#:tprel_hi12:lift_host_main_context_v2\s*$"),
        re.compile(rf"^\s*add\s+{reg},\s*{reg},\s*#:tprel_lo12_nc:lift_host_main_context_v2\s*$"),
        None,
    ]
    label = None
    for idx, rx in enumerate(expected_new):
        line = new_lines[ni + idx]
        if idx == 5:
            m = rx.match(line)
            if not m:
                return None
            label = m.group(1)
        elif idx == 10:
            if line.strip() != f"{label}:":
                return None
        elif not rx.match(line):
            return None
    return (old_consumed, 11)


def _normalize_scratch(line: str) -> str:
    return _SCRATCH_REG_RE.sub(r"\1<SCRATCH>", line)


def _split_q_spills(lines: list[str]) -> tuple[set[str], str] | None:
    saved = set()
    start, end = 0, len(lines)
    while end and not lines[end - 1].strip():
        end -= 1
    while start < end:
        if pair := _Q_PAIR_SAVE_RE.fullmatch(lines[start]):
            first, second = pair.groups()
            if int(first) >= int(second):
                return None
            regs = {first, second}
            restore = f"    ldp q{first}, q{second}, [sp], #32"
        elif single := _Q_SINGLE_SAVE_RE.fullmatch(lines[start]):
            regs = {single[1]}
            restore = f"    ldr q{single[1]}, [sp], #16"
        else:
            break
        if start + 1 >= end or lines[end - 1] != restore or saved & regs:
            return None
        saved.update(regs)
        start += 1
        end -= 1
    return saved, "\n".join(lines[start:end])


def _match_partial_q_spill(old: list[str], new: list[str]) -> bool:
    old_spills = _split_q_spills(old)
    new_spills = _split_q_spills(new)
    if not old_spills or not new_spills:
        return False
    old_saved, old_body = old_spills
    new_saved, new_body = new_spills
    if not new_saved or not new_saved < old_saved:
        return False
    if re.search(r"\b(?:sp|wsp)\b", old_body):
        return False
    old_operands = _SCRATCH_REG_RE.findall(old_body)
    new_operands = _SCRATCH_REG_RE.findall(new_body)
    if len(old_operands) != len(new_operands):
        return False
    old_regs = {number for _, number in old_operands}
    dropped = old_saved - new_saved
    if not dropped <= old_regs:
        return False
    fixed_regs = (old_regs | old_saved) - dropped
    renames = {}
    for (_, before), (_, after) in zip(old_operands, new_operands):
        if before == after and before not in dropped:
            continue
        if before not in dropped or after in fixed_regs:
            return False
        if renames.setdefault(before, after) != after:
            return False
    if len(set(renames.values())) != len(renames):
        return False
    return new_body == _SCRATCH_REG_RE.sub(
        lambda match: match[1] + renames.get(match[2], match[2]),
        old_body,
    )


def _align_partial_q_spills(old: list[str], new: list[str]) -> list[str]:
    old_starts = [i for i, line in enumerate(old) if _GUEST_INST_RE.match(line)]
    new_starts = [i for i, line in enumerate(new) if _GUEST_INST_RE.match(line)]
    if [old[i] for i in old_starts] != [new[i] for i in new_starts]:
        return new
    aligned = new.copy()
    old_ends = [*old_starts[1:], len(old)]
    new_ends = [*new_starts[1:], len(new)]
    # Work backwards because replacing a spill can change the slice length.
    for oi, ni, old_end, new_end in reversed(list(zip(old_starts, new_starts, old_ends, new_ends))):
        if ni + 1 == new_end or not (
            _Q_SINGLE_SAVE_RE.fullmatch(new[ni + 1]) or _Q_PAIR_SAVE_RE.fullmatch(new[ni + 1])
        ):
            continue
        if _match_partial_q_spill(old[oi + 1:old_end], new[ni + 1:new_end]):
            aligned[ni + 1:new_end] = old[oi + 1:old_end]
    return aligned


def verify_chunk_diff(
    chunk: str,
    base_s: Path,
    new_s: Path,
    base_jt: Path,
    new_jt: Path,
    allow_hostctx: bool,
    allow_ymm: bool,
) -> None:
    if json.loads(base_jt.read_text()) != json.loads(new_jt.read_text()):
        raise AssertionError(f"{chunk}: jump-tables.json mismatch")

    base_lines = base_s.read_text().splitlines()
    new_lines = new_s.read_text().splitlines()

    base_anchors = [i for i, line in enumerate(base_lines) if _SYMBOL_RE.match(line)]
    new_anchors = [i for i, line in enumerate(new_lines) if _SYMBOL_RE.match(line)]
    if [base_lines[i] for i in base_anchors] != [new_lines[i] for i in new_anchors]:
        raise AssertionError(
            f"{chunk}: symbol/label sequence mismatch ({len(base_anchors)} vs {len(new_anchors)})"
        )

    # Verified labels delimit the instruction sequences that may change.
    # Matching an entire chunk compares each repeated instruction across functions.
    base_start = new_start = 0
    for base_end, new_end in zip([*base_anchors, len(base_lines)], [*new_anchors, len(new_lines)]):
        verify_instruction_diff(
            chunk, base_lines[base_start:base_end], new_lines[new_start:new_end],
            base_start, new_start, allow_hostctx, allow_ymm,
        )
        base_start, new_start = base_end + 1, new_end + 1


def verify_instruction_diff(
    chunk: str, base_lines: list[str], new_lines: list[str],
    base_start: int, new_start: int, allow_hostctx: bool, allow_ymm: bool,
) -> None:
    if base_lines == new_lines:
        return
    if allow_ymm:
        new_lines = _align_partial_q_spills(base_lines, new_lines)
    sm = difflib.SequenceMatcher(None, base_lines, new_lines, autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            continue
        old_blk = base_lines[i1:i2]
        new_blk = new_lines[j1:j2]
        oi, ni = 0, 0
        while oi < len(old_blk) or ni < len(new_blk):
            if oi < len(old_blk) and old_blk[oi].strip() == "":
                oi += 1
                continue
            if ni < len(new_blk) and new_blk[ni].strip() == "":
                ni += 1
                continue
            if allow_hostctx:
                matched = _match_hostctx_block(old_blk, oi, new_blk, ni)
                if matched:
                    oi += matched[0]
                    ni += matched[1]
                    continue
            if allow_ymm and oi < len(old_blk) and _Q_STACK_RE.match(old_blk[oi]):
                oi += 1
                continue
            if (
                allow_ymm
                and oi < len(old_blk)
                and ni < len(new_blk)
                and _normalize_scratch(old_blk[oi]) == _normalize_scratch(new_blk[ni])
            ):
                oi += 1
                ni += 1
                continue
            raise AssertionError(
                f"{chunk}: unexpected diff at base:{base_start + i1 + oi + 1} / new:{new_start + j1 + ni + 1}\n"
                f"  old: {old_blk[oi] if oi < len(old_blk) else '<EOF>'}\n"
                f"  new: {new_blk[ni] if ni < len(new_blk) else '<EOF>'}"
            )


def verify_no_flagm2(path: Path) -> None:
    counts = flagm2_counts(path)
    if any(counts.values()):
        raise RuntimeError(f"{path}: forbidden FlagM2 opcodes: {counts}")


def process_chunk(
    chunk: str,
    input_s: Path,
    base_jt: Path,
    relifter: Path,
    guest_image: Path,
    extra_flags: list[str],
    work_dir: Path,
    macho_script: Path,
    allow_hostctx: bool,
    allow_ymm: bool,
    skip_diff_verify: bool = False,
) -> tuple[str, Path]:
    emit_dir = work_dir / "emitted" / chunk
    emit_dir.mkdir(parents=True, exist_ok=True)
    run_cmd([str(relifter), "-tso=false", *extra_flags, str(guest_image), str(input_s), str(emit_dir)])

    new_s = emit_dir / f"{chunk}.s"
    new_jt = emit_dir / "jump-tables.json"
    if not skip_diff_verify:
        verify_chunk_diff(chunk, input_s, new_s, base_jt, new_jt, allow_hostctx, allow_ymm)

    problems = []
    rewritten = rewrite(new_s.read_text(encoding="utf-8"), chunk, Counter(), problems)
    if problems:
        raise RuntimeError(f"{chunk}: FlagM2 rewrite failed: " + "\n".join(problems[:20]))
    safe_s = work_dir / "flagm2-free" / new_s.name
    safe_s.parent.mkdir(parents=True, exist_ok=True)
    safe_s.write_text(rewritten, encoding="utf-8")

    elf_s = work_dir / "elf" / f"{chunk}.s"
    elf_s.parent.mkdir(parents=True, exist_ok=True)
    run_cmd(["python3", str(macho_script), str(safe_s), str(elf_s)])

    obj_o = work_dir / "obj" / f"{chunk}.o"
    obj_o.parent.mkdir(parents=True, exist_ok=True)
    partial_o = obj_o.with_suffix(".o.tmp")
    try:
        run_cmd([DEVKIT_AS, "-march=armv8.5-a", str(elf_s), "-o", str(partial_o)])
        verify_no_flagm2(partial_o)
        partial_o.replace(obj_o)
    finally:
        partial_o.unlink(missing_ok=True)
    return chunk, obj_o


def link_nro(
    repo: Path,
    control_build_dir: Path,
    work_dir: Path,
    out_nro: Path,
    chunk_objs: dict[str, Path],
    *,
    inline_host_ctx: bool = False,
    ps4recomp_dir: Path | None = None,
    extra_flags: list[str] | None = None,
) -> None:
    cfg_inputs_path = control_build_dir / "configured-inputs.json"
    archive_receipt_path = control_build_dir / "archive-receipt.json"
    if not cfg_inputs_path.exists():
        raise FileNotFoundError(f"missing {cfg_inputs_path}")
    if not archive_receipt_path.exists():
        raise FileNotFoundError(f"missing {archive_receipt_path}")

    m = json.loads(cfg_inputs_path.read_text())
    archive = json.loads(archive_receipt_path.read_text())
    units = {u["name"]: u for u in m["units"]}
    noncorpus = repo / "build" / "noncorpus"
    link = json.loads((noncorpus / "link.json").read_text())
    providers = json.loads((noncorpus / "providers.json").read_text())

    link_dir = work_dir / "link"
    link_dir.mkdir(parents=True, exist_ok=True)
    switch_elf = link_dir / "switch.elf"
    switch_nx2 = link_dir / "switch-nx2.elf"
    switch_map = link_dir / "switch.map"

    cmd: list[str] = []
    replaced = 0
    for token in link["tokens"]:
        variant_flag = token.get("variant_flag")
        if variant_flag and m.get("variant", {}).get(variant_flag) != "ON":
            continue
        if "option" in token:
            cmd.append(token["option"])
        elif "unit" in token:
            role = m.get("link_role_map", {}).get(token["unit"], token["unit"])
            cmd.append(units[role]["object"])
        elif "corpus" in token:
            stem = Path(token["corpus"]).stem
            if stem in chunk_objs:
                cmd.append(str(chunk_objs[stem]))
                replaced += 1
            else:
                cmd.append(token["corpus"])
        elif "provider" in token:
            cmd.append(providers["providers"][token["provider"]]["path"])
        elif "archive" in token:
            cmd.append(archive["archive"])
        elif "map" in token:
            cmd.append(f"-Wl,-Map,{switch_map}")
        elif "elf" in token:
            cmd.append(str(switch_elf))
        else:
            raise AssertionError(f"unknown link token: {token}")

    env = os.environ.copy()
    link_env_path = repo / "build" / "noncorpus" / "link-command.json"
    if link_env_path.exists():
        env.update(json.loads(link_env_path.read_text()).get("env", {}))

    run_cmd(cmd, env=env)
    run_cmd(["python3", str(repo / "scripts" / "patch_replay_libgcc.py"), str(switch_elf), str(switch_nx2)])
    if m.get("variant", {}).get("ctx_inline") == "ON" and not inline_host_ctx:
        run_cmd(["python3", str(repo / "tools" / "patch_ctx_inline.py"), str(switch_nx2)])

    verify_no_flagm2(switch_nx2)
    nacp = control_build_dir / "F4.nacp"
    if not nacp.exists():
        nacp = _resolve_data_root(repo) / "out" / "t3613" / "RESTORED" / "F4.nacp"
    out_nro.parent.mkdir(parents=True, exist_ok=True)
    run_cmd([ELF2NRO, str(switch_nx2), str(out_nro), f"--nacp={nacp}"])
    run_cmd(["python3", str(repo / "scripts" / "check_nro.py"), str(out_nro), str(switch_nx2)])

    write_f2b_corpus_metadata(
        control_build_dir=control_build_dir,
        out_nro=out_nro,
        ps4recomp_dir=ps4recomp_dir,
        extra_flags=extra_flags or [],
    )
    print(f"PASS link+check_nro replaced_corpus={replaced} nro={out_nro}", flush=True)


def _git_short_head(repo_dir: Path | None) -> str:
    if repo_dir is None or not repo_dir.exists():
        return ""
    res = subprocess.run(
        ["git", "-C", str(repo_dir), "rev-parse", "--short", "HEAD"],
        capture_output=True,
        text=True,
    )
    return res.stdout.strip() if res.returncode == 0 else ""


def _nro_hashes(nro_path: Path) -> tuple[str, str]:
    data = nro_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    build_id = data[0x40:0x50].hex() if len(data) >= 0x50 else ""
    return sha256, build_id


def write_f2b_corpus_metadata(
    *,
    control_build_dir: Path,
    out_nro: Path,
    ps4recomp_dir: Path | None,
    extra_flags: list[str],
) -> None:
    cfg_inputs_path = control_build_dir / "configured-inputs.json"
    if not cfg_inputs_path.exists():
        return

    variant_name = out_nro.parent.name
    sha256, build_id = _nro_hashes(out_nro)
    override_meta = {
        "ps4recomp_dir": str(ps4recomp_dir) if ps4recomp_dir is not None else "",
        "ps4recomp_commit": _git_short_head(ps4recomp_dir),
        "extra_flags": list(extra_flags),
        "control_build_dir": str(control_build_dir),
        "nro": str(out_nro),
        "sha256": sha256,
        "build_id": build_id,
    }

    cfg_data = json.loads(cfg_inputs_path.read_text(encoding="utf-8"))
    variant = dict(cfg_data.get("variant") or {})

    dest_cfg = out_nro.parent / "configured-inputs.json"
    if dest_cfg.resolve() != cfg_inputs_path.resolve():
        variant["name"] = variant_name
        cfg_data["variant"] = variant
        cfg_data["f2b_corpus_override"] = override_meta
        dest_cfg.write_text(json.dumps(cfg_data, indent=2) + "\n", encoding="utf-8")

    src_batch = control_build_dir.parent / "batch.json"
    dest_batch = out_nro.parent.parent / "batch.json"
    if src_batch.exists() and dest_batch.resolve() != src_batch.resolve():
        batch_data = json.loads(src_batch.read_text(encoding="utf-8"))
        selected = list(batch_data.get("selected_variants") or [])
        if variant_name not in selected:
            selected.append(variant_name)
        batch_data["selected_variants"] = selected
        for key in ("draw_pipe", "fixed_cores", "overlap_diagnostic", "present_trace", "early_flip"):
            if (key not in batch_data or batch_data[key] is None or batch_data[key] == "") and key in variant:
                batch_data[key] = variant[key]
        batch_data["f2b_corpus_override"] = override_meta
        dest_batch.write_text(json.dumps(batch_data, indent=2) + "\n", encoding="utf-8")


def _resolve_data_root(repo: Path) -> Path:
    candidates = [repo]
    if len(repo.parents) >= 4 and repo.parents[1].name == "worktrees" and repo.parents[2].name == ".relevo":
        candidates.append(repo.parents[3])
    candidates.append(Path("/mnt/v/masseffect/me1-sw2"))
    for cand in candidates:
        if (cand / "out" / "lift" / "guest_image.bin").exists():
            return cand
    return repo


def check_min_free_c_gb(min_free_c_gb: float, path: str = "/mnt/c") -> None:
    """Fail early if free space on /mnt/c is below min_free_c_gb GiB."""
    free_bytes = shutil.disk_usage(path).free
    required_bytes = min_free_c_gb * 1024**3
    if free_bytes <= required_bytes:
        raise RuntimeError(
            f"insufficient free space on {path}: {free_bytes / 1024**3:.2f} GiB <= {min_free_c_gb} GiB"
        )


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--ps4recomp-dir", type=Path, required=True)
    ap.add_argument("--extra-flags", default="", help="Comma-separated relifter flags, e.g. -inline-host-ctx,-ymm-mask-scratch")
    ap.add_argument("--work-dir", type=Path, required=True)
    ap.add_argument("--control-build-dir", type=Path, required=True)
    ap.add_argument("--out-nro", type=Path, required=True)
    ap.add_argument("--only-chunks", default="", help="Comma-separated chunk names (e.g. code_257); skips link unless --link")
    ap.add_argument("--link", action="store_true", help="Force link even when --only-chunks is set")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--resume", action="store_true", help="Reuse nonempty objects from the same inputs and flags")
    ap.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    ap.add_argument("--guest-image", type=Path, default=None)
    ap.add_argument("--corpus-emitted-dir", type=Path, default=None)
    ap.add_argument("--skip-diff-verify", action="store_true", help="Skip diff verification against base corpus")
    ap.add_argument("--min-free-c-gb", type=float, default=25.0, help="Minimum free space in GiB on /mnt/c (default: 25.0)")
    raw_argv = []
    i = 0
    argv = sys.argv[1:]
    while i < len(argv):
        if argv[i] == "--extra-flags" and i + 1 < len(argv):
            raw_argv.append(f"--extra-flags={argv[i + 1]}")
            i += 2
        else:
            raw_argv.append(argv[i])
            i += 1
    args = ap.parse_args(raw_argv)
    check_min_free_c_gb(args.min_free_c_gb)

    repo = args.repo.resolve()
    data_root = _resolve_data_root(repo)
    work_dir = args.work_dir.resolve()
    guest_image = (args.guest_image or (data_root / "out" / "lift" / "guest_image.bin")).resolve()
    corpus_dir = (args.corpus_emitted_dir or (data_root / "out" / "t2354-f41" / "emitted")).resolve()
    macho_script = repo / "tools" / "macho_asm_to_elf.py"

    extra_flags = [f.strip() for f in args.extra_flags.split(",") if f.strip()]
    allow_hostctx = "-inline-host-ctx" in extra_flags or "--inline-host-ctx" in extra_flags
    allow_ymm = "-ymm-mask-scratch" in extra_flags or "--ymm-mask-scratch" in extra_flags

    t0 = time.monotonic()
    if args.only_chunks.strip():
        requested = (part.strip() for part in args.only_chunks.split(","))
        chunks = list(dict.fromkeys(f"code_{c}" if c.isdecimal() else c for c in requested if c))
    else:
        chunks = sorted(p.name for p in corpus_dir.iterdir() if p.is_dir() and p.name.startswith("code_"))
    if not chunks:
        raise RuntimeError(f"no chunks found in {corpus_dir}")

    chunk_objs: dict[str, Path] = {}
    if args.resume:
        for chunk in chunks:
            obj_o = work_dir / "obj" / f"{chunk}.o"
            if obj_o.is_file() and obj_o.stat().st_size > 0 and not any(flagm2_counts(obj_o).values()):
                chunk_objs[chunk] = obj_o
    pending = [chunk for chunk in chunks if chunk not in chunk_objs]
    if args.resume:
        print(f"RESUME skipped={len(chunk_objs)} pending={len(pending)}", flush=True)
    if pending:
        relifter = build_relifter(args.ps4recomp_dir.resolve(), work_dir / "bin" / "t2213")
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            futs = [
                pool.submit(
                    process_chunk,
                    c,
                    corpus_dir / c / f"{c}.s",
                    corpus_dir / c / "jump-tables.json",
                    relifter,
                    guest_image,
                    extra_flags,
                    work_dir,
                    macho_script,
                    allow_hostctx,
                    allow_ymm,
                    args.skip_diff_verify,
                )
                for c in pending
            ]
            for completed, fut in enumerate(as_completed(futs), start=1):
                c, obj_o = fut.result()
                chunk_objs[c] = obj_o
                if completed % 20 == 0:
                    elapsed = time.monotonic() - t0
                    print(f"PROGRESS chunks={len(chunk_objs)}/{len(chunks)} elapsed={elapsed:.1f}s", flush=True)

    print(f"PASS relift+verify+asm chunks={len(chunk_objs)} axflag=0 xaflag=0 "
          f"elapsed={time.monotonic() - t0:.1f}s", flush=True)
    if args.only_chunks.strip() and not args.link:
        print("SKIP link (--only-chunks)", flush=True)
        return

    link_nro(
        repo, args.control_build_dir.resolve(), work_dir, args.out_nro.resolve(), chunk_objs,
        inline_host_ctx=allow_hostctx,
        ps4recomp_dir=args.ps4recomp_dir.resolve(),
        extra_flags=extra_flags,
    )


if __name__ == "__main__":
    main()
