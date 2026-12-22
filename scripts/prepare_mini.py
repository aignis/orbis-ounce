#!/usr/bin/env python3
"""Build and lift one freestanding mini ELF; replace its two native syscall wrappers.

Usage: python scripts/prepare_mini.py fcmp|atomic
Generated output stays under out/minilift/<name>.  The caller then builds the same
generated ARM64 corpus for the Linux/QEMU and Switch hosts.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CLANG = Path(r"C:\Program Files\LLVM\bin\clang.exe")
NM = Path(r"C:\Program Files\LLVM\bin\llvm-nm.exe")
RECOMP = Path(r"C:\src\PS4Recomp\ps4-recomp.exe")


def run(args):
    subprocess.run([str(a) for a in args], cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("name", choices=("fcmp", "atomic", "atomic-unaligned", "refcount", "rendezvous"))
    name = parser.parse_args().name
    out = ROOT / "out" / "minilift" / name
    lift = out / "lift"
    out.mkdir(parents=True, exist_ok=True)
    elf = out / "guest.elf"
    guest_source = "atomic" if name == "atomic-unaligned" else name
    variant = ["-DMINI_ATOMIC_FAULT_UNALIGNED16"] if name == "atomic-unaligned" else []
    sync_names = ("mini_thread_create", "mini_thread_join", "mini_mutex_lock", "mini_mutex_unlock",
                  "mini_cond_wait", "mini_cond_signal") if name == "rendezvous" else ()
    sync_source = [ROOT / "tests" / "minilift" / "guest_sync_stubs.c"] if sync_names else []
    run([CLANG, "--target=x86_64-unknown-linux-gnu", "-fuse-ld=lld", "-nostdlib", "-static",
         "-fno-stack-protector", "-fno-builtin", "-mno-red-zone", "-mstackrealign", "-mcx16", "-O1",
         *variant, ROOT / "tests" / "minilift" / f"mini_{guest_source}.c", ROOT / "tests" / "minilift" / "native_linux.c", *sync_source, "-o", elf])
    symbols = subprocess.check_output([str(NM), "--defined-only", str(elf)], text=True)
    addresses = {}
    for line in symbols.splitlines():
        m = re.fullmatch(r"([0-9a-fA-F]+)\s+\w\s+([A-Za-z_][A-Za-z_0-9]*)", line.strip())
        if m:
            if m.group(2) in ("_start", "mini_mark", "mini_exit", *sync_names):
                addresses[m.group(2)] = int(m.group(1), 16)
    if set(addresses) != {"_start", "mini_mark", "mini_exit", *sync_names}:
        raise SystemExit(f"missing mini symbols: {addresses}")
    run([RECOMP, "build", elf, "-o", lift, "-compile=false", *( ["-all-symbols"] if sync_names else [] )])
    chunks = list(lift.glob("code_*.s"))
    found = set()
    for chunk in chunks:
        text = chunk.read_text(encoding="utf-8")
        for ident, name_ in enumerate(("mini_mark", "mini_exit", *sync_names), start=1):
            symbol = f"_fn_0x{addresses[name_]:x}:"
            if symbol in text:
                text = text.replace(symbol, f"{symbol}\n    mov x0, #{ident}\n    b _recomp_call_shim", 1)
                found.add(name_)
        chunk.write_text(text, encoding="utf-8")
        run([sys.executable, ROOT / "tools" / "macho_asm_to_elf.py", chunk, out / chunk.name])
    if found != {"mini_mark", "mini_exit", *sync_names}:
        raise SystemExit(f"missing lifted imports: {found}")
    # The lifter also emits thousands of synthetic module entries unrelated to
    # this freestanding ELF; index only the converted code chunks.
    run([sys.executable, ROOT / "tools" / "gen_dispatch_table.py", out, out])
    (out / "config.mk").write_text(f"MINI_ENTRY := _fn_0x{addresses['_start']:x}\nMINI_NAME := {name}\n", encoding="utf-8")
    print(f"prepared {name}: {addresses}")


if __name__ == "__main__":
    main()
