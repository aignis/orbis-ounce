#!/usr/bin/env python3
"""Switch 2 NRO/ELF compatibility checker.

Takes one or more ``.nro`` / ``.elf`` files and checks the properties that
distinguish a valid Switch 2 (libounce + kaiHEN) build from a Switch 1
(libnx) build:

* ELF ``ET_DYN`` (PIE) with ``.relr.dyn`` / ``DT_RELR`` relocations;
* CPU ``cortex-a78c`` in the build attributes/notes *when readable* (an
  ``.elf`` keeps the DWARF/attributes; a stripped ``.nro`` does not);
* libounce build (the ``OUN0`` OunceInfo block with platform 2 in the NRO, or
  ``__ounce_platform`` / ``ounce*`` symbols in the ELF);
* linked with ``-lkaihen`` (kaihen symbols in the ELF; the kaiHEN JIT SVC
  fingerprint or ``kaihen`` strings in the stripped NRO).  In an ELF that does
  not reference the kaiHEN JIT, a missing ``-lkaihen`` is a ``SKIP``, not a
  ``FAIL``;
* NACP metadata (exact match via ``--title`` / ``--author`` / ``--version``,
  or, by default, presence + printable-ASCII format only).

Each check prints ``PASS`` / ``FAIL`` / ``SKIP`` with the property and the
value actually found.  The process exits non-zero if any file has a ``FAIL``.
``SKIP`` is used when a property cannot be read from that container (CPU and
kaihen symbols are stripped from an NRO; the NACP only exists in an NRO).

The reference artifact is ``dist/probe.nro`` (the only one known to boot on the
console); it was built with ``libounce/switch2_rules`` and ``-lkaihen``.

Deterministic and dependency-free (stdlib only).
"""

import argparse
import os
import re
import struct
import sys

# --- ELF constants -----------------------------------------------------------
ET_DYN = 3
EM_AARCH64 = 183
PT_DYNAMIC = 2
DT_RELR = 0x24
DT_RELRSZ = 0x23
DT_RELRENT = 0x25
DT_FLAGS_1 = 0x6FFFFFFB
DF_1_PIE = 0x08000000
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_DYNSYM = 11
SHN_UNDEF = 0

# --- NRO constants -----------------------------------------------------------
NRO_MAGIC = b"NRO0"
NRO_PREAMBLE = b"HOMEBREW"
ASSET_MAGIC = b"ASET"
OUNCE_MAGIC = b"OUN0"
SWITCH2_PLATFORM = 2

# Register encoding with the direction bit (MRS/MSR) and Rt masked out.
ALLOWED_SYSREGS = {
    0xD51BE020: "cntpct_el0", 0xD51BE000: "cntfrq_el0",
    0xD51B4200: "nzcv", 0xD51B4400: "fpcr", 0xD51B4420: "fpsr",
    0xD51BD040: "tpidr_el0", 0xD51BD060: "tpidrro_el0",
}
SYSREG_NAMES = {0xD51BE040: "cntvct_el0", 0xD51B0020: "ctr_el0",
                0xD51B00E0: "dczid_el0", 0xD5180000: "midr_el1"}
# Read-only cache description registers occur in libnx/libounce and the
# console-tested probe.nro. Their MSR encodings remain forbidden.
READ_ONLY_SYSREGS = {0xD51B0020: "ctr_el0", 0xD51B00E0: "dczid_el0"}


def _check_nro_sysregs(data, image_size, segment):
    """Scan aligned MRS/MSR register instructions in the NRO text segment.

    Text may include literal data; matches are conservative, not proof of execution.
    """
    off, size = segment
    if off % 4 or size % 4 or not size or off + size > min(image_size, len(data)):
        return _fail("sysregs", "invalid text segment offset=0x%x size=0x%x" % (off, size))
    bad = []
    count = 0
    view = memoryview(data)[off:off + size]
    for i, (word,) in enumerate(struct.iter_unpack("<I", view)):
        if word & 0xFFF00000 not in (0xD5300000, 0xD5100000):
            continue
        reg = word & 0xFFDFFFE0
        # Switch 2 libounce uses software TLS; hardware TPIDR_EL0 reads are
        # incompatible even though the register's write encoding stays allowed.
        bad_hardware_tls = reg == 0xD51BD040 and bool(word & 0x00200000)
        if bad_hardware_tls or (reg not in ALLOWED_SYSREGS and not (word & 0x00200000 and reg in READ_ONLY_SYSREGS)):
            count += 1
            if len(bad) < 12:
                bad.append("%s %s at 0x%x (0x%08x)" % (
                    "mrs" if word & 0x00200000 else "msr",
                    "tpidr_el0" if bad_hardware_tls else SYSREG_NAMES.get(reg, "sysreg=0x%08x" % reg), off + i * 4, word))
    if count:
        return _fail("sysregs", "%d disallowed MRS/MSR in text: %s; text may contain data" %
                     (count, "; ".join(bad)))
    return _pass("sysregs", "no disallowed MRS/MSR in aligned text words (data may be embedded)")

# kaiHEN's Switch 2 JIT map SVC: ``mov w0, #0xfdf2`` (__nx_jit_map_code prologue).
KAIHEN_JIT_SVC = bytes.fromhex("40be9f52")

KAIHEN_SYMBOL_RE = re.compile(r"kaihen|kaiHEN|__nx_jit_|kaihenJitPublishRanges")

VERDICTS = ("PASS", "FAIL", "SKIP")


class Finding:
    """One check result: a property, a verdict and the value found."""

    __slots__ = ("name", "verdict", "detail")

    def __init__(self, name, verdict, detail=""):
        assert verdict in VERDICTS, verdict
        self.name = name
        self.verdict = verdict
        self.detail = detail

    def ok(self):
        return self.verdict != "FAIL"


def _fail(name, detail):
    return Finding(name, "FAIL", detail)


def _pass(name, detail):
    return Finding(name, "PASS", detail)


def _skip(name, detail):
    return Finding(name, "SKIP", detail)


# --- ELF parsing -------------------------------------------------------------

def _read_elf(path):
    """Return (data, header, sections, symbols, dynamic_tags).

    ``header`` holds e_type/e_machine/e_phoff/e_phnum/e_phentsize/e_shentsize/
    e_shnum/e_shstrndx.  ``sections`` is a list of section dicts.
    ``symbols`` is a list of symbol names.  ``dynamic_tags`` is a dict
    {tag: value} parsed from PT_DYNAMIC (empty if none).
    """
    with open(path, "rb") as f:
        data = f.read()

    if len(data) < 64 or data[:4] != b"\x7fELF":
        raise ValueError("%s: not an ELF file" % path)
    if data[4] != 2 or data[5] != 1:
        raise ValueError("%s: expected little-endian ELF64" % path)

    e_type = struct.unpack_from("<H", data, 0x10)[0]
    e_machine = struct.unpack_from("<H", data, 0x12)[0]
    e_phoff = struct.unpack_from("<Q", data, 0x20)[0]
    e_phentsize = struct.unpack_from("<H", data, 0x36)[0]
    e_phnum = struct.unpack_from("<H", data, 0x38)[0]
    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    e_shnum = struct.unpack_from("<H", data, 0x3C)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x3E)[0]

    header = {
        "type": e_type,
        "machine": e_machine,
        "phoff": e_phoff,
        "phentsize": e_phentsize,
        "phnum": e_phnum,
        "shentsize": e_shentsize,
        "shnum": e_shnum,
        "shstrndx": e_shstrndx,
    }

    # Program headers -> dynamic segment.
    dynamic_tags = {}
    if e_phoff and e_phentsize and e_phnum:
        for i in range(e_phnum):
            off = e_phoff + i * e_phentsize
            if off + 0x38 > len(data):
                break
            p_type, _flags, p_offset, _vaddr, _paddr, p_filesz = struct.unpack_from(
                "<IIQQQQ", data, off
            )
            if p_type == PT_DYNAMIC and p_offset + p_filesz <= len(data):
                for d in range(0, p_filesz - 15, 16):
                    tag, val = struct.unpack_from("<QQ", data, p_offset + d)
                    dynamic_tags[tag] = val
                    if tag == 0:
                        break
                break

    # Sections.
    sections = []
    if e_shoff and e_shentsize and e_shnum and e_shnum < 0x10000:
        for i in range(e_shnum):
            off = e_shoff + i * e_shentsize
            if off + 0x40 > len(data):
                break
            name_off, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
                struct.unpack_from("<IIQQQQIIQQ", data, off)
            )
            sections.append({
                "name_off": name_off,
                "type": sh_type,
                "offset": sh_offset,
                "size": sh_size,
                "link": sh_link,
                "entsize": sh_entsize,
            })

    def _cstr(blob, off):
        end = blob.find(b"\x00", off)
        if end < 0:
            end = len(blob)
        return blob[off:end]

    # Section names.
    shstr_data = b""
    if e_shstrndx < len(sections):
        sh = sections[e_shstrndx]
        shstr_data = data[sh["offset"]:sh["offset"] + sh["size"]]

    def sec_name(s):
        return _cstr(shstr_data, s["name_off"]).decode("utf-8", "replace")

    # Symbol names (from .symtab, falling back to .dynsym): defined symbols
    # plus the set of undefined references (used to detect "uses the JIT but
    # did not link -lkaihen").
    symbol_names = []
    undef_names = []
    for want_type in (SHT_SYMTAB, SHT_DYNSYM):
        for s in sections:
            if s["type"] != want_type:
                continue
            if s["link"] >= len(sections):
                continue
            strtab = sections[s["link"]]
            if strtab["type"] != SHT_STRTAB:
                continue
            str_data = data[strtab["offset"]:strtab["offset"] + strtab["size"]]
            sym_data = data[s["offset"]:s["offset"] + s["size"]]
            entsize = s["entsize"] or 24
            for off in range(0, len(sym_data) - entsize + 1, entsize):
                st_name, _info, _other, st_shndx = struct.unpack_from("<IBBH", sym_data, off)
                name = _cstr(str_data, st_name).decode("utf-8", "replace")
                if not name:
                    continue
                if st_shndx == SHN_UNDEF:
                    undef_names.append(name)
                else:
                    symbol_names.append(name)
            break

    return data, header, sections, symbol_names, undef_names, dynamic_tags, sec_name


# --- NRO parsing -------------------------------------------------------------

def _read_nro(data):
    """Return (size_field, segments, nacp_bytes, icon_bytes) parsed from an NRO."""
    if len(data) < 0x80 or data[0x10:0x14] != NRO_MAGIC:
        raise ValueError("not an NRO (missing NRO0 magic at 0x10)")
    size = struct.unpack_from("<I", data, 0x18)[0]
    segments = []
    for i in range(3):
        file_off = struct.unpack_from("<I", data, 0x20 + i * 8)[0]
        seg_size = struct.unpack_from("<I", data, 0x24 + i * 8)[0]
        segments.append((file_off, seg_size))

    nacp = b""
    icon = b""
    if size + 0x38 <= len(data) and data[size:size + 4] == ASSET_MAGIC:
        icon_off, icon_size = struct.unpack_from("<QQ", data, size + 8)
        nacp_off = struct.unpack_from("<Q", data, size + 8 + 16)[0]
        nacp_size = struct.unpack_from("<Q", data, size + 16 + 16)[0]
        start = size + nacp_off
        end = start + nacp_size
        if 0 <= start < end <= len(data):
            nacp = data[start:end]
        start, end = size + icon_off, size + icon_off + icon_size
        if icon_size and 0 <= start < end <= len(data):
            icon = data[start:end]
    return size, segments, nacp, icon


def _baseline_jpeg_info(data):
    """Return dimensions for a complete baseline, three-component JPEG."""
    if len(data) < 4 or data[:2] != b"\xff\xd8" or data[-2:] != b"\xff\xd9":
        return None
    i = 2
    dimensions = None
    while i < len(data) - 2:
        if data[i] != 0xff:
            return None
        while i < len(data) and data[i] == 0xff:
            i += 1
        if i >= len(data):
            return None
        marker = data[i]
        i += 1
        if marker in (0xd8, 0xd9, 0x01) or 0xd0 <= marker <= 0xd7:
            continue
        if i + 2 > len(data):
            return None
        length = struct.unpack_from(">H", data, i)[0]
        if length < 2 or i + length > len(data):
            return None
        if 0xc0 <= marker <= 0xcf and marker not in (0xc4, 0xc8, 0xcc):
            if marker != 0xc0 or length != 17 or data[i + 2] != 8 or data[i + 7] != 3:
                return None
            height, width = struct.unpack_from(">HH", data, i + 3)
            dimensions = (width, height)
        if marker == 0xda:
            return dimensions
        i += length
    return None


def _find_nro_dynamic(data):
    """Locate the dynamic section in a stripped NRO.

    The section headers are gone, but ``.dynamic`` is loaded in the data
    segment.  Anchor on the very rare ``DT_FLAGS_1`` tag (0x6ffffffb) and
    verify that ``DT_RELR`` / ``DT_RELRSZ`` follow it, then return
    (flags_1, relr, relrsz) or None.
    """
    if len(data) < 24:
        return None
    for i in range(0, len(data) - 8, 8):
        if struct.unpack_from("<Q", data, i)[0] != DT_FLAGS_1:
            continue
        flags_1 = struct.unpack_from("<Q", data, i + 8)[0]
        relr = relrsz = None
        for d in range(16, 0x80, 16):
            off = i + d
            if off + 16 > len(data):
                break
            tag = struct.unpack_from("<Q", data, off)[0]
            val = struct.unpack_from("<Q", data, off + 8)[0]
            if tag == DT_RELR:
                relr = val
            elif tag == DT_RELRSZ:
                relrsz = val
            elif tag == 0:
                break
        if relr is not None and relrsz is not None:
            return flags_1, relr, relrsz
    return None


def _nacp_field(nacp, off, length):
    if off + length > len(nacp):
        return ""
    raw = nacp[off:off + length]
    raw = raw.split(b"\x00", 1)[0]
    return raw.decode("utf-8", "replace").strip()


def _nacp_format_ok(value, maxlen):
    """Validate presence + printable-ASCII format of a NACP field."""
    if value == "":
        return False, "empty field"
    if len(value) > maxlen:
        return False, "field is %d bytes (max %d)" % (len(value), maxlen)
    if not all(0x20 <= ord(c) <= 0x7E for c in value):
        return False, "not printable ASCII"
    return True, ""


def _find_cpu_names(data):
    names = set()
    for m in re.finditer(rb"cortex-[a-z0-9]+", data):
        names.add(m.group(0).decode("ascii", "replace"))
    return sorted(names)


# --- Checks ------------------------------------------------------------------

def check_elf(path):
    findings = []

    try:
        data, header, sections, symbols, undef, dynamic, sec_name = _read_elf(path)
    except ValueError as exc:
        return [_fail("elf", str(exc))]

    # 1. AArch64 ELF (container sanity).
    machine = header["machine"]
    if machine == EM_AARCH64:
        findings.append(_pass("elf machine", "AArch64 (%d)" % machine))
    else:
        findings.append(_fail("elf machine", "machine=%d, expected AArch64 (%d)" % (machine, EM_AARCH64)))

    # 2. ET_DYN (PIE).
    e_type = header["type"]
    if e_type == ET_DYN:
        findings.append(_pass("elf type", "ET_DYN (%d) - PIE" % e_type))
    else:
        findings.append(_fail("elf type", "e_type=%d, expected ET_DYN (%d)" % (e_type, ET_DYN)))

    # 3. RELR relocations (.relr.dyn / DT_RELR).
    relr = dynamic.get(DT_RELR)
    relrsz = dynamic.get(DT_RELRSZ)
    has_relr_section = any(sec_name(s) == ".relr.dyn" for s in sections)
    if (relr and relrsz) or has_relr_section:
        findings.append(_pass(
            "relr",
            "DT_RELR=0x%x DT_RELRSZ=%d bytes%s"
            % (relr or 0, relrsz or 0, ", section .relr.dyn" if has_relr_section else ""),
        ))
    else:
        findings.append(_fail(
            "relr",
            "no DT_RELR/DT_RELRSZ in .dynamic and no .relr.dyn section found",
        ))

    # 4. CPU cortex-a78c (readable in the ELF's attributes/DWARF).
    cpu_names = _find_cpu_names(data)
    if "cortex-a78c" in cpu_names:
        findings.append(_pass("cpu", "found cortex-a78c (cortex names: %s)" % ", ".join(cpu_names)))
    elif cpu_names:
        findings.append(_fail(
            "cpu",
            "expected cortex-a78c, found %s (Switch 1 CPU flags)" % ", ".join(cpu_names),
        ))
    else:
        findings.append(_fail("cpu", "no cortex-* CPU attribute found (expected cortex-a78c)"))

    # 5. libounce.
    ounce_symbols = [n for n in symbols if "ounce" in n.lower()]
    if ounce_symbols:
        marker = next((n for n in ounce_symbols if n == "__ounce_platform"), ounce_symbols[0])
        findings.append(_pass("libounce", "symbol %r present (%d ounce* symbols)" % (marker, len(ounce_symbols))))
    else:
        libounce_strings = [s for s in (b"libounce", b"ouncevk", b"OUN0") if s in data]
        if libounce_strings:
            findings.append(_pass("libounce", "string(s) %s present (no ounce* symbols)" % [s.decode() for s in libounce_strings]))
        else:
            findings.append(_fail("libounce", "no libounce marker (no ounce* symbol, no 'libounce'/'ouncevk'/'OUN0' string) - built with libnx/switch_rules?"))

    # 6. kaihen (-lkaihen).  A binary that does not reference the kaiHEN JIT
    # does not need -lkaihen: missing kaihen symbols are then a SKIP, not a
    # FAIL.  FAIL only when the binary references JIT symbols but none are
    # defined (it uses the JIT without linking kaihen).
    kaihen_defined = [n for n in symbols if KAIHEN_SYMBOL_RE.search(n)]
    if kaihen_defined:
        findings.append(_pass("kaihen", "symbol %r present" % kaihen_defined[0]))
    else:
        jit_refs = sorted({n for n in undef if KAIHEN_SYMBOL_RE.search(n)})
        if jit_refs:
            findings.append(_fail(
                "kaihen",
                "references kaiHEN JIT symbol(s) %s but none defined (expected -lkaihen)"
                % ", ".join(jit_refs),
            ))
        else:
            findings.append(_skip(
                "kaihen",
                "no kaihen symbols and no kaiHEN JIT references - does not use the JIT, -lkaihen not required",
            ))

    # 7. NACP is not embedded in an ELF.
    findings.append(_skip("nacp", "NACP lives in the NRO (--nacp=); check the built .nro"))

    return findings


def check_nro(path, title=None, author=None, version=None, require_icon=False):
    findings = []
    with open(path, "rb") as f:
        data = f.read()

    # 1. NRO container.
    if len(data) < 0x80 or data[0x10:0x14] != NRO_MAGIC:
        return [_fail("nro", "missing NRO0 magic at 0x10 (found %r)" % data[0x10:0x14])]
    preamble = data[0x08:0x10]
    if preamble == NRO_PREAMBLE:
        findings.append(_pass("nro", "NRO0 magic + HOMEBREW preamble present (%d bytes)" % len(data)))
    else:
        findings.append(_fail("nro", "NRO0 magic present but preamble at 0x08 is %r, expected %r" % (preamble, NRO_PREAMBLE)))

    try:
        size, segments, nacp, icon = _read_nro(data)
    except ValueError as exc:
        return findings + [_fail("nro", str(exc))]

    findings.append(_check_nro_sysregs(data, size, segments[0]))
    if require_icon:
        if _baseline_jpeg_info(icon) == (256, 256):
            findings.append(_pass("icon", "256x256 RGB baseline JPEG"))
        else:
            findings.append(_fail("icon", "missing or invalid 256x256 RGB baseline JPEG in ASET icon entry"))

    # 2. ET_DYN / PIE (read from DF_1_PIE in .dynamic).
    dyn = _find_nro_dynamic(data)
    if dyn is None:
        findings.append(_fail("elf type", "no .dynamic/DT_FLAGS_1 found - cannot read DF_1_PIE"))
        findings.append(_fail("relr", "no .dynamic/DT_FLAGS_1 found - cannot read DT_RELR"))
    else:
        flags_1, relr, relrsz = dyn
        if flags_1 & DF_1_PIE:
            findings.append(_pass("elf type", "DF_1_PIE set (flags_1=0x%x) - PIE" % flags_1))
        else:
            findings.append(_fail("elf type", "DF_1_PIE not set (flags_1=0x%x, expected bit 0x%x)" % (flags_1, DF_1_PIE)))
        if relr and relrsz:
            findings.append(_pass("relr", "DT_RELR=0x%x DT_RELRSZ=%d bytes" % (relr, relrsz)))
        else:
            findings.append(_fail("relr", "DT_RELR/DT_RELRSZ missing or zero (relr=0x%x relrsz=%d)" % (relr or 0, relrsz or 0)))

    # 3. CPU: stripped from the NRO.
    findings.append(_skip("cpu", "CPU attributes are not readable in a stripped NRO; check the matching .elf"))

    # 4. libounce (OUN0 OunceInfo block, platform 2).
    ounce_at = data.find(OUNCE_MAGIC)
    if ounce_at < 0:
        findings.append(_fail("libounce", "no 'OUN0' OunceInfo block found - not a libounce build (built with libnx/switch_rules?)"))
    else:
        platform = struct.unpack_from("<I", data, ounce_at + 4)[0] if ounce_at + 8 <= len(data) else None
        if platform == SWITCH2_PLATFORM:
            findings.append(_pass("libounce", "OUN0 present, platform=%d (Switch 2)" % platform))
        else:
            findings.append(_fail("libounce", "OUN0 present but platform=%r, expected %d" % (platform, SWITCH2_PLATFORM)))

    # 5. kaihen (-lkaihen): kaiHEN JIT SVC fingerprint or kaihen strings.
    kaihen_markers = []
    if KAIHEN_JIT_SVC in data:
        kaihen_markers.append("kaiHEN JIT SVC (mov w0,#0xfdf2)")
    for s in (b"kaihen", b"kaiHEN"):
        if s in data:
            kaihen_markers.append("string %r" % s.decode())
            break
    if kaihen_markers:
        findings.append(_pass("kaihen", "found %s" % " + ".join(kaihen_markers)))
    else:
        findings.append(_skip("kaihen", "no kaihen marker in stripped NRO (kaihen is code-only); verify -lkaihen in the matching .elf"))

    # 6. NACP metadata: exact match when --title/--author/--version are given,
    #    otherwise presence + printable-ASCII format only (no fixed string).
    if not nacp:
        findings.append(_fail("nacp", "no NACP found in NRO asset section (missing ASET/nacp entry)"))
    else:
        found_title = _nacp_field(nacp, 0x000, 0x200)
        found_author = _nacp_field(nacp, 0x200, 0x100)
        found_version = _nacp_field(nacp, 0x3060, 0x10)
        for field, found, expected, maxlen in (
            ("nacp title", found_title, title, 0x200),
            ("nacp author", found_author, author, 0x100),
            ("nacp version", found_version, version, 0x10),
        ):
            if expected is not None:
                if found == expected:
                    findings.append(_pass(field, "%r" % found))
                else:
                    findings.append(_fail(field, "expected %r, found %r" % (expected, found)))
            else:
                ok, why = _nacp_format_ok(found, maxlen)
                if ok:
                    findings.append(_pass(field, "%r" % found))
                else:
                    findings.append(_fail(field, "%s (found %r)" % (why, found)))

    return findings


# --- CLI ---------------------------------------------------------------------

def _sniff_kind(path):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".nro":
        return "nro"
    if ext == ".elf":
        return "elf"
    with open(path, "rb") as f:
        head = f.read(0x20)
    if head[:4] == b"\x7fELF":
        return "elf"
    if head[0x10:0x14] == NRO_MAGIC:
        return "nro"
    raise ValueError("%s: unrecognized file (expected .nro or .elf)" % path)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Check Switch 2 (libounce/kaiHEN) NRO/ELF compatibility.")
    ap.add_argument("files", nargs="+", help="one or more .nro / .elf files")
    ap.add_argument("--title", help="expected NACP title (exact match; default: presence + printable ASCII)")
    ap.add_argument("--author", help="expected NACP author (exact match; default: presence + printable ASCII)")
    ap.add_argument("--version", help="expected NACP version (exact match; default: presence + printable ASCII)")
    ap.add_argument("--require-icon", action="store_true", help="require a 256x256 baseline JPEG in each NRO")
    args = ap.parse_args(argv)

    any_fail = False
    for path in args.files:
        print("== %s ==" % path)
        try:
            kind = _sniff_kind(path)
        except ValueError as exc:
            print("  FAIL  %s" % exc)
            any_fail = True
            continue

        findings = check_nro(path, title=args.title, author=args.author, version=args.version, require_icon=args.require_icon) if kind == "nro" else check_elf(path)
        for f in findings:
            print("  %-4s  %-12s  %s" % (f.verdict, f.name, f.detail))
            if f.verdict == "FAIL":
                any_fail = True
        print()

    print("RESULT: %s" % ("FAIL" if any_fail else "PASS"))
    return 1 if any_fail else 0


if __name__ == "__main__":
    sys.exit(main())
