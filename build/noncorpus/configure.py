"""Prepare source-based incremental Ninja graph; no corpus generation or task objects."""
import argparse, hashlib, io, json, os, re, shlex, shutil, subprocess, sys, tarfile
from pathlib import Path

import object_cache

SHADER_CACHE_MANUAL_VER = "v1"
SHADER_CACHE_INPUT_FILES = (
    'renderer/base133/base/video_core/renderer_vulkan/vk_pipeline_serialization.cpp',
    'renderer/base133/layers/01/t8_cache_io.h',
    'renderer/base133/layers/01/t8_cache_identity.h',
)
SHADER_CACHE_KEY_SOURCES = {
    'renderer/base133/layers/01/backend.cpp',
    'renderer/base133/base/platform.cpp',
    'renderer/base133/base/video_core/renderer_vulkan/vk_pipeline_serialization.cpp',
    'renderer/base133/base/video_core/renderer_vulkan/vk_pipeline_cache.cpp',
    'renderer/base133/base/video_core/cache_storage.cpp',
}

def compute_shader_cache_key(source_root, manual_ver=SHADER_CACHE_MANUAL_VER):
    """Compute sc-<manual_ver>-<hash12> from shader_recompiler and cache serialization headers."""
    root = Path(source_root)
    recompiler_dir = root / 'renderer/base133/base/shader_recompiler'
    assert recompiler_dir.is_dir(), f'missing shader_recompiler dir: {recompiler_dir}'
    rel_paths = {
        p.relative_to(root).as_posix()
        for p in recompiler_dir.rglob('*')
        if p.is_file() and p.suffix in ('.cpp', '.h')
    }
    for rel in SHADER_CACHE_INPUT_FILES:
        assert (root / rel).is_file(), f'missing shader cache input: {root / rel}'
        rel_paths.add(rel)
    digest = hashlib.sha256()
    digest.update(f'manual:{manual_ver}\0'.encode('utf-8'))
    for rel in sorted(rel_paths):
        digest.update(rel.encode('utf-8'))
        digest.update(b'\0')
        digest.update((root / rel).read_bytes())
        digest.update(b'\0')
    return f'sc-{manual_ver}-{digest.hexdigest()[:12]}'

def _no_duplicate_keys(pairs):
    """Reject duplicate JSON object keys at any nesting level."""
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise ValueError(f"Duplicate JSON key {key!r}")
        obj[key] = value
    return obj


def load_json_no_duplicates(text, source='<json>'):
    """Parse JSON text and raise ValueError if any object contains duplicate keys."""
    try:
        return json.loads(text, object_pairs_hook=_no_duplicate_keys)
    except ValueError as exc:
        raise ValueError(f"{source}: {exc}") from exc


def compute_shader_cache_key_from_git(git, commit, manual_ver=SHADER_CACHE_MANUAL_VER):
    """Compute sc-<manual_ver>-<hash12> directly from a git commit without a checkout."""
    try:
        raw_paths = subprocess.check_output(
            git + ['ls-tree', '-r', '-z', '--name-only', commit, '--', 'renderer/base133/base/shader_recompiler'],
            stderr=subprocess.DEVNULL,
        )
    except subprocess.CalledProcessError:
        return None
    rel_paths = {
        p for p in raw_paths.decode('utf-8', errors='replace').split('\0')
        if p and Path(p).suffix in ('.cpp', '.h')
    }
    rel_paths.update(SHADER_CACHE_INPUT_FILES)
    digest = hashlib.sha256()
    digest.update(f'manual:{manual_ver}\0'.encode('utf-8'))
    for rel in sorted(rel_paths):
        try:
            blob = subprocess.check_output(git + ['show', f'{commit}:{rel}'], stderr=subprocess.DEVNULL)
        except subprocess.CalledProcessError:
            return None
        digest.update(rel.encode('utf-8'))
        digest.update(b'\0')
        digest.update(blob)
        digest.update(b'\0')
    return f'sc-{manual_ver}-{digest.hexdigest()[:12]}'


_PP_DIRECTIVE_RE = re.compile(r'^\s*#\s*(?:if|ifdef|ifndef|elif)\b(.*)$', re.MULTILINE)
_IDENT_RE = re.compile(r'\b([A-Za-z_][A-Za-z0-9_]*)\b')
_INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)

# Safe per-TU -D exceptions (group B from T6051: no struct/sizeof/vtable/inline ODR drift).
ODR_DEFINE_GUARD_ALLOWLIST = {
    # B-safe: only enables 3 TU-local static warmup declarations in cache_storage.h.
    'ME1_WARMUP_FAST',
    # B-safe: only toggles non-inline declarations/methods and IsHostQueryResetSupported() in defining TUs.
    'T8_OCCL_UPSTREAM',
}


def extract_unit_defines(command):
    """Return {macro_name: value} from -D / -U flags in a compiler command list."""
    defines = {}
    i = 0
    n = len(command)
    while i < n:
        arg = command[i]
        if arg == '-D' and i + 1 < n:
            spec = command[i + 1]
            name, _, val = spec.partition('=')
            defines[name] = val if '=' in spec else '1'
            i += 2
            continue
        if arg.startswith('-D') and len(arg) > 2:
            spec = arg[2:]
            name, _, val = spec.partition('=')
            defines[name] = val if '=' in spec else '1'
        elif arg == '-U' and i + 1 < n:
            defines.pop(command[i + 1], None)
            i += 2
            continue
        elif arg.startswith('-U') and len(arg) > 2:
            defines.pop(arg[2:], None)
        i += 1
    return defines


def find_header_macro_refs(source_root, target_macros):
    """Return {macro_name: sorted_headers} where macro appears in #if/#ifdef/#ifndef/#elif."""
    if not target_macros:
        return {}
    root = Path(source_root)
    refs = {}
    for path in root.rglob('*'):
        if not path.is_file() or path.suffix.lower() not in ('.h', '.hpp'):
            continue
        try:
            text = path.read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        # Join backslash-newline continuations so multi-line #if / defined(...) match.
        joined = text.replace('\\\r\n', ' ').replace('\\\n', ' ')
        rel = path.relative_to(root).as_posix()
        for match in _PP_DIRECTIVE_RE.finditer(joined):
            for ident in _IDENT_RE.findall(match.group(1)):
                if ident in target_macros and ident != 'defined':
                    refs.setdefault(ident, set()).add(rel)
    return {name: sorted(paths) for name, paths in refs.items()}


def _extract_include_options(command, root):
    """Return (include_dirs, pre_includes) within source_root from a compiler command."""
    inc_dirs = []
    pre_includes = []
    i = 0
    n = len(command)
    while i < n:
        arg = command[i]
        val = None
        kind = None
        if arg in ('-I', '-isystem', '-iquote') and i + 1 < n:
            kind, val = 'inc', command[i + 1]
            i += 2
        elif arg.startswith('-I') and len(arg) > 2:
            kind, val = 'inc', arg[2:]
            i += 1
        elif arg.startswith('-isystem') and len(arg) > 8:
            kind, val = 'inc', arg[8:]
            i += 1
        elif arg == '-include' and i + 1 < n:
            kind, val = 'pre', command[i + 1]
            i += 2
        else:
            i += 1
            continue
        p = Path(val)
        if not p.is_absolute():
            p = root / p
        try:
            rp = p.resolve()
            if rp.is_relative_to(root):
                (inc_dirs if kind == 'inc' else pre_includes).append(rp)
        except OSError:
            pass
    return inc_dirs, pre_includes


def _read_includes_cached(path, parsed_cache):
    """Return cached list of (is_quoted, target) #include directives for a file."""
    cached = parsed_cache.get(path)
    if cached is not None:
        return cached
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError:
        parsed_cache[path] = ()
        return ()
    items = tuple((m.group(1) == '"', m.group(2)) for m in _INCLUDE_RE.finditer(text))
    parsed_cache[path] = items
    return items


def _resolve_include_cached(cur_dir, inc_dirs_tuple, is_quoted, target, root, resolve_cache):
    """Resolve an #include target to a resolved Path inside root, or None."""
    key = (cur_dir, inc_dirs_tuple, is_quoted, target)
    if key in resolve_cache:
        return resolve_cache[key]
    search = ((cur_dir,) + inc_dirs_tuple) if is_quoted else inc_dirs_tuple
    found = None
    for d in search:
        cand = d / target
        if cand.is_file():
            try:
                rc = cand.resolve()
                if rc.is_relative_to(root):
                    found = rc
                    break
            except OSError:
                pass
    resolve_cache[key] = found
    return found


def _collect_unit_headers(unit, root, parsed_cache, resolve_cache):
    """Return set of repo-relative headers transitively included by unit, or None if source missing."""
    src_rel = unit.get('source')
    if not src_rel:
        return None
    src_path = root / src_rel
    if not src_path.is_file():
        return None
    try:
        src_resolved = src_path.resolve()
    except OSError:
        return None
    inc_dirs, pre_includes = _extract_include_options(unit['command'], root)
    inc_dirs_tuple = tuple(inc_dirs)
    seen = {src_resolved}
    queue = [src_resolved]
    headers = set()
    for pre in pre_includes:
        if pre.is_file() and pre not in seen:
            seen.add(pre)
            queue.append(pre)
            headers.add(pre.relative_to(root).as_posix())
    while queue:
        cur = queue.pop()
        cur_dir = cur.parent
        for is_quoted, target in _read_includes_cached(cur, parsed_cache):
            target_path = _resolve_include_cached(
                cur_dir, inc_dirs_tuple, is_quoted, target, root, resolve_cache
            )
            if target_path is not None and target_path not in seen:
                seen.add(target_path)
                queue.append(target_path)
                headers.add(target_path.relative_to(root).as_posix())
    return headers


def find_odr_define_violations(units, source_root):
    """Find -D<NAME> macros that differ across TUs actually including the same referencing header."""
    if not units:
        return []
    root = Path(source_root).resolve()
    unit_defines = [extract_unit_defines(unit['command']) for unit in units]
    macro_tus = {}
    macro_values = {}
    for unit, defs in zip(units, unit_defines):
        src = unit.get('source', unit.get('name', '<unknown>'))
        for name, val in defs.items():
            macro_tus.setdefault(name, set()).add(src)
            macro_values.setdefault(name, set()).add(val)
    total = len(units)
    suspects = {
        name for name, tus in macro_tus.items()
        if name not in ODR_DEFINE_GUARD_ALLOWLIST
        and ((0 < len(tus) < total) or len(macro_values[name]) > 1)
    }
    header_refs = find_header_macro_refs(root, suspects)
    if not header_refs:
        return []
    parsed_cache = {}
    resolve_cache = {}
    unit_headers = [
        _collect_unit_headers(unit, root, parsed_cache, resolve_cache) for unit in units
    ]
    violations = []
    for name in sorted(header_refs):
        mismatch_headers = []
        affected_tus = set()
        defined_tus = set()
        observed_values = set()
        for hdr in header_refs[name]:
            includers = [i for i, hset in enumerate(unit_headers) if hset is None or hdr in hset]
            if len(includers) < 2:
                continue
            vals = {unit_defines[i].get(name, '<UNDEF>') for i in includers}
            if len(vals) > 1:
                mismatch_headers.append(hdr)
                for i in includers:
                    src = units[i].get('source', units[i].get('name', '<unknown>'))
                    affected_tus.add(src)
                    if name in unit_defines[i]:
                        defined_tus.add(src)
                        observed_values.add(unit_defines[i][name])
        if mismatch_headers:
            sample = sorted(defined_tus) or sorted(affected_tus)
            violations.append(dict(
                macro=name,
                defined_in=len(defined_tus),
                total_units=len(affected_tus),
                values=sorted(observed_values),
                sample_tus=sample[:5],
                headers=mismatch_headers,
            ))
    return violations


def check_odr_define_guard(units, source_root):
    """Raise ValueError with details if any per-TU -D macro risks ODR mismatch via headers."""
    violations = find_odr_define_violations(units, source_root)
    if not violations:
        return
    lines = ['ODR define guard failed: per-TU -D macro(s) referenced in .h/.hpp headers:']
    for v in violations:
        hdr_preview = ', '.join(v['headers'][:4])
        if len(v['headers']) > 4:
            hdr_preview += f" (+{len(v['headers']) - 4} more)"
        tu_preview = ', '.join(v['sample_tus'][:3])
        if v['defined_in'] > 3:
            tu_preview += f" (+{v['defined_in'] - 3} more)"
        lines.append(
            f"  - {v['macro']} (values={v['values']}, {v['defined_in']}/{v['total_units']} TUs: {tu_preview}) "
            f"in headers: {hdr_preview}"
        )
    raise ValueError('\n'.join(lines))


def sha(p): return hashlib.sha256(Path(p).read_bytes()).hexdigest()
RENDERER_TIERS = ('layers/01', 'layers/02', 'layers/03', 'layers/04', 'layers/05', 'layers/06', 'layers/08', 'layers/09', 'base', 'fallback-f952')
def header_shadowed(source_root, git_path):
    prefix = 'renderer/base133/'
    if not git_path.startswith(prefix): return False
    rest = git_path[len(prefix):]
    for idx, tier in enumerate(RENDERER_TIERS):
        if rest.startswith(tier + '/'):
            rel = rest[len(tier) + 1:]
            return any((source_root / prefix / higher / rel).exists() for higher in RENDERER_TIERS[:idx])
    return False
def read(p): return load_json_no_duplicates(Path(p).read_text(encoding='utf-8-sig'), source=str(p))
def save(p, x): Path(p).write_text(json.dumps(x, indent=2)+'\n')
def esc(s): return str(s).replace('$', '$$').replace(' ', '$ ').replace(':', '$:')

def variant_names(cfg):
    if 'variants' not in cfg:
        raise ValueError('The selected commit predates config.json variant inheritance')
    return ('control', *(k for k in cfg['variants'] if k != 'control'))


def resolve_variant(cfg, name, _seen=None):
    names = variant_names(cfg)
    if name not in names:
        raise ValueError(f"Unknown variant {name!r} (allowed: {', '.join(names)})")
    seen = set() if _seen is None else set(_seen)
    if name in seen:
        raise ValueError(f"Cyclic variant inheritance for {name!r}")
    seen.add(name)
    defaults = cfg['variant']
    raw_overrides = cfg['variants'].get(name, {})
    if not isinstance(raw_overrides, dict):
        raise ValueError(f"Variant {name!r} must be a JSON object")
    base_name = raw_overrides.get('base')
    if base_name is not None:
        if not isinstance(base_name, str) or not base_name:
            raise ValueError(f"Invalid base for {name}: {base_name!r}")
        base_resolved = resolve_variant(cfg, base_name, seen)
        base_resolved.pop('name', None)
    else:
        base_resolved = dict(defaults)
    overrides = {k: v for k, v in raw_overrides.items() if k != 'base'}
    for flag, value in overrides.items():
        if flag == 'pc_null_renderer' and isinstance(defaults.get(flag), bool) and isinstance(value, bool):
            continue
        if flag == 'post_link_wraps' and (
            value in ('ON', 'OFF') or (isinstance(value, list) and all(isinstance(s, str) for s in value))
        ):
            continue
        if defaults.get(flag) not in ('ON', 'OFF') or value not in ('ON', 'OFF'):
            raise ValueError(f'Invalid override for {name}: {flag}={value}')
    return dict(base_resolved, **overrides, name=name)


def diff_against_control(cfg, effective):
    """Return sorted {key: (control_val, effective_val)} for keys differing from control."""
    control_cfg = resolve_variant(cfg, 'control')
    keys = sorted((set(control_cfg) | set(effective)) - {'name'})
    return {
        k: (control_cfg.get(k), effective.get(k))
        for k in keys
        if control_cfg.get(k) != effective.get(k)
    }


def disabled_promoted_flags(cfg, effective):
    """Return sorted list of flags that are ON in control but not ON in effective."""
    control_cfg = resolve_variant(cfg, 'control')
    return sorted(
        k for k, v in control_cfg.items()
        if k != 'name' and v == 'ON' and effective.get(k) != 'ON'
    )


def format_prebuild_summary(variant_name, cfg, effective, shader_cache_key, reference_cache_key=None):
    """Format pre-build summary with effective config, diff vs control, cache key, and warnings."""
    diff = diff_against_control(cfg, effective)
    disabled = disabled_promoted_flags(cfg, effective)
    lines = [
        f'=== Pre-build summary: {variant_name} ===',
        f'shader_cache_key: {shader_cache_key}',
        'diff_vs_control: ' + (
            ', '.join(f'{k}: {old} -> {new}' for k, (old, new) in diff.items())
            if diff else '(none)'
        ),
        'effective_config: ' + json.dumps({k: effective[k] for k in sorted(effective) if k != 'name'}, sort_keys=True),
    ]
    if disabled:
        lines.append('WARNING: promoted flag(s) disabled vs control: ' + ', '.join(f'{k}={effective.get(k)}' for k in disabled))
    if reference_cache_key is not None and shader_cache_key != reference_cache_key:
        lines.append(f'WARNING: shader_cache_key changed: {reference_cache_key} -> {shader_cache_key}')
    return '\n'.join(lines)


def compute_variant_header_macros(enabled, variant):
    """Return {MACRO: value_or_None} for centralized ME1_*/T8_* variant macros.

    None emits /* #undef NAME */ so #ifdef checks remain 100% faithful.
    Explicit values (including '0' for T8_INVAL_QUEUE_LARGE) emit #define NAME <val>.
    """
    has = lambda flag: flag in enabled
    macros = {
        'ME1_G3_TRACE': '1' if has('g3_trace') else None,
        'OVERLAP_TRACE': '1' if has('overlap_trace') else None,
        'ME1_OVERLAP_TRACE': '1' if has('overlap_trace') else None,
        'ME1_CP_UPSTREAM_DIAG': '1' if has('cp_upstream_diag') else None,
        'ME1_DISABLE_SHADER_IMPORT': '1' if not has('shader_import') else None,
        'ME1_PC_NULL_RENDERER': '1' if variant.get('pc_null_renderer', False) else None,
        'ME1_C2_SKIP_CPU_PM4': '1' if has('c2_skip_cpu_pm4') else None,
        'ME1_OCCL_WAKE': '1' if has('me1_occl_wake') else None,
        'T8_DRAW_PIPE': '1' if has('draw_pipe') else None,
        'T8_SFM_WAITERS': '1' if has('sfm_waiters') else None,
        'ME1_ISMAPPED_FLAT': '1' if has('me1_ismapped_flat') else None,
        'T8_DRAW_PIPE_EOS': '1' if has('draw_pipe_eos') else None,
        'ME1_FASE0_DIAG': '1' if bool({'fase0_diag', 'fase0_gpu_only', 'fase0_rt_only'} & enabled) else None,
        'ME1_FASE0_NO_RUNTIME': '1' if has('fase0_gpu_only') else None,
        'ME1_FASE0_NO_GPU': '1' if has('fase0_rt_only') else None,
        'T8_SYNC_FILTER_HASH': '1' if has('sync_filter_hash') else None,
        'T8_DRAW_PIPE_COHERENCE': '1' if has('draw_pipe_coherence') else None,
        'ME1_FAST_TRAMP_LEAF': '1' if has('fast_tramp_leaf') else None,
        'ME1_F2A_CALL_SHIM': '1' if has('f2a_call_shim') else None,
        'ME1_TRAMP_BENCH': '1' if (has('fast_tramp_leaf') and has('tramp_bench')) else None,
        'ME1_FAST_TRAMP_SYNC': '1' if (has('fast_tramp_leaf') and has('fast_tramp_sync')) else None,
        'ME1_TRAMPOLINE_TOP_DIAG': '1' if has('trampoline_top_diag') else None,
        'T8_PM4_NO_T3018_PKT': '1' if has('pm4_no_t3018_pkt') else None,
        'ME1_WARMUP_FAST': '1' if has('warmup_fast') else None,
        'ME1_CACHE_PACK': '1' if has('cache_pack') else None,
        'ME1_F1_SH_GEN': '1' if has('f1_sh_user_data_gen') else None,
        'ME1_F1_SH_GEN_VERIFY': '1' if has('f1_sh_user_data_gen_verify') else None,
        'ME1_F1_DYN_DIRTY': '1' if has('f1_dyn_dirty') else None,
        'ME1_CP_DIFF_BENCH': '1' if has('cp_diff_bench') else None,
        'ME1_F3_OCCL_STALE': '1' if has('f3_occl_stale') else None,
        'ME1_OCCL_NO_WAIT': '1' if has('me1_occl_no_wait') else None,
        'ME1_TELEM_RAM': '1' if has('me1_telem_ram') else None,
        'ME1_F3_OCCL_LATENCY1': '1' if has('f3_occl_latency1') else None,
        'ME1_F3_OCCL_DIAG_NO_EARLY_FLIP': '1' if has('f3_occl_diag_no_early_flip') else None,
        'ME1_ORBIS_RHI_POC': '1' if has('orbis_rhi_poc') else None,
        'ME1_ORBIS_RHI_B0_TRACE': '1' if has('orbis_rhi_b0_trace') else None,
        'ME1_ORBIS_RHI_B1_SHADOW': '1' if has('orbis_rhi_b1_shadow') else None,
        'ME1_L2_PASS_TIMING': '1' if has('l2_pass_timing') else None,
        'ME1_L2_EARLY_CONSUME': '1' if has('l2_early_consume') else None,
        'L2_SCENE_RING_SLICE_CAP': '1024u' if has('l2_early_consume') else None,
        'ME1_L2_EARLY_CONSUME_ACTIVE': '1' if has('l2_early_consume_act') else None,
        'ME1_UE3_SCENE_CALLER_TRACE': '1' if has('ue3_scene_caller_trace') else None,
        'ME1_UE3_SCENE_SNAPSHOT': '1' if has('ue3_scene_snapshot') else None,
        'ME1_UE3_BASEPASS_SHADOW': '1' if has('ue3_basepass_shadow') else None,
        'ME1_UE3_BASEPASS_ACTIVE': '1' if has('ue3_basepass_active') else None,
        'ME1_UE3_BP_INJECT_RP_BREAK': '1' if has('ue3_bp_inject_rp_break') else None,
        'ME1_UE3_NATIVE_DEPTH_PASS': '1' if has('ue3_native_depth_pass') else None,
        'ME1_ORBIS_RHI_B1_ACTIVE': '1' if has('orbis_rhi_b1_active') else None,
        'ME1_ORBIS_B1_PROFILE': '2' if has('orbis_rhi_b1_active') else None,
        'ME1_ORBIS_RHI_P1B_MEASURE': '1' if has('orbis_rhi_p1b0') else None,
        'ME1_ORBIS_RHI_P1B_STAGES_MEMO': '1' if has('orbis_rhi_p1b1_stg') else None,
        'ME1_ORBIS_RHI_P1B_STAGES_VERIFY': '1' if has('orbis_rhi_p1b1_stg_verify') else None,
        'ME1_ORBIS_RHI_P1B_BINDTEX_MEMO': '1' if has('orbis_rhi_p1b1_tex') else None,
        'ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY': '1' if has('orbis_rhi_p1b1_tex_verify') else None,
        'ME1_CP_B2_BINDRES_SHADOW': '1' if has('cp_b2_bindres_shadow') else None,
        'ME1_BINDRES_IMG_REUSE_SHADOW': '1' if has('bindres_img_reuse_shadow') else None,
        'ME1_CS_IMAGE_COPY_3BUF': '1' if has('cs_image_copy_3buf') else None,
        'ME1_MAINT8_DIRECT_COPY': '1' if has('maint8_direct_copy') else None,
        'ME1_DEPTH_TO_R32_PASS': '1' if has('me1_depth_to_r32_pass') else None,
        'ME1_BINDRES_IMG_REUSE': '1' if has('bindres_img_reuse') else None,
        'ME1_PASS_MAP': '1' if has('pass_map') else None,
        'ME1_TUNE_MENU': '1' if has('tune_menu') else None,
        'NATIVE_PASS_CORE_ENABLED': '1' if bool({'native_pass_shadow', 'native_pass_p1', 'native_pass_p2', 'native_pass_token'} & enabled) else None,
        'ME1_NATIVE_PASS_SHADOW': '1' if has('native_pass_shadow') else None,
        'ME1_NATIVE_PASS_P1_ACTIVE': '1' if bool({'native_pass_p1', 'native_pass_p2'} & enabled) else None,
        'ME1_NATIVE_PASS_P2_ACTIVE': '1' if has('native_pass_p2') else None,
        'ME1_NATIVE_PASS_DCB_TOKEN': '1' if has('native_pass_token') else None,
        'ME1_NATIVE_PASS_TOKEN': '1' if has('native_pass_token') else None,
        'ME1_NATIVE_PASS_TOKEN_EXEC_P2': '1' if has('native_pass_token_exec') else None,
        'ME1_NATIVE_PASS_TOKEN_EXEC_P1': '1' if has('native_pass_token_exec_p1') else None,
        'ME1_PM4_BATCH': '1' if has('pm4_batch') else None,
        'ME1_PM4_BATCH_LOCKS': '1' if has('pm4_batch_locks') else None,
        'T8_SRT_BULK_COPY': '1' if has('srt_bulk_copy') else None,
        'T8_CP_PROF_DEFAULT': '1' if has('cp_prof') else None,
        'T8_REGION_MGR_LOCKFREE': '1' if has('region_mgr_lockfree') else None,
        'T8_SLOT_VECTOR_CHUNKED': '1' if has('slot_vector_chunked') else None,
        'T8_TEXCACHE_OPT': '1' if has('texcache_opt') else None,
        'ME1_CTX_INLINE': '1' if has('ctx_inline') else None,
        'T8_INVAL_QUEUE_CAP': '16384' if has('inval_q16384') else None,
        'T8_INVAL_DIAG': '1' if has('inval_diag') else None,
        'T8_TILER_PCACHE': '1' if has('tiler_pcache') else None,
        'T8_LATE_PIPELINES': '1' if has('late_pipelines') else None,
        'T8_OCCL_HIDDEN': '1' if has('occl_hidden') else None,
        'T8_OCCLUSION_QUERY': '1' if has('occl_query') else None,
        'T8_OCCL_GEN_GUARD': '1' if has('occl_gen_guard') else None,
        'T8_OCCL_ZPASS_ACCUM': '1' if has('occl_zpass_accum') else None,
        'T8_GP_PERM_CACHE': '1' if has('gp_perm_cache') else None,
        'T8_GP_PERM_CACHE_VERIFY': '1' if (has('gp_perm_cache') and has('gp_perm_cache_verify')) else None,
        'T8_INVAL_QUEUE_LARGE': '0' if not has('inval_q4096') else None,
        'T8_OCCL_UPSTREAM': '1' if has('occl_upstream') else None,
        'T8_OCCL_NO_EMPTY_FLUSH': '1' if has('occl_no_empty_flush') else None,
    }
    return macros


def render_variant_config_header(macros):
    """Render deterministic C/C++/ASM preprocessor header preserving #ifdef semantics."""
    lines = [
        '/* Auto-generated by build/noncorpus/configure.py - do not edit. */',
        '/* Included via -include on all runtime/ and renderer/ TUs (.c/.cpp/.cc/.cxx/.S). */',
        '#ifndef ME1_VARIANT_CONFIG_H',
        '#define ME1_VARIANT_CONFIG_H',
        '',
    ]
    for name in sorted(macros):
        val = macros[name]
        if val is None:
            lines.append(f'/* #undef {name} */')
        else:
            lines.append(f'#define {name} {val}')
    lines.extend(['', '#endif /* ME1_VARIANT_CONFIG_H */', ''])
    return '\n'.join(lines)


def write_variant_config_header(build_dir, macros):
    """Write content-addressed me1_variant_config_<hash>.h only when absent or changed."""
    text = render_variant_config_header(macros)
    digest = hashlib.sha256(text.encode('utf-8')).hexdigest()[:12]
    gen_dir = Path(build_dir) / 'generated'
    gen_dir.mkdir(parents=True, exist_ok=True)
    header_path = gen_dir / f'me1_variant_config_{digest}.h'
    if not header_path.is_file() or header_path.read_text(encoding='utf-8') != text:
        header_path.write_text(text, encoding='utf-8')
    return header_path, digest


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--repo', type=Path, default=Path(__file__).resolve().parents[2])
    ap.add_argument('--commit', default='HEAD')
    ap.add_argument('--input-root', type=Path, default=os.environ.get('O2O_INPUT_ROOT'),
                    help='Protected input directory (default: O2O_INPUT_ROOT or <repo>/NO-BORRAR)')
    ap.add_argument('--build', type=Path, required=True)
    ap.add_argument('--evidence', type=Path, required=True)
    ap.add_argument('--prepare', action='store_true')
    ap.add_argument('--overlap-diagnostic', action='store_true')
    ap.add_argument('--present-trace', action='store_true',
                    help='Add -DLIFT_PRESENT_TRACE=1 only to lift_videoout.c, '
                         'lift_async_present.c, tile_manager.cpp, runtime_lift.c and backend.cpp')
    ap.add_argument('--early-flip', action='store_true',
                    help='Add -DLIFT_EXPERIMENT_ASYNC_EARLY_FLIP=1 only to lift_videoout.c')
    ap.add_argument('--draw-pipe', action='store_true', default=None,
                    help='Add -DT8_DRAW_PIPE=1 only to the 6 TUs that include vk_rasterizer.h')
    ap.add_argument('--no-draw-pipe', dest='draw_pipe', action='store_false',
                    help='Disable -DT8_DRAW_PIPE=1')
    ap.add_argument('--fixed-cores', dest='fixed_cores', action='store_true', default=None,
                    help='Add -DLIFT_EXPERIMENT_FIXED_CORES=1 only to lift_threads.c, '
                         'lift_2c0.c and runtime_lift.c')
    ap.add_argument('--no-fixed-cores', dest='fixed_cores', action='store_false',
                    help='Disable -DLIFT_EXPERIMENT_FIXED_CORES=1')
    ap.add_argument('--cp-prof', choices=['on', 'off'],
                    help='Enable T8::CpProf; the -DT8_CP_PROF_DEFAULT=1 flag is local '
                         'to backend.cpp.o, the only unit that reads it (default: off; '
                         'the --variant cp-prof batch enables it explicitly)')
    ap.add_argument('--variant', default='control')
    ap.add_argument('--config', type=Path, help='Validate a candidate config during --prepare')
    ap.add_argument('--object-cache-dir', type=Path)
    ap.add_argument('--no-object-cache', action='store_true')
    ap.add_argument('--frozen-aux-dir', type=Path, default=None,
                    help='Generated frozen_aux directory to overlay into the isolated build snapshot')
    a = ap.parse_args()
    if a.config and not a.prepare:
        ap.error('--config requires --prepare')
    b = a.build.resolve(); e = a.evidence.resolve(); root = a.repo.resolve()
    assert any(b.is_relative_to(p) for p in [Path('/tmp/me1-build'), Path('/home/icasula/me1-build')]), 'isolated WSL build root required'
    b.mkdir(parents=True, exist_ok=True); e.mkdir(parents=True, exist_ok=True)
    git = ['git', '--git-dir='+str(root/'.git')]
    commit = subprocess.check_output(git+['rev-parse', a.commit], text=True).strip()
    s = b/'source'; pin = b/'source-commit.json'
    if pin.exists():
        previous = read(pin)['commit']
        if previous != commit:
            changes = subprocess.check_output(git+['diff', '--name-status', '--no-renames', previous, commit, '--', 'runtime', 'renderer', 'scripts', 'third_party', 'build/noncorpus'], text=True)
            updated = []
            for line in changes.splitlines():
                status, name = line.split('\t')
                target = s/name
                assert target.resolve().is_relative_to(s.resolve()), name
                if status == 'D':
                    target.unlink(missing_ok=True)
                else:
                    updated.append(name)
            if updated:
                with tarfile.open(fileobj=io.BytesIO(subprocess.check_output(git+['archive', commit, '--', *updated]))) as archive:
                    archive.extractall(s, filter='data')
            save(pin, dict(commit=commit, previous=previous))
    else:
        assert not s.exists(), 'unidentified snapshot'
        with tarfile.open(fileobj=io.BytesIO(subprocess.check_output(git+['archive', commit, 'runtime', 'renderer', 'scripts', 'third_party', 'build/noncorpus']))) as archive:
            archive.extractall(s, filter='data')
        save(pin, dict(commit=commit))
    # Configuration belongs to the declared source commit, not the live checkout.
    cfgpath = a.config or s/'build/noncorpus/config.json'
    cfg = read(cfgpath)
    try:
        variant = resolve_variant(cfg, a.variant)
    except ValueError as exc:
        ap.error(str(exc))
    for flag in ('draw_pipe', 'fixed_cores'):
        override = getattr(a, flag)
        if override is not None:
            variant[flag] = 'ON' if override else 'OFF'
    for flag in ('overlap_diagnostic', 'present_trace', 'early_flip'):
        if getattr(a, flag):
            variant[flag] = 'ON'
    if a.cp_prof is not None:
        variant['cp_prof'] = a.cp_prof.upper()

    enabled = {flag for flag, value in variant.items() if value == 'ON'}
    control_enabled = {flag for flag, value in resolve_variant(cfg, 'control').items() if value == 'ON'}
    variant_header_macros = compute_variant_header_macros(enabled, variant)
    variant_header_path, variant_header_hash = write_variant_config_header(b, variant_header_macros)
    # Compatibility echo for build_nro.py:verify_variant_defines(), which inspects
    # -D*<NEEDLE>* tokens on command lines for non-control boolean ON overrides.
    # Emitted uniformly on all header-included TUs so ODR stays strictly consistent.
    control_header_macros = compute_variant_header_macros(control_enabled, resolve_variant(cfg, 'control'))
    variant_override_defines = [
        f'-D{name}={val}'
        for name, val in sorted(variant_header_macros.items())
        if val is not None and control_header_macros.get(name) != val
    ]
    overlap_diag = 'overlap_diagnostic' in enabled
    async_rebuild = {'async_present', 'async_rebuild'} <= enabled
    earlyflip_trace = bool({'earlyflip_trace3', 'earlyflip_trace4'} & enabled)
    earlyflip_deferred = 'earlyflip_deferred' in enabled
    if a.frozen_aux_dir is not None:
        aux_src = a.frozen_aux_dir.resolve()
        assert aux_src.is_dir(), f'missing frozen_aux dir: {aux_src}'
        aux_dst = s/'runtime/switch/frozen_aux'
        if aux_dst.exists():
            shutil.rmtree(aux_dst)
        shutil.copytree(aux_src, aux_dst)
    for path, digest in cfg.get('pins', {}).items():
        if a.frozen_aux_dir is not None and path.startswith('runtime/switch/frozen_aux/'):
            assert (s/path).is_file(), ('missing generated frozen_aux file', path)
            continue
        assert sha(s/path) == digest, ('selected input pin mismatch', path)
    for pin_name in ('external-pins.json', 'renderer-header-pins.json', 'selected-header-pins.json', 'fallback-pins.json'):
        external_pins = s/'build/noncorpus'/pin_name
        if external_pins.exists():
            for item in read(external_pins)['files']:
                assert sha(s/item['path']) == item['sha256'], ('external import pin mismatch', item['path'])
    overlay = b/'header-overlay'; aliases = []
    for alias, original in cfg.get('renderer_header_aliases', {}).items():
        dest = overlay/alias; dest.parent.mkdir(parents=True, exist_ok=True)
        payload = (s/original).read_bytes()
        if not dest.exists() or dest.read_bytes() != payload: dest.write_bytes(payload)
        aliases.append((original, dest))
    problems = list(cfg['unresolved']); seen = set(); units = []
    cache_dir = None if a.no_object_cache else (a.object_cache_dir.resolve() if a.object_cache_dir else object_cache.default_object_cache_dir(b))
    content_cache = {}
    def content(path):
        path = Path(path); info = path.stat(); key = (str(path), info.st_size, info.st_mtime_ns)
        if key not in content_cache: content_cache[key] = sha(path)
        return content_cache[key]
    compiler_sha_cache = {}
    def compiler_sha(comp):
        if comp not in compiler_sha_cache:
            resolved = shutil.which(comp) or comp
            compiler_sha_cache[comp] = content(os.path.realpath(resolved))
        return compiler_sha_cache[comp]
    overlap_files = ['lift_async_present.c', 'lift_videoout.c', 'lift_videocore_bridge.c', 'backend.cpp', 'sw_libc_shims125.c', 'lift_profile_integration.c', 'lift_equeue.c']
    shader_cache_key = compute_shader_cache_key(s)
    draw_pipe_sources = {
        'renderer/base133/base/video_core/page_manager.cpp',
        'renderer/base133/layers/01/backend.cpp',
        'renderer/base133/layers/01/buffer_cache.cpp',
        'renderer/base133/layers/01/vk_rasterizer.cpp',
        'renderer/base133/layers/01/vk_shader_hle.cpp',
        'renderer/base133/layers/09/liverpool.cpp',
    }
    draw_pipe_eos_sources = {
        'renderer/base133/layers/01/vk_rasterizer.cpp',
        'renderer/base133/layers/09/liverpool.cpp',
    }
    draw_pipe_coherence_sources = {
        'renderer/base133/layers/01/buffer_cache.cpp',
        'renderer/base133/layers/01/vk_rasterizer.cpp',
    }
    memcpy_coalesce_sources = {
        'runtime/bare/gnm/gnm_driver.c',
        'runtime/switch/source/lift_async_present.c',
        'runtime/switch/source/lift_dispatch.c',
        'runtime/switch/source/lift_fast_libc.c',
        'runtime/switch/source/lift_heap.c',
        'runtime/switch/source/lift_videocore_bridge.c',
        'runtime/switch/source/lift_videoout.c',
        'runtime/switch/source/sw_libc_shims125.c',
    }
    diag_memcpy_hist_sources = {
        'runtime/switch/source/lift_fast_libc.c',
        'runtime/switch/source/lift_session.c',
        'runtime/switch/source/lift_async_present.c',
        'runtime/switch/source/lift_autobench.c',
    }
    slot_vector_chunked_sources = {
        'renderer/base133/base/shader_recompiler/backend/spirv/spirv_emit_context.cpp',
        'renderer/base133/base/shader_recompiler/ir/passes/shader_info_collection_pass.cpp',
        'renderer/base133/base/video_core/page_manager.cpp',
        'renderer/base133/base/video_core/renderer_vulkan/vk_pipeline_cache.cpp',
        'renderer/base133/base/video_core/texture_cache/blit_helper.cpp',
        'renderer/base133/base/video_core/texture_cache/image_info.cpp',
        'renderer/base133/layers/01/backend.cpp',
        'renderer/base133/layers/01/buffer_cache.cpp',
        'renderer/base133/layers/01/fault_manager.cpp',
        'renderer/base133/layers/01/image_view.cpp',
        'renderer/base133/layers/01/texture_cache.cpp',
        'renderer/base133/layers/01/tile_manager.cpp',
        'renderer/base133/layers/01/vk_rasterizer.cpp',
        'renderer/base133/layers/01/vk_shader_hle.cpp',
        'renderer/base133/layers/09/liverpool.cpp',
        'renderer/base133/layers/10/image.cpp',
    }
    texcache_opt_sources = {
        'renderer/base133/base/video_core/amdgpu/pixel_format.cpp',
        'renderer/base133/base/video_core/amdgpu/tiling.cpp',
        'renderer/base133/base/video_core/page_manager.cpp',
        'renderer/base133/base/video_core/renderer_vulkan/liverpool_to_vk.cpp',
        'renderer/base133/base/video_core/texture_cache/blit_helper.cpp',
        'renderer/base133/base/video_core/texture_cache/image_info.cpp',
        'renderer/base133/layers/01/backend.cpp',
        'renderer/base133/layers/01/buffer_cache.cpp',
        'renderer/base133/layers/01/image_view.cpp',
        'renderer/base133/layers/01/texture_cache.cpp',
        'renderer/base133/layers/01/tile_manager.cpp',
        'renderer/base133/layers/01/vk_rasterizer.cpp',
        'renderer/base133/layers/01/vk_shader_hle.cpp',
        'renderer/base133/layers/09/liverpool.cpp',
        'renderer/base133/layers/10/image.cpp',
    }
    for row in cfg['sources']:
        source = row['source']
        if row['status'] != 'tracked':
            problems.append(dict(source=source, reason=row['reason'])); continue
        variant_flag = row.get('variant_flag')
        if variant_flag:
            if isinstance(variant_flag, list):
                if not any(f in enabled for f in variant_flag):
                    continue
            elif variant_flag not in enabled:
                continue
        path = Path(source)
        assert not path.is_absolute() and '..' not in path.parts
        assert source not in seen, ('duplicate source', source)
        seen.add(source)
        if not (s/path).is_file():
            problems.append(dict(source=source, reason='missing in pinned integration commit')); continue
        async_role = row.get('name') == 'lift_async_present_off.o'
        async_unit = async_rebuild and async_role
        async_off_unit = 'async_present' not in enabled and async_role
        no_shader_import_unit = 'shader_import' not in enabled and row.get('name') == 'src__video_core__cache_storage.cpp.o'
        pc_sampler_diag = 'pc_sampler' in enabled and not earlyflip_trace
        diag_main_cpu_unit = (
            ('diagnostic' in enabled and path.name in ['lift_dispatch.c', 'sw_trampoline.S', 'lift_nro_io.c', 'lift_session.c', 'sw_libc_shims125.c'])
            or (pc_sampler_diag and path.name == 'lift_dispatch.c')
        )
        pc_sampler_unit = pc_sampler_diag and path.name == 'runtime_lift.c'
        earlyflip_trace_pc_sampler_unit = 'pc_sampler' in enabled and earlyflip_trace and path.name == 'runtime_lift.c'
        pc_sampler_wait_unit = 'pc_sampler' in enabled and source in (
            'runtime/switch/source/lift_equeue.c',
            'runtime/switch/source/lift_videoout.c',
            'runtime/switch/source/sw_libc_shims125.c',
        )
        pc_sampler_cp_unit = 'pc_sampler' in enabled and source in (
            'renderer/base133/base/video_core/renderer_vulkan/vk_pipeline_cache.cpp',
            'renderer/base133/layers/09/liverpool.cpp',
            'renderer/base133/layers/01/vk_rasterizer.cpp',
            'renderer/base133/layers/01/buffer_cache.cpp',
            'renderer/base133/layers/10/vk_occlusion.cpp',
            'renderer/base133/layers/10/vk_scheduler.cpp',
        )
        present_trace_unit = 'present_trace' in enabled and path.name in ['lift_videoout.c', 'lift_async_present.c', 'tile_manager.cpp', 'runtime_lift.c', 'backend.cpp']
        early_flip_unit = 'early_flip' in enabled and path.name == 'lift_videoout.c'
        pc_null_renderer_unit = variant.get('pc_null_renderer', False) and source in (
            'runtime/switch/source/lift_videoout.c',
            'runtime/switch/source/selected/t3670/runtime_lift/runtime_lift.c',
        )
        earlyflip_deferred_unit = earlyflip_deferred and path.name in ['lift_videoout.c', 'runtime_lift.c']
        sync_filter_hash_unit = (
            'sync_filter_hash' in enabled and source == 'renderer/base133/layers/01/buffer_cache.cpp'
        )
        draw_pipe_unit = 'draw_pipe' in enabled and source in draw_pipe_sources
        draw_pipe_coherence_unit = 'draw_pipe_coherence' in enabled and source in draw_pipe_coherence_sources
        draw_pipe_eos_unit = 'draw_pipe_eos' in enabled and source in draw_pipe_eos_sources
        memcpy_coalesce_unit = 'memcpy_coalesce' in enabled and source in memcpy_coalesce_sources
        diag_memcpy_hist_unit = 'diag_memcpy_hist' in enabled and source in diag_memcpy_hist_sources
        fast_memcpy_leaf_unit = 'fast_memcpy_leaf' in enabled and source == 'runtime/switch/source/sw_trampoline.S'
        fast_tramp_leaf_unit = 'fast_tramp_leaf' in enabled and source in (
            'runtime/switch/source/sw_trampoline.S', 'runtime/switch/source/lift_dispatch.c',
        )
        f2a_call_shim_unit = 'f2a_call_shim' in enabled and source in (
            'runtime/switch/source/sw_trampoline.S',
            'runtime/switch/source/lift_dispatch.c',
            'runtime/switch/source/lift_nro_io.c',
        )
        fast_tramp_sync_unit = fast_tramp_leaf_unit and 'fast_tramp_sync' in enabled
        fast_tramp_sync_tls_unit = 'fast_tramp_sync' in enabled and source == (
            'runtime/switch/source/selected/t3666/lift_threads/lift_threads.c'
        )
        trampoline_top_diag_unit = 'trampoline_top_diag' in enabled and source.startswith('runtime/switch/source/') and path.name in (
            'sw_trampoline.S', 'sw_libc_shims125.c', 'lift_session.c',
        )
        backend_unit = row.get('name') == 'backend.cpp.o'
        cp_prof_unit = 'cp_prof' in enabled and backend_unit
        fixed_cores_unit = 'fixed_cores' in enabled and path.name in ['lift_threads.c', 'lift_2c0.c', 'runtime_lift.c']
        bb_futex_unit = 'bb_futex' in enabled and path.name == 'sw_libc_shims125.c'
        region_mgr_lockfree_unit = 'region_mgr_lockfree' in enabled and row.get('name') == 'src__video_core__buffer_cache__buffer_cache.cpp.o'
        slot_vector_chunked_unit = 'slot_vector_chunked' in enabled and source in slot_vector_chunked_sources
        texcache_opt_unit = 'texcache_opt' in enabled and source in texcache_opt_sources
        fast_guest_ctx_unit = 'fast_guest_ctx' in enabled and path.name in ['dispatch_guest.S', 'guest_call.S', 'threads.S', 'sw_trampoline.S']
        inval_q16384_unit = 'inval_q16384' in enabled and backend_unit
        inval_diag_unit = 'inval_diag' in enabled and backend_unit
        tiler_pcache_unit = 'tiler_pcache' in enabled and row.get('name') in ('src__video_core__texture_cache__tile_manager.cpp.o', 'src__video_core__texture_cache__blit_helper.cpp.o')
        late_pipelines_unit = 'late_pipelines' in enabled and row.get('name') == 'src__video_core__renderer_vulkan__vk_pipeline_cache.cpp.o'
        occl_hidden_unit = 'occl_hidden' in enabled and row.get('name') == 'src__video_core__amdgpu__liverpool.cpp.o'
        occl_query_unit = 'occl_query' in enabled and row.get('name') in (
            'src__video_core__renderer_vulkan__vk_scheduler.cpp.o',
            'src__video_core__renderer_vulkan__vk_rasterizer.cpp.o',
            'src__video_core__renderer_vulkan__t8_occlusion_query.cpp.o',
            'backend.cpp.o',
        )
        inval_qlarge_off_unit = 'inval_q4096' not in enabled and backend_unit
        occl_upstream_unit = 'occl_upstream' in enabled and row.get('name') in (
            'src__video_core__renderer_vulkan__vk_instance.cpp.o',
            'src__video_core__renderer_vulkan__vk_scheduler.cpp.o',
            'src__video_core__renderer_vulkan__vk_rasterizer.cpp.o',
            'src__video_core__amdgpu__liverpool.cpp.o',
            'src__video_core__renderer_vulkan__vk_occlusion.cpp.o',
            'backend.cpp.o',
        )
        occl_no_empty_flush_unit = (
            'occl_no_empty_flush' in enabled
            and row.get('name') == 'src__video_core__renderer_vulkan__vk_occlusion.cpp.o'
        )
        unit_name = 'lift_async_present_on.o' if async_unit else row.get('name', path.name)
        profile = cfg['profiles'][row['profile']]
        language = 'cxx' if path.suffix in ['.cpp', '.cc', '.cxx'] else 'c'
        compiler = cfg['toolchain']+('g++' if language == 'cxx' else 'gcc')
        flags = cfg['common']+profile['flags']+(profile[language] if path.suffix not in ['.s', '.S'] else [])
        flags += row.get('flags', [])
        flags += ['-I'+str(s/p) for p in cfg['includes']]+['-I'+p for p in cfg['sdk_includes']]
        if source.endswith('nro_filelist.S'):
            flags += ['-Wa,-I'+str(s/'runtime/switch/frozen_aux')]
        template = row.get('flags_template', profile.get('flags_template'))
        if template is not None:
            flags = [x.replace('{source}', str(s)).replace('{overlay}', str(overlay)) for x in template]
            if 'reference_source_sha256' in row:
                assert sha(s/path) == row['reference_source_sha256'], ('external source differs from selected inventory', source)
        flags += [x.replace('{source}', str(s)) for x in row.get('extra_flags_template', [])]
        g3_trace_unit = path.name in (
            'lift_session.c', 'lift_videoout.c', 'lift_equeue.c', 'lift_videocore_bridge.c',
            'backend.cpp', 'liverpool.cpp', 'vk_scheduler.cpp',
        )
        if g3_trace_unit:
            flags.append('-I'+str(s/'runtime/switch/source'))
        uses_variant_header = (
            source.startswith(('runtime/', 'renderer/'))
            and path.suffix in ('.c', '.cpp', '.cc', '.cxx', '.S')
        )
        if uses_variant_header:
            flags.extend(['-include', str(variant_header_path)])
            flags.extend(variant_override_defines)
        if overlap_diag and path.name in overlap_files:
            flags += ['-DLIFT_DIAG_OVERLAP=1']
        assert not any(x.startswith('-flto') for x in flags), 'LTO prohibited in phase 1'
        if async_unit:
            flags = [f for f in flags if not f.startswith('-DLIFT_EXPERIMENT_ASYNC_PRESENT=')]
            flags.append('-DLIFT_EXPERIMENT_ASYNC_PRESENT=1')
        if async_off_unit:
            flags = [f for f in flags if not f.startswith('-DLIFT_EXPERIMENT_ASYNC_PRESENT=')]
            flags.append('-DLIFT_EXPERIMENT_ASYNC_PRESENT=0')
        if diag_main_cpu_unit:
            flags.append('-DLIFT_DIAG_MAIN_CPU=1')
        if pc_sampler_unit:
            flags.extend(['-DLIFT_DIAG_MAIN_CPU=1', '-DLIFT_PC_SAMPLER=1'])
        if earlyflip_trace_pc_sampler_unit or pc_sampler_wait_unit or pc_sampler_cp_unit:
            flags.append('-DLIFT_PC_SAMPLER=1')
        if present_trace_unit:
            flags.append('-DLIFT_PRESENT_TRACE=1')
        if early_flip_unit:
            flags.append('-DLIFT_EXPERIMENT_ASYNC_EARLY_FLIP=1')
        if earlyflip_deferred_unit:
            flags.append('-DLIFT_EXPERIMENT_EARLY_FLIP_DEFERRED=1')
        if 'earlyflip_vo_cp_done' in enabled and path.name == 'lift_videoout.c':
            flags.append('-DLIFT_EARLYFLIP_VO_ON_CP_DONE=1')
        if 'earlyflip_skip_wgi' in enabled and path.name == 'backend.cpp':
            flags.append('-DLIFT_EARLYFLIP_SKIP_WGI=1')
        if 'earlyflip_c2' in enabled and path.name in {'backend.cpp', 'liverpool.cpp', 'lift_videoout.c', 'gnm_driver.c', 'lift_async_present.c', 'lift_pm4_queue.c', 'lift_equeue.c', 'l2_pass_timing.c', 'lift_videocore_bridge.c', 'lift_nro_io.c'}:
            flags.append('-DLIFT_EARLYFLIP_C2=1')
        if 'occl_real_only' in enabled and path.name == 'gnm_driver.c':
            flags.append('-DLIFT_OCCL_REAL_ONLY=1')
        if memcpy_coalesce_unit:
            flags.append('-DLIFT_VC_INVAL_TLS_COALESCE=1')
        if diag_memcpy_hist_unit:
            flags.append('-DLIFT_DIAG_MEMCPY_HIST=1')
        if fast_memcpy_leaf_unit:
            flags.append('-DLIFT_FAST_MEMCPY_LEAF=1')
        if fast_tramp_sync_tls_unit:
            flags.extend(['-include', str(s/'runtime/switch/source/lift_tramp_sync_tls.inc')])
        if fixed_cores_unit:
            flags.append('-DLIFT_EXPERIMENT_FIXED_CORES=1')
        if source in SHADER_CACHE_KEY_SOURCES:
            flags.append(f'-DT8_SHADER_CACHE_KEY="{shader_cache_key}"')
        if bb_futex_unit:
            flags.append('-DLIFT_EXPERIMENT_BB_FUTEX=1')
        if fast_guest_ctx_unit:
            flags.append('-DLIFT_EXPERIMENT_FAST_GUEST_CTX=1')
        PGO_RUNTIME_SOURCES = {
            'runtime/switch/source/lift_dispatch.c',
            'runtime/switch/frozen_aux/selected/dispatch_gen_patched.c',
            'runtime/switch/source/lift_equeue.c',
            'runtime/switch/source/lift_pm4_queue.c',
            'runtime/switch/source/lift_sync.c',
            'runtime/switch/source/selected/t3666/lift_threads/lift_threads.c',
            'runtime/switch/source/lift_videoout.c',
            'runtime/switch/source/lift_hle_io.c',
            'runtime/switch/source/lift_hle_oodle.c',
            'runtime/switch/source/lift_hle_platform.c',
            'runtime/switch/source/lift_fast_libc.c',
            'runtime/bare/gnm/gnm_driver.c',
            'runtime/switch/source/lift_videocore_bridge.c',
            'runtime/switch/source/lift_async_present.c',
            'runtime/switch/source/lift_guest_arena.c',
            'runtime/switch/source/lift_job_memory.c',
            'runtime/switch/source/lift_nro_io.c',
            'runtime/switch/source/selected/t3666/lift_vc_pthread_stack/lift_vc_pthread_stack.c',
            'runtime/switch/source/selected/t3670/lift_capture_context/lift_capture_context.c',
            'runtime/bare/guest_context.c',
            'runtime/bare/heapwatch.c',
            'runtime/bare/libm_shims.c',
            'runtime/bare/ooz/ooz_glue.cpp',
        }
        pgo_target = row.get('name', '').startswith('src__video_core__') or (
            ('pgo_gen_rt' in enabled or 'pgo_use_rt' in enabled) and source in PGO_RUNTIME_SOURCES
        )
        if 'pgo_gen' in enabled:
            assert 'pgo_use' not in enabled and 'pgo_use_rt' not in enabled, 'pgo_gen and pgo_use are mutually exclusive'
            if pgo_target:
                flags.extend(['-fprofile-generate', '-fprofile-info-section'])
            if path.name == 'lift_pgo_dump.c':
                flags.append('-DLIFT_PGO_GEN=1')
                if 'pgo_gen_rt' in enabled:
                    flags.append('-DLIFT_PGO_GEN_RT=1')
        recipe_flags = flags
        use_pgo_profile = False
        pgo_dir = None
        if 'pgo_use' in enabled and pgo_target:
            # GCC matches profiles by function index and CFG, so the overlapped-frame sources need their own recording.
            input_root = a.input_root.resolve() if a.input_root else root / 'NO-BORRAR'
            pgo_dir = input_root / 'pgo' / (
                'pgo-c2-merged' if 'earlyflip_c2' in enabled else
                'pgo-rt-merged' if 'pgo_use_rt' in enabled else 'p431b-merged')
            if pgo_dir.is_dir():
                gen_flags = flags + ['-fprofile-generate', '-fprofile-info-section']
                recipe_flags = gen_flags
                use_pgo_profile = True
                flags.extend([
                    '-fprofile-use=' + str(b / 'profiles'),
                    '-fprofile-partial-training',
                    '-fprofile-correction',
                    '-Wmissing-profile',
                    '-Wcoverage-mismatch',
                    '-Wno-error=missing-profile',
                    '-Wno-error=coverage-mismatch',
                ])
            elif a.frozen_aux_dir is None:
                assert pgo_dir.is_dir(), f'missing pgo profile dir: {pgo_dir}'
        # All variants are prepared before linking. Distinct recipes for the
        # same source must keep distinct objects and compile receipts.
        recipe = [source, unit_name, compiler, [f.replace(str(b) + '/', '{build}/') for f in recipe_flags]]
        object_key = json.dumps(recipe, separators=(',', ':'))
        obj = b/'objects'/(hashlib.sha256(object_key.encode()).hexdigest()[:16]+'.o')
        obj.parent.mkdir(exist_ok=True)
        if use_pgo_profile and pgo_dir is not None:
            pgo_manifest = read(pgo_dir / 'manifest.json')
            src_gcda = pgo_dir / pgo_manifest[source]
            assert src_gcda.is_file(), f'missing merged gcda for {source}: {src_gcda}'
            dst_gcda = b / 'profiles' / str(obj.with_suffix('.gcda')).lstrip('/')
            dst_gcda.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_gcda, dst_gcda)
        dep = obj.with_suffix('.d')
        receipt = obj.with_suffix('.receipt.json')
        command = [compiler, *flags, '-MMD', '-MP', '-MF', str(dep), '-c', str(s/path), '-o', str(obj)]
        # T6104 used a cached lift_nro_io.o compiled outside the training
        # directory. GCC includes the input spelling in local PGO identities.
        # Keep it stable and independent of the absolute build directory.
        if source == 'runtime/switch/source/lift_nro_io.c' and 'pgo_use' in enabled:
            command[command.index('-c') + 1] = (s / path).relative_to(b).as_posix()
        wrapper = s/'scripts/t1987/compile_with_receipt.py'
        invoke = [sys.executable, str(wrapper), '--object', str(obj), '--output-receipt', str(receipt), '--source-repo', str(root), '--source-commit', commit, '--source', source+'='+str(s/path), '--depfile', str(dep), '--depfile-repo-root', str(s), '--', *command]
        dependencies = [str(variant_header_path)] if uses_variant_header else []
        if row['profile'] == 'renderer':
            split = invoke.index('--')
            for original, dest in aliases:
                invoke[split:split] = ['--header', original+'='+str(dest)]
                split += 2; dependencies.append(str(dest))
        if row.get('transform'):
            generated = b/'generated'/path.name
            generated.parent.mkdir(exist_ok=True)
            script = s/'build/noncorpus/transform.py'
            spec = dict(name=row['transform'], script=dict(git_path='build/noncorpus/transform.py', local_path=str(script)), inputs=[dict(git_path=source, local_path=str(s/path))], outputs=[str(generated)], command=[sys.executable, str(script), row['transform'], str(s/path), str(generated)])
            for name in row.get('transform_inputs', []):
                spec['inputs'].append(dict(git_path=name, local_path=str(s/name)))
            specpath = b/'generated'/(path.name+'.transform.json')
            save(specpath, spec)
            command[command.index(str(s/path))] = str(generated)
            split = invoke.index('--'); invoke = invoke[:split]+['--generated-source', str(generated), '--transform-spec', str(specpath)]+['--', *command]
            dependencies += [str(script), str(specpath)]
            dependencies += [str(s/name) for name in row.get('transform_inputs', [])]
        if source.endswith('nro_filelist.S'):
            filelist = 'runtime/switch/frozen_aux/filelist.txt'
            split = invoke.index('--'); invoke[split:split] = ['--header', filelist+'='+str(s/filelist)]
            dependencies.append(str(s/filelist))
        compiled_commit = commit; reused = False
        src_sha = content(s/path)
        norm_cmd = object_cache.normalize_command(command, b)
        bucket = object_cache.cache_bucket(object_key, norm_cmd, src_sha, compiler_sha(compiler))
        t_cmds = [spec['command']] if row.get('transform') else []
        previous_receipt = None
        if receipt.exists() and obj.exists():
            try:
                cand = read(receipt)
            except (OSError, ValueError):
                cand = None
            if cand and object_cache.validate_receipt(
                cand, obj, command, b, commit=commit, header_shadowed_fn=header_shadowed, digest_fn=content, transform_cmds=t_cmds
            ):
                previous_receipt = cand
        if previous_receipt is None and cache_dir:
            previous_receipt = object_cache.restore_cached_object(
                cache_dir, bucket, obj, receipt, command, b, commit=commit, header_shadowed_fn=header_shadowed, digest_fn=content, transform_cmds=t_cmds
            )
        if previous_receipt is not None:
            compiled_commit = previous_receipt['sources'][0]['commit']
            invoke[invoke.index('--source-commit')+1] = compiled_commit
            reused = True
        units.append(dict(variable_object=diag_main_cpu_unit or pc_sampler_wait_unit or pc_sampler_cp_unit or pc_sampler_unit or earlyflip_trace_pc_sampler_unit or diag_memcpy_hist_unit or fast_memcpy_leaf_unit or fast_tramp_leaf_unit or f2a_call_shim_unit or fast_tramp_sync_tls_unit or trampoline_top_diag_unit or path.name in overlap_files, name=unit_name, source=source, source_sha256=src_sha, object=str(obj), depfile=str(dep), receipt=str(receipt), cache_bucket=bucket, transform_commands=t_cmds, command=command, invoke=invoke, dependencies=dependencies, compiled_source_commit=compiled_commit, reused_source_equivalent=reused, source_equivalent_to_commit=commit))
    try:
        check_odr_define_guard(units, s)
    except ValueError as exc:
        raise SystemExit(str(exc))
    # Preserve the report schema for legacy variants with these flags disabled.
    for flag in ('async_rebuild', 'cp_prof', 'occl_hidden', 'occl_query'):
        if flag not in enabled:
            variant.pop(flag)
    variant['overlap_diagnostic'] = overlap_diag
    if overlap_diag:
        variant['diagnostic'] = 'ON'
    manifest = dict(source_commit=commit, config_sha256=sha(cfgpath), reference_sha256=cfg['reference_nro_sha256'], variant=variant, variant_config_header=str(variant_header_path), variant_config_header_sha256=variant_header_hash, link_role_map={'lift_async_present_off.o': 'lift_async_present_on.o'} if async_rebuild else {}, units=units, blockers=problems, complete=False, required_symbols=cfg['required_symbols'], corpus_regenerated=False, historical_objects_selected=False)
    save(e/'configured-inputs.json', manifest)
    graph = ['ninja_required_version = 1.10', 'rule compile', '  command = $cmd', '  depfile = $dep', '  deps = gcc', '  description = COMPILE $in', 'rule incomplete', '  command = python3 -c '+shlex.quote('raise SystemExit("source/link contract incomplete; see configured-inputs.json")')]
    outputs = []
    for u in units:
        outputs.append(esc(u['object']))
        graph += ['build '+esc(u['object'])+' | '+esc(u['receipt'])+': compile '+esc(s/u['source'])+' | '+esc(s/'scripts/t1987/compile_with_receipt.py')+' '+ ' '.join(esc(p) for p in u['dependencies']), '  dep = '+esc(u['depfile']), '  cmd = '+shlex.join(u['invoke']).replace('$', '$$')]
    graph += ['build compiled: phony '+' '.join(outputs), 'build control: incomplete', 'default control']
    content = '\n'.join(graph)+'\n'; ninja = b/'build.ninja'
    if not ninja.exists() or ninja.read_text() != content: ninja.write_text(content)
    print(json.dumps(dict(commit=commit, tracked_compile_units=len(units), blockers=len(problems), graph=str(ninja), complete=False)))
    if not a.prepare: raise SystemExit('Refusing build: source/configuration/link contracts remain incomplete')

if __name__ == '__main__': main()
