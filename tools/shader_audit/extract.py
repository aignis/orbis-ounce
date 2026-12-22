"""Extracts the compiled GCN shaders of ME1 from its shader caches (GlobalShaderCache-Orbis.bin, RefShaderCache-Orbis.xxx).

Every shader ends with a 24-byte `OrbShdr` footer (shadPS4 AmdGpu::BinaryInfo): signature[7], version, then a dword
{pssl_or_cg:1, cached:1, type:4, source_type:2, length:24}, chunk info bytes, u64 shader_hash, u32 crc32. The code is the
`length` bytes right before the footer. Shaders are de-duplicated by (hash, length).

    python tools/shader_audit/extract.py <CookedOrbis dir> <out dir>

Writes <out>/shaders.bin (records: u32 index, u32 file_id, u64 footer_offset, u32 type, u32 length, u64 hash, code bytes)
and <out>/extract.json (counts per file / type). Game files are read-only inputs; nothing is copied into git.
"""
import collections
import json
import mmap
import pathlib
import re
import struct
import sys

FILES = ['GlobalShaderCache-Orbis.bin', 'RefShaderCache-Orbis.xxx']


def main(src, out):
    src, out = pathlib.Path(src), pathlib.Path(out)
    out.mkdir(parents=True, exist_ok=True)
    seen = set()
    stats = collections.defaultdict(lambda: collections.Counter())
    n = 0
    with open(out / 'shaders.bin', 'wb') as bin_out:
        for fid, name in enumerate(FILES):
            with open(src / name, 'rb') as f:
                m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
                for x in re.finditer(b'OrbShdr', m):
                    i = x.start()
                    word = struct.unpack_from('<I', m, i + 8)[0]
                    typ, length = (word >> 2) & 15, word >> 8
                    h = struct.unpack_from('<Q', m, i + 16)[0]
                    stats[name]['footers'] += 1
                    if length < 8 or length > i or length % 4:
                        stats[name]['bad_length'] += 1
                        continue
                    if (h, length) in seen:
                        stats[name]['duplicate'] += 1
                        continue
                    # The program starts with `s_mov_b32 vcc_hi, imm` (0xBEEB03FF, imm): the binary info lies
                    # (imm + 1) * 8 bytes after the first word; `length` counts the code from that word to s_endpgm.
                    start = None
                    for k in range(2, 8192):
                        p = i - 8 * k
                        if p < 0:
                            break
                        if struct.unpack_from('<I', m, p)[0] == 0xBEEB03FF and struct.unpack_from('<I', m, p + 4)[0] + 1 == k:
                            start = p
                            break
                    if start is None or start + length > i:
                        stats[name]['no_header'] += 1
                        continue
                    seen.add((h, length))
                    code = m[start:start + length]
                    bin_out.write(struct.pack('<IIQIIQ', n, fid, i, typ, length, h) + code)
                    stats[name]['type%d' % typ] += 1
                    n += 1
    (out / 'extract.json').write_text(json.dumps({'unique': n, 'files': stats}, indent=1))
    print('unique shaders:', n, {k: dict(v) for k, v in stats.items()})


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
