#!/usr/bin/env python3
"""Annotate imported NIDs with their function names and group them by PS4 module.

Input:
    data/aerolib.csv   NID -> symbol name (from ps4_module_loader, single CSV)
    out/imports_*.json report produced by tools/ps4elf.py

Output:
    JSON with every imported NID resolved, grouped by module estimate, plus the list of
    names nothing could resolve (those are the real unknowns for the HLE work).

The grouping is by symbol-name prefix, which is how Sony's own SDK names them
(``sceGnmDrawIndexAuto`` -> libSceGnm). It is an estimate: the authoritative mapping is
the libstub table inside the executable (open question Q-B in docs/01-analysis-me1.md).
"""

from __future__ import annotations

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path

# Order matters: more specific prefixes first.
RULES: list[tuple[str, str]] = [
    (r"^sceGnmx", "libSceGnmx"),
    (r"^sceGnmDriver", "libSceGnmDriver"),
    (r"^sceGnm(?!x|Driver)", "libSceGnm"),
    (r"^sceGpuAddress", "libSceGpuAddress"),
    (r"^sceVideoOut", "libSceVideoOut"),
    (r"^sceAudioOut", "libSceAudioOut"),
    (r"^sceAudio3d", "libSceAudio3d"),
    (r"^sceAudioIn", "libSceAudioIn"),
    (r"^sceAudiodec", "libSceAudiodec"),
    (r"^sceAjm", "libSceAjm"),
    (r"^sceNgs2", "libSceNgs2"),
    (r"^scePad", "libScePad"),
    (r"^sceSaveData", "libSceSaveData"),
    (r"^sceUserService", "libSceUserService"),
    (r"^sceSystemService", "libSceSystemService"),
    (r"^sceSysmodule", "libSceSysmodule"),
    (r"^sceRtc", "libSceRtc"),
    (r"^sceRandom", "libSceRandom"),
    (r"^sceFios", "libSceFios2"),
    (r"^scePlayGo", "libScePlayGo"),
    (r"^sceShaderBinary", "libSceShaderBinary"),
    (r"^sceVideoRecording", "libSceVideoRecording"),
    (r"^sceSharePlay", "libSceSharePlay"),
    (r"^sceGameLiveStreaming", "libSceGameLiveStreaming"),
    (r"^sceVoice", "libSceVoice"),
    (r"^sceCoredump", "libSceCoredump"),
    (r"^sceAppContent", "libSceAppContent"),
    (r"^sceIme", "libSceIme"),
    (r"^sceMsgDialog", "libSceMsgDialog"),
    (r"^sceErrorDialog", "libSceErrorDialog"),
    (r"^sceCommonDialog", "libSceCommonDialog"),
    (r"^sceJson", "libSceJson2"),
    (r"^sceHttp", "libSceHttp"),
    (r"^sceSsl", "libSceSsl"),
    (r"^sceNetCtl", "libSceNetCtl"),
    (r"^sceNet", "libSceNet"),
    (r"^sceNp", "libSceNp*"),
    (r"^sceKernel", "libkernel"),
    (r"^sceLibc|^Need_sceLibc|^sceRazor", "libSceLibcInternal"),
    (r"^scePthread", "libScePosix"),
    (r"^_ZN3sce", "libSceNpToolkit2 (C++)"),
    (r"^_?pthread|^_?posix|^select$|^poll$|^munmap|^mmap|^open$|^read$|^write$|^close$|^fstat|^lseek|^nanosleep|^clock_|^gettimeofday",
     "libScePosix / libc"),
]


def classify(name: str) -> str:
    for pattern, module in RULES:
        if re.search(pattern, name):
            return module
    # No sce* prefix: the C/C++ runtime the game links (libc, libc++, libm).
    if "sce" not in name.lower():
        return "libc / libc++ / libm"
    return "unclassified"


def load_names(csv_path: Path) -> dict[str, str]:
    names: dict[str, str] = {}
    with csv_path.open(encoding="utf-8", errors="replace") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            nid, _, name = line.partition(" ")
            if nid and name:
                names.setdefault(nid, name.strip())
    return names


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Map imported NIDs to names and modules")
    ap.add_argument("imports_json")
    ap.add_argument("--csv", default="data/aerolib.csv")
    ap.add_argument("--out", default="out/imports_ME1_named.json")
    ap.add_argument("--md", default="docs/02-nid-map.md")
    args = ap.parse_args(argv)

    names = load_names(Path(args.csv))
    rep = json.loads(Path(args.imports_json).read_text(encoding="utf-8"))
    nids: list[str] = rep["nids"]

    groups: dict[str, list[dict]] = defaultdict(list)
    unknown: list[str] = []
    for nid in nids:
        name = names.get(nid)
        if not name:
            unknown.append(nid)
            continue
        groups[classify(name)].append({"nid": nid, "name": name})

    total = len(nids)
    resolved = total - len(unknown)
    summary = sorted(
        ({"module": m, "count": len(v)} for m, v in groups.items()),
        key=lambda x: -x["count"],
    )

    out = {
        "source": args.imports_json,
        "total_nids": total,
        "resolved": resolved,
        "unknown": len(unknown),
        "groups": {m: groups[m] for m in sorted(groups)},
        "summary": summary,
        "unknown_nids": unknown,
    }
    Path(args.out).write_text(json.dumps(out, indent=2), encoding="utf-8")

    lines = [
        "# NID → function map (ME1, PS4 CUSA19500)",
        "",
        f"Source: `{args.imports_json}` · names: `{args.csv}` · "
        f"**{resolved}/{total} NIDs resolved** ({len(unknown)} unknown)",
        "",
        "Grouping is by symbol prefix (Sony naming convention). The authoritative",
        "per-library mapping lives in the executable's libstub (see Q-B).",
        "",
        "| Module | Functions |",
        "|---|---|",
    ]
    for row in summary:
        lines.append(f"| `{row['module']}` | {row['count']} |")
    lines.append("")
    for module in sorted(groups):
        lines.append(f"## `{module}` ({len(groups[module])})")
        lines.append("")
        for entry in groups[module]:
            lines.append(f"- `{entry['name']}` — `{entry['nid']}`")
        lines.append("")
    if unknown:
        lines.append(f"## Unknown NIDs ({len(unknown)})")
        lines.append("")
        for nid in unknown:
            lines.append(f"- `{nid}`")
        lines.append("")
    Path(args.md).write_text("\n".join(lines), encoding="utf-8")

    print(f"NIDs: {total} total, {resolved} resolved, {len(unknown)} unknown")
    for row in summary:
        print(f"  {row['module']:24s} {row['count']:4d}")
    print(f"\nwrote {args.out}\nwrote {args.md}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
