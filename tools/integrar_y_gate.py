"""Fast-forward a selected branch, build an NRO batch and run its PC gates."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys


DEFAULT_REPO = Path(__file__).resolve().parents[1]
DEFAULT_BUILD = str(DEFAULT_REPO / "out" / "t3622-r1")
WSL = ["wsl", "-d", "Ubuntu", "--", "python3"]


def wsl_path(path):
    drive = path.drive
    if not re.fullmatch(r"[A-Za-z]:", drive) or not path.is_absolute():
        raise ValueError(f"Expected an absolute Windows drive path: {path}")
    return "/".join([f"/mnt/{drive[0].lower()}", *path.parts[1:]])


def run(command, *, cwd, dry_run=False, capture=False):
    print(f"$ {subprocess.list2cmdline(command)}", flush=True)
    if not dry_run:
        result = subprocess.run(command, cwd=cwd, check=True,
                                stdout=subprocess.PIPE if capture else None)
        if capture:
            return result.stdout.decode("utf-8", errors="surrogateescape")


def variant_inputs(output, variant):
    manifest = output / variant / "configured-inputs.json"
    return json.loads(manifest.read_text(encoding="utf-8"))["variant"]


def integrate(args, repo, worktree, output, variants):
    output_wsl = wsl_path(output)
    worktree_wsl = wsl_path(worktree)
    repo_wsl = wsl_path(repo)
    git = ["git", "-C", str(worktree)]
    push_branch = args.push_branch or subprocess.check_output(
        git + ["branch", "--show-current"], cwd=repo, text=True).strip()
    if not args.skip_push and not push_branch:
        raise ValueError("worktree is detached; pass --push-branch or --skip-push")

    if not args.skip_merge:
        head = run(git + ["rev-parse", "--verify", "HEAD"], cwd=repo, capture=True).strip()
        commit = run(git + ["rev-parse", "--verify", "--end-of-options",
                            f"{args.commit}^{{commit}}"], cwd=repo, capture=True).strip()
        delta = f"{head}..{commit}"
        names = run(git + ["diff", "--name-only", "--no-renames", "-z", delta],
                    cwd=repo, capture=True).split("\0")
        protected = [name for name in names if name.endswith(".h") or name.startswith("selected/")]
        if protected and not args.allow_headers:
            raise ValueError(f"Protected paths changed: {', '.join(protected)}")
        run(git + ["diff", "--stat", delta], cwd=repo)
        if head == commit:
            print(f"HEAD is already {commit}. Skipping merge.", flush=True)
        else:
            run(git + ["merge", "--ff-only", commit], cwd=repo, dry_run=args.dry_run)

    if not args.skip_push:
        run([sys.executable, str(worktree / "tools/git_push.py"), "--repo", str(worktree),
             "--branch", push_branch], cwd=repo, dry_run=args.dry_run)

    run(WSL + [f"{worktree_wsl}/build/build_nro.py", "--repo", repo_wsl,
               "--commit", args.commit, "--build", args.build_dir, "--output", output_wsl,
               "--variants", ",".join(variants), "--task", args.task],
        cwd=repo, dry_run=args.dry_run)

    if args.dry_run:
        nros = sorted(output / variant / f"{args.task}-{variant.upper()}-ME1.nro"
                      for variant in variants)
    else:
        nros = sorted(path for path in output.rglob(f"{args.task}-*.nro") if path.is_file())
        if len(nros) != len(variants):
            raise ValueError(f"Expected {len(variants)} NROs in {output}, found {len(nros)}")

    for nro in nros:
        gate_output = nro.parent / f"gate-{nro.stem}"
        run(WSL + [f"{worktree_wsl}/tools/gate_nro.py", "--trace", "off",
                   "--out", wsl_path(gate_output), wsl_path(nro)],
            cwd=repo, dry_run=args.dry_run)

    if args.dry_run:
        print("Dry run. DIFF_KEYS will be read from the generated configured-inputs.json files.")
        return

    control = variant_inputs(output, "control")
    for variant in variants:
        if variant != "control":
            candidate = variant_inputs(output, variant)
            diff = {key: (control.get(key), candidate.get(key))
                    for key in sorted(control.keys() | candidate.keys())
                    if control.get(key) != candidate.get(key)}
            print(f"DIFF_KEYS {variant} {diff}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--commit", required=True, help="Git commit hash")
    parser.add_argument("--task", required=True, help="Task label, e.g. T34")
    parser.add_argument("--variants", required=True, help="Comma-separated variants including control")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--repo", type=Path, default=DEFAULT_REPO)
    parser.add_argument("--worktree", type=Path)
    parser.add_argument("--build-dir", default=DEFAULT_BUILD)
    parser.add_argument("--allow-headers", action="store_true", help="Allow changes to .h and selected/")
    parser.add_argument("--skip-merge", action="store_true")
    parser.add_argument("--skip-push", action="store_true")
    parser.add_argument("--push-branch", default=None, help="Branch to push (default: current worktree branch)")
    parser.add_argument("--dry-run", action="store_true", help="Only run read-only Git checks")
    args = parser.parse_args()
    variants = [name.strip() for name in args.variants.split(",")]
    if (any(not re.fullmatch(r"[A-Za-z0-9_-]+", name) for name in variants)
            or len(variants) != len(set(variants)) or "control" not in variants):
        parser.error("--variants must list distinct variant names, including control")
    if not re.fullmatch(r"T[0-9]+", args.task):
        parser.error("--task must be T followed by digits")
    if not re.fullmatch(r"[0-9a-fA-F]{4,40}", args.commit):
        parser.error("--commit must be a Git commit hash")

    repo = args.repo.absolute()
    worktree = args.worktree or repo / ".relevo/worktrees/t3794-build"
    try:
        integrate(args, repo, worktree.absolute(), args.out.absolute(), variants)
    except subprocess.CalledProcessError as error:
        return error.returncode
    except (OSError, ValueError, KeyError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
