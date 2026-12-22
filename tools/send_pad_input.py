#!/usr/bin/env python3
"""Write a virtual-pad button mask into a running ME1 runtime (QEMU gdbstub).

The bare runtime has no input device: libc_shims.c reads ScePadData.buttons from the
mailbox at guest offset LIBC_TABLES_OFF + 0x3000.  This tool finds the runtime's
`guest` symbol in the ELF, adds that offset and writes the mask with the GDB remote
protocol, so scePadRead/ReadState deliver the injected buttons.

Attach to a runtime started with a gdbstub (scripts/run-runtime.ps1 -Gdb 1234):

    python tools/send_pad_input.py --buttons cross,up
    python tools/send_pad_input.py --mask 0x4010
    python tools/send_pad_input.py --mask 0            # release

Self-test (builds tests/arm64/pad_inject.c, runs it under QEMU, injects CROSS+UP,
CIRCLE+DOWN and release, and checks what scePadRead returns):

    python tools/send_pad_input.py --demo
"""
from __future__ import annotations

import argparse
import pathlib
import socket
import struct
import subprocess
import sys
import time

# LIBC_TABLES_OFF (0x0c000000, AArch64) + the pad mailbox offset in libc_shims.c.
PAD_MAILBOX_OFF = 0x0C003000

BUTTONS = {
    "l3": 0x00000002,
    "r3": 0x00000004,
    "options": 0x00000008,
    "up": 0x00000010,
    "right": 0x00000020,
    "down": 0x00000040,
    "left": 0x00000080,
    "l2": 0x00000100,
    "r2": 0x00000200,
    "l1": 0x00000400,
    "r1": 0x00000800,
    "triangle": 0x00001000,
    "circle": 0x00002000,
    "cross": 0x00004000,
    "square": 0x00008000,
}


def parse_mask(mask: str | None, buttons: str | None) -> int:
    value = 0
    if mask:
        value |= int(mask, 0)
    if buttons:
        for name in buttons.replace(" ", "").split(","):
            key = name.lower()
            if not key:
                continue
            if key not in BUTTONS:
                raise ValueError(f"unknown button {name!r} (use one of {', '.join(BUTTONS)})")
            value |= BUTTONS[key]
    if not mask and not buttons:
        raise ValueError("give --mask and/or --buttons")
    if value < 0 or value > 0xFFFFFFFF:
        raise ValueError("mask does not fit in 32 bits")
    return value


def elf_symbol(path: pathlib.Path, name: str) -> int:
    """Return st_value of `name` from a little-endian ELF64 symbol table."""
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise ValueError(f"{path}: not a little-endian ELF64 file")
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    shnum = struct.unpack_from("<H", data, 0x3C)[0]
    shstrndx = struct.unpack_from("<H", data, 0x3E)[0]
    sections = []
    for i in range(shnum):
        off = shoff + i * shentsize
        (sh_name, sh_type, _flags, _addr, sh_offset, sh_size, sh_link,
         _info, _align, sh_entsize) = struct.unpack_from("<IIQQQQIIQQ", data, off)
        sections.append({
            "name_off": sh_name, "type": sh_type, "offset": sh_offset,
            "size": sh_size, "link": sh_link, "entsize": sh_entsize,
        })
    strtab = sections[shstrndx]

    def cstr(section, offset):
        start = section["offset"] + offset
        end = data.index(b"\0", start)
        return data[start:end].decode("ascii", "replace")

    for sec in sections:
        if sec["type"] != 2 or not sec["entsize"]:  # SHT_SYMTAB
            continue
        strings = sections[sec["link"]]
        for off in range(sec["offset"], sec["offset"] + sec["size"], sec["entsize"]):
            st_name, _info, _other, _shndx, st_value, _size = struct.unpack_from(
                "<IBBHQQ", data, off)
            if st_name and cstr(strings, st_name) == name:
                return st_value
    raise ValueError(f"{path}: symbol {name!r} not found")


def _checksum(payload: bytes) -> int:
    return sum(payload) & 0xFF


def _packet(payload: bytes) -> bytes:
    return b"$" + payload + b"#" + f"{_checksum(payload):02x}".encode()


def _recv_packet(sock: socket.socket) -> bytes:
    """Read one RSP packet, skipping '+'/'-' acknowledgements."""
    while True:
        ch = sock.recv(1)
        if not ch:
            raise ConnectionError("gdbstub closed the connection")
        if ch == b"$":
            break
    payload = bytearray()
    while True:
        ch = sock.recv(1)
        if not ch:
            raise ConnectionError("gdbstub closed the connection")
        if ch == b"#":
            break
        payload += ch
    got = sock.recv(2)
    if len(got) != 2 or int(got, 16) != _checksum(bytes(payload)):
        raise ConnectionError("bad RSP checksum")
    sock.sendall(b"+")
    return bytes(payload)


def gdb_write(host: str, port: int, addr: int, data: bytes) -> None:
    """Stop the target, write `data` at `addr`, then resume it."""
    with socket.create_connection((host, port), timeout=10) as sock:
        # Connecting stops the VM; \x03 also covers a target that was still running.
        sock.settimeout(1.0)
        sock.sendall(b"\x03")
        try:
            _recv_packet(sock)          # stop reply, if QEMU sends one
        except socket.timeout:
            pass
        sock.settimeout(10)
        payload = f"M{addr:x},{len(data):x}:".encode() + data.hex().encode()
        sock.sendall(_packet(payload))
        reply = _recv_packet(sock)
        if reply != b"OK":
            raise ConnectionError(f"memory write failed: {reply!r}")
        sock.sendall(_packet(b"c"))     # continue
        try:
            _recv_packet(sock)
        except socket.timeout:
            pass


def _wait_for(log: pathlib.Path, needle: str, timeout: float, proc) -> bool:
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            text = log.read_text(errors="replace")
        except FileNotFoundError:
            text = ""
        if needle in text:
            return True
        if proc is not None and proc.poll() is not None:
            return False
        time.sleep(0.1)
    return False


def _free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def run_demo(args) -> int:
    root = pathlib.Path(__file__).resolve().parents[1]
    clang = pathlib.Path(args.clang)
    qemu = pathlib.Path(args.qemu)
    out = root / "out"
    out.mkdir(exist_ok=True)
    elf = out / "pad_inject.elf"
    log = out / "pad_inject.log"
    err = out / "pad_inject-err.log"

    built = subprocess.run(
        [str(clang), "--target=aarch64-none-elf", "-nostdlib", "-ffreestanding",
         "-O2", "-std=c11", "-fuse-ld=lld", "-Wl,-Ttext=0x40000000", "-Wl,-e,_start",
         "-o", str(elf), str(root / "tests/arm64/pad_inject.c"),
         str(root / "runtime/bare/libc_shims.c")],
        capture_output=True, text=True)
    if built.returncode != 0:
        print("compile failed:\n" + built.stdout + built.stderr)
        return 1

    port = args.port or _free_port()
    log.write_text("")
    proc = subprocess.Popen(
        [str(qemu), "-M", "virt", "-cpu", "max", "-m", "512", "-nographic",
         "-kernel", str(elf), "-gdb", f"tcp:127.0.0.1:{port}"],
        cwd=root, stdout=log.open("w"), stderr=err.open("w"))
    try:
        if not _wait_for(log, "PAD_INJECT_READY", 30, proc):
            print("test never reached PAD_INJECT_READY; log:\n" + log.read_text(errors="replace"))
            return 1
        host = "127.0.0.1"
        mailbox = elf_symbol(elf, "guest") + PAD_MAILBOX_OFF
        if not _wait_for(log, "buttons=0x0000000000000000", 5, proc):
            print("neutral: scePadRead did not return 0; log:\n"
                  + log.read_text(errors="replace"))
            return 1
        print("neutral: PASS (buttons=0x00000000)")
        cases = [(0x4010, "cross+up"), (0x2040, "circle+down"), (0, "release")]
        for mask, label in cases:
            gdb_write(host, port, mailbox, struct.pack("<I", mask))
            needle = f"buttons=0x{mask:016x}"
            if not _wait_for(log, needle, 10, proc):
                print(f"{label}: scePadRead did not return {needle}; log:\n"
                      + log.read_text(errors="replace"))
                return 1
            print(f"{label}: PASS (buttons=0x{mask:08x})")
        print(f"pad injection demo: PASS (mailbox {mailbox:#x})")
        return 0
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=10)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mask", help="raw 32-bit button mask (hex or decimal)")
    ap.add_argument("--buttons", help="comma-separated names: " + ", ".join(BUTTONS))
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1234)
    ap.add_argument("--elf", type=pathlib.Path, default=pathlib.Path("out/me1_arm64.elf"))
    ap.add_argument("--demo", action="store_true", help="build and run tests/arm64/pad_inject.c")
    ap.add_argument("--qemu", default=r"C:\Program Files\qemu\qemu-system-aarch64.exe")
    ap.add_argument("--clang", default=r"C:\Program Files\LLVM\bin\clang.exe")
    args = ap.parse_args()

    if args.demo:
        return run_demo(args)
    try:
        mask = parse_mask(args.mask, args.buttons)
        mailbox = elf_symbol(args.elf, "guest") + PAD_MAILBOX_OFF
        gdb_write(args.host, args.port, mailbox, struct.pack("<I", mask))
    except (ValueError, OSError, ConnectionError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    print(f"pad mask 0x{mask:08x} -> guest {mailbox:#x} ({args.host}:{args.port})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
