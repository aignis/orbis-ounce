#!/usr/bin/env python3
"""Snapshot the AArch64 registers of a running QEMU guest through its gdbstub.

Start the runtime with `scripts/run-runtime.ps1 -Gdb 1234`, then:

    python tools/qemu_regs.py --port 1234 [--samples 5] [--elf out/me1_arm64.map]

Each sample interrupts the guest (0x03), reads x0..x30/sp/pc with the `g` packet, prints
them and resumes with `c`.  pc is resolved against the linker map when --map is given
(runtime functions) and the guest register mapping of the lifter is shown next to it
(x19..x26 = RAX,RBX,RCX,RDX,RSI,RDI,RBP,RSP).  Read-only diagnostic: it never writes guest
memory or registers.
"""
from __future__ import annotations

import argparse
import socket
import struct
import time


def csum(b: bytes) -> bytes:
    return b"%02x" % (sum(b) & 0xFF)


class Gdb:
    def __init__(self, port: int):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.buf = b""

    def _read_packet(self) -> bytes:
        while True:
            i = self.buf.find(b"$")
            j = self.buf.find(b"#", i + 1) if i >= 0 else -1
            if i >= 0 and j >= 0 and len(self.buf) >= j + 3:
                pkt = self.buf[i + 1 : j]
                self.buf = self.buf[j + 3 :]
                self.s.sendall(b"+")
                return pkt
            d = self.s.recv(65536)
            if not d:
                raise ConnectionError("gdbstub closed")
            self.buf += d

    def send(self, payload: bytes) -> bytes:
        self.s.sendall(b"$" + payload + b"#" + csum(payload))
        return self._read_packet()

    def interrupt(self, running: bool) -> None:
        # Connecting already stops the VM; only a resumed guest needs 0x03 and answers it.
        if running:
            self.s.sendall(b"\x03")
            self._read_packet()          # stop reply (T05...)

    def cont(self) -> None:
        self.s.sendall(b"$c#63")

    def mem(self, addr, n):
        r = self.send(b"m%x,%x" % (addr, n))
        return bytes.fromhex(r.decode()) if r and r[:1] != b"E" else b""

    def regs(self):
        raw = bytes.fromhex(self.send(b"g").decode())
        x = struct.unpack_from("<31Q", raw, 0)
        sp, pc = struct.unpack_from("<2Q", raw, 31 * 8)
        return x, sp, pc


def load_map(path):
    rows = []
    try:
        for line in open(path, errors="replace"):
            t = line.split()
            if len(t) >= 5 and len(t[0]) == 8 and t[-1][0] not in "(":
                try:
                    rows.append((int(t[0], 16), int(t[2], 16), t[-1]))
                except ValueError:
                    pass
    except OSError:
        pass
    rows.sort()
    return rows


def resolve(rows, pc):
    best = None
    for a, sz, n in rows:
        if a <= pc < a + max(sz, 1) and n and not n.startswith("C:") and ".o:" not in n:
            best = (a, n)
        elif a > pc:
            break
    return f"{best[1]}+{pc - best[0]:#x}" if best else ""


def wait_frozen(path, need, timeout):
    """Block until the last `need` [threads60] reports all have blocks_delta=0 (guest frozen)."""
    t0 = time.time()
    last, same, pos = None, 0, 0
    while time.time() - t0 < timeout:
        try:
            with open(path, "rb") as f:
                f.seek(pos)
                data = f.read().decode("latin1")
                pos = f.tell()
        except OSError:
            time.sleep(5)
            continue
        for line in data.splitlines():
            if line.startswith("[threads60] global_blocks="):
                v = int(line.split("=")[1], 16)
                same = same + 1 if v == last else 0
                last = v
        if same >= need:
            print(f"frozen after {time.time() - t0:.0f}s watch (global_blocks={last:#x})", flush=True)
            return
        time.sleep(5)
    print("timeout waiting for freeze; sampling anyway", flush=True)


def unwind(g, rows, x, pc, depth=10):
    fp = x[29]
    out = []
    for _ in range(depth):
        d = g.mem(fp, 16) if fp else b""
        if len(d) < 16:
            break
        nfp, ret = struct.unpack("<2Q", d)
        out.append(f"    {ret:#x} {resolve(rows, ret)}")
        if nfp <= fp:
            break
        fp = nfp
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", type=int, default=1234)
    ap.add_argument("--samples", type=int, default=3)
    ap.add_argument("--delay", type=float, default=1.0)
    ap.add_argument("--map", default="")
    ap.add_argument("--watch", default="", help="log file: wait until global_blocks is unchanged for --frozen reports")
    ap.add_argument("--frozen", type=int, default=3)
    ap.add_argument("--timeout", type=float, default=3000)
    a = ap.parse_args()
    if a.watch:
        wait_frozen(a.watch, a.frozen, a.timeout)
    rows = load_map(a.map) if a.map else []
    g = Gdb(a.port)
    names = ["RAX", "RBX", "RCX", "RDX", "RSI", "RDI", "RBP", "RSP"]
    for n in range(a.samples):
        g.interrupt(n > 0)
        x, sp, pc = g.regs()
        print(f"sample {n}: pc={pc:#x} {resolve(rows, pc)} sp={sp:#x} lr={x[30]:#x} {resolve(rows, x[30])}")
        print("  x0..x7  = " + " ".join(f"{v:#x}" for v in x[0:8]))
        print("  guest regs (x19..x26) = " + " ".join(f"{nm}={x[19 + i]:#x}" for i, nm in enumerate(names)))
        print("  x19..x30 = " + " ".join(f"{v:#x}" for v in x[19:31]))
        print("  fp chain:")
        print(chr(10).join(unwind(g, rows, x, pc)), flush=True)
        g.cont()
        time.sleep(a.delay)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
