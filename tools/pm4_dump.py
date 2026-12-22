#!/usr/bin/env python3
"""Decode PM4 command buffers captured by runtime/bare/gnm/gnm_driver.c (out/gnm/*.pm4). P-D38.

    python tools/pm4_dump.py out/gnm/submit_000_0_dcb.pm4 [--regs] [--summary]

Prints one line per packet (opcode, size, decoded fields for the packets the engine uses),
debug markers as text and, with --regs, every register write. --summary prints only counts.
Register offsets: SET_SH_REG base 0x2c00, SET_CONTEXT_REG base 0xa000, SET_UCONFIG_REG 0xc000.
"""
import struct
import sys
from collections import Counter

OPS = {0x10: 'NOP', 0x11: 'SET_BASE', 0x12: 'CLEAR_STATE', 0x15: 'DISPATCH_DIRECT', 0x16: 'DISPATCH_INDIRECT',
       0x24: 'DRAW_INDIRECT', 0x25: 'DRAW_INDEX_INDIRECT', 0x26: 'INDEX_BASE', 0x27: 'DRAW_INDEX_2',
       0x28: 'CONTEXT_CONTROL', 0x2a: 'INDEX_TYPE', 0x2d: 'DRAW_INDEX_AUTO', 0x2f: 'NUM_INSTANCES',
       0x33: 'INDIRECT_BUFFER_CONST', 0x35: 'DRAW_INDEX_OFFSET_2', 0x37: 'WRITE_DATA', 0x3c: 'WAIT_REG_MEM',
       0x3f: 'INDIRECT_BUFFER', 0x40: 'COPY_DATA', 0x46: 'EVENT_WRITE', 0x47: 'EVENT_WRITE_EOP',
       0x48: 'EVENT_WRITE_EOS', 0x49: 'RELEASE_MEM', 0x50: 'DMA_DATA', 0x58: 'ACQUIRE_MEM',
       0x68: 'SET_CONFIG_REG', 0x69: 'SET_CONTEXT_REG', 0x73: 'SET_CONTEXT_REG_INDIRECT', 0x76: 'SET_SH_REG',
       0x77: 'SET_SH_REG_OFFSET', 0x79: 'SET_UCONFIG_REG', 0x80: 'LOAD_CONST_RAM', 0x81: 'WRITE_CONST_RAM',
       0x83: 'DUMP_CONST_RAM', 0x84: 'INCREMENT_CE_COUNTER', 0x85: 'INCREMENT_DE_COUNTER',
       0x86: 'WAIT_ON_CE_COUNTER', 0x88: 'WAIT_ON_DE_COUNTER_DIFF', 0x22: 'COND_EXEC', 0x23: 'PRED_EXEC'}
# a few register names (dword offsets inside each space)
SH = {0x08: 'SPI_SHADER_PGM_LO_PS', 0x0a: 'SPI_SHADER_PGM_RSRC1_PS', 0x0c: 'SPI_SHADER_USER_DATA_PS_0',
      0x48: 'SPI_SHADER_PGM_LO_VS', 0x4a: 'SPI_SHADER_PGM_RSRC1_VS', 0x4c: 'SPI_SHADER_USER_DATA_VS_0',
      0x20c: 'COMPUTE_PGM_LO', 0x212: 'COMPUTE_PGM_RSRC1', 0x207: 'COMPUTE_NUM_THREAD_X',
      0x240: 'COMPUTE_USER_DATA_0'}
CTX = {0x000: 'DB_RENDER_CONTROL', 0x00c: 'DB_DEPTH_INFO?', 0x010: 'DB_Z_INFO', 0x08f: 'CB_SHADER_MASK',
       0x08e: 'CB_TARGET_MASK', 0x1b1: 'SPI_VS_OUT_CONFIG', 0x1b3: 'SPI_PS_INPUT_ENA', 0x1c3: 'SPI_SHADER_POS_FORMAT',
       0x1c4: 'SPI_SHADER_Z_FORMAT', 0x1c5: 'SPI_SHADER_COL_FORMAT', 0x200: 'DB_DEPTH_CONTROL',
       0x202: 'CB_COLOR_CONTROL', 0x203: 'DB_SHADER_CONTROL', 0x204: 'PA_CL_CLIP_CNTL', 0x205: 'PA_SU_SC_MODE_CNTL',
       0x207: 'PA_CL_VS_OUT_CNTL', 0x2aa: 'IA_MULTI_VGT_PARAM', 0x318: 'CB_COLOR0_BASE', 0x31c: 'CB_COLOR0_INFO',
       0x31d: 'CB_COLOR0_ATTRIB', 0x081: 'PA_SC_WINDOW_SCISSOR_TL', 0x082: 'PA_SC_WINDOW_SCISSOR_BR',
       0x10f: 'PA_CL_VPORT_XSCALE'}
MARK = {0x68750001: 'PUSH', 0x68750002: 'POP', 0x68750003: 'SET', 0x6875000e: 'PUSH_COLOR',
        0x68750776: 'PATCHED_FLIP', 0x68750777: 'PREPARE_FLIP'}


def main(argv):
    path = argv[1]
    regs = '--regs' in argv
    summary = '--summary' in argv
    d = open(path, 'rb').read()
    w = struct.unpack('<%dI' % (len(d) // 4), d[:len(d) // 4 * 4])
    i = 0
    cnt = Counter()
    depth = 0
    while i < len(w):
        h = w[i]
        t = h >> 30
        if t == 2:
            i += 1
            continue
        if t != 3:
            print(f'{i*4:#07x}: type-{t} header {h:#010x}, stopping')
            break
        op = (h >> 8) & 0xff
        n = ((h >> 16) & 0x3fff) + 1
        b = w[i + 1:i + 1 + n]
        name = OPS.get(op, f'OP_{op:#04x}')
        cnt[name] += 1
        line = None
        if op == 0x10 and b and b[0] in MARK:
            kind = MARK[b[0]]
            text = struct.pack('<%dI' % (len(b) - 1), *b[1:]).split(b'\0')[0].decode('latin1', 'replace')
            if kind == 'POP':
                depth = max(0, depth - 1)
            line = f'{"  " * depth}[{kind}] {text}'
            if kind.startswith('PUSH'):
                depth += 1
        elif op in (0x69, 0x76, 0x79, 0x68) and b:
            base = {0x69: 0xa000, 0x76: 0x2c00, 0x79: 0xc000, 0x68: 0x2000}[op]
            names = {0x69: CTX, 0x76: SH}.get(op, {})
            off = b[0] & 0xffff
            if regs:
                vals = ' '.join(f'{v:#010x}' for v in b[1:])
                line = f'{name} {names.get(off, hex(base + off))}: {vals}'
            cnt['regs'] += len(b) - 1
        elif op == 0x2d:
            line = f'DRAW_INDEX_AUTO count={b[0]} initiator={b[1]:#x}'
        elif op == 0x27:
            line = f'DRAW_INDEX_2 max={b[0]} base={b[1] | b[2] << 32:#x} count={b[3]}'
        elif op == 0x35:
            line = f'DRAW_INDEX_OFFSET_2 max={b[0]} offset={b[1]} count={b[2]}'
        elif op == 0x15:
            line = f'DISPATCH_DIRECT {b[0]}x{b[1]}x{b[2]} initiator={b[3]:#x}'
        elif op == 0x47:
            line = f'EVENT_WRITE_EOP event={b[0] & 0x3f:#x} addr={b[1] | (b[2] & 0xffff) << 32:#x} data_sel={(b[2] >> 29) & 7} int_sel={(b[2] >> 24) & 3} data={b[3]:#x}'
        elif op == 0x49:
            line = f'RELEASE_MEM event={b[0] & 0x3f:#x} addr={b[2] | b[3] << 32:#x} data_sel={(b[1] >> 29) & 7} data={b[4]:#x}'
        elif op == 0x3c:
            line = f'WAIT_REG_MEM func={b[0] & 7} mem={(b[0] >> 4) & 1} addr={b[1] | b[2] << 32:#x} ref={b[3]:#x} mask={b[4]:#x}'
        elif op == 0x3f:
            line = f'INDIRECT_BUFFER addr={b[0] | (b[1] & 0xffff) << 32:#x} dwords={b[2] & 0xfffff}'
        elif op == 0x2a:
            line = f'INDEX_TYPE {("u16", "u32")[b[0] & 1] if b else "?"}'
        elif op == 0x2f:
            line = f'NUM_INSTANCES {b[0] if b else "?"}'
        elif op != 0x10:
            line = f'{name} [{n}] ' + ' '.join(f'{v:#x}' for v in b[:6])
        if line and not summary:
            print(f'{i*4:#07x}: {line}')
        i += 1 + n
    print('--', ', '.join(f'{k}={v}' for k, v in cnt.most_common()))


if __name__ == '__main__':
    main(sys.argv)
