#!/usr/bin/env python3
"""Remove unreachable SME/GCS sysreg instructions from devkitA64 15.2 replay.

The T239 has no GCS or SME. libgcc gates these instructions with CHKFEAT
and __aarch64_have_sme, respectively. Fail closed on any library change.
The input ELF is never changed; the output is consumed only by elf2nro.
"""
import struct
import sys
from pathlib import Path

NOP = 0xd503201f
PATCHES = (
    ('_Unwind_RaiseException_Phase2', 0xb8, 0xd53b2521, 'gcs'),
    ('_Unwind_ForcedUnwind_Phase2', 0xd4, 0xd53b2521, 'gcs'),
    ('__arm_za_disable', 0xc, 0xd53bd0ae, 'sme'),
    ('__arm_za_disable', 0x20, 0xd51bd0bf, 'sme'),
    ('__arm_tpidr2_save', 0xc, 0xd53bd0ae, 'sme'),
)

def patch(data):
    if data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('expected little-endian ELF64')
    shoff = struct.unpack_from('<Q', data, 40)[0]
    shentsize, shnum = struct.unpack_from('<HH', data, 58)
    if shentsize != 64:
        raise ValueError('unexpected ELF section layout')
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    symbols = {}
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[section[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for pos in range(section[4], section[4] + section[5], section[9]):
            name, info, other, index, value, size = struct.unpack_from('<IBBHQQ', data, pos)
            if not name or index >= len(sections):
                continue
            end = names.find(b'\0', name)
            key = bytes(names[name:end]).decode('utf-8', errors='replace')
            sec = sections[index]
            if sec[3] <= value < sec[3] + sec[5]:
                symbols[key] = (sec[4] + value - sec[3], size, value, sec[2])
    required = {p[0] for p in PATCHES} | {'__aarch64_have_sme'}
    if required - symbols.keys():
        raise ValueError('missing symbols: ' + ', '.join(sorted(required - symbols.keys())))
    if symbols['__aarch64_have_sme'][3] & 1 or data[symbols['__aarch64_have_sme'][0]] != 0:
        raise ValueError('__aarch64_have_sme is writable or nonzero')
    changes = []
    for name, delta, expected, kind in PATCHES:
        base, size, address, _ = symbols[name]
        if delta + 4 > size:
            raise ValueError(f'{name}: offset outside function')
        pos = base + delta
        word = struct.unpack_from('<I', data, pos)[0]
        if word != expected:
            raise ValueError(f'{name}+{delta:#x}: expected {expected:#x}, got {word:#x}')
        if kind == 'gcs':
            # mov x16,#1; chkfeat x16; cbnz x16, backward.
            guard = bytes(data[base:pos])
            marker = struct.pack('<II', 0xd2800030, 0xd503251f)
            index = guard.rfind(marker)
            if index < 0 or index + 12 > len(guard):
                raise ValueError(f'{name}: GCS feature guard absent')
            branch = struct.unpack_from('<I', guard, index + 8)[0]
            if branch & 0xff00001f != 0xb5000010 or not branch & (1 << 23):
                raise ValueError(f'{name}: GCS guard branch changed')
        else:
            # Both functions start with adrp/ldrb/cbz w14; SME remains disabled.
            adrp, ldrb, branch = struct.unpack_from('<III', data, base)
            if adrp & 0x9f00001f != 0x9000000e or ldrb & 0xffc003ff != 0x394001ce:
                raise ValueError(f'{name}: SME flag load changed')
            imm = ((adrp >> 29) & 3) | (((adrp >> 5) & 0x7ffff) << 2)
            if imm & (1 << 20):
                imm -= 1 << 21
            loaded_address = (address & ~4095) + (imm << 12) + ((ldrb >> 10) & 0xfff)
            if loaded_address != symbols['__aarch64_have_sme'][2]:
                raise ValueError(f'{name}: SME flag address changed')
            if branch & 0xff00001f != 0x3400000e:
                raise ValueError(f'{name}: SME guard changed')
        changes.append(pos)
    for pos in changes:
        struct.pack_into('<I', data, pos, NOP)
    return data

if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('usage: patch_replay_libgcc.py input.elf output.elf')
    source, destination = map(Path, sys.argv[1:])
    if source.resolve() == destination.resolve():
        sys.exit('input and output must differ')
    try:
        result = patch(bytearray(source.read_bytes()))
        destination.write_bytes(result)
    except (ValueError, struct.error, OSError) as exc:
        sys.exit(f'libgcc patch failed: {exc}')
    print('libgcc: patched 5 guarded SME/GCS instructions')
