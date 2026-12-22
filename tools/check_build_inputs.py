"""Verify the frozen inputs and the reviewed recipes before any compilation."""
import argparse
from datetime import datetime, timedelta, timezone
from fnmatch import fnmatchcase
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys
import time
import uuid

TREE = Path(__file__).resolve().parents[1]
DEFAULT = TREE
STRICT_RECIPES = frozenset({'build/noncorpus/corpus.json', 'build/noncorpus/providers.json'})
# Stat cache lives outside NO-BORRAR (which rejects unexpected files) and .relevo
# is git-ignored. Entries are only reused for a recent, exact stat match of a
# file whose previously verified digest equals the pinned MANIFEST.sha256 one.
CACHE_VERSION = 1
CACHE_MAX_AGE_SECONDS = 24 * 60 * 60
CACHE_RELATIVE = Path('.relevo/check_build_inputs_cache.json')


def is_real_dir(info):
    return stat.S_ISDIR(info.st_mode) and getattr(info, 'st_reparse_tag', 0) == 0


def is_reparse_or_link(entry):
    return entry.is_symlink() or (hasattr(entry, 'is_junction') and entry.is_junction())


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def cache_path(repo):
    return repo.resolve() / CACHE_RELATIVE


def load_cache(path):
    try:
        doc = json.loads(path.read_text(encoding='utf8'))
        if doc.get('version') != CACHE_VERSION or not isinstance(doc.get('files'), dict):
            return {}
        return {key: entry for key, entry in doc['files'].items() if isinstance(entry, dict)}
    except (OSError, ValueError, AttributeError):
        return {}


def save_cache(path, files):
    temp = None
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        temp = path.with_name(f'{path.name}.{os.getpid()}.{uuid.uuid4().hex[:8]}.tmp')
        temp.write_text(json.dumps({'version': CACHE_VERSION, 'files': files},
                                   separators=(',', ':'), sort_keys=True), encoding='utf8')
        os.replace(temp, path)
        temp = None
    except OSError:
        pass
    finally:
        if temp is not None:
            try:
                temp.unlink()
            except OSError:
                pass


def verify_archive(files, manifest_hash, recipes, report):
    recipes = recipes.resolve()
    index = json.loads((recipes / 'index.json').read_text(encoding='utf8'))
    checked_dirs = {recipes}

    def require_real_dirs(path, name):
        chain = []
        directory = path.parent
        while directory not in checked_dirs:
            if directory == directory.parent:
                raise ValueError(f'Redirected recipe: {name}')
            chain.append(directory)
            directory = directory.parent
        for entry in reversed(chain):
            try:
                info = entry.lstat()
            except OSError:
                raise ValueError(f'Redirected recipe: {name}') from None
            if not is_real_dir(info):
                raise ValueError(f'Redirected recipe: {name}')
            checked_dirs.add(entry)

    for name, expected in index['sha256'].items():
        parts = Path(name).parts
        if not parts or '..' in parts or '\\' in name or Path(name).is_absolute():
            raise ValueError(f'Redirected recipe: {name}')
        path = recipes / name
        if path == recipes or not path.is_relative_to(recipes):
            raise ValueError(f'Redirected recipe: {name}')
        require_real_dirs(path, name)
        try:
            info = path.lstat()
        except OSError:
            raise ValueError(f'Changed archive recipe: {name}') from None
        if not stat.S_ISREG(info.st_mode):
            raise ValueError(f'Redirected recipe: {name}')
        data = path.read_bytes().replace(b'\r\n', b'\n')
        if not data or hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f'Changed archive recipe: {name}')
    for name in files:
        if name.endswith('.json'):
            continue
        matches = [v for k, v in index['inputs'].items() if fnmatchcase(name, k)]
        if len(matches) != 1 or not matches[0] or not set(matches[0]) <= index['sha256'].keys():
            raise ValueError(f'Missing or ambiguous recipe: {name}')
    status = json.loads(report.read_text(encoding='utf8'))
    stamp = datetime.fromisoformat(status['fecha'])
    if (status['estado'] != 'OK' or status['manifest'] != manifest_hash or
            status['ficheros'] != len(files) or stamp.tzinfo is None or
            not timedelta() <= datetime.now(timezone.utc) - stamp < timedelta(hours=26)):
        raise ValueError(f'Stale or failed backup: {report}')


def verify(repo, allow_unreviewed_recipes=False, full_verify=False, no_cache=False):
    root = repo.resolve()
    pins = json.loads((TREE / 'tools/build_input_pins.json').read_text())
    # Fail closed on new dynamic filesystem reads, including computed paths.
    # An edited recipe must be reviewed before its source digest is updated.
    for name, expected in pins['recipes'].items():
        data = (TREE / name).read_bytes().replace(b'\r\n', b'\n')
        if hashlib.sha256(data).hexdigest() != expected:
            if not allow_unreviewed_recipes or name in STRICT_RECIPES:
                raise ValueError(f'Unreviewed recipe: {name}')
            print(f'WARN unreviewed recipe (allowed for branch build): {name}', file=sys.stderr, flush=True)
    manifest = root / 'MANIFEST.sha256'
    if root.is_symlink() or manifest.is_symlink() or digest(manifest) != pins['manifest']:
        raise ValueError('Untrusted MANIFEST.sha256 or root')
    try:
        if not is_real_dir(root.lstat()):
            raise ValueError('Untrusted MANIFEST.sha256 or root')
    except OSError:
        raise ValueError('Untrusted MANIFEST.sha256 or root') from None
    cache_file = cache_path(repo)
    cache = {} if no_cache else load_cache(cache_file)
    dirty = False
    now = time.time()
    # Verify every unique parent directory under root with lstat instead of
    # resolving each file path (Path.resolve() is very slow on WSL 9P mounts).
    checked_dirs = {root}

    def require_real_dirs(path, name):
        chain = []
        directory = path.parent
        while directory not in checked_dirs:
            if directory == directory.parent:
                raise ValueError(f'Missing, redirected or changed input: {name}')
            chain.append(directory)
            directory = directory.parent
        for entry in reversed(chain):
            try:
                info = entry.lstat()
            except OSError:
                raise ValueError(f'Missing, redirected or changed input: {name}') from None
            if not is_real_dir(info):
                raise ValueError(f'Missing, redirected or changed input: {name}')
            checked_dirs.add(entry)

    files = {}
    for line in manifest.read_text(encoding='utf8').splitlines():
        h, name = line.split('  ', 1)
        parts = Path(name).parts
        p = root / name
        if (not re.fullmatch('[0-9a-f]{64}', h) or name in files or
                not parts or '..' in parts or '\\' in name or Path(name).is_absolute() or
                p == root or not p.is_relative_to(root)):
            raise ValueError(f'Missing, redirected or changed input: {name}')
        require_real_dirs(p, name)
        try:
            info = p.lstat()
        except OSError:
            raise ValueError(f'Missing, redirected or changed input: {name}') from None
        if not stat.S_ISREG(info.st_mode):
            raise ValueError(f'Missing, redirected or changed input: {name}')
        key = str(p)
        entry = None if (full_verify or no_cache) else cache.get(key)
        cached = (isinstance(entry, dict) and entry.get('size') == info.st_size and
                  entry.get('mtime_ns') == info.st_mtime_ns and
                  entry.get('sha256') == h and
                  isinstance(entry.get('verified'), (int, float)) and
                  0 <= now - entry['verified'] < CACHE_MAX_AGE_SECONDS)
        if not cached:
            actual = digest(p)
            if actual != h:
                raise ValueError(f'Missing, redirected or changed input: {name}')
            if not no_cache:
                after = p.lstat()
                if after.st_size == info.st_size and after.st_mtime_ns == info.st_mtime_ns:
                    fresh = {'size': info.st_size, 'mtime_ns': info.st_mtime_ns,
                             'sha256': actual, 'verified': now}
                    if cache.get(key) != fresh:
                        cache[key] = fresh
                        dirty = True
        files[name] = h
    # Drop stale entries for this root so removed/renamed files do not linger.
    if not no_cache:
        prefix = str(root) + os.sep
        seen = {str(root / name) for name in files}
        for key in list(cache):
            if key.startswith(prefix) and key not in seen:
                del cache[key]
                dirty = True
    # Walk with os.scandir (cached dirent metadata) rather than Path.rglob,
    # which is an order of magnitude slower on WSL 9P mounts.
    stack = []
    for directory in ('gate', 'providers', 'reference', 'corpus', 'pgo', 'banco'):
        path = root / directory
        try:
            directory_info = path.lstat()
        except OSError:
            raise ValueError(f'Unexpected file in protected inputs: {path}') from None
        if not is_real_dir(directory_info):
            raise ValueError(f'Unexpected file in protected inputs: {path}')
        stack.append((path, directory))
    while stack:
        current, relative = stack.pop()
        with os.scandir(current) as entries:
            for entry in entries:
                name = f'{relative}/{entry.name}'
                if is_reparse_or_link(entry):
                    raise ValueError(f'Unexpected file in protected inputs: {root / name}')
                if entry.is_dir(follow_symlinks=False):
                    stack.append((Path(entry.path), name))
                elif name not in files:
                    raise ValueError(f'Unexpected file in protected inputs: {root / name}')
    report_env = os.environ.get('O2O_VERIFY_REPORT')
    report = Path(report_env) if report_env else (TREE / 'out/ULTIMA-VERIFICACION.txt')
    verify_archive(files, pins['manifest'], TREE / 'build/recetas', report)
    cfg = TREE / 'build/noncorpus'

    def read(name):
        return json.loads((cfg / name).read_text(encoding='utf8'))

    def require(path, expected=None):
        candidate = Path(path)
        if candidate.is_absolute():
            try:
                name = candidate.resolve().relative_to(root.resolve()).as_posix()
            except ValueError:
                raise ValueError(f'External input: {path}') from None
        else:
            name = candidate.as_posix()
        name = name.removeprefix('NO-BORRAR/')
        if name not in files or (expected and files[name] != expected):
            raise ValueError(f'Unpinned input: {name}')

    objects = read('corpus.json')['objects']
    providers = read('providers.json')['providers']
    link = read('link.json')
    if len(objects) != 466 or {t['corpus'] for t in link['tokens'] if 'corpus' in t} != set(objects):
        raise ValueError('Incomplete frozen corpus or link selection')
    for path, h in objects.items():
        require(path, h)
    for row in providers.values():
        require(row['path'], row['sha256'])
    for token in link['tokens']:
        if 'provider' in token:
            require(token['reference_path'], providers[token['provider']]['sha256'])
    ref = json.loads((root / 'reference/delivery.json').read_text())
    require(ref['nro'], link['reference_sha256'])
    for name in files:
        if name.startswith('pgo/') and name.endswith('/manifest.json'):
            for entry in json.loads((root / name).read_text()).values():
                require((Path(name).parent / entry).as_posix())
    if dirty and not no_cache:
        save_cache(cache_file, cache)
    print(f'PASS protected build inputs: {len(files)} SHA-256, {len(objects)} corpus objects')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--repo', type=Path, default=DEFAULT,
                        help='Project repository containing NO-BORRAR (default: this repository)')
    parser.add_argument('--input-root', type=Path, default=os.environ.get('O2O_INPUT_ROOT'),
                        help='Protected input directory (default: <repo>/NO-BORRAR or O2O_INPUT_ROOT)')
    parser.add_argument('--allow-unreviewed-recipes', action='store_true',
                        help='Warn instead of failing when a non-critical pinned recipe differs (candidate branch builds)')
    parser.add_argument('--full-verify', action='store_true',
                        help='Ignore cached digests, re-hash every protected input from disk, and refresh the cache')
    parser.add_argument('--no-cache', action='store_true',
                        help='Bypass the metadata cache completely (neither read nor write)')
    args = parser.parse_args()
    try:
        input_root = args.input_root or (args.repo / 'NO-BORRAR')
        verify(input_root, allow_unreviewed_recipes=args.allow_unreviewed_recipes,
               full_verify=args.full_verify, no_cache=args.no_cache)
    except (OSError, ValueError, KeyError) as error:
        sys.exit(f'FAIL build inputs: {error}')
