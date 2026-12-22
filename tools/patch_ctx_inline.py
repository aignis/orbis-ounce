#!/usr/bin/env python3
"""Inline the Switch guest context lookup in a linked AArch64 ELF."""
import argparse
import mmap
import re
import struct
from pathlib import Path


LOOKUP = b'_recomp_guest_context_v2'
SECTION = struct.Struct('<IIQQQQIIQQ')
SYMBOL = struct.Struct('<IBBHQQ')
WORD = struct.Struct('<I')
MRS_TPIDRRO = 0xd53bd060
LDR_X = 0xf9400000
NOP = 0xd503201f
# stp x16,x30,[sp,#-16]!; bl ...; mov x6/x7,x16; ldp x16,x30,[sp],#16
SITE = re.compile(rb'\xf0\x7b\xbf\xa9....[\xe6\xe7]\x03\x10\xaa\xf0\x7b\xc1\xa8', re.DOTALL)


def elf_layout(data):
    header = struct.unpack_from('<16sHHIQQQIHHHHHH', data)
    if header[0][:7] != b'\x7fELF\x02\x01\x01' or header[2] != 183:
        raise ValueError('expected little-endian AArch64 ELF64')
    table, entry_size, count = header[6], header[11], header[12]
    if entry_size != SECTION.size or not count:
        raise ValueError('unsupported ELF section table')
    sections = [SECTION.unpack_from(data, table + i * entry_size) for i in range(count)]
    executable = []
    symbols = set()
    for _, kind, flags, address, offset, size, link, _, _, stride in sections:
        if kind == 1 and flags & 4:  # SHT_PROGBITS, SHF_EXECINSTR
            if (address | offset | size) & 3 or offset + size > len(data):
                raise ValueError('invalid executable section range')
            executable.append((address, offset, size))
        if kind == 2:  # SHT_SYMTAB
            if stride != SYMBOL.size or size % stride:
                raise ValueError('invalid ELF symbol table')
            strings, length = sections[link][4:6]
            name = data.find(b'\0' + LOOKUP + b'\0', strings, strings + length)
            if name != -1:
                for pos in range(offset, offset + size, stride):
                    index, _, _, section, value, _ = SYMBOL.unpack_from(data, pos)
                    if index == name + 1 - strings and section:
                        symbols.add(value)
    if len(symbols) != 1:
        raise ValueError('expected one defined _recomp_guest_context_v2 address')
    return executable, symbols.pop()


def lookup_offsets(data, sections, target):
    for address, offset, size in sections:
        if address <= target and target + 44 <= address + size:
            words = struct.unpack_from('<11I', data, offset + target - address)
            break
    else:
        raise ValueError('context lookup is outside executable sections')
    mrs, load, add_hi, add_lo, deref, cbnz, fallback_mrs, fallback_load, hi, lo, ret = words
    immediate = 0xfff << 10
    if (mrs != MRS_TPIDRRO | 16 or load & ~immediate != 0xf9400210
            or add_hi & ~immediate != 0x91400210 or add_lo & ~immediate != 0x91000210
            or deref != 0xf9400210 or cbnz != 0xb50000b0
            or fallback_mrs != mrs or fallback_load != load
            or hi & ~immediate != 0x91400210 or lo & ~immediate != 0x91000210
            or ret != 0xd65f03c0):
        raise ValueError('unexpected _recomp_guest_context_v2 instruction sequence')
    slot_off = ((load >> 10) & 0xfff) * 8
    tls_off = ((add_hi & immediate) << 2) + ((add_lo & immediate) >> 10)
    if slot_off != 504 or tls_off % 8 or tls_off > 0x7ff8:
        raise ValueError(f'unsupported context offsets: slot={slot_off}, TLS={tls_off}')
    return slot_off, tls_off


def signed(value, width):
    sign = 1 << (width - 1)
    return (value ^ sign) - sign


def check_direct_branches(data, sections, interiors):
    for address, offset, size in sections:
        with memoryview(data)[offset:offset + size] as code:
            for index, (word,) in enumerate(WORD.iter_unpack(code)):
                if word & 0x7c000000 == 0x14000000:  # B, BL
                    delta = signed(word & 0x3ffffff, 26)
                elif word >> 24 == 0x54 or word & 0x7e000000 == 0x34000000:
                    # B.cond, BC.cond, CBZ, CBNZ
                    delta = signed((word >> 5) & 0x7ffff, 19)
                elif word & 0x7e000000 == 0x36000000:  # TBZ, TBNZ
                    delta = signed((word >> 5) & 0x3fff, 14)
                else:
                    continue
                pc = address + index * 4
                target = pc + delta * 4
                if target in interiors:
                    raise ValueError(f'direct branch at {pc:#x} enters patch at {target:#x}')


def patch(data):
    sections, lookup = elf_layout(data)
    slot_off, tls_off = lookup_offsets(data, sections, lookup)
    sites = []
    interiors = set()
    for address, offset, size in sections:
        for match in SITE.finditer(data, offset, offset + size):
            pos = match.start()
            pc = address + pos - offset
            if pc % 4:
                continue
            bl = WORD.unpack_from(data, pos + 4)[0]
            if bl >> 26 == 0x25 and pc + 4 + signed(bl & 0x3ffffff, 26) * 4 == lookup:
                sites.append((pos, pc, data[pos + 8] & 31))
                interiors.update((pc + 4, pc + 8, pc + 12))
    if not sites:
        raise ValueError('no eligible context lookup sites found')
    check_direct_branches(data, sections, interiors)
    for pos, _, reg in sites:
        ldr = LDR_X | reg << 5 | reg
        struct.pack_into('<4I', data, pos, MRS_TPIDRRO | reg,
                         ldr | (slot_off // 8) << 10, ldr | (tls_off // 8) << 10, NOP)
    return len(sites), sites[0][1], slot_off, tls_off


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path, help='linked ELF to patch in place')
    args = parser.parse_args()
    try:
        with args.elf.open('r+b') as file, mmap.mmap(file.fileno(), 0) as data:
            count, first, slot_off, tls_off = patch(data)
            data.flush()
    except (ValueError, struct.error, IndexError, OSError) as exc:
        parser.exit(1, f'{args.elf}: {exc}\n')
    print(f'patched={count} direct_branches_into_sites=0 '
          f'first={first:#x} slot_off={slot_off} tls_off={tls_off}')


if __name__ == '__main__':
    main()
