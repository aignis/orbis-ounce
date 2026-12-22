#!/usr/bin/env python3
"""Incremental ISA and variant-flag audit for build_nro manifests.

Compares a new configured-inputs.json against an optional reference manifest:
  * checks every unit against the reference by whole-object sha256 and
    non-debug/executable section hashes;
  * requires differing units to fall within EXPECTED_DIFFERS (plus DECL_ONLY
    header consumers);
  * checks forbidden AArch64 mnemonics (SME/SVE/MTE/BF16/I8MM/FlagM2/FRINTTS);
  * verifies variant flags (async, early flip, present trace) appear only in
    the intended units, with PRESENT_TRACE asserted according to --trace.
"""
import argparse
import hashlib
import json
import mmap
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

def _default_objdump():
    env = os.environ.get('OBJDUMP')
    if env:
        return env
    if sys.platform == 'win32':
        return 'wsl:llvm-objdump-19'
    for candidate in ('llvm-objdump-19', 'llvm-objdump-18', 'llvm-objdump'):
        found = shutil.which(candidate)
        if found:
            return found
    return 'llvm-objdump'


DEFAULT_OD = _default_objdump()
DEFAULT_NM = os.environ.get('NM', '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm')

ROLE = {'lift_async_present_off.o': 'lift_async_present_on.o'}

EXPECTED_DIFFERS = {
    'backend.cpp.o': 'CpProf + present_at/generation + present trace paths',
    'lift_async_present_on.o': 'watermark + watchdog + present trace',
    'lift_videoout.o': 'early flip flag + admission watermark + watchdog + present trace',
    'runtime_lift.o': 'PC sampler + no_present_10s watchdog dump under PRESENT_TRACE',
    'lift_render_job.o': 'job tail field + lift_render_flip_at_gen',
    'lift_videocore_bridge.o': 'lift_vc_present_at call',
    'lift_videocore_stubs.o': 'weak lift_vc_present_at/generation stubs',
    'lift_nro_io.o': 'session profile append used by CpProf',
    'src__video_core__amdgpu__liverpool.cpp.o': 'CpProf scopes',
    'src__video_core__buffer_cache__buffer_cache.cpp.o': 'CpProf scopes',
    'src__video_core__texture_cache__texture_cache.cpp.o': 'CpProf scopes',
    'src__video_core__renderer_vulkan__vk_rasterizer.cpp.o': 'CpProf scopes',
    'src__video_core__renderer_vulkan__vk_master_semaphore.cpp.o': 'CpProf scopes',
    'src__video_core__renderer_vulkan__vk_scheduler.cpp.o': 'CpProf scopes',
    'src__video_core__renderer_vulkan__vk_pipeline_cache.cpp.o': 'CpProf scopes',
    'src__video_core__texture_cache__tile_manager.cpp.o': 'PRESENT_TRACE=1 flag only',
}

DECL_ONLY = {
    'lift_dispatch.o': 'includes lift_videocore_abi.h (new prototypes only)',
    'lift_fast_libc.o': 'includes lift_videocore_abi.h (new prototypes only)',
    'lift_heap.o': 'includes lift_videocore_abi.h (new prototypes only)',
}

BUILD_ROOT = re.compile(rb'/home/[^/]+/[^/]+/[^/]+')
FLAGM2 = {b'\x5f\x40\x00\xd5': 'axflag', b'\x3f\x40\x00\xd5': 'xaflag'}
FLAGM2_WORD = re.compile(b'|'.join(map(re.escape, FLAGM2)))
DISASM_LINE = re.compile(r'^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]{8})\s+(.+?)\s*$')
FLAGM2_DISASM = re.compile(r'^(?:axflag|xaflag)\b|^msr\s+S0_0_C4_C0_[12]\b')
LIBGCC_SME_OPCODES = {0x04305A10, 0x04E0E3F0} | set(range(0xE1206200, 0xE1206210))
ISA_FILTER = r'<unknown>|S0_0_C4_C0_[12]|axflag|xaflag'
ISA_CACHE_VERSION = 'isa-v2'
_ISA_POLICY_DIGEST = hashlib.sha256(
    json.dumps({
        'mcpu': 'cortex-a78c',
        'mattr': '+crypto',
        'filter': ISA_FILTER,
        'sme': sorted(LIBGCC_SME_OPCODES),
    }, sort_keys=True).encode('utf-8')
).hexdigest()[:16]
_OBJDUMP_VER_CACHE = {}


def _default_cache_path():
    repo_root = Path(__file__).resolve().parent.parent
    try:
        common = subprocess.check_output(
            ['git', '-C', str(repo_root), 'rev-parse', '--git-common-dir'],
            text=True, stderr=subprocess.DEVNULL, timeout=5,
        ).strip()
        if common:
            common_path = Path(common)
            if not common_path.is_absolute():
                common_path = (repo_root / common_path).resolve()
            if common_path.name == '.git':
                return common_path.parent / '.relevo' / 'isa_audit_cache.json'
    except (OSError, subprocess.SubprocessError):
        pass
    return repo_root / '.relevo' / 'isa_audit_cache.json'


def _objdump_version(od_bin):
    if od_bin in _OBJDUMP_VER_CACHE:
        return _OBJDUMP_VER_CACHE[od_bin]
    ver = None
    try:
        if od_bin.startswith('wsl:'):
            tool = od_bin[4:]
            proc = subprocess.run(
                ['wsl', '-d', 'Ubuntu', '--', 'bash', '-c', f'{shlex.quote(tool)} --version'],
                capture_output=True, text=True, errors='replace', timeout=15,
            )
        else:
            proc = subprocess.run(
                [od_bin, '--version'],
                capture_output=True, text=True, errors='replace', timeout=15,
            )
        if proc.returncode == 0:
            header = []
            for line in proc.stdout.splitlines():
                stripped = line.strip()
                if stripped.startswith('Registered Targets:'):
                    break
                if stripped:
                    header.append(stripped)
            if header:
                ver_hash = hashlib.sha256('\n'.join(header).encode('utf-8')).hexdigest()[:16]
                ver = f'{ver_hash}:{_ISA_POLICY_DIGEST}'
    except (OSError, subprocess.SubprocessError):
        pass
    _OBJDUMP_VER_CACHE[od_bin] = ver
    return ver


def _load_isa_cache(cache_path):
    p = Path(cache_path)
    if not p.is_file():
        return {'version': ISA_CACHE_VERSION, 'objects': {}, 'binaries': {}}
    try:
        doc = json.loads(p.read_text(encoding='utf-8'))
        if (isinstance(doc, dict) and doc.get('version') == ISA_CACHE_VERSION
                and isinstance(doc.get('objects'), dict)
                and isinstance(doc.get('binaries'), dict)):
            valid_objs = {
                k: v for k, v in doc['objects'].items()
                if isinstance(k, str) and isinstance(v, list) and all(isinstance(x, str) for x in v)
            }
            valid_bins = {
                k: v for k, v in doc['binaries'].items()
                if isinstance(k, str) and isinstance(v, list) and all(isinstance(x, str) for x in v)
            }
            return {'version': ISA_CACHE_VERSION, 'objects': valid_objs, 'binaries': valid_bins}
    except (OSError, ValueError):
        pass
    return {'version': ISA_CACHE_VERSION, 'objects': {}, 'binaries': {}}


def _save_isa_cache(cache_path, cache):
    p = Path(cache_path)
    tmp = None
    try:
        p.parent.mkdir(parents=True, exist_ok=True)
        tmp = p.with_suffix(p.suffix + f'.{os.getpid()}.{uuid.uuid4().hex[:8]}.tmp')
        tmp.write_text(json.dumps(cache, indent=1) + '\n', encoding='utf-8')
        os.replace(tmp, p)
        tmp = None
    except OSError:
        pass
    finally:
        if tmp is not None:
            try:
                tmp.unlink()
            except OSError:
                pass


def flagm2_counts(path):
    """Count aligned FlagM2 opcodes in NRO text or executable ELF sections."""
    counts = dict.fromkeys(FLAGM2.values(), 0)
    with open(path, 'rb') as binary, mmap.mmap(binary.fileno(), 0, access=mmap.ACCESS_READ) as data:
        if data[0x10:0x14] == b'NRO0':
            offset, size = struct.unpack_from('<II', data, 0x20)
            if offset != 0 or size < 0x80:
                raise ValueError(f'{path}: invalid NRO text range')
            # The NRO header and build ID occupy 0x10..0x7f inside text.
            ranges = [(0, 0x10), (0x80, size - 0x80)]
        elif data[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', data, 0x12)[0] == 183:
            shoff, = struct.unpack_from('<Q', data, 0x28)
            stride, count = struct.unpack_from('<HH', data, 0x3a)
            if stride != 64 or not count:
                raise ValueError(f'{path}: missing ELF section table')
            ranges = []
            for i in range(count):
                _, kind, flags, _, offset, size = struct.unpack_from('<IIQQQQ', data, shoff + i * stride)
                if flags & 4 and kind != 8:  # SHF_EXECINSTR, excluding SHT_NOBITS.
                    ranges.append((offset, size))
        else:
            raise ValueError(f'{path}: expected an NRO or little-endian AArch64 ELF')
        for offset, size in ranges:
            if offset + size > len(data):
                raise ValueError(f'{path}: truncated executable range')
            for match in FLAGM2_WORD.finditer(data, offset, offset + size):
                if (match.start() - offset) % 4 == 0:
                    counts[FLAGM2[match[0]]] += 1
    return counts


def load_manifest(path):
    with open(path, 'r', encoding='utf-8') as f:
        return {u['name']: u for u in json.load(f)['units']}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def sections(path):
    data = Path(path).read_bytes()
    e_shoff, = struct.unpack_from('<Q', data, 0x28)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', data, 0x3a)
    sh = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        sh.append(struct.unpack_from('<IIQQQQIIQQ', data, off))
    stroff = sh[e_shstrndx][4]
    out = {}
    for name, typ, flags, addr, offset, size, link, info, align, entsize in sh:
        end = data.index(b'\0', stroff + name)
        sname = data[stroff + name:end].decode()
        body = b'' if typ == 8 else data[offset:offset + size]
        body = BUILD_ROOT.sub(b'BUILDROOT', body)
        out[sname] = (typ, flags, hashlib.sha256(body).hexdigest())
    return out


def syms(nm_bin, path, undef):
    out = subprocess.check_output(
        [nm_bin] + (['-u'] if undef else ['--defined-only']) + [path],
        text=True, errors='replace'
    )
    return {line.split()[-1] for line in out.splitlines() if line.split()}


def _to_wsl_path(path):
    p = os.path.abspath(str(path))
    if len(p) >= 2 and p[1] == ':':
        drive = p[0].lower()
        rest = p[2:].replace('\\', '/')
        return f'/mnt/{drive}{rest}'
    return p.replace('\\', '/')


def _run_llvm_objdump(od_bin, elf_path, filter_pattern=None):
    """Run llvm-objdump -d --mcpu=cortex-a78c --mattr=+crypto on elf_path."""
    def _pipe_script(base_cmd_str, pattern):
        return (
            f'{base_cmd_str} | grep -E {shlex.quote(pattern)}\n'
            's=("${PIPESTATUS[@]}")\n'
            'if [ "${s[0]}" -ne 0 ]; then exit "${s[0]}"; fi\n'
            'if [ "${s[1]}" -gt 1 ]; then exit "${s[1]}"; fi\n'
            'exit 0\n'
        )
    if od_bin.startswith('wsl:'):
        tool = od_bin[4:]
        wsl_elf = _to_wsl_path(elf_path)
        cmd_str = f'{shlex.quote(tool)} -d --mcpu=cortex-a78c --mattr=+crypto {shlex.quote(wsl_elf)}'
        script = _pipe_script(cmd_str, filter_pattern) if filter_pattern else (cmd_str + '\n')
        proc = subprocess.run(
            ['wsl', '-d', 'Ubuntu', '--', 'bash'],
            input=script.encode('utf-8'),
            capture_output=True,
        )
        return proc.returncode, proc.stdout.decode('utf-8', errors='replace')
    cmd = [od_bin, '-d', '--mcpu=cortex-a78c', '--mattr=+crypto', str(elf_path)]
    if filter_pattern and shutil.which('grep'):
        script = _pipe_script(' '.join(shlex.quote(c) for c in cmd), filter_pattern)
        proc = subprocess.run(['bash'], input=script.encode('utf-8'), capture_output=True)
        return proc.returncode, proc.stdout.decode('utf-8', errors='replace')
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
        return proc.returncode, proc.stdout
    except OSError:
        return 127, ''


def _nro_exec_ranges(data):
    """Return executable (offset, size) ranges of an NRO, excluding NRO0 and MOD0 headers."""
    offset, size = struct.unpack_from('<II', data, 0x20)
    if offset != 0 or size < 0x80 or size > len(data):
        raise ValueError('invalid NRO text range')
    ranges = [(0, 0x8)]
    mod0_off, = struct.unpack_from('<I', data, 0x4)
    mod0_end = 0x80
    if 0x80 <= mod0_off <= size - 0x38 and data[mod0_off:mod0_off + 4] == b'MOD0':
        lny2 = data.find(b'LNY2', mod0_off, min(size, mod0_off + 0x40))
        mod0_end = (lny2 + 8) if lny2 != -1 else (mod0_off + 0x38)
        if mod0_off > 0x80:
            ranges.append((0x80, mod0_off - 0x80))
    if mod0_end < size:
        ranges.append((mod0_end, size - mod0_end))
    return ranges


def _write_nro_elf(nro_path, elf_path):
    """Wrap NRO executable text ranges in a minimal AArch64 ELF for llvm-objdump."""
    data = Path(nro_path).read_bytes()
    if data[0x10:0x14] != b'NRO0':
        raise ValueError(f'{nro_path}: not an NRO0 binary')
    ranges = _nro_exec_ranges(data)
    shstr = b'\x00' + b'\x00'.join(f'.text.{i}'.encode() for i in range(len(ranges))) + b'\x00.shstrtab\x00'
    ehdr_size = 64
    shdr_size = 64
    num_sh = len(ranges) + 2
    cur_off = ehdr_size
    shdrs = [struct.pack('<IIQQQQIIQQ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)]
    str_pos = 1
    chunks = []
    for idx, (off, sz) in enumerate(ranges):
        chunks.append(data[off:off + sz])
        shdrs.append(struct.pack('<IIQQQQIIQQ', str_pos, 1, 6, off, cur_off, sz, 0, 0, 4, 0))
        cur_off += sz
        str_pos += len(f'.text.{idx}') + 1
    off_shstr = cur_off
    off_shdr = (off_shstr + len(shstr) + 7) & ~7
    shdrs.append(struct.pack('<IIQQQQIIQQ', str_pos, 3, 0, 0, off_shstr, len(shstr), 0, 0, 1, 0))
    ehdr = struct.pack(
        '<16sHHIQQQIHHHHHH',
        b'\x7fELF\x02\x01\x01' + b'\x00' * 9,
        2, 183, 1, 0, 0, off_shdr, 0, ehdr_size, 0, 0, shdr_size, num_sh, num_sh - 1,
    )
    with open(elf_path, 'wb') as out:
        out.write(ehdr)
        for chunk in chunks:
            out.write(chunk)
        out.write(shstr)
        out.write(b'\x00' * (off_shdr - (off_shstr + len(shstr))))
        for sh in shdrs:
            out.write(sh)
    return data


def _is_nro_trampoline_string(data, addr):
    """Check if addr in NRO .text lies inside an inline _recomp_* ASCII string literal."""
    lo = max(0, addr - 64)
    hi = min(len(data), addr + 8)
    str_start = data.rfind(b'_recomp_', lo, hi)
    if str_start == -1:
        return False
    str_end = data.find(b'\x00', str_start, min(len(data), str_start + 128))
    if str_end == -1:
        return False
    return str_start <= addr + 3 and addr < str_end


def _is_libgcc_sme_stub(data, addr, opcode):
    """Allow the devkitA64 libgcc runtime-guarded SMEZA save/restore stub in linked NROs."""
    if opcode not in LIBGCC_SME_OPCODES:
        return False
    # Require nearby str za[w15, 0] (0xe1206200) to avoid masking isolated SME/SVE opcodes.
    lo = max(0, addr - 0x60)
    hi = min(len(data), addr + 0x60)
    return b'\x00\x62\x20\xe1' in data[lo:hi]


def _filter_disasm_hits(out, is_nro=False, nro_data=None, base_addr=0):
    hits = []
    for line in out.splitlines():
        m = DISASM_LINE.match(line)
        if not m:
            continue
        addr_hex, op_hex, rest = m.groups()
        addr = base_addr + int(addr_hex, 16)
        opcode = int(op_hex, 16)
        if '<unknown>' in rest:
            if is_nro and (_is_nro_trampoline_string(nro_data, addr) or _is_libgcc_sme_stub(nro_data, addr, opcode)):
                continue
            hits.append(f'0x{addr:x}: 0x{op_hex} <unknown>')
        elif FLAGM2_DISASM.match(rest):
            hits.append(f'0x{addr:x}: 0x{op_hex} {rest}')
    return hits


def _write_chunk_elf(elf_path, body, vaddr):
    shstr = b'\x00.text\x00.shstrtab\x00'
    ehdr_size = 64
    shdr_size = 64
    cur_off = ehdr_size
    size = len(body)
    sh_text = struct.pack('<IIQQQQIIQQ', 1, 1, 6, vaddr, cur_off, size, 0, 0, 4, 0)
    cur_off += size
    off_shstr = cur_off
    off_shdr = (off_shstr + len(shstr) + 7) & ~7
    sh_str = struct.pack('<IIQQQQIIQQ', 7, 3, 0, 0, off_shstr, len(shstr), 0, 0, 1, 0)
    ehdr = struct.pack(
        '<16sHHIQQQIHHHHHH',
        b'\x7fELF\x02\x01\x01' + b'\x00' * 9,
        2, 183, 1, 0, 0, off_shdr, 0, ehdr_size, 0, 0, shdr_size, 3, 2,
    )
    with open(elf_path, 'wb') as out:
        out.write(ehdr)
        out.write(body)
        out.write(shstr)
        out.write(b'\x00' * (off_shdr - (off_shstr + len(shstr))))
        out.write(struct.pack('<IIQQQQIIQQ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
        out.write(sh_text)
        out.write(sh_str)


def check_isa_whitelist_parallel(od_bin, nro_path, workers=8, chunk_bytes=6 << 20):
    """Parallel chunked Cortex-A78C disassembly of an NRO's executable text."""
    nro_data = Path(nro_path).read_bytes()
    if nro_data[0x10:0x14] != b'NRO0':
        raise ValueError(f'{nro_path}: not an NRO0 binary')
    ranges = _nro_exec_ranges(nro_data)
    chunks = []
    for off, size in ranges:
        if size <= chunk_bytes:
            chunks.append((off, size))
            continue
        pos = off
        end = off + size
        step = chunk_bytes & ~3
        while pos < end:
            sz = min(step, end - pos)
            chunks.append((pos, sz))
            pos += sz

    tmp_dir = tempfile.TemporaryDirectory()
    try:
        chunk_specs = []
        for idx, (off, sz) in enumerate(chunks):
            elf_path = Path(tmp_dir.name) / f'chunk_{idx}.elf'
            _write_chunk_elf(elf_path, nro_data[off:off + sz], off)
            chunk_specs.append((str(elf_path), off))

        def _audit_chunk(spec):
            elf_path, _ = spec
            rc, out = _run_llvm_objdump(od_bin, elf_path, filter_pattern=ISA_FILTER)
            if rc != 0:
                return [f'<objdump failed rc={rc}>']
            return _filter_disasm_hits(out, is_nro=True, nro_data=nro_data, base_addr=0)

        max_w = max(1, min(workers, len(chunk_specs)))
        hits = []
        if max_w == 1:
            for spec in chunk_specs:
                hits.extend(_audit_chunk(spec))
        else:
            with ThreadPoolExecutor(max_workers=max_w) as ex:
                for chunk_hits in ex.map(_audit_chunk, chunk_specs):
                    hits.extend(chunk_hits)
        return hits
    finally:
        tmp_dir.cleanup()


def check_isa_whitelist(od_bin, path):
    """Disassemble executable sections with Cortex-A78C whitelist; return list of violations."""
    with open(path, 'rb') as f:
        magic = f.read(0x20)
    is_nro = len(magic) >= 0x14 and magic[0x10:0x14] == b'NRO0'
    nro_data = None
    tmp_dir = None
    try:
        if is_nro:
            tmp_dir = tempfile.TemporaryDirectory()
            elf_path = Path(tmp_dir.name) / 'nro_text.elf'
            nro_data = _write_nro_elf(path, elf_path)
            target = str(elf_path)
        else:
            target = str(path)
        rc, out = _run_llvm_objdump(od_bin, target, filter_pattern=ISA_FILTER)
    finally:
        if tmp_dir is not None:
            tmp_dir.cleanup()
    if rc != 0:
        return [f'<objdump failed rc={rc}>']
    return _filter_disasm_hits(out, is_nro=is_nro, nro_data=nro_data, base_addr=0)


def forbidden(od_bin, path):
    return check_isa_whitelist(od_bin, path)


def unit_flags(u):
    flags = [a for a in u.get('command', []) if a.startswith('-D')]
    paths = [a[2:] for a in u.get('command', []) if a.startswith('-I')]
    return set(flags), paths


def check_variant_flags(new, trace_mode, early_mode):
    fails = []
    early = sorted(n for n, u in new.items() if '-DLIFT_EXPERIMENT_ASYNC_EARLY_FLIP=1' in unit_flags(u)[0])
    trace = sorted(n for n, u in new.items() if '-DLIFT_PRESENT_TRACE=1' in unit_flags(u)[0])
    async_on = sorted(n for n, u in new.items() if '-DLIFT_EXPERIMENT_ASYNC_PRESENT=1' in unit_flags(u)[0])

    if early_mode == 'on' and early != ['lift_videoout.o']:
        fails.append(('flags', 'EARLY_FLIP=1 units: ' + repr(early)))
    elif early_mode == 'off' and early != []:
        fails.append(('flags', 'EARLY_FLIP=1 units: ' + repr(early)))
    elif early_mode is None and not (set(early) <= {'lift_videoout.o'}):
        fails.append(('flags', 'EARLY_FLIP=1 units: ' + repr(early)))

    async_unit = 'lift_async_present_on.o' if 'lift_async_present_on.o' in new else 'lift_async_present_off.o'
    expected_trace = sorted([async_unit, 'backend.cpp.o', 'lift_videoout.o', 'runtime_lift.o', 'src__video_core__texture_cache__tile_manager.cpp.o'])
    if trace_mode == 'on' and trace != expected_trace:
        fails.append(('flags', 'PRESENT_TRACE=1 units: ' + repr(trace) + ' expected: ' + repr(expected_trace)))
    elif trace_mode == 'off' and trace != []:
        fails.append(('flags', 'PRESENT_TRACE=1 units: ' + repr(trace) + ' expected: []'))
    elif trace_mode is None and trace not in ([], expected_trace):
        fails.append(('flags', 'PRESENT_TRACE=1 units: ' + repr(trace)))

    expected_async = [async_unit]
    if async_on != expected_async:
        fails.append(('flags', 'ASYNC_PRESENT=1 units: ' + repr(async_on)))

    return fails, {'early_flip': early, 'present_trace': trace, 'async_present': async_on}


def main():
    ap = argparse.ArgumentParser(description='Incremental ISA and variant-flag audit')
    ap.add_argument('new_manifest', nargs='?', help='Path to new configured-inputs.json')
    ap.add_argument('--binary', help='Final NRO or ELF to check for FlagM2, with or without a manifest')
    ap.add_argument('ref_manifest_pos', nargs='?', help='Optional path to reference configured-inputs.json')
    ap.add_argument('--ref', dest='ref_manifest_opt', help='Optional path to reference configured-inputs.json')
    ap.add_argument('--out', help='Optional output JSON path')
    ap.add_argument('--trace', choices=('on', 'off'), default=None, help='Assert PRESENT_TRACE=1 state')
    ap.add_argument('--early-flip', choices=('on', 'off'), default=None, help='Assert EARLY_FLIP=1 state')
    ap.add_argument('--objdump', default=DEFAULT_OD, help='Path to aarch64 objdump')
    ap.add_argument('--nm', default=DEFAULT_NM, help='Path to aarch64 nm')
    ap.add_argument('--full-isa', action='store_true', help='Force legacy full uncached ELF/NRO disassembly')
    ap.add_argument('--cache', default=str(_default_cache_path()), help='Path to ISA audit cache JSON')
    ap.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 4), help='Parallel objdump workers')
    args = ap.parse_args()

    ref_path = args.ref_manifest_opt or args.ref_manifest_pos
    if not args.new_manifest and (not args.binary or ref_path or args.trace or args.early_flip):
        ap.error('a manifest is required for reference and variant checks, or supply --binary alone')
    new = load_manifest(args.new_manifest) if args.new_manifest else {}
    ref = load_manifest(ref_path) if ref_path else None
    inv_role = {v: k for k, v in ROLE.items()}

    od_ver = _objdump_version(args.objdump) if not args.full_isa else None
    use_cache = (not args.full_isa) and (od_ver is not None)
    cache = _load_isa_cache(args.cache) if use_cache else None
    cache_dirty = False
    binary_cache_hit = False
    obj_cache_hits = 0
    obj_cache_misses = 0

    def _is_objdump_err(hits):
        return any(h.startswith('<objdump failed ') for h in hits)

    def _cached_forbidden(obj_path, obj_sha=None):
        nonlocal cache_dirty, obj_cache_hits, obj_cache_misses
        if not use_cache:
            return forbidden(args.objdump, obj_path)
        sha = obj_sha or sha256_file(obj_path)
        key = f'{ISA_CACHE_VERSION}|{od_ver}|{sha}'
        if key in cache['objects']:
            obj_cache_hits += 1
            return list(cache['objects'][key])
        obj_cache_misses += 1
        bad = forbidden(args.objdump, obj_path)
        if not _is_objdump_err(bad):
            cache['objects'][key] = bad
            cache_dirty = True
        return bad

    same, differs, fails, warnings = [], [], [], []
    metadata_only, text_changed, payload_diffs = [], [], []
    report = {}
    binary_counts = None
    binary_isa_hits = None
    if args.binary:
        try:
            binary_counts = flagm2_counts(args.binary)
            if any(binary_counts.values()):
                fails.append((args.binary, f'forbidden FlagM2 opcodes: {binary_counts}'))
            if use_cache:
                bin_sha = sha256_file(args.binary)
                bin_key = f'{ISA_CACHE_VERSION}|{od_ver}|{bin_sha}'
                if bin_key in cache['binaries']:
                    binary_isa_hits = list(cache['binaries'][bin_key])
                    binary_cache_hit = True
                else:
                    with open(args.binary, 'rb') as bf:
                        magic = bf.read(0x20)
                    if len(magic) >= 0x14 and magic[0x10:0x14] == b'NRO0':
                        binary_isa_hits = check_isa_whitelist_parallel(args.objdump, args.binary, workers=args.jobs)
                    else:
                        binary_isa_hits = check_isa_whitelist(args.objdump, args.binary)
                    if not _is_objdump_err(binary_isa_hits):
                        cache['binaries'][bin_key] = binary_isa_hits
                        cache_dirty = True
            else:
                binary_isa_hits = check_isa_whitelist(args.objdump, args.binary)
            if binary_isa_hits:
                sample = ', '.join(binary_isa_hits[:10])
                extra = f' (+{len(binary_isa_hits) - 10} more)' if len(binary_isa_hits) > 10 else ''
                fails.append((args.binary, f'non-A78C instructions ({len(binary_isa_hits)}): {sample}{extra}'))
        except (OSError, ValueError, struct.error) as error:
            fails.append((args.binary, str(error)))

    if ref is None and use_cache and new:
        to_audit = []
        unit_shas = {}
        for name, u in sorted(new.items()):
            sha = sha256_file(u['object'])
            unit_shas[name] = sha
            key = f'{ISA_CACHE_VERSION}|{od_ver}|{sha}'
            if key in cache['objects']:
                obj_cache_hits += 1
                bad = list(cache['objects'][key])
                report[name] = {'forbidden_new': bad}
                if bad:
                    fails.append((name, 'forbidden mnemonics: ' + ','.join(bad)))
            else:
                to_audit.append((name, u['object'], sha, key))
        if to_audit:
            obj_cache_misses += len(to_audit)
            max_w = max(1, min(args.jobs, len(to_audit)))
            if max_w == 1:
                results = [forbidden(args.objdump, p) for _, p, _, _ in to_audit]
            else:
                with ThreadPoolExecutor(max_workers=max_w) as ex:
                    results = list(ex.map(lambda item: forbidden(args.objdump, item[1]), to_audit))
            for (name, _, _, key), bad in zip(to_audit, results):
                if not _is_objdump_err(bad):
                    cache['objects'][key] = bad
                    cache_dirty = True
                report[name] = {'forbidden_new': bad}
                if bad:
                    fails.append((name, 'forbidden mnemonics: ' + ','.join(bad)))
    else:
        for name, u in sorted(new.items()):
            if ref is None:
                bad = forbidden(args.objdump, u['object'])
                report[name] = {'forbidden_new': bad}
                if bad:
                    fails.append((name, 'forbidden mnemonics: ' + ','.join(bad)))
                continue

            ref_name = inv_role.get(name, name)
            if ref_name not in ref:
                fails.append((name, 'REF unit missing (new role?)'))
                continue
            h_new, h_ref = sha256_file(u['object']), sha256_file(ref[ref_name]['object'])
            ns, rs = sections(u['object']), sections(ref[ref_name]['object'])
            exec_changed = sorted(
                s for s in set(ns) | set(rs)
                if s.startswith('.text') and ns.get(s) != rs.get(s)
            )
            payload_changed = sorted(
                s for s in set(ns) | set(rs)
                if not s.startswith('.debug') and not s.startswith('.rela.debug')
                and ns.get(s) != rs.get(s)
            )
            text_equal = not exec_changed
            entry = {
                'reason': EXPECTED_DIFFERS.get(name, DECL_ONLY.get(name, 'UNEXPECTED')),
                'ref_unit': ref_name,
                'full_sha_equal': h_new == h_ref,
                'text_equal': text_equal,
                'exec_sections_changed': exec_changed,
                'payload_sections_changed': payload_changed,
            }
            if h_new == h_ref:
                same.append(name)
            else:
                differs.append(name)
                if text_equal:
                    metadata_only.append(name)
                    if payload_changed:
                        payload_diffs.append(name)

            if text_equal:
                if name in EXPECTED_DIFFERS:
                    warnings.append((name, 'predicted code change did not happen'))
                entry['forbidden_new'] = []
                report[name] = entry
                continue

            text_changed.append(name)
            if name not in EXPECTED_DIFFERS:
                why = 'declaration-only consumer text changed' if name in DECL_ONLY else 'UNEXPECTED code change'
                fails.append((name, why))
            a = syms(args.nm, u['object'], False), syms(args.nm, u['object'], True)
            b = syms(args.nm, ref[ref_name]['object'], False), syms(args.nm, ref[ref_name]['object'], True)
            entry.update({
                'defined_added': sorted(a[0] - b[0]),
                'defined_removed': sorted(b[0] - a[0]),
                'undef_added': sorted(a[1] - b[1]),
                'undef_removed': sorted(b[1] - a[1]),
                'forbidden_new': _cached_forbidden(u['object'], obj_sha=h_new),
            })
            if entry['forbidden_new']:
                fails.append((name, 'forbidden mnemonics: ' + ','.join(entry['forbidden_new'])))
            report[name] = entry

    if use_cache and cache_dirty:
        _save_isa_cache(args.cache, cache)

    flag_summary = {}
    if args.new_manifest:
        flag_fails, flag_summary = check_variant_flags(new, args.trace, args.early_flip)
        fails.extend(flag_fails)

    result = {
        'status': 'FAIL' if fails else 'PASS',
        'new_manifest': args.new_manifest,
        'binary': args.binary,
        'binary_flagm2': binary_counts,
        'binary_isa_hits': binary_isa_hits,
        'isa_cache': {
            'mode': 'cached' if use_cache else 'full-isa',
            'path': args.cache if use_cache else None,
            'binary_hit': binary_cache_hit,
            'object_hits': obj_cache_hits,
            'object_misses': obj_cache_misses,
        },
        'ref_manifest': ref_path,
        'trace': args.trace,
        'units': len(new),
        'full_sha_identical': len(same),
        'full_sha_differs': sorted(differs),
        'metadata_only': sorted(metadata_only),
        'code_changed': sorted(text_changed),
        'expected_code_changed': sorted(EXPECTED_DIFFERS) if ref else [],
        'payload_only_diffs': sorted(payload_diffs),
        'flags': flag_summary,
        'warnings': warnings,
        'failures': fails,
        'report': report,
    }
    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(result, indent=1) + '\n', encoding='utf-8')

    if ref is not None:
        print('units=%d full_sha_identical=%d full_sha_differs=%d' % (len(new), len(same), len(differs)))
        print('code_changed :', ', '.join(sorted(text_changed)))
        print('metadata_only:', len(metadata_only), 'units (debug/build paths; code identical)')
        print('payload_only :', len(payload_diffs), 'units (rodata __FILE__ build paths; code identical)')
        print('skipped_code : %d units with executable sections identical to reference' % (len(new) - len(text_changed)))
    elif args.new_manifest:
        print('units=%d mode=standalone-isa-and-flags' % len(new))
    if flag_summary:
        print('flags        : trace=%s early_flip=%s async=%s' % (
            len(flag_summary['present_trace']), len(flag_summary['early_flip']), len(flag_summary['async_present'])))
    if binary_counts is not None:
        print(f"{'FAIL' if any(binary_counts.values()) else 'PASS'} FlagM2 {args.binary}: {binary_counts}")
    for w in warnings:
        print('WARN', w[0], '-', w[1])
    for f in fails:
        print('FAIL', f[0], '-', f[1])
    if args.out:
        print('report  :', args.out)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
