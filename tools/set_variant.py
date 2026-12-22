"""Edit noncorpus variant flags and validate the resulting build configuration."""
import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--variant', help='Edit an existing variant or control')
    target.add_argument('--new', help='Create a variant inheriting control')
    parser.add_argument('--set', action='append', default=[], metavar='FLAG=ON|OFF')
    parser.add_argument('--dry-run', action='store_true', help='Validate without writing config.json')
    parser.add_argument('--repo', type=Path, help='Source repository used for validation')
    parser.add_argument('--commit', help='Source commit used for validation (default: checkout HEAD)')
    args = parser.parse_args()
    name = args.new if args.new is not None else args.variant
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]*', name):
        parser.error('variant names must use lowercase letters, digits and hyphens')
    if args.variant and not args.set:
        parser.error('--variant requires at least one --set')

    root = Path(__file__).resolve().parents[1]
    build_scripts = root/'build/noncorpus'
    config_path = build_scripts/'config.json'
    original = config_path.read_bytes()
    config = json.loads(original)
    defaults = config['variant']
    variants = config['variants']
    if args.new:
        if name == 'control' or name in variants:
            parser.error(f'variant already exists: {name}')
        variants[name] = {}
    elif name != 'control' and name not in variants:
        parser.error(f'unknown variant: {name}')

    flags = defaults if name == 'control' else variants[name]
    for setting in args.set:
        flag, _, value = setting.partition('=')
        if defaults.get(flag) not in ('ON', 'OFF') or value not in ('ON', 'OFF'):
            parser.error(f'invalid flag setting: {setting!r} (expected a known flag and ON or OFF)')
        flags[flag] = value
    for overrides in variants.values():
        for flag, value in list(overrides.items()):
            if flag in defaults and value == defaults[flag]:
                del overrides[flag]

    updated = (json.dumps(config, indent=2, ensure_ascii=False) + '\n').encode()
    if b'\r\n' in original:
        updated = updated.replace(b'\n', b'\r\n')
    git = ['git', '-C', str(root)]
    try:
        commit = args.commit or subprocess.check_output(
            git + ['rev-parse', 'HEAD'], text=True, stderr=subprocess.PIPE
        ).strip()
        repo = args.repo
        if repo is None:
            git_dir = subprocess.check_output(
                git + ['rev-parse', '--path-format=absolute', '--git-common-dir'],
                text=True, stderr=subprocess.PIPE,
            ).strip()
            repo = Path(git_dir).parent
    except subprocess.CalledProcessError:
        parser.error('cannot resolve checkout in Git; pass --repo and --commit for validation')
    build_root = Path('/tmp/me1-build')
    build_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='set-variant-', dir=build_root) as tmp:
        build = Path(tmp)
        candidate = build/'config.json'
        candidate.write_bytes(updated)
        result = subprocess.run(
            [sys.executable, build_scripts/'configure.py', '--prepare', '--config', candidate,
             '--repo', repo, '--commit', commit, '--build', build,
             '--evidence', build, '--variant', name, '--no-object-cache'],
            stdout=subprocess.DEVNULL,
        )
        if result.returncode:
            raise SystemExit(result.returncode)
        variant = json.loads((build/'configured-inputs.json').read_text())['variant']

    if not args.dry_run and updated != original:
        with tempfile.NamedTemporaryFile(dir=config_path.parent, delete=False) as pending:
            replacement = Path(pending.name)
            pending.write(updated)
        try:
            if config_path.read_bytes() != original:
                parser.error('config.json changed during validation, retry the edit')
            replacement.replace(config_path)
        finally:
            replacement.unlink(missing_ok=True)
    print(json.dumps(variant, indent=2))


if __name__ == '__main__':
    main()
