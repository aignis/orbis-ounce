import sys
from pathlib import Path
src=Path(sys.argv[1]); out=Path(sys.argv[2]); text=src.read_text(encoding='utf-8-sig')
marker,target={'code_146.s':('// 0x747dda: MOV RDI, [RIP+0x1f6c277]','core_probe_resolver_asm'),'code_366.s':('// 0x161ecbd: CALL [RAX+0x20]','core_probe_entry_asm')}[src.name]
assert text.count(marker)==1
out.write_text(text.replace(marker,f'stp x30, xzr, [sp, #-16]!\n    bl {target}\n    ldr x30, [sp], #16\n    {marker}'),encoding='utf-8',newline='\n')
