#!/usr/bin/env python3
"""Analyze the SD logs copied from the microSD and report PASS/FAIL/NO EJECUTADO.

Usage:
    python scripts/analyze_sd_logs.py --dir <carpeta-con-logs> [--file <ruta>]

The directory holds whichever of ``probe.txt``, ``lift.log``, ``present.log``,
``vkdiag.log``, ``pad.log``, ``runtime.log`` and ``io.log`` were produced on the
console.  A missing file is reported as ``NO EJECUTADO`` (never as a failure);
an absent *test* is not an error.

For every log the analyzer checks the marks the protocol table in PROGRESS.md
declares as expected and the marks that indicate failure.  It prints one line
per test (``PASS``, ``FAIL (falta X)``, ``FAIL (X)`` or ``NO EJECUTADO``) plus
the first error mark found.  Exit code is 1 when any test is FAIL, 0 otherwise.

``probe.txt`` is special (its section names ``SECnn_*`` are dynamic): the probe
is PASS when at least one section is present and no ``ERROR``/``TIMEOUT`` mark
appears, FAIL otherwise.  With ``--file <ruta>`` the ``IO_HASH`` of ``io.log``
is additionally compared against the FNV-1a 64-bit hash of the first 64 KiB of
that file.

The protocol table is the source of truth: this script embeds the per-test
semantics but parses PROGRESS.md at startup and warns when the table mentions a
mark it does not know (so a protocol change is never silently ignored).  The
test ``tests/test_analyze_sd_logs.py`` turns that same check into a hard fail.

Dependency-free: standard library only.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PROGRESS = ROOT / "PROGRESS.md"

# ---------------------------------------------------------------------------
# FNV-1a 64-bit (offset 0xcbf29ce484222325, prime 0x100000001b3), the same
# hash io_probe.c computes over the first 64 KiB of the asset.
# ---------------------------------------------------------------------------
FNV1A_OFFSET = 0xCBF29CE484222325
FNV1A_PRIME = 0x100000001B3
MASK64 = 0xFFFFFFFFFFFFFFFF
READ_MAX = 64 * 1024


def fnv1a64(data: bytes) -> int:
    h = FNV1A_OFFSET
    for b in data:
        h ^= b
        h = (h * FNV1A_PRIME) & MASK64
    return h


# ---------------------------------------------------------------------------
# Per-test semantics (embedded; cross-checked against PROGRESS.md).
#
# ``required`` marks must all appear for a PASS.  ``any_of`` is a list of
# alternative groups: at least one mark of every group must appear.  ``failure``
# marks make the test FAIL when present.  Only marks that actually reach the SD
# log are required (e.g. the runtime mirrors to sdmc:/runtime.log only after the
# SD is mounted, so its pre-mount APPINIT_OK/MAIN/... marks are context, not
# requirements).  probe.txt uses its own dynamic-section rule (analyze_probe).
# ---------------------------------------------------------------------------
SPEC = {
    "lift.log": {
        "required": ["TABLE_SRC", "TABLE_OK", "BLOCK_OK"],
        "failure": ["TABLE_FAIL", "BLOCK_FAIL"],
    },
    "present.log": {
        "required": ["PRESENT_OK"],
        "failure": ["PRESENT_FAIL", "PRESENT_FS_FAIL", "PRESENT_NXLINK_FAIL"],
    },
    "vkdiag.log": {
        "required": ["VK_INSTANCE_OK", "VK_DEVICE_OK", "VK_SWAPCHAIN_OK",
                     "VK_FRAME_OK", "VK_DONE"],
        "failure": ["VK_FAIL", "VKDIAG_FS_FAIL", "VKDIAG_NXLINK_FAIL"],
    },
    "pad.log": {
        "required": ["PAD_INIT_OK", "PAD_DONE"],
        "failure": ["PAD_FAIL", "PAD_NXLINK_FAIL", "PAD_FS_FAIL", "PAD_LOG_FAIL"],
    },
    "runtime.log": {
        "required": ["RUNTIME_FS_OK", "RUNTIME_NATIVE_OK", "RUNTIME_NATIVE_DONE",
                     "RUNTIME_READY", "RUNTIME_FRAME_OK", "RUNTIME_DONE"],
        "failure": ["RUNTIME_NATIVE_FAIL", "RUNTIME_FS_FAIL", "RUNTIME_NXLINK_FAIL",
                    "PRESENT_FAIL", "VK_FAIL"],
    },
    "io.log": {
        "required": ["IO_SD_OK", "IO_OPEN_OK", "IO_STAT", "IO_READ_OK",
                     "IO_HASH", "IO_DONE"],
        "any_of": [["IO_PATH", "IO_NOPATH"]],
        "failure": ["IO_SD_FAIL", "IO_OPEN_FAIL", "IO_NOTFOUND",
                    "IO_READ_FAIL", "IO_READ_SHORT", "IO_STAT_FAIL"],
    },
}

# Marks the protocol table mentions but that are conditional, informational or
# live on the stdout/console channel instead of the SD log.  They are "known"
# so the PROGRESS.md cross-check does not flag them, but they are not required.
CONTEXT_MARKS = {
    # probe.partial marks (the probe writes these beside probe.txt).
    "APPINIT_OK", "MAIN", "CONSOLE_OK", "BOOT", "SD_OK", "PAD_OK",
    # runtime marks emitted before the SD log is opened.
    "RUNTIME_SM_OK", "RUNTIME_NXLINK_OK", "RUNTIME_CONSOLE_OK", "RUNTIME_PAD_OK",
    # pad conditional/informational marks.
    "PAD_STYLE", "PAD_STICKS", "PAD_BTN", "PAD_NO_INPUT",
}

# Log files analysed, in protocol order.
LOG_FILES = ["probe.txt", "lift.log", "present.log", "vkdiag.log",
             "pad.log", "runtime.log", "io.log"]

# Protocol command name -> SD log (None = stdout only, not analysed here).
NAME_TO_LOG = {
    "probe": "probe.txt",
    "lift": "lift.log",
    "present": "present.log",
    "vkdiag": "vkdiag.log",
    "pad": "pad.log",
    "runtime": "runtime.log",
    "io": "io.log",
    "smoke": None,
    "smoke2": None,
    "smoke3": None,
}

MARK_RE = re.compile(r"^[A-Z][A-Z0-9_]{2,}$")
# Dynamic probe section family: SEC, SEC01_, SEC14_*, SEC01_BEGIN, ...
FAMILY_RES = [re.compile(r"^SEC\d{0,2}_")]

SEC_MARK_RE = re.compile(r"SEC\d{1,2}_")
IO_HASH_RE = re.compile(r"\bIO_HASH\s+([0-9a-fA-F]{16})\b")


class Result:
    __slots__ = ("name", "status", "reason")

    def __init__(self, name, status, reason=""):
        self.name = name
        self.status = status
        self.reason = reason


# ---------------------------------------------------------------------------
# Mark helpers
# ---------------------------------------------------------------------------
def _has_mark(text: str, mark: str) -> bool:
    return re.search(r"\b" + re.escape(mark) + r"\b", text) is not None


def _first_failure(text: str, failure_marks) -> str:
    """First failure mark (by position in the log), or the empty string."""
    best_pos = None
    best_mark = ""
    for mark in failure_marks:
        m = re.search(r"\b" + re.escape(mark) + r"\b", text)
        if m and (best_pos is None or m.start() < best_pos):
            best_pos = m.start()
            best_mark = mark
    return best_mark


def _known_marks() -> set:
    marks = set(CONTEXT_MARKS)
    for spec in SPEC.values():
        marks.update(spec.get("required", ()))
        for group in spec.get("any_of", ()):
            marks.update(group)
        marks.update(spec.get("failure", ()))
    return marks


def is_known_mark(token: str) -> bool:
    return token in _known_marks() or any(f.match(token) for f in FAMILY_RES)


# ---------------------------------------------------------------------------
# Per-log analyzers
# ---------------------------------------------------------------------------
def analyze_probe(text: str) -> Result:
    """probe.txt: dynamic SECnn_* sections; ERROR/TIMEOUT is a failure.

    Sections are counted from three sources so both the protocol's model
    (SECnn_* marks) and the real file (``[seccion]`` headers and ``bloque=...
    estado=...`` lines) are accepted; specific names are never required.
    """
    sections = set(SEC_MARK_RE.findall(text))            # SEC01_, SEC14_, ...
    sections.update(re.findall(r"^bloque=(\w+)", text, re.M))
    sections.update(name for name in re.findall(r"^\[([^\]]+)\]$", text, re.M)
                    if name and not re.match(r"^(fin )?run\b", name))

    first_fail = ""
    for line in text.splitlines():
        m = re.search(r"estado=(ERROR|TIMEOUT)\b", line)
        if m:
            first_fail = "estado=" + m.group(1)
            break
        m = re.search(r"SEC\d{1,2}_(FAIL|TIMEOUT)\b", line)
        if m:
            first_fail = m.group(0)
            break
        if line.startswith("error="):
            first_fail = line.strip()
            break

    if first_fail:
        return Result("probe.txt", "FAIL", first_fail)
    if sections:
        return Result("probe.txt", "PASS", "%d secciones" % len(sections))
    return Result("probe.txt", "FAIL", "falta secciones (ni SECnn_ ni bloque=)")


def analyze_token_log(name: str, text: str) -> Result:
    spec = SPEC[name]
    for mark in spec.get("required", ()):
        if not _has_mark(text, mark):
            return Result(name, "FAIL", "falta %s" % mark)
    for group in spec.get("any_of", ()):
        if not any(_has_mark(text, mark) for mark in group):
            return Result(name, "FAIL", "falta %s" % " o ".join(group))
    fail = _first_failure(text, spec.get("failure", ()))
    if fail:
        return Result(name, "FAIL", fail)
    return Result(name, "PASS", "%d/%d marcas" % (
        len(spec.get("required", ())) + len(spec.get("any_of", ())),
        len(spec.get("required", ())) + len(spec.get("any_of", ())),
    ))


def check_io_hash(text: str, file_path: Path) -> str | None:
    """Return an error string when --file is given and IO_HASH mismatches."""
    m = IO_HASH_RE.search(text)
    if not m:
        return "falta IO_HASH (no se puede contrastar con --file)"
    logged = int(m.group(1), 16)
    try:
        data = file_path.read_bytes()[:READ_MAX]
    except OSError as exc:
        return "no se pudo leer --file: %s" % exc
    host = fnv1a64(data)
    if logged != host:
        return "hash mismatch (io=%016x host=%016x)" % (logged, host)
    return None


# ---------------------------------------------------------------------------
# PROGRESS.md protocol table parsing (source of truth cross-check)
# ---------------------------------------------------------------------------
def extract_marks(cell: str) -> list:
    """Mark-like backticked tokens of a protocol cell.

    ``IO_STAT <tamaño>`` -> ``IO_STAT``, ``SEC14_*`` -> ``SEC14_``; paths and
    mixed-case words (``nxlinkStdio``, ``sdmc:/probe.txt``) are ignored.
    """
    marks = []
    for span in re.findall(r"`([^`]+)`", cell):
        for word in span.split():
            w = word.rstrip(",*")
            if MARK_RE.match(w):
                marks.append(w)
    return marks


def parse_protocol_table(path=DEFAULT_PROGRESS) -> list:
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return []
    m = re.search(r"^## Protocolo de prueba en consola\n(.*?)(?=^#{2,3} |\Z)",
                  text, re.S | re.M)
    if not m:
        return []
    rows = []
    for line in m.group(1).splitlines():
        line = line.strip()
        if not line.startswith("|"):
            continue
        cells = [c.strip() for c in line.strip("|").split("|")]
        if len(cells) < 4 or not re.match(r"^\d+$", cells[0]):
            continue
        name = None
        cm = re.search(r"nxlink_run\.sh\s+([a-z0-9-]+)", cells[1])
        if cm:
            name = cm.group(1)
        rows.append({
            "order": int(cells[0]),
            "name": name,
            "log_file": NAME_TO_LOG.get(name),
            "expected_marks": extract_marks(cells[2]),
            "failure_marks": extract_marks(cells[3]),
        })
    return rows


def unknown_protocol_marks(path=DEFAULT_PROGRESS) -> list:
    unknown = []
    for row in parse_protocol_table(path):
        if row["log_file"] is None:  # smoke variants have no SD log
            continue
        for token in row["expected_marks"] + row["failure_marks"]:
            if not is_known_mark(token) and token not in unknown:
                unknown.append(token)
    return unknown


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def analyze_dir(directory: Path, file_arg: Path | None) -> list:
    results = []
    for name in LOG_FILES:
        path = directory / name
        if not path.exists():
            results.append(Result(name, "NO EJECUTADO"))
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        if name == "probe.txt":
            res = analyze_probe(text)
        else:
            res = analyze_token_log(name, text)
            if name == "io.log" and file_arg is not None and res.status == "PASS":
                err = check_io_hash(text, file_arg)
                if err:
                    res = Result(name, "FAIL", err)
                else:
                    res.reason = "%s, hash OK" % res.reason
        results.append(res)
    return results


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="Analyze microSD logs and report PASS/FAIL/NO EJECUTADO per test.")
    ap.add_argument("--dir", required=True, type=Path,
                    help="directory with the logs copied from the microSD")
    ap.add_argument("--file", type=Path, default=None,
                    help="optional asset to contrast io.log's IO_HASH (first 64 KiB)")
    ap.add_argument("--progress", type=Path, default=DEFAULT_PROGRESS,
                    help="PROGRESS.md to use as source of truth (default: repo PROGRESS.md)")
    args = ap.parse_args(argv)

    if not args.dir.is_dir():
        print("analyze_sd_logs: --dir %s no es un directorio" % args.dir,
              file=sys.stderr)
        return 2

    for token in unknown_protocol_marks(args.progress):
        print("analyze_sd_logs: PROGRESS.md menciona la marca %r que este "
              "script no conoce" % token, file=sys.stderr)

    results = analyze_dir(args.dir, args.file)

    print("analyze_sd_logs: dir=%s" % args.dir)
    fails = 0
    for r in results:
        if r.status == "PASS":
            verdict = "PASS"
        elif r.status == "FAIL":
            verdict = "FAIL (%s)" % r.reason
        else:
            verdict = "NO EJECUTADO"
        print("  %-10s %s" % (r.name, verdict))
        if r.status == "FAIL":
            fails += 1

    passes = sum(1 for r in results if r.status == "PASS")
    skipped = sum(1 for r in results if r.status == "NO EJECUTADO")
    print("RESULT: %s (%d pass, %d fail, %d no ejecutadas)"
          % ("FAIL" if fails else "PASS", passes, fails, skipped))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
