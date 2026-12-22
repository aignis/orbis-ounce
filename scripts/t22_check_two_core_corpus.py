#!/usr/bin/env python3
"""Reject a two-core Switch link using an unrepaired or changed guest corpus."""
import hashlib,json,shlex,sys
from pathlib import Path
r=Path(__file__).resolve().parents[1]
expected={x['name']:x['sha256'] for x in json.loads((r/'docs/reports/t22-switch-two-core/corpus.json').read_text())['objects']}
paths=[Path(x) for x in shlex.split(Path(sys.argv[1]).read_text())]
assert len(paths)==len(expected)==466 and len({x.name for x in paths})==466,'corpus count/duplicates'
for p in paths:
 assert p.is_absolute(),'use absolute corpus paths'
 assert expected.get(p.name)==hashlib.sha256(p.read_bytes()).hexdigest(),'unverified two-core corpus member: '+str(p)
print('T22_TWO_CORE_CORPUS_PASS 466 exact Switch objects')
