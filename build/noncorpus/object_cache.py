"""Cache Git objects and compiled .o/.receipt.json artifacts by normalized content/flags."""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
from pathlib import Path


def _sha256_file(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def compute_receipt_digest(receipt):
    body = {k: v for k, v in receipt.items() if k != 'receipt_digest_sha256'}
    raw = json.dumps(body, sort_keys=True, separators=(',', ':'), ensure_ascii=True).encode()
    return hashlib.sha256(raw).hexdigest()


def receipt_build_root(receipt):
    cwd = receipt.get('cwd')
    if cwd:
        return str(cwd)
    obj_path = receipt.get('object', {}).get('path')
    if obj_path:
        p = Path(obj_path)
        if p.parent.name == 'objects':
            return str(p.parent.parent)
    return ''


def normalize_command(cmd, build_root):
    root = str(build_root).rstrip('/')
    if not root:
        return list(map(str, cmd))
    prefix = root + '/'
    out = []
    for tok in cmd:
        s = str(tok)
        if s == root:
            out.append('<BUILD>')
        elif prefix in s:
            out.append(s.replace(prefix, '<BUILD>/'))
        else:
            out.append(s)
    return out


def commands_equivalent(receipt, expected_cmd, current_build_root):
    old_root = receipt_build_root(receipt)
    return normalize_command(receipt.get('command', []), old_root) == normalize_command(expected_cmd, current_build_root)


def resolve_receipt_path(record, current_build_root):
    b = Path(current_build_root)
    origin = record.get('origin')
    if origin == 'git' and record.get('git_path'):
        return b / 'source' / record['git_path']
    if origin == 'generated' and record.get('local_path'):
        return b / 'generated' / Path(record['local_path']).name
    return Path(record['local_path'])


def validate_receipt(
    receipt,
    obj_path,
    expected_cmd,
    build_root,
    commit=None,
    header_shadowed_fn=None,
    digest_fn=None,
    transform_cmds=None,
):
    """Validate a compile receipt against current build_root contents and normalized command."""
    digest = digest_fn or _sha256_file
    b = Path(build_root)
    try:
        if compute_receipt_digest(receipt) != receipt.get('receipt_digest_sha256'):
            return False
        if receipt.get('compile_returncode', 1) != 0:
            return False
        if not commands_equivalent(receipt, expected_cmd, b):
            return False
        if digest(obj_path) != receipt['object']['sha256']:
            return False
        tc = receipt['toolchain']
        if digest(tc['compiler_realpath']) != tc['compiler_sha256']:
            return False

        old_root = receipt_build_root(receipt)
        transformations = receipt.get('transformations', [])
        if transform_cmds is not None and len(transformations) != len(transform_cmds):
            return False

        for idx, t in enumerate(transformations):
            if t.get('returncode', 1) != 0:
                return False
            if transform_cmds is not None:
                if normalize_command(t.get('command', []), old_root) != normalize_command(transform_cmds[idx], b):
                    return False
            t_records = ([t['script']] if t.get('script') else []) + list(t.get('inputs', []))
            for x in t_records:
                if x['sha256_before'] != x['sha256_after']:
                    return False
                if x['origin'] == 'git':
                    if x['git_blob_sha256'] != x['sha256_after']:
                        return False
                    if commit is not None and header_shadowed_fn is not None and x.get('commit') != commit:
                        if header_shadowed_fn(b / 'source', x['git_path']):
                            return False
                    if digest(b / 'source' / x['git_path']) != x['sha256_after']:
                        return False
                else:
                    if digest(resolve_receipt_path(x, b)) != x['sha256_after']:
                        return False

        for x in receipt['sources'] + receipt['headers']:
            if x['sha256_before'] != x['sha256_after']:
                return False
            if x['origin'] == 'git':
                if x['git_blob_sha256'] != x['sha256_after']:
                    return False
                if commit is not None and header_shadowed_fn is not None and x.get('commit') != commit:
                    if header_shadowed_fn(b / 'source', x['git_path']):
                        return False
                if digest(b / 'source' / x['git_path']) != x['sha256_after']:
                    return False
            elif x['origin'] == 'generated':
                local_gen = resolve_receipt_path(x, b)
                if local_gen.exists():
                    if digest(local_gen) != x['sha256_after']:
                        return False
                elif not transformations:
                    return False
            else:
                if digest(resolve_receipt_path(x, b)) != x['sha256_after']:
                    return False
        return True
    except (OSError, KeyError, ValueError, TypeError):
        return False


def default_object_cache_dir(build_root):
    override = os.environ.get('ME1_OBJECT_CACHE_DIR')
    if override == '0' or override == 'none':
        return None
    if override:
        return Path(override)
    return Path(build_root).resolve().parent / '.object-cache'


def cache_bucket(object_key, norm_cmd, source_sha256, compiler_sha256):
    payload = json.dumps(
        [object_key, list(norm_cmd), source_sha256, compiler_sha256],
        separators=(',', ':'),
        ensure_ascii=True,
    ).encode()
    return hashlib.sha256(payload).hexdigest()[:24]


def _link_or_copy(src, dst):
    dst = Path(dst)
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_name(f'.{dst.name}.{os.getpid()}.tmp')
    try:
        try:
            os.link(src, tmp)
        except OSError:
            shutil.copyfile(src, tmp)
        os.replace(tmp, dst)
    except Exception:
        tmp.unlink(missing_ok=True)
        raise


def restore_cached_object(
    cache_dir,
    bucket,
    obj_path,
    receipt_path,
    expected_cmd,
    build_root,
    commit=None,
    header_shadowed_fn=None,
    digest_fn=None,
    transform_cmds=None,
):
    if not cache_dir:
        return None
    bucket_dir = Path(cache_dir) / bucket
    if not bucket_dir.is_dir():
        return None
    for cand_receipt in sorted(bucket_dir.glob('*.receipt.json')):
        cand_obj = cand_receipt.with_name(cand_receipt.name[:-len('.receipt.json')] + '.o')
        if not cand_obj.is_file():
            continue
        try:
            rec = json.loads(cand_receipt.read_text(encoding='utf-8-sig'))
        except (OSError, ValueError):
            continue
        if validate_receipt(
            rec,
            cand_obj,
            expected_cmd,
            build_root,
            commit=commit,
            header_shadowed_fn=header_shadowed_fn,
            digest_fn=digest_fn,
            transform_cmds=transform_cmds,
        ):
            _link_or_copy(cand_obj, obj_path)
            _link_or_copy(cand_receipt, receipt_path)
            return rec
    return None


def store_cached_object(cache_dir, bucket, obj_path, receipt_path, receipt):
    if not cache_dir:
        return False
    digest = receipt.get('receipt_digest_sha256')
    if not digest:
        return False
    bucket_dir = Path(cache_dir) / bucket
    key = digest[:16]
    dst_obj = bucket_dir / f'{key}.o'
    dst_rec = bucket_dir / f'{key}.receipt.json'
    if dst_obj.is_file() and dst_rec.is_file():
        return False
    _link_or_copy(obj_path, dst_obj)
    _link_or_copy(receipt_path, dst_rec)
    return True


def main():
    ap = argparse.ArgumentParser(description='Cache exact current-tree Git objects locally; preserve canonical repo identity.')
    ap.add_argument('--commit', required=True)
    ap.add_argument('--repo', type=Path, default=Path(__file__).resolve().parents[2])
    ap.add_argument('--cache', type=Path, required=True)
    a = ap.parse_args()
    root = a.repo.resolve()
    git = ['git', '--git-dir=' + str(root / '.git')]
    commit = subprocess.check_output(git + ['rev-parse', a.commit], text=True).strip()
    cache = a.cache.resolve()
    cache.mkdir(parents=True, exist_ok=True)
    assert not (cache / 'receipt.json').exists(), 'immutable cache already exists'
    tree = subprocess.check_output(git + ['ls-tree', '-r', '-t', '-z', commit])
    objects = {commit, subprocess.check_output(git + ['rev-parse', commit + '^{tree}'], text=True).strip()}
    for entry in tree.split(b'\0'):
        if not entry:
            continue
        head, name = entry.split(b'\t', 1)
        mode, kind, oid = head.split()
        if kind in (b'blob', b'tree'):
            objects.add(oid.decode())
    environment = dict(os.environ, GIT_OBJECT_DIRECTORY=str(cache))
    pack = cache / 'input.pack'
    with pack.open('wb') as stream:
        subprocess.run(git + ['pack-objects', '--stdout'], input=('\n'.join(sorted(objects)) + '\n').encode(), stdout=stream, check=True)
    with pack.open('rb') as stream:
        index = subprocess.check_output(git + ['index-pack', '--stdin'], stdin=stream, env=environment, text=True).strip()
    assert subprocess.check_output(git + ['ls-tree', '-r', '-t', '-z', commit], env=environment) == tree
    metadata = cache / 'git-metadata'
    metadata.mkdir()
    (metadata / 'HEAD').write_text(commit + '\n')
    (metadata / 'config').write_text('[core]\nrepositoryformatversion = 0\nbare = true\n')
    (metadata / 'refs').mkdir()
    (metadata / 'objects').symlink_to(cache, target_is_directory=True)
    local_environment = dict(environment, GIT_DIR=str(metadata))
    assert subprocess.check_output(['git', '-C', str(root), 'ls-tree', '-r', '-t', '-z', commit], env=local_environment) == tree
    with pack.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    result = dict(
        commit=commit,
        canonical_repository=str(root),
        cached_objects=len(objects),
        pack_sha256=digest,
        pack_bytes=pack.stat().st_size,
        index=index,
        tree_identical=True,
        scope='Exact current commit/tree/blob objects only; not a clone, source fork or substitute repository. Git verifies native object IDs and pack checksum; normal receipt blob SHA256 checks remain active.',
    )
    result['git_metadata'] = str(metadata)
    (cache / 'receipt.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result), flush=True)


if __name__ == '__main__':
    main()
