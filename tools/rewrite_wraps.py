#!/usr/bin/env python3
"""Rewrite intra-TU AArch64 B/BL calls to wrapped symbols in a linked ELF."""
import argparse
import mmap
import struct
import sys
from pathlib import Path

ELF_HDR = struct.Struct('<16sHHIQQQIHHHHHH')
SEC_HDR = struct.Struct('<IIQQQQIIQQ')
SYM_ENT = struct.Struct('<IBBHQQ')
WORD_ST = struct.Struct('<I')

SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHF_EXECINSTR = 4
EM_AARCH64 = 183

EXCLUDED_PREFIXES = ('f3_occl_', 'orbis_rhi_poc')


def read_cstr(data, str_off, str_size, name_off):
    if name_off >= str_size:
        return ''
    start = str_off + name_off
    end = data.find(b'\0', start, str_off + str_size)
    if end == -1:
        end = str_off + str_size
    return data[start:end].decode('utf-8', errors='replace')


def parse_elf(data):
    if len(data) < ELF_HDR.size:
        raise ValueError('file too small to be an ELF64')
    hdr = ELF_HDR.unpack_from(data, 0)
    if hdr[0][:7] != b'\x7fELF\x02\x01\x01' or hdr[2] != EM_AARCH64:
        raise ValueError('expected little-endian AArch64 ELF64')
    shoff, shentsize, shnum, shstrndx = hdr[6], hdr[11], hdr[12], hdr[13]
    if shentsize != SEC_HDR.size or shnum == 0 or shoff + shnum * shentsize > len(data):
        raise ValueError('invalid ELF section header table')
    sections = [SEC_HDR.unpack_from(data, shoff + i * shentsize) for i in range(shnum)]

    if shstrndx >= shnum:
        raise ValueError('invalid shstrndx')
    shstr_off, shstr_size = sections[shstrndx][4], sections[shstrndx][5]

    text_sec = None
    symtab_sec = None
    for sec in sections:
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, _, _, sh_entsize = sec
        name = read_cstr(data, shstr_off, shstr_size, sh_name)
        if name == '.text' and sh_type == SHT_PROGBITS and (sh_flags & SHF_EXECINSTR):
            if (sh_addr | sh_offset | sh_size) & 3 or sh_offset + sh_size > len(data):
                raise ValueError('invalid .text section bounds')
            text_sec = (sh_addr, sh_offset, sh_size)
        elif sh_type == SHT_SYMTAB:
            if sh_entsize != SYM_ENT.size or sh_size % sh_entsize or sh_link >= shnum:
                raise ValueError('invalid SHT_SYMTAB section')
            symtab_sec = (sh_offset, sh_size, sections[sh_link][4], sections[sh_link][5])

    if text_sec is None:
        raise ValueError('missing executable .text section')
    if symtab_sec is None:
        raise ValueError('missing SHT_SYMTAB symbol table')

    sym_off, sym_size, str_off, str_size = symtab_sec
    symbols = {}
    text_addrs = set()
    text_start, _, text_len = text_sec
    text_end = text_start + text_len

    for pos in range(sym_off, sym_off + sym_size, SYM_ENT.size):
        st_name, st_info, _, st_shndx, st_value, st_size = SYM_ENT.unpack_from(data, pos)
        if st_shndx == 0:
            continue
        if text_start <= st_value < text_end:
            text_addrs.add(st_value)
        name = read_cstr(data, str_off, str_size, st_name)
        if not name:
            continue
        # Prefer global/weak (STB > 0) or non-zero size if duplicate names exist.
        bind = st_info >> 4
        prev = symbols.get(name)
        if prev is None or (bind > prev[2]) or (bind == prev[2] and st_size > prev[1]):
            symbols[name] = (st_value, st_size, bind)

    sorted_text_addrs = sorted(text_addrs)
    return text_sec, symbols, sorted_text_addrs


def symbol_range(addr, size, sorted_text_addrs, text_end):
    if size > 0:
        return addr, addr + size
    # Fallback when st_size == 0: bound by the next symbol in .text.
    import bisect
    idx = bisect.bisect_right(sorted_text_addrs, addr)
    end = sorted_text_addrs[idx] if idx < len(sorted_text_addrs) else text_end
    return addr, max(addr + 4, end)


def merge_ranges(ranges, lo, hi):
    clipped = []
    for a, b in ranges:
        ca, cb = max(a, lo), min(b, hi)
        if ca < cb:
            clipped.append((ca, cb))
    clipped.sort()
    merged = []
    for a, b in clipped:
        if merged and a <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged


def complement_ranges(lo, hi, excluded):
    scan = []
    cur = lo
    for a, b in excluded:
        if cur < a:
            scan.append((cur, a))
        if cur < b:
            cur = b
    if cur < hi:
        scan.append((cur, hi))
    return scan


def rewrite_elf(elf_path, wrap_names):
    if sys.byteorder != 'little':
        raise RuntimeError('little-endian host required')

    with elf_path.open('r+b') as f:
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_WRITE) as mm:
            (text_addr, text_offset, text_size), symbols, sorted_text_addrs = parse_elf(mm)
            text_end = text_addr + text_size

            if wrap_names:
                targets = []
                for name in wrap_names:
                    if name not in symbols:
                        raise ValueError(f'missing target symbol {name!r}')
                    wrap_sym = f'__wrap_{name}'
                    if wrap_sym not in symbols:
                        raise ValueError(f'missing wrapper symbol {wrap_sym!r}')
                    targets.append((name, wrap_sym))
            else:
                targets = sorted(
                    (name, f'__wrap_{name}')
                    for name in symbols
                    if name.startswith('_fn_') and f'__wrap_{name}' in symbols
                )

            if not targets:
                print('rewrite_wraps: 0 wrap pairs found; nothing patched')
                return {}

            excluded = []
            target_map = {}
            counts = {}
            for orig_name, wrap_sym in targets:
                orig_addr, _, _ = symbols[orig_name]
                wrap_addr, wrap_size, _ = symbols[wrap_sym]
                if wrap_addr & 3:
                    raise ValueError(f'unaligned wrapper {wrap_sym} at {wrap_addr:#x}')
                excluded.append(symbol_range(wrap_addr, wrap_size, sorted_text_addrs, text_end))
                target_map[orig_addr] = (orig_name, wrap_addr)
                counts[orig_name] = [0, 0]  # [BL_count, B_count]

            for sym_name, (sym_addr, sym_size, _) in symbols.items():
                if sym_name.startswith(EXCLUDED_PREFIXES) and text_addr <= sym_addr < text_end:
                    excluded.append(symbol_range(sym_addr, sym_size, sorted_text_addrs, text_end))

            merged_excl = merge_ranges(excluded, text_addr, text_end)
            scan_ranges = complement_ranges(text_addr, text_end, merged_excl)

            for start_addr, end_addr in scan_ranges:
                off_start = text_offset + (start_addr - text_addr)
                off_end = text_offset + (end_addr - text_addr)
                words = memoryview(mm)[off_start:off_end].cast('I')
                try:
                    for idx, word in enumerate(words):
                        if (word & 0x7C000000) == 0x14000000:
                            imm26 = word & 0x03FFFFFF
                            delta = (imm26 ^ 0x02000000) - 0x02000000
                            pc = start_addr + idx * 4
                            target = pc + (delta << 2)
                            hit = target_map.get(target)
                            if hit is not None:
                                orig_name, wrap_addr = hit
                                new_delta_bytes = wrap_addr - pc
                                if (new_delta_bytes & 3) != 0 or not (-0x08000000 <= new_delta_bytes <= 0x07FFFFFC):
                                    raise ValueError(
                                        f'branch at {pc:#x} to {wrap_addr:#x} ({orig_name}) '
                                        f'exceeds ±128 MiB range ({new_delta_bytes:#x})'
                                    )
                                new_imm26 = (new_delta_bytes >> 2) & 0x03FFFFFF
                                words[idx] = (word & 0xFC000000) | new_imm26
                                is_bl = (word >> 31) & 1
                                counts[orig_name][0 if is_bl else 1] += 1
                finally:
                    words.release()

            mm.flush()

    total = sum(bl + b for bl, b in counts.values())
    print(f'rewrite_wraps: patched {total} call/branch site(s) across {len(counts)} symbol(s) in {elf_path}')
    for orig_name, wrap_sym in targets:
        bl_cnt, b_cnt = counts[orig_name]
        orig_addr = symbols[orig_name][0]
        wrap_addr = symbols[wrap_sym][0]
        print(f'  {orig_name} ({orig_addr:#x}) -> {wrap_sym} ({wrap_addr:#x}): total={bl_cnt + b_cnt} (BL={bl_cnt}, B={b_cnt})')
    return counts


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('elf', type=Path, help='Path to linked AArch64 switch.elf')
    ap.add_argument('--wrap', action='append', default=[], help='Symbol name to wrap (repeatable; autodetects _fn_* + __wrap__fn_* if omitted)')
    args = ap.parse_args()

    wrap_names = []
    for item in args.wrap:
        for part in item.split(','):
            part = part.strip()
            if part:
                wrap_names.append(part)

    rewrite_elf(args.elf, wrap_names)


if __name__ == '__main__':
    main()
