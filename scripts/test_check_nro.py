#!/usr/bin/env python3
"""Tests for scripts/check_nro.py.

Run:  python scripts/test_check_nro.py
      python -m unittest scripts.test_check_nro

The core tests build synthetic NROs and ELFs (a valid Switch 2 / libounce +
kaiHEN build and a Switch 1 / libnx-switch_rules build) and assert the checker's
verdicts and failure messages.  Integration tests against the real artifacts are
skipped when those files are absent.
"""

import os
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_nro

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROBE_NRO = os.path.join(ROOT, "dist", "probe.nro")
RUNTIME_IO_NRO = os.path.join(ROOT, "dist", "runtime-io.nro")
PROBE_ELF = os.path.join(ROOT, "probe", "nro", "probe.elf")
RUNTIME_IO_ELF = os.path.join(ROOT, "runtime", "switch", "runtime-io.elf")


def _put_cstr(buf, off, text, length):
    b = text.encode("utf-8")
    buf[off:off + min(len(b), length)] = b[:length]


def build_nro(*, ounce=True, kaihen=True, dynamic=True,
              title="me1-sw2 probe", author="me1-sw2", version="1.0"):
    """Build a structurally valid NRO with the given markers and NACP.

    The checker locates the ASET/NACP through the ``size`` field at 0x18 and
    scans the whole file for the OUN0 block, the kaiHEN JIT SVC fingerprint and
    the dynamic section, so the segment offsets below are only cosmetic.
    """
    content = bytearray()

    if ounce:
        content += check_nro.OUNCE_MAGIC + struct.pack("<I", 2)  # platform 2
    if kaihen:
        content += check_nro.KAIHEN_JIT_SVC + b"\x00" * 4
        content += b"kaihen status ok\x00"

    content += b"TEXT\x00"

    if dynamic:
        while len(content) % 8:
            content.append(0)
        content += struct.pack("<QQ", 0x6FFFFFFB, 0x08000001)  # DT_FLAGS_1 = NOW|PIE
        content += struct.pack("<QQ", 0x24, 0x1000)            # DT_RELR
        content += struct.pack("<QQ", 0x23, 0x100)             # DT_RELRSZ
        content += struct.pack("<QQ", 0x25, 8)                 # DT_RELRENT
        content += struct.pack("<QQ", 0, 0)                    # DT_NULL

    header = bytearray(0x80)
    struct.pack_into("<I", header, 0x00, 0x14000020)
    struct.pack_into("<I", header, 0x04, 0xF0)
    header[0x08:0x10] = b"HOMEBREW"
    header[0x10:0x14] = b"NRO0"
    struct.pack_into("<I", header, 0x14, 0)
    struct.pack_into("<I", header, 0x18, 0x80 + len(content))  # size -> ASET offset
    struct.pack_into("<I", header, 0x1C, 0)
    struct.pack_into("<I", header, 0x20, 0)
    struct.pack_into("<I", header, 0x24, len(content))
    struct.pack_into("<I", header, 0x28, 0)
    struct.pack_into("<I", header, 0x2C, 0)
    struct.pack_into("<I", header, 0x30, 0)
    struct.pack_into("<I", header, 0x34, 0)
    struct.pack_into("<I", header, 0x38, 0)  # bss_size
    # build_id / padding stay zero.

    nacp = bytearray(0x4000)
    _put_cstr(nacp, 0x000, title, 0x200)
    _put_cstr(nacp, 0x200, author, 0x100)
    _put_cstr(nacp, 0x3060, version, 0x10)

    aset = (
        struct.pack("<II", 0x54455341, 0)          # "ASET", version 0
        + struct.pack("<QQ", 0, 0)                 # icon {off, size}
        + struct.pack("<QQ", 0x38, 0x4000)         # nacp {off, size}
        + struct.pack("<QQ", 0, 0)                 # romfs {off, size}
    )

    return bytes(header) + bytes(content) + aset + bytes(nacp)


def build_elf(*, kaihen=False, jit_undef=False):
    """Minimal ELF64 AArch64 ET_DYN that _read_elf can parse.

    Defines ``__ounce_platform`` (so libounce passes).  ``kaihen=True`` adds a
    defined ``_kaihenJitDispatch`` symbol; ``jit_undef=True`` adds an undefined
    ``__nx_jit_alloc`` reference (uses the JIT but -lkaihen missing).
    """
    shstrtab = b"\x00.symtab\x00.strtab\x00.shstrtab\x00"

    strtab = bytearray(b"\x00")

    def add_str(s):
        nonlocal strtab
        off = len(strtab)
        strtab += s.encode("ascii") + b"\x00"
        return off

    entries = []  # (name_off, shndx)
    entries.append((add_str("__ounce_platform"), 1))
    if kaihen:
        entries.append((add_str("_kaihenJitDispatch"), 1))
    if jit_undef:
        entries.append((add_str("__nx_jit_alloc"), 0))  # SHN_UNDEF

    symtab = bytearray()
    symtab += struct.pack("<IBBHQQ", 0, 0, 0, 0, 0, 0)  # null symbol
    for name_off, shndx in entries:
        symtab += struct.pack("<IBBHQQ", name_off, 0x10, 0, shndx, 0, 0)

    ehdr_size = 64
    symtab_off = ehdr_size
    strtab_off = symtab_off + len(symtab)
    shstrtab_off = strtab_off + len(strtab)
    shoff = (shstrtab_off + len(shstrtab) + 7) & ~7  # 8-byte aligned

    ehdr = bytearray(ehdr_size)
    ehdr[0:4] = b"\x7fELF"
    ehdr[4] = 2   # ELFCLASS64
    ehdr[5] = 1   # little-endian
    ehdr[6] = 1   # EI_VERSION
    struct.pack_into("<H", ehdr, 0x10, 3)      # e_type = ET_DYN
    struct.pack_into("<H", ehdr, 0x12, 183)    # e_machine = EM_AARCH64
    struct.pack_into("<I", ehdr, 0x14, 1)      # e_version
    struct.pack_into("<Q", ehdr, 0x18, 0)      # e_entry
    struct.pack_into("<Q", ehdr, 0x20, 0)      # e_phoff (no program headers)
    struct.pack_into("<Q", ehdr, 0x28, shoff)  # e_shoff
    struct.pack_into("<I", ehdr, 0x30, 0)      # e_flags
    struct.pack_into("<H", ehdr, 0x34, 64)     # e_ehsize
    struct.pack_into("<H", ehdr, 0x36, 56)     # e_phentsize
    struct.pack_into("<H", ehdr, 0x38, 0)      # e_phnum
    struct.pack_into("<H", ehdr, 0x3A, 64)     # e_shentsize
    struct.pack_into("<H", ehdr, 0x3C, 4)      # e_shnum
    struct.pack_into("<H", ehdr, 0x3E, 3)      # e_shstrndx

    def shdr(name_off, sh_type, off, size, link, entsize):
        return struct.pack("<IIQQQQIIQQ", name_off, sh_type, 0, 0, off, size, link, 0, 8, entsize)

    shdrs = bytearray()
    shdrs += shdr(0, 0, 0, 0, 0, 0)                       # [0] null
    shdrs += shdr(1, 2, symtab_off, len(symtab), 2, 24)   # [1] .symtab -> .strtab(2)
    shdrs += shdr(9, 3, strtab_off, len(strtab), 0, 0)    # [2] .strtab
    shdrs += shdr(17, 3, shstrtab_off, len(shstrtab), 0, 0)  # [3] .shstrtab

    out = bytearray()
    out += ehdr
    out += symtab
    out += strtab
    out += shstrtab
    while len(out) % 8:
        out.append(0)
    out += shdrs
    return bytes(out)


def _verdicts(findings):
    return {f.name: f.verdict for f in findings}


def _detail(findings, name):
    for f in findings:
        if f.name == name:
            return f.detail
    return None


class SyntheticNroTest(unittest.TestCase):
    def test_system_registers_allowlist_and_directions(self):
        allowed = [0xd53be020, 0xd53be000, 0xd53b4200, 0xd53b4400,
                   0xd53b4420, 0xd53bd060]
        for base in allowed:
            for direction in (0, 0x200000):
                for rt in (0, 7, 31):
                    word = (base & ~0x200000) | direction | rt
                    self.assertEqual(check_nro._check_nro_sysregs(
                        struct.pack('<I', word), 4, (0, 4)).verdict, 'PASS')
        for word in (0xd53b00e5, 0xd53b0028):
            self.assertEqual(check_nro._check_nro_sysregs(struct.pack('<I', word), 4, (0, 4)).verdict, 'PASS')
        for rt in range(32):
            result = check_nro._check_nro_sysregs(struct.pack('<I', 0xd53bd040 | rt), 4, (0, 4))
            self.assertEqual(result.verdict, 'FAIL')
            self.assertIn('mrs tpidr_el0', result.detail)
            self.assertEqual(check_nro._check_nro_sysregs(struct.pack('<I', 0xd51bd040 | rt), 4, (0, 4)).verdict, 'PASS')
        for word, name in ((0xd53be040, 'cntvct_el0'), (0xd51be047, 'cntvct_el0'),
                           (0xd51b00e5, 'dczid_el0'), (0xd5380000, 'midr_el1'),
                           (0xd51b0028, 'ctr_el0'), (0xd5381000, 'sysreg=')):
            result = check_nro._check_nro_sysregs(struct.pack('<I', word), 4, (0, 4))
            self.assertEqual(result.verdict, 'FAIL')
            self.assertIn(name, result.detail)

    def test_system_register_scan_limits_and_non_register_instructions(self):
        # SVC, DSB and SYS/DC are outside the requested MRS/MSR-register class.
        data = struct.pack('<IIIII', 0xd4000001, 0xd5033f9f, 0xd50b7e28,
                           0xd53be040, 0xd503201f)
        self.assertEqual(check_nro._check_nro_sysregs(data, len(data), (0, 12)).verdict, 'PASS')
        self.assertEqual(check_nro._check_nro_sysregs(data, len(data), (0, 16)).verdict, 'FAIL')
        self.assertEqual(check_nro._check_nro_sysregs(data, len(data), (1, 16)).verdict, 'FAIL')
        self.assertEqual(check_nro._check_nro_sysregs(data, len(data), (0, 24)).verdict, 'FAIL')

    def test_tpidr_el0_in_nro_text_is_rejected(self):
        image = bytearray(build_nro())
        struct.pack_into('<I', image, 0x40, 0xd53bd043)  # mrs x3, tpidr_el0
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'hardware-tls.nro')
            with open(path, 'wb') as f:
                f.write(image)
            result = check_nro.check_nro(path)
        self.assertEqual(_verdicts(result)['sysregs'], 'FAIL')
        self.assertIn('mrs tpidr_el0', _detail(result, 'sysregs'))

    def test_valid_switch2_nro_passes(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "valid.nro")
            with open(path, "wb") as f:
                f.write(build_nro())
            findings = check_nro.check_nro(path)
        self.assertTrue(all(f.ok() for f in findings), findings)
        v = _verdicts(findings)
        self.assertEqual(v["libounce"], "PASS")
        self.assertEqual(v["kaihen"], "PASS")
        self.assertEqual(v["nacp title"], "PASS")
        self.assertEqual(v["nacp author"], "PASS")
        self.assertEqual(v["nacp version"], "PASS")
        self.assertEqual(v["elf type"], "PASS")
        self.assertEqual(v["relr"], "PASS")

    def test_different_title_passes_generic_nacp(self):
        """An NRO with its own (non-probe) title passes the generic NACP check.

        Without --title/--author/--version the checker validates presence and
        printable-ASCII format only, so a legitimate 'me1-sw2 smoke' title is
        not a FAIL.
        """
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "smoke.nro")
            with open(path, "wb") as f:
                f.write(build_nro(title="me1-sw2 smoke", author="me1-sw2", version="1.0"))
            findings = check_nro.check_nro(path)
        self.assertTrue(all(f.ok() for f in findings), findings)
        self.assertEqual(_verdicts(findings)["nacp title"], "PASS")
        self.assertEqual(_detail(findings, "nacp title"), "'me1-sw2 smoke'")

    def test_libnx_switch_rules_nro_fails(self):
        """An NRO built with libnx/switch_rules (no OUN0) fails on libounce.

        Its NACP is well-formed (present + printable ASCII), so the generic
        NACP check passes; libounce is the real discriminator.
        """
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "libnx.nro")
            with open(path, "wb") as f:
                f.write(build_nro(
                    ounce=False, kaihen=False,
                    title="runtime-io", author="Unspecified Author", version="1.0.0",
                ))
            findings = check_nro.check_nro(path)
        self.assertTrue(any(f.verdict == "FAIL" for f in findings), findings)
        v = _verdicts(findings)
        self.assertEqual(v["libounce"], "FAIL")
        self.assertEqual(v["nacp title"], "PASS")
        self.assertEqual(v["nacp author"], "PASS")
        self.assertEqual(v["nacp version"], "PASS")

    def test_failure_message_names_property_and_value(self):
        """With explicit expectations, FAIL messages name property + value."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "libnx.nro")
            with open(path, "wb") as f:
                f.write(build_nro(
                    ounce=False, kaihen=False,
                    title="runtime-io", author="Unspecified Author", version="1.0.0",
                ))
            findings = check_nro.check_nro(
                path, title="me1-sw2 probe", author="me1-sw2", version="1.0",
            )
        libounce = _detail(findings, "libounce")
        self.assertIn("OUN0", libounce)
        self.assertIn("libounce", libounce.lower())
        title = _detail(findings, "nacp title")
        self.assertIn("me1-sw2 probe", title)
        self.assertIn("runtime-io", title)
        author = _detail(findings, "nacp author")
        self.assertIn("me1-sw2", author)
        self.assertIn("Unspecified Author", author)

    def test_wrong_version_reported_with_expected(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "wrongver.nro")
            with open(path, "wb") as f:
                f.write(build_nro(version="9.9"))
            findings = check_nro.check_nro(path, version="1.0")
        detail = _detail(findings, "nacp version")
        self.assertEqual(_verdicts(findings)["nacp version"], "FAIL")
        self.assertIn("9.9", detail)
        self.assertIn("1.0", detail)

    def test_missing_ounce_platform_fails(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "platform1.nro")
            with open(path, "wb") as f:
                # OUN0 present but platform != 2.
                data = bytearray(build_nro())
                idx = data.find(check_nro.OUNCE_MAGIC)
                struct.pack_into("<I", data, idx + 4, 1)
                f.write(bytes(data))
            findings = check_nro.check_nro(path)
        detail = _detail(findings, "libounce")
        self.assertEqual(_verdicts(findings)["libounce"], "FAIL")
        self.assertIn("1", detail)


class SyntheticElfTest(unittest.TestCase):
    def test_elf_without_kaihen_and_no_jit_skips(self):
        """ELF without kaihen symbols and without JIT references -> SKIP."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "nojit.elf")
            with open(path, "wb") as f:
                f.write(build_elf())
            findings = check_nro.check_elf(path)
        v = _verdicts(findings)
        self.assertEqual(v["kaihen"], "SKIP")
        self.assertEqual(v["libounce"], "PASS")

    def test_elf_with_kaihen_symbol_passes(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "kaihen.elf")
            with open(path, "wb") as f:
                f.write(build_elf(kaihen=True))
            findings = check_nro.check_elf(path)
        self.assertEqual(_verdicts(findings)["kaihen"], "PASS")

    def test_elf_referencing_jit_but_missing_kaihen_fails(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "jitref.elf")
            with open(path, "wb") as f:
                f.write(build_elf(jit_undef=True))
            findings = check_nro.check_elf(path)
        self.assertEqual(_verdicts(findings)["kaihen"], "FAIL")
        self.assertIn("__nx_jit_alloc", _detail(findings, "kaihen"))


class CliTest(unittest.TestCase):
    def test_exit_code_zero_on_valid_one_on_fail(self):
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_nro.py")
        with tempfile.TemporaryDirectory() as d:
            good = os.path.join(d, "good.nro")
            bad = os.path.join(d, "bad.nro")
            with open(good, "wb") as f:
                f.write(build_nro())
            with open(bad, "wb") as f:
                f.write(build_nro(ounce=False, kaihen=False,
                                  title="runtime-io", author="Unspecified Author", version="1.0.0"))
            r1 = subprocess.run([sys.executable, script, good],
                                capture_output=True, text=True)
            r2 = subprocess.run([sys.executable, script, bad],
                                capture_output=True, text=True)
        self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
        self.assertNotEqual(r2.returncode, 0)

    def test_cli_title_override(self):
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_nro.py")
        with tempfile.TemporaryDirectory() as d:
            smoke = os.path.join(d, "smoke.nro")
            with open(smoke, "wb") as f:
                f.write(build_nro(title="me1-sw2 smoke"))
            # No --title: generic presence/format check -> PASS.
            r1 = subprocess.run([sys.executable, script, smoke],
                                capture_output=True, text=True)
            # --title mismatch -> FAIL, non-zero, message names the value found.
            r2 = subprocess.run([sys.executable, script, smoke,
                                 "--title", "me1-sw2 probe"],
                                capture_output=True, text=True)
        self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
        self.assertNotEqual(r2.returncode, 0)
        self.assertIn("me1-sw2 smoke", r2.stdout)

    def test_baseline_jpeg_with_huffman_tables(self):
        import io
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow unavailable")
        for fmt, progressive, expected in [("JPEG", False, (256, 256)), ("JPEG", True, None), ("PNG", False, None)]:
            buf = io.BytesIO()
            Image.new("RGB", (256, 256)).save(buf, fmt, progressive=progressive)
            self.assertEqual(check_nro._baseline_jpeg_info(buf.getvalue()), expected)

    def test_require_icon_rejects_iconless_nro(self):
        """An iconless artifact must fail final icon validation."""
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_nro.py")
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "iconless.nro")
            with open(path, "wb") as f:
                f.write(build_nro())
            result = subprocess.run([sys.executable, script, path, "--require-icon"],
                                    capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("FAIL  icon", result.stdout)


class RealArtifactTest(unittest.TestCase):
    @unittest.skipUnless(os.path.exists(PROBE_NRO), "dist/probe.nro not present")
    def test_probe_nro_passes(self):
        findings = check_nro.check_nro(PROBE_NRO)
        self.assertTrue(all(f.ok() for f in findings), findings)

    @unittest.skipUnless(os.path.exists(RUNTIME_IO_NRO), "dist/runtime-io.nro not present")
    def test_runtime_io_nro_passes_switch2(self):
        """dist/runtime-io.nro is a real Switch 2 (libounce) build, not a libnx one.

        E1 realigned it to libounce/switch2_rules: OUN0 with platform=2 plus a
        PIE/RELR dynamic section, so the checker must report PASS everywhere
        (except the NRO-only SKIPs for cpu/kaihen, which are not FAILs).
        """
        findings = check_nro.check_nro(RUNTIME_IO_NRO)
        self.assertTrue(all(f.ok() for f in findings), findings)
        v = _verdicts(findings)
        self.assertEqual(v["libounce"], "PASS")
        self.assertIn("platform=2", _detail(findings, "libounce"))
        self.assertEqual(v["elf type"], "PASS")
        self.assertEqual(v["relr"], "PASS")

    @unittest.skipUnless(os.path.exists(PROBE_ELF), "probe.elf not present")
    def test_probe_elf_passes(self):
        findings = check_nro.check_elf(PROBE_ELF)
        self.assertTrue(all(f.ok() for f in findings), findings)

    @unittest.skipUnless(os.path.exists(RUNTIME_IO_ELF), "runtime-io.elf not present")
    def test_runtime_io_elf_passes_switch2_skips_kaihen(self):
        """runtime/switch/runtime-io.elf is a real Switch 2 build.

        It defines __ounce_platform (libounce PASS), is ET_DYN with RELR and
        cortex-a78c, and does not reference the kaiHEN JIT, so kaihen stays a
        SKIP (not a FAIL).
        """
        findings = check_nro.check_elf(RUNTIME_IO_ELF)
        self.assertTrue(all(f.ok() for f in findings), findings)
        v = _verdicts(findings)
        self.assertEqual(v["libounce"], "PASS")
        self.assertEqual(v["elf type"], "PASS")
        self.assertEqual(v["relr"], "PASS")
        self.assertEqual(v["cpu"], "PASS")
        self.assertEqual(v["kaihen"], "SKIP")


if __name__ == "__main__":
    unittest.main(verbosity=2)
