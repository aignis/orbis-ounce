"""Read-only comparison of allocated ELF sections for the quota A/B."""
import argparse
import hashlib
import json
import mmap
import struct
from pathlib import Path


def layout(raw):
    assert raw[:6] == b"\x7fELF\x02\x01"
    off = struct.unpack_from("<Q", raw, 40)[0]
    size, count, names_index = struct.unpack_from("<HHH", raw, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", raw, off+i*size) for i in range(count)]
    names = sections[names_index]
    strings = raw[names[4]:names[4]+names[5]]
    named = {strings[s[0]:strings.find(b"\0", s[0])].decode(): s for s in sections}
    sym = named[".symtab"]
    names = sections[sym[6]]
    strings = raw[names[4]:names[4]+names[5]]
    target = strings.find(b"lift_yield_quota\0")
    assert target >= 0 and (not target or strings[target-1] == 0)
    for pos in range(sym[4], sym[4]+sym[5], sym[9]):
        if struct.unpack_from("<I", raw, pos)[0] == target:
            name, info, other, index, value, length = struct.unpack_from("<IBBHQQ", raw, pos)
            assert length == 4
            sec = sections[index]
            quota_off = sec[4]+value-sec[3]
            return named, quota_off, struct.unpack_from("<I", raw, quota_off)[0]
    raise ValueError("missing quota symbol")


def compare(a, b):
    with a.open("rb") as fa, b.open("rb") as fb, mmap.mmap(fa.fileno(), 0, access=mmap.ACCESS_READ) as ra, mmap.mmap(fb.fileno(), 0, access=mmap.ACCESS_READ) as rb:
        sa, qa, va = layout(ra)
        sb, qb, vb = layout(rb)
        assert (va, vb) == (4096, 1000), (va, vb)
        alloc = {n for n, s in sa.items() if s[2] & 2}
        assert alloc == {n for n, s in sb.items() if s[2] & 2}
        rows = []
        for name in sorted(alloc):
            x, y = sa[name], sb[name]
            assert (x[1:4], x[5], x[8]) == (y[1:4], y[5], y[8]), name
            if x[1] == 8:  # NOBITS: equal address, size and alignment already checked
                rows.append(dict(section=name, status="SAME_NOBITS", bytes=x[5]))
                continue
            ha, hb = hashlib.sha256(), hashlib.sha256()
            for at in range(0, x[5], 1024*1024):
                end = min(x[5], at+1024*1024)
                ba, bb = bytearray(ra[x[4]+at:x[4]+end]), bytearray(rb[y[4]+at:y[4]+end])
                ha.update(ba); hb.update(bb)
                for data, sec, qoff in ((ba, x, qa), (bb, y, qb)):
                    rel = qoff-sec[4]-at
                    if 0 <= rel <= len(data)-4:
                        data[rel:rel+4] = b"\0"*4
                if name != ".note.gnu.build-id":
                    assert ba == bb, "unexpected allocated data/code difference: "+name+" chunk "+str(at)
            rows.append(dict(section=name, status="BUILD_ID_METADATA" if name == ".note.gnu.build-id" else "SAME_EXCEPT_QUOTA", bytes=x[5], sha256_a=ha.hexdigest(), sha256_b=hb.hexdigest()))
        return dict(status="PASS_ALLOC_SECTIONS_ONLY_QUOTA_AND_BUILD_ID", quota_a=va, quota_b=vb, a=str(a), b=str(b), sections=rows,
            scope="All SHF_ALLOC section payloads/addresses/sizes/alignment; debug/file headers excluded, GNU build-id metadata declared.")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--baseline", type=Path, required=True)
    p.add_argument("--variant", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()
    result = compare(args.baseline, args.variant)
    args.out.write_text(json.dumps(result, indent=2)+"\n")
    print(result["status"])
