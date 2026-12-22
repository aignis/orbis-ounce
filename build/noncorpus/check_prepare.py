"""Check graph preparation, deterministic reuse and the incomplete-control gate."""
import hashlib, json, os, subprocess, sys
from pathlib import Path
script = Path(__file__).with_name('configure.py')
e = Path(os.environ.get('O2O_PREPARE_EVIDENCE', Path(__file__).resolve().parents[2] / 'out/t3622'))
b = Path(os.environ.get('O2O_PREPARE_BUILD', e / 'build'))
cmd = [sys.executable, str(script), '--build', str(b), '--evidence', str(e), '--prepare']
subprocess.run(cmd, check=True)
graph = b/'build.ninja'; initial = graph.stat().st_mtime_ns
subprocess.run(cmd, check=True)
assert initial == graph.stat().st_mtime_ns, 'no-op configure rewrote graph'
dry = subprocess.run(['ninja', '-C', str(b), '-n', 'compiled'], capture_output=True, text=True)
assert dry.returncode == 0, dry.stderr
gate = subprocess.run(['ninja', '-C', str(b), 'control'], capture_output=True, text=True)
assert gate.returncode != 0 and 'source/link contract incomplete' in gate.stdout
inputs = json.loads((e/'configured-inputs.json').read_text())
assert len(inputs['units']) == 171 and not inputs['historical_objects_selected']
assert not list((b/'objects').glob('*.o')), 'preparation unexpectedly compiled'
result = dict(status='PASS_PREPARATION_ONLY', units=171, graph_sha256=hashlib.sha256(graph.read_bytes()).hexdigest(), graph_timestamp_stable=True, ninja_dry_run=True, incomplete_control_rejected=True, compiled_objects=0, limitations=['No compile/link/ABI/ISA claim; source and link contracts incomplete'])
(e/'prepare-check.json').write_text(json.dumps(result, indent=2)+'\n')
print(json.dumps(result))
