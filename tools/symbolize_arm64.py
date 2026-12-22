"""Resolve host ELRs to lifted functions and guest basic-block labels in an ELF."""
import argparse
from bisect import bisect_right
import hashlib
import json
from pathlib import Path
import re
import struct

FUNCTION = re.compile(rb'_fn_0x([0-9a-fA-F]+)$')
BLOCK = re.compile(rb'L_fn_0x([0-9a-fA-F]+)_loc_0x([0-9a-fA-F]+)$')

def read_at(f, offset, count, total):
    if offset < 0 or count < 0 or offset > total or count > total-offset:
        raise ValueError('ELF range outside file')
    f.seek(offset)
    data = f.read(count)
    if len(data) != count: raise ValueError('ELF changed or truncated during read')
    return data

def symbolize(path, addresses):
    with Path(path).open('rb') as f:
        f.seek(0, 2); total = f.tell()
        h = read_at(f, 0, 64, total)
        if h[:6] != b'\x7fELF\x02\x01': raise ValueError('requires little-endian ELF64')
        if struct.unpack_from('<HH', h, 16) != (2, 183): raise ValueError('requires executable AArch64 ELF')
        offset = struct.unpack_from('<Q', h, 40)[0]
        stride, count = struct.unpack_from('<HH', h, 58)
        if stride != 64 or not count: raise ValueError('unsupported section table')
        raw = read_at(f, offset, count*stride, total)
        sections = list(struct.iter_unpack('<IIQQQQIIQQ', raw))
        tables = []
        for s in sections:
            if s[1] != 2: continue
            if s[9] != 24 or s[5] % 24 or s[6] >= count: raise ValueError('invalid symbol table')
            strings = sections[s[6]]
            if strings[1] != 3: raise ValueError('symbol names require string table')
            tables.append((read_at(f,s[4],s[5],total),read_at(f,strings[4],strings[5],total)))
    if not tables: raise ValueError('ELF has no static symbols; use unstripped build')
    digest = hashlib.sha256()
    for syms, strings in tables: digest.update(syms); digest.update(strings)
    def symbols():
        for syms, strings in tables:
            for name, info, other, index, value, size in struct.iter_unpack('<IBBHQQ',syms):
                if not name or index >= count or not (sections[index][2] & 4): continue
                if name >= len(strings): raise ValueError('symbol name outside string table')
                # Most of the four million symbols are internal TSO labels.
                if not strings.startswith((b'_fn_0x',b'L_fn_0x'),name) and not ((info >> 4) or (info & 15)==2): continue
                end = strings.find(b'\0',name)
                if end < 0: raise ValueError('unterminated symbol name')
                yield strings[name:end], value, index
    functions = []
    boundaries = []
    for name, value, index in symbols():
        match = FUNCTION.fullmatch(name)
        if match: functions.append((value,int(match[1],16),index,name.decode()))
        if not BLOCK.fullmatch(name): boundaries.append(value)
    functions.sort()
    starts = [x[0] for x in functions]
    boundaries = sorted(set(boundaries))
    results = []
    for pc in addresses:
        item = dict(host_pc=hex(pc), status='unmapped')
        i = bisect_right(starts,pc)-1
        if i >= 0:
            host, guest, index, name = functions[i]
            sec = sections[index]
            end = sec[3]+sec[5]
            next_boundary = bisect_right(boundaries,host)
            if next_boundary < len(boundaries): end = min(end,boundaries[next_boundary])
            if sec[3] <= host <= pc < end:
                item.update(status='resolved',function=name,guest_function=hex(guest),host_function=hex(host),host_function_offset=hex(pc-host))
        results.append(item)
    for name, value, index in symbols():
        match = BLOCK.fullmatch(name)
        if not match: continue
        guest_function, block = (int(x,16) for x in match.groups())
        for item in results:
            if item['status'] != 'resolved' or int(item['guest_function'],16) != guest_function: continue
            pc = int(item['host_pc'],16)
            if value <= pc and value >= int(item.get('host_block','0'),16):
                item.update(guest_block=hex(block),host_block=hex(value),host_block_offset=hex(pc-value))
    return dict(format='me1-sw2.arm64-symbolization',version=1,elf=str(Path(path).resolve()),symbol_tables_sha256=digest.hexdigest(),addresses=results,
                precision='guest_block is a label, not the exact x86 instruction at the ELR')

def decode_esr(esr):
    ec = (esr >> 26) & 63
    result = dict(raw=hex(esr),exception_class=hex(ec),instruction_length=32 if esr & (1<<25) else 16)
    if ec in (0x24,0x25):
        result.update(kind='data abort',dfsc=hex(esr & 63),write=bool(esr & 64),far_valid=not bool(esr & (1<<10)))
        if esr & 63 == 0x21: result['fault']='alignment'
    elif ec in (0x20,0x21): result.update(kind='instruction abort',ifsc=hex(esr & 63))
    return result

def number(value):
    n = int(value,0)
    if not 0 <= n < 1<<64: raise argparse.ArgumentTypeError('requires uint64')
    return n

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('elf',type=Path)
    ap.add_argument('--elr',type=number,nargs='+',required=True)
    ap.add_argument('--esr',type=number)
    ap.add_argument('--far',type=number)
    ap.add_argument('--guest-base',type=number)
    ap.add_argument('--guest-size',type=number)
    args = ap.parse_args()
    if (args.guest_base is None) != (args.guest_size is None): ap.error('guest-base and guest-size must be supplied together')
    try: report = symbolize(args.elf,args.elr)
    except (ValueError,OSError,struct.error) as exc: ap.exit(1,str(exc)+'\n')
    if args.esr is not None: report['esr']=decode_esr(args.esr)
    if args.far is not None:
        report['far']=dict(host=hex(args.far))
        if args.guest_base is not None:
            offset=args.far-args.guest_base
            report['far'].update(guest_offset=hex(offset) if offset>=0 else None,in_guest_memory=0<=offset<args.guest_size)
    print(json.dumps(report,indent=2))
    return 0

if __name__=='__main__': raise SystemExit(main())
