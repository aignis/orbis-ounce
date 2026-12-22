import re
from pathlib import Path

LIFT = Path(__file__).resolve().parents[1] / "out" / "lift"
func_re = re.compile(r"^_fn_0x([0-9a-f]+):")

def parse(path):
    funcs, cur, body = [], None, []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = func_re.match(line)
        if m:
            if cur is not None:
                funcs.append((cur, path.name, body))
            cur, body = m.group(1), []
            continue
        if cur is None:
            continue
        st = line.strip()
        if not st or st.startswith("//") or st.startswith(".") or st.endswith(":"):
            continue
        body.append(st)
    if cur is not None:
        funcs.append((cur, path.name, body))
    return funcs

cands = []
for s in sorted(LIFT.glob("*.s")):
    cands.extend(parse(s))

def getterish(body):
    text = "\n".join(body)
    if not body or body[-1] != "ret" or len(body) > 26:
        return False
    if any(t in text for t in ("_shim_", "_recomp_", "brk", "blr")):
        return False
    if "x24" not in text:              # takes something in RDI
        return False
    if not re.search(r"ldr\s+(x19|w19|x\d+),\s*\[x28,", text):
        return False
    if not re.search(r"mov\s+x16,\s*x24", text):
        return False
    return True

sel = [(a, f, b) for a, f, b in cands if getterish(b)]
print(f"candidatas tipo getter (RDI -> [x28,...] -> x19): {len(sel)} de {len(cands)}")
sel.sort(key=lambda x: len(x[2]))
for addr, fname, body in sel[:5]:
    print(f"\n=== fn_0x{addr} ({fname}) ===")
    for line in body:
        print("   ", line)
