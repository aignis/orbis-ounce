"""Restore the existing historical spin-yield instrumentation in one ABI2 object."""
import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--out", required=True, type=Path)
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
shared = root.parent.parent
stage = shared / "out/jump-table-recovery"
source = stage / "corpus-evaluation/on/objects/code_135.s"
original = source.with_suffix(".o")
compiler = Path("C:/Program Files/LLVM/bin/clang.exe")
metadata = json.loads((stage / "regeneration.json").read_text())
assert sha(compiler) == metadata["compiler_sha256"]
a.out.mkdir(parents=True, exist_ok=False)
commands = []
def run(command):
    command = list(map(str, command)); commands.append(command)
    subprocess.run(command, check=True)
raw = a.out / "unmodified.o"
run([compiler, "--target=aarch64-none-elf", "-mcpu=cortex-a78c+crypto", "-c", source, "-o", raw])
assert sha(raw) == sha(original), "source/tool reproduction differs from sealed code_135.o"
patched = a.out / "code_135.s"
run([sys.executable, root / "tools/instrument_spin_yield.py", source, patched])
obj = a.out / "code_135.o"
run([compiler, "--target=aarch64-none-elf", "-mcpu=cortex-a78c+crypto", "-c", patched, "-o", obj])
report = dict(status="ONE_OBJECT_SPIN_CONTROL_PREPARED_NOT_PRODUCTION_FIX", source=str(source), source_sha256=sha(source),
    original_sha256=sha(original), reproduced_sha256=sha(raw), compiler_sha256=sha(compiler),
    tool_sha256=sha(root / "tools/instrument_spin_yield.py"), patched_source_sha256=sha(patched), object=str(obj), object_sha256=sha(obj),
    marker="// 0x6a29b8: MOV RAX, [R15+0x60]", commands=commands)
(a.out / "manifest.json").write_text(json.dumps(report, indent=2)+"\n")
print("SPIN_CONTROL_PREPARED exact unmodified object reproduction; one existing instrumentation site")
