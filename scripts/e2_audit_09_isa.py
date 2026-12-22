#!/usr/bin/env python3
import json,re,subprocess,sys
from pathlib import Path
elf=Path(sys.argv[1]); out=Path(sys.argv[2]); observations=[]; prohibited=[]; function=''
p=subprocess.Popen(['/usr/bin/llvm-objdump-19','-d',str(elf)],stdout=subprocess.PIPE,text=True)
for line in p.stdout:
 m=re.match(r'^([0-9a-f]+) <([^>]+)>:$',line.strip())
 if m: function=m.group(2)
 l=line.lower()
 if re.search(r'\bmrs\b.*\btpidr_el0\b|\b(?:axflag|xaflag)\b|\b(?:cntvct_el0|gcspr_el0|tpidr2_el0)\b',l): prohibited.append([function,line.strip()])
 if re.search(r'\b(?:smstop|addsvl|cntd)\b|\bstr\s+za\b',l): observations.append([function,line.strip()])
assert p.wait()==0
summary={'elf':str(elf),'prohibited':prohibited,'observed_sme_sve':observations,'note':'Compare guarded libgcc and unwinder cntd instructions against accepted 08; five unwinder cntd have no proven guard.'}
out.write_text(json.dumps(summary,indent=2)+'\n')
print('prohibited',len(prohibited),'observed_sme_sve',len(observations))
if prohibited:sys.exit(1)
