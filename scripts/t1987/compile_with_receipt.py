#!/usr/bin/env python3
"""Compile wrapper that emits a verifiable source->object provenance receipt (T1658).

Wraps an actual compilation (and optional source transformation/generator step)
and records:
  - sources and headers (Git repo, resolved commit, git_path, blob OID/SHA256,
    local SHA256 before and after compilation);
  - depfile-discovered project headers (when --depfile is provided);
  - transformations/generators (script, inputs, outputs, command, returncode);
  - exact compile command and toolchain fingerprint (path, realpath, version,
    compiler binary SHA256);
  - output object path, size and SHA256;
  - canonical receipt_digest_sha256 binding all fields together.

100% Python stdlib, deterministic, works on Windows and Linux/WSL.
"""

import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time


SCHEMA_VERSION = "2.0"
PRODUCER_KIND = "compile_wrapper"
PRODUCER_TOOL = "compile_with_receipt.py"


def _utc_now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%fZ")


def _sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(4 * 1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def compute_receipt_digest(receipt):
    """Canonical SHA256 over receipt fields excluding receipt_digest_sha256."""
    body = {k: v for k, v in receipt.items() if k != "receipt_digest_sha256"}
    canonical = json.dumps(body, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
    return _sha256_bytes(canonical)


def _git_resolve_commit(repo, commit, cache=None):
    key = (repo, commit)
    if cache is not None and key in cache:
        return cache[key]
    proc = subprocess.run(
        ["git", "-C", repo, "rev-parse", "--verify", "%s^{commit}" % commit],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if proc.returncode != 0:
        raise ValueError("cannot resolve commit %r in %s: %s" % (commit, repo, (proc.stderr or proc.stdout).strip()))
    resolved = proc.stdout.strip()
    if cache is not None:
        cache[key] = resolved
    return resolved


def _git_tree_blobs(repo, resolved_commit, tree_cache=None):
    """Return {git_path: (obj_type, oid)} for resolved_commit using one `git ls-tree -r -z` call."""
    key = (repo, resolved_commit)
    if tree_cache is not None and key in tree_cache:
        return tree_cache[key]
    proc = subprocess.run(
        ["git", "-C", repo, "ls-tree", "-r", "-z", resolved_commit],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or b"").decode("utf-8", errors="replace").strip()
        raise ValueError("failed listing tree %s in %s: %s" % (resolved_commit[:12], repo, err))
    mapping = {}
    for entry in proc.stdout.split(b"\x00"):
        if not entry:
            continue
        meta, path_bytes = entry.split(b"\t", 1)
        _, obj_type, oid = meta.decode("ascii").split(" ", 2)
        mapping[path_bytes.decode("utf-8", errors="surrogateescape")] = (obj_type, oid)
    if tree_cache is not None:
        tree_cache[key] = mapping
    return mapping


def _git_cat_file_batch(repo, resolved_commit, specs_and_labels):
    """Fetch blobs via `git cat-file --batch` and return {spec: (oid, sha256)}."""
    if not specs_and_labels:
        return {}
    stdin_data = ("\n".join(spec for spec, _ in specs_and_labels) + "\n").encode("utf-8")
    proc = subprocess.run(
        ["git", "-C", repo, "cat-file", "--batch"],
        input=stdin_data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or b"").decode("utf-8", errors="replace").strip()
        raise ValueError("failed reading blobs in %s (%s): %s" % (repo, resolved_commit[:12], err))

    data = proc.stdout
    pos = 0
    total = len(data)
    out = {}
    for spec, label in specs_and_labels:
        nl = data.find(b"\n", pos)
        if nl == -1:
            raise ValueError("unexpected EOF reading git cat-file header for %s in %s" % (label, resolved_commit[:12]))
        header = data[pos:nl].decode("utf-8", errors="replace")
        pos = nl + 1
        parts = header.split(" ")
        if header.endswith(" missing") or len(parts) != 3:
            raise ValueError("missing blob %s in %s (%s)" % (label, resolved_commit[:12], header))
        oid, obj_type, size_str = parts
        if obj_type != "blob":
            raise ValueError("expected blob for %s in %s, got %s" % (label, resolved_commit[:12], obj_type))
        try:
            size = int(size_str)
        except ValueError as exc:
            raise ValueError("invalid size %r for %s in %s" % (size_str, label, resolved_commit[:12])) from exc
        if size < 0 or pos + size > total:
            raise ValueError("truncated blob payload for %s in %s" % (label, resolved_commit[:12]))
        blob_bytes = data[pos : pos + size]
        pos += size
        if pos >= total or data[pos : pos + 1] != b"\n":
            raise ValueError("missing trailing newline after blob %s in %s" % (label, resolved_commit[:12]))
        pos += 1
        out[spec] = (oid, _sha256_bytes(blob_bytes))

    if pos != total:
        raise ValueError("unexpected trailing bytes from git cat-file --batch in %s" % (resolved_commit[:12],))
    return out


def _git_blob_info_batch(repo, resolved_commit, git_paths, cache=None, tree_cache=None):
    """Query blob OIDs and SHA256 digests in one `git cat-file --batch` call.

    For large batches (>8 paths) or when a tree map is already cached, resolve
    path->OID via `git ls-tree -r -z` once and feed raw OIDs to `cat-file --batch`,
    avoiding repeated tree walks per path (critical over 9P/WSL).
    """
    results = {}
    pending = []
    seen_pending = set()
    for gp in git_paths:
        key = (repo, resolved_commit, gp)
        if cache is not None and key in cache:
            results[gp] = cache[key]
        elif gp not in seen_pending:
            if "\n" in gp or "\r" in gp:
                raise ValueError("invalid newline in git path %r" % (gp,))
            seen_pending.add(gp)
            pending.append(gp)

    if not pending:
        return results

    use_tree = len(pending) > 8 or (tree_cache is not None and (repo, resolved_commit) in tree_cache)
    if use_tree:
        tree_map = _git_tree_blobs(repo, resolved_commit, tree_cache=tree_cache)
        oid_by_gp = {}
        oid_specs = []
        seen_oids = set()
        for gp in pending:
            entry = tree_map.get(gp)
            if entry is None:
                raise ValueError("missing blob %s in %s (not in tree)" % (gp, resolved_commit[:12]))
            obj_type, oid = entry
            if obj_type != "blob":
                raise ValueError("expected blob for %s in %s, got %s" % (gp, resolved_commit[:12], obj_type))
            oid_by_gp[gp] = oid
            if oid not in seen_oids:
                seen_oids.add(oid)
                oid_specs.append((oid, gp))
        fetched = _git_cat_file_batch(repo, resolved_commit, oid_specs)
        for gp in pending:
            info = fetched[oid_by_gp[gp]]
            results[gp] = info
            if cache is not None:
                cache[(repo, resolved_commit, gp)] = info
        return results

    specs = [("%s:%s" % (resolved_commit, gp), gp) for gp in pending]
    fetched = _git_cat_file_batch(repo, resolved_commit, specs)
    for (spec, gp) in specs:
        info = fetched[spec]
        results[gp] = info
        if cache is not None:
            cache[(repo, resolved_commit, gp)] = info
    return results


def _git_blob_info(repo, resolved_commit, git_path, cache=None):
    return _git_blob_info_batch(repo, resolved_commit, [git_path], cache=cache)[git_path]


def _parse_map_spec(spec):
    if "=" not in spec:
        raise ValueError("expected GIT_PATH=LOCAL_PATH, got %r" % (spec,))
    gp, lp = spec.split("=", 1)
    gp = gp.strip().replace("\\", "/")
    lp = lp.strip()
    if not gp or not lp:
        raise ValueError("empty git or local path in %r" % (spec,))
    return gp, lp


def parse_depfile(depfile_path):
    """Parse a GCC/Clang -MD/-MF depfile and return list of prerequisite paths."""
    with open(depfile_path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    # Join backslash-newline continuations.
    text = re.sub(r"\\\r?\n", " ", text)
    if ":" not in text:
        return []
    _, deps_part = text.split(":", 1)
    # Tokenize respecting escaped spaces (\ ).
    tokens = []
    cur = []
    i = 0
    n = len(deps_part)
    while i < n:
        ch = deps_part[i]
        if ch == "\\" and i + 1 < n and deps_part[i + 1] in (" ", "\t"):
            cur.append(deps_part[i + 1])
            i += 2
        elif ch in (" ", "\t", "\r", "\n"):
            if cur:
                tokens.append("".join(cur))
                cur = []
            i += 1
        else:
            cur.append(ch)
            i += 1
    if cur:
        tokens.append("".join(cur))
    return tokens


def _probe_toolchain(compiler_arg, version_override=None):
    resolved = shutil.which(compiler_arg) or compiler_arg
    realpath = os.path.realpath(resolved) if os.path.exists(resolved) else resolved
    compiler_sha = _sha256_file(realpath) if os.path.isfile(realpath) else None
    version = version_override
    if not version:
        try:
            proc = subprocess.run(
                [compiler_arg, "--version"],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                timeout=15,
            )
            out = (proc.stdout or proc.stderr or "").strip()
            version = out.splitlines()[0] if out else "unknown"
        except Exception as exc:
            version = "probe-error: %s" % exc
    return {
        "compiler_path": compiler_arg,
        "compiler_realpath": realpath,
        "compiler_sha256": compiler_sha,
        "compiler_version": version,
    }


def _is_frozen_aux_path(git_path):
    return (git_path or "").replace("\\", "/").startswith("runtime/switch/frozen_aux/")


def _record_git_file_before(repo, resolved_commit, git_path, local_path, blob_cache=None):
    if not os.path.isfile(local_path):
        raise FileNotFoundError("file not found before compile: %s" % local_path)
    if _is_frozen_aux_path(git_path):
        return {
            "origin": "frozen_aux_disk",
            "repo": repo,
            "commit": resolved_commit,
            "git_path": git_path,
            "local_path": os.path.abspath(local_path),
            "sha256_before": _sha256_file(local_path),
            "sha256_after": None,
        }
    oid, blob_sha = _git_blob_info(repo, resolved_commit, git_path, cache=blob_cache)
    return {
        "origin": "git",
        "repo": repo,
        "commit": resolved_commit,
        "git_path": git_path,
        "git_blob_oid": oid,
        "git_blob_sha256": blob_sha,
        "local_path": os.path.abspath(local_path),
        "sha256_before": _sha256_file(local_path),
        "sha256_after": None,
    }


def _finalize_file_after(entry):
    lp = entry["local_path"]
    if not os.path.isfile(lp):
        raise FileNotFoundError("file disappeared during compile: %s" % lp)
    entry["sha256_after"] = _sha256_file(lp)
    return entry


def _run_transformation(spec, default_repo, default_resolved_commit, blob_cache=None, commit_cache=None):
    """Execute one transformation spec and return its recorded provenance entry."""
    cmd = spec.get("command")
    if not isinstance(cmd, list) or not cmd:
        raise ValueError("transformation spec must contain non-empty 'command' list")
    script_spec = spec.get("script")
    if not isinstance(script_spec, dict) or not script_spec.get("local_path"):
        raise ValueError("transformation spec must contain 'script' with 'local_path'")

    s_repo = script_spec.get("repo", default_repo)
    s_commit = _git_resolve_commit(s_repo, script_spec["commit"], cache=commit_cache) if script_spec.get("commit") else default_resolved_commit
    resolved_inputs = []
    for inp in spec.get("inputs", []):
        i_repo = inp.get("repo", default_repo)
        i_commit = _git_resolve_commit(i_repo, inp["commit"], cache=commit_cache) if inp.get("commit") else default_resolved_commit
        resolved_inputs.append((inp, i_repo, i_commit))

    # Batch-prefetch git blobs for script and inputs when all local files exist.
    git_items = []
    if script_spec.get("git_path") and s_repo and s_commit:
        git_items.append((s_repo, s_commit, script_spec["git_path"], script_spec["local_path"]))
    for inp, i_repo, i_commit in resolved_inputs:
        if inp.get("git_path") and i_repo and i_commit:
            git_items.append((i_repo, i_commit, inp["git_path"], inp["local_path"]))
    if git_items and all(os.path.isfile(lp) for _, _, _, lp in git_items):
        by_repo_commit = {}
        for r_path, r_commit, gp, _ in git_items:
            by_repo_commit.setdefault((r_path, r_commit), []).append(gp)
        for (r_path, r_commit), gps in by_repo_commit.items():
            _git_blob_info_batch(r_path, r_commit, gps, cache=blob_cache)

    if script_spec.get("git_path") and s_repo and s_commit:
        script_rec = _record_git_file_before(s_repo, s_commit, script_spec["git_path"], script_spec["local_path"], blob_cache=blob_cache)
    else:
        lp = os.path.abspath(script_spec["local_path"])
        script_rec = {
            "origin": "local",
            "local_path": lp,
            "sha256_before": _sha256_file(lp),
            "sha256_after": None,
        }

    inputs_rec = []
    for inp, i_repo, i_commit in resolved_inputs:
        if inp.get("git_path") and i_repo and i_commit:
            inputs_rec.append(_record_git_file_before(i_repo, i_commit, inp["git_path"], inp["local_path"], blob_cache=blob_cache))
        else:
            lp = os.path.abspath(inp["local_path"])
            inputs_rec.append({
                "origin": "local",
                "local_path": lp,
                "sha256_before": _sha256_file(lp),
                "sha256_after": None,
            })

    started = _utc_now()
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    finished = _utc_now()

    _finalize_file_after(script_rec)
    for inp_rec in inputs_rec:
        _finalize_file_after(inp_rec)

    outputs_rec = []
    for out_path in spec.get("outputs", []):
        ap = os.path.abspath(out_path)
        outputs_rec.append({
            "local_path": ap,
            "sha256_after": _sha256_file(ap) if os.path.isfile(ap) else None,
            "size_bytes": os.path.getsize(ap) if os.path.isfile(ap) else None,
        })

    return {
        "name": spec.get("name", os.path.basename(script_rec["local_path"])),
        "command": list(cmd),
        "started_utc": started,
        "finished_utc": finished,
        "returncode": proc.returncode,
        "script": script_rec,
        "inputs": inputs_rec,
        "outputs": outputs_rec,
    }


def compile_with_receipt(
    *,
    object_path,
    receipt_path,
    command,
    source_repo=None,
    source_commit=None,
    sources=None,
    generated_sources=None,
    headers=None,
    depfile=None,
    depfile_repo_root=None,
    transform_specs=None,
    toolchain_version=None,
    object_name=None,
):
    """Run optional transformations + compile command and emit compile receipt."""
    if not command:
        raise ValueError("compile command cannot be empty")
    commit_cache = {}
    blob_cache = {}
    tree_cache = {}
    resolved_commit = _git_resolve_commit(source_repo, source_commit, cache=commit_cache) if (source_repo and source_commit) else None

    transformations = []
    for spec in (transform_specs or []):
        t_rec = _run_transformation(spec, source_repo, resolved_commit, blob_cache=blob_cache, commit_cache=commit_cache)
        transformations.append(t_rec)
        if t_rec["returncode"] != 0:
            raise RuntimeError("transformation %s failed with exit code %d" % (t_rec["name"], t_rec["returncode"]))

    if source_repo and resolved_commit:
        pre_git_items = [(gp, lp) for gp, lp in (list(sources or []) + list(headers or [])) if not _is_frozen_aux_path(gp)]
        if pre_git_items and all(os.path.isfile(lp) for _, lp in pre_git_items):
            _git_blob_info_batch(source_repo, resolved_commit, [gp for gp, _ in pre_git_items], cache=blob_cache, tree_cache=tree_cache)

    source_entries = []
    for gp, lp in (sources or []):
        if not source_repo or not resolved_commit:
            raise ValueError("--source-repo and --source-commit are required for git sources")
        source_entries.append(_record_git_file_before(source_repo, resolved_commit, gp, lp, blob_cache=blob_cache))

    for lp in (generated_sources or []):
        ap = os.path.abspath(lp)
        if not os.path.isfile(ap):
            raise FileNotFoundError("generated source not found before compile: %s" % ap)
        source_entries.append({
            "origin": "generated",
            "local_path": ap,
            "sha256_before": _sha256_file(ap),
            "sha256_after": None,
        })

    header_entries = []
    known_header_paths = set()
    for gp, lp in (headers or []):
        if not source_repo or not resolved_commit:
            raise ValueError("--source-repo and --source-commit are required for git headers")
        rec = _record_git_file_before(source_repo, resolved_commit, gp, lp, blob_cache=blob_cache)
        header_entries.append(rec)
        known_header_paths.add(os.path.normcase(os.path.abspath(lp)))

    toolchain = _probe_toolchain(command[0], version_override=toolchain_version)
    t0 = time.monotonic()
    started_utc = _utc_now()
    proc = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    finished_utc = _utc_now()
    duration_s = round(time.monotonic() - t0, 6)

    for rec in source_entries:
        _finalize_file_after(rec)
    for rec in header_entries:
        _finalize_file_after(rec)

    depfile_record = None
    if depfile and os.path.isfile(depfile):
        discovered = parse_depfile(depfile)
        dep_headers = []
        pending_git_headers = []
        src_abs_set = {os.path.normcase(os.path.abspath(s["local_path"])) for s in source_entries}
        repo_root_abs = os.path.abspath(depfile_repo_root or source_repo) if (depfile_repo_root or source_repo) else None
        repo_root_prefix = (os.path.normcase(repo_root_abs) + os.sep) if repo_root_abs else None
        for raw_p in discovered:
            ap = os.path.abspath(raw_p)
            ap_norm = os.path.normcase(ap)
            if ap_norm in src_abs_set:
                continue
            if not os.path.isfile(ap):
                continue
            dep_headers.append(ap)
            if repo_root_prefix and ap_norm.startswith(repo_root_prefix):
                if ap_norm not in known_header_paths and source_repo and resolved_commit:
                    rel_gp = os.path.relpath(ap, repo_root_abs).replace("\\", "/")
                    pending_git_headers.append((ap, rel_gp))
                    known_header_paths.add(ap_norm)
        git_only_headers = [(ap, rel_gp) for ap, rel_gp in pending_git_headers if not _is_frozen_aux_path(rel_gp)]
        if git_only_headers:
            _git_blob_info_batch(
                source_repo,
                resolved_commit,
                [rel_gp for _, rel_gp in git_only_headers],
                cache=blob_cache,
                tree_cache=tree_cache,
            )
        for ap, rel_gp in pending_git_headers:
            h_sha = _sha256_file(ap)
            if _is_frozen_aux_path(rel_gp):
                header_entries.append({
                    "origin": "frozen_aux_disk",
                    "repo": source_repo,
                    "commit": resolved_commit,
                    "git_path": rel_gp,
                    "local_path": ap,
                    "sha256_before": h_sha,
                    "sha256_after": h_sha,
                })
                continue
            oid, blob_sha = blob_cache[(source_repo, resolved_commit, rel_gp)]
            header_entries.append({
                "origin": "git",
                "repo": source_repo,
                "commit": resolved_commit,
                "git_path": rel_gp,
                "git_blob_oid": oid,
                "git_blob_sha256": blob_sha,
                "local_path": ap,
                "sha256_before": h_sha,
                "sha256_after": h_sha,
            })
        depfile_record = {
            "path": os.path.abspath(depfile),
            "sha256": _sha256_file(depfile),
            "headers_discovered": dep_headers,
        }

    obj_abs = os.path.abspath(object_path)
    obj_exists = os.path.isfile(obj_abs)
    receipt = {
        "schema_version": SCHEMA_VERSION,
        "producer_kind": PRODUCER_KIND,
        "producer_tool": PRODUCER_TOOL,
        "started_utc": started_utc,
        "finished_utc": finished_utc,
        "duration_s": duration_s,
        "cwd": os.getcwd(),
        "toolchain": toolchain,
        "command": list(command),
        "compile_returncode": proc.returncode,
        "sources": source_entries,
        "headers": header_entries,
        "depfile": depfile_record,
        "transformations": transformations,
        "object": {
            "name": object_name or os.path.basename(obj_abs),
            "path": obj_abs,
            "sha256": _sha256_file(obj_abs) if obj_exists else None,
            "size_bytes": os.path.getsize(obj_abs) if obj_exists else None,
        },
    }
    receipt["receipt_digest_sha256"] = compute_receipt_digest(receipt)

    os.makedirs(os.path.dirname(os.path.abspath(receipt_path)), exist_ok=True)
    with open(receipt_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(receipt, f, indent=2, ensure_ascii=True)
        f.write("\n")

    return receipt, proc.returncode, proc.stdout, proc.stderr


def main(argv=None):
    ap = argparse.ArgumentParser(description="Compile an object file and emit a verifiable provenance receipt (T1658).")
    ap.add_argument("--object", required=True, help="output .o path")
    ap.add_argument("--object-name", help="logical object name (default: basename of --object)")
    ap.add_argument("--output-receipt", required=True, help="path to write the generated receipt JSON")
    ap.add_argument("--source-repo", help="Git repository path")
    ap.add_argument("--source-commit", help="Git commit/ref for sources and headers")
    ap.add_argument("--source", action="append", default=[], help="repeatable GIT_PATH=LOCAL_PATH compiled source")
    ap.add_argument("--generated-source", action="append", default=[], help="repeatable LOCAL_PATH produced by a transformation")
    ap.add_argument("--header", action="append", default=[], help="repeatable GIT_PATH=LOCAL_PATH header")
    ap.add_argument("--depfile", help="optional .d depfile produced by compiler")
    ap.add_argument("--depfile-repo-root", help="repository root used to map depfile headers to git_path")
    ap.add_argument("--transform-spec", action="append", default=[], help="JSON file describing a transformation step to run before compile")
    ap.add_argument("--toolchain-version", help="optional override for compiler version string")
    ap.add_argument("command", nargs=argparse.REMAINDER, help="compile command after '--'")
    args = ap.parse_args(argv)

    cmd = list(args.command)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        ap.error("provide the compile command after '--'")

    transform_specs = []
    for ts_path in args.transform_spec:
        with open(ts_path, "r", encoding="utf-8-sig") as f:
            transform_specs.append(json.load(f))

    _, rc, stdout, stderr = compile_with_receipt(
        object_path=args.object,
        object_name=args.object_name,
        receipt_path=args.output_receipt,
        command=cmd,
        source_repo=args.source_repo,
        source_commit=args.source_commit,
        sources=[_parse_map_spec(s) for s in args.source],
        generated_sources=args.generated_source,
        headers=[_parse_map_spec(h) for h in args.header],
        depfile=args.depfile,
        depfile_repo_root=args.depfile_repo_root,
        transform_specs=transform_specs,
        toolchain_version=args.toolchain_version,
    )
    if stdout:
        sys.stdout.write(stdout)
    if stderr:
        sys.stderr.write(stderr)
    return rc


if __name__ == "__main__":
    sys.exit(main())
