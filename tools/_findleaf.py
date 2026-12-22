import re
from pathlib import Path

LIFT = Path(__file__).resolve().parents[1] / "out" / "lift"
func_re = re.compile(r"^_fn_0x([0-9a-f]+):")

cands = []
for s_path in sorted(LIFT.glob("*.s")):
    lines = s_path.read_text(encoding="utf-8", errors="replace").splitlines()
    cur, body = None, []
    for line in lines:
        m = func_re.match(line)
        if m:
            if cur is not None:
                cands.append((cur, s_path.name, body))
            cur, body = m.group(1), []
            continue
        if cur is not None:
            st = line.strip()
            if st and not st.startswith("//") and not st.endswith(":"):
                body.append(st)
    if cur is not None:
        cands.append((cur, s_path.name, body))

store_re = re.compile(r"str\s+(x\d+|w\d+),\s*\[x28,\s*#(0x[0-9a-f]+|\d+)\]")
movz_re = re.compile(r"movz\s+(x\d+),\s*#(0x[0-9a-f]+|\d+)")

out = []
for addr, fname, body in cands:
    if not body or len(body) > 10:
        continue
    text = "\n".join(body)
    if any(t in text for t in ("_shim_", "_recomp_", "brk", "blr")):
        continue
    if re.search(r"^\s*(b|bl|cbz|cbnz|tbz|tbnz|br)\b", text, re.M):
        continue
    if "x28" not in text:
        continue
    store = store_re.search(text)
    if not store:
        continue
    reg, off = store.group(1), store.group(2)
    mov = movz_re.search(text)
    if not mov or mov.group(1) != reg:
        continue
    out.append((addr, fname, body, off, int(mov.group(2), 0)))

print(f"funciones que escriben una constante conocida en memoria huésped: {len(out)}")
out.sort(key=lambda x: len(x[2]))
for addr, fname, body, off, val in out[:8]:
    print(f"\n=== fn_0x{addr} ({fname})  ->  [x28+{off}] = {hex(val)} ===")
    for line in body:
        print("   ", line)
