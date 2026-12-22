"""Validate the frozen corpus and source-role link inventory without linking."""
import hashlib
import json
import os
from pathlib import Path
import argparse

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--input-root', type=Path, default=Path(os.environ.get('O2O_INPUT_ROOT', here.parents[1] / 'NO-BORRAR')))
args = parser.parse_args()
input_root = args.input_root.resolve()
read = lambda name: json.loads((here/name).read_text())
config, link, corpus = (read(name) for name in ('config.json', 'link.json', 'corpus.json'))
assert config['reference_nro_sha256'] == link['reference_sha256'] == corpus['reference_sha256']
names = [row['name'] for row in config['sources']]
assert len(names) == len(set(names)), 'duplicate logical compile unit'
roles = [token['unit'] for token in link['tokens'] if 'unit' in token]
assert len(roles) == len(set(roles))
assert set(roles) <= set(names)
selected = [token['corpus'] for token in link['tokens'] if 'corpus' in token]
assert set(selected) == set(corpus['objects']) and len(selected) == len(set(selected))
for path, digest in corpus['objects'].items():
    candidate = Path(path)
    if not candidate.is_absolute():
        candidate = input_root / candidate
    with candidate.open('rb') as stream:
        assert hashlib.file_digest(stream, 'sha256').hexdigest() == digest, path
assert 'lift_mutex_failure.o' in roles
assert 'lift_async_present_off.o' in roles and 'lift_async_present_on.o' not in roles
options = [t['option'] for t in link['tokens'] if 'option' in t]
assert '-Wl,--wrap=svcArbitrateLock' in options
assert any('--wrap=svcBreak' in t for t in options)
assert not link['complete'], 'provider closure must precede executable link'
closed = {}
if link.get('provider_registry'):
    registry = json.loads((here.parents[1]/link['provider_registry']).read_text())
    for name, row in registry['providers'].items():
        candidate = Path(row['path'])
        if not candidate.is_absolute():
            candidate = input_root / candidate
        with candidate.open('rb') as stream:
            assert hashlib.file_digest(stream, 'sha256').hexdigest() == row['sha256'], name
        closed[name] = row['sha256']
    assert set(registry['pending']) == set(link['unresolved_provider_boundaries'])
print(json.dumps(dict(status='PASS_INVENTORY_ONLY', frozen_corpus=len(selected), source_roles=len(roles), source_built_providers=closed, unresolved_providers=link['unresolved_provider_boundaries'], link_executed=False)))
