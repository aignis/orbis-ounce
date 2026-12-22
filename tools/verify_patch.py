#!/usr/bin/env python3
"""Verify flags, Python scripts and selected noncorpus objects in WSL."""

import argparse
import json
import os
from pathlib import Path
import py_compile
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


class VerificationError(Exception):
    pass


def csv_list(value):
    items = [item.strip() for item in value.split(",")]
    if not all(items):
        raise argparse.ArgumentTypeError("expected a comma-separated list without empty entries")
    return items


def run(command, label, allowed=(0,)):
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, errors="replace")
    if result.returncode not in allowed:
        lines = (result.stdout + "\n" + result.stderr).splitlines()
        detail = next((line.strip() for line in lines if "error:" in line.lower()), "")
        if not detail:
            detail = next((line.strip() for line in reversed(lines) if line.strip()), "")
        raise VerificationError(f"{label} exited {result.returncode} {detail}".rstrip())
    return result


def object_targets(objects, build, evidence, variant):
    units = json.loads((evidence / "configured-inputs.json").read_text())["units"]
    graph_targets = run(["ninja", "-C", build, "-t", "targets", "all"],
                        f"{variant} Ninja targets").stdout
    available = {line.rsplit(": ", 1)[0] for line in graph_targets.splitlines()
                 if line.endswith(": compile")}
    targets = []
    for name in objects:
        matches = {unit["object"] for unit in units
                   if name in (unit["name"], Path(unit["source"]).stem + ".o",
                               Path(unit["object"]).name, unit["object"])}
        if len(matches) != 1:
            reason = "ambiguous object" if matches else "unknown object"
            raise VerificationError(f"{variant} {reason} {name}")
        target = matches.pop()
        if target not in available:
            raise VerificationError(f"{variant} missing Ninja target {target}")
        targets.append(target)
    return targets


def verify_symbols(symbols, variant_targets):
    nm = shutil.which("aarch64-none-elf-nm")
    if not nm:
        devkit = Path(os.environ.get("DEVKITA64", "/opt/devkitpro/devkitA64"))
        nm = devkit / "bin/aarch64-none-elf-nm"
    for variant, targets in variant_targets:
        output = run([nm, "-P", *targets], f"{variant} nm").stdout
        kinds = {}
        for line in output.splitlines():
            fields = line.split()
            if len(fields) >= 2:
                kinds.setdefault(fields[0], set()).add(fields[1])
        for symbol in symbols:
            # A bare name requires a definition (#954). NAME:U checks a reference.
            name, sep, kind = symbol.rpartition(":")
            if not sep or kind not in {"T", "W", "U"}:
                name = symbol
                expected = {"T", "W"}
            else:
                expected = {kind}
            found = kinds.get(name, set())
            if not found.intersection(expected):
                raise VerificationError(
                    f"{variant} symbol {name} expected {'/'.join(sorted(expected))}, "
                    f"found {'/'.join(sorted(found)) or 'absent'}")
    print(f"symbols OK ({len(symbols)} per variant)")


def verify(args):
    git = ["git", "-C", args.repo]
    commit = run([*git, "rev-parse", "--verify", "--end-of-options",
                  args.commit + "^{commit}"], "resolve commit").stdout.strip()
    for flag in args.flags:
        matches = run([*git, "grep", "-n", "-A3", "-F", "-e", flag, commit, "--", "*.h"],
                      f"git grep {flag}", allowed=(0, 1))
        if matches.returncode == 0:
            raise VerificationError(f"flag {flag} in header {matches.stdout.splitlines()[0]}")
        print(f"flag {flag} OK")

    configure = Path(__file__).resolve().parents[1] / "build/noncorpus/configure.py"
    if args.py:
        with TemporaryDirectory(prefix="verify-patch-py-") as temp:
            for index, name in enumerate(args.py):
                script = configure.parents[2] / name
                py_compile.compile(str(script), cfile=str(Path(temp) / f"{index}.pyc"),
                                   doraise=True)
                print(f"py_compile {name} OK")

    for variant in args.variants:
        if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*", variant):
            raise VerificationError(f"invalid variant {variant!r}")
    work = Path("/tmp/me1-build") / f"vp-{commit[:8]}"
    work.parent.mkdir(parents=True, exist_ok=True)
    work.mkdir()  # Reserve a fresh directory without modifying an existing run.
    variant_targets = []
    for variant in args.variants:
        build = work / variant
        evidence = build / "evidence"
        run([sys.executable, configure, "--prepare", "--repo", args.repo,
             "--commit", commit, "--variant", variant, "--build", build,
             "--evidence", evidence], f"{variant} configure")
        targets = object_targets(args.objects, build, evidence, variant)
        run(["ninja", "-C", build, *targets], f"{variant} Ninja")
        variant_targets.append((variant, targets))
        print(f"{variant} OK ({len(targets)} objects)")
    if args.symbols:
        verify_symbols(args.symbols, variant_targets)
    shutil.rmtree(work)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--variants", required=True, type=csv_list)
    parser.add_argument("--objects", required=True, type=csv_list)
    parser.add_argument("--nm-expect", "--symbols", dest="symbols", type=csv_list, default=[],
                        help="symbol names (require T/W), or NAME:T, NAME:W, NAME:U")
    parser.add_argument("--flags", type=csv_list, default=[])
    parser.add_argument("--py", type=csv_list, default=[],
                        help="Python files relative to the script's checkout, or absolute paths")
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    try:
        verify(args)
    except (VerificationError, OSError, ValueError, py_compile.PyCompileError) as exc:
        print("ERROR " + " ".join(str(exc).splitlines()))
        print("VERIFY_PATCH FAIL")
        return 1
    print("VERIFY_PATCH PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
