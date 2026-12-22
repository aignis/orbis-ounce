#!/usr/bin/env python3
"""Fail the diagnostic NRO gate if session routing/emergency objects were omitted."""
from pathlib import Path
import argparse,subprocess,json
p=argparse.ArgumentParser();p.add_argument('--elf',type=Path,required=True);a=p.parse_args()
text=subprocess.check_output(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm','--defined-only',str(a.elf)],text=True)
symbols={line.split()[-1] for line in text.splitlines() if line.split()}
required={'lift_session_reserve','lift_session_directory','lift_session_emergency_fd','lift_session_failure','lift_session_phase','__wrap_open','__wrap_fopen','__wrap__open_r','__wrap_abort'}
missing=sorted(required-symbols)
if missing:raise SystemExit('T149_MISSING_LINKED_ROUTING: '+','.join(missing))
print(json.dumps(dict(status='PASS',elf=str(a.elf),required=sorted(required)),indent=2))
