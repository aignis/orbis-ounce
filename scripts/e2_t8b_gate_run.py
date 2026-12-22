#!/usr/bin/env python3
import importlib.util, os, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('bench',root/'scripts/e2_t7d_bench.py')
bench=importlib.util.module_from_spec(spec);spec.loader.exec_module(bench)
base=Path(sys.argv[1]).resolve(); run=base/(sys.argv[2] if len(sys.argv)>2 else 'mock-run');run.mkdir(exist_ok=False);(run/'build').mkdir()
(run/'build/lift-host').symlink_to(base/'mock-build/lift-host')
(run/'guest_image.bin').symlink_to(base/'guest_image.bin')
bench.run_group(run,'gate',[1],1200,until_ime=True,wait_free=True,tier2=0)
