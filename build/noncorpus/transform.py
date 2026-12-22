"""Explicit source transformations retained from Makefile.runtime-lift."""
import sys
import shlex
import subprocess
from pathlib import Path

kind, source, output = sys.argv[1:]
text = Path(source).read_text(encoding='utf-8-sig')
if kind == 'gnm':
    root = Path(source).parents[3]
    recipe = (root/'runtime/switch/Makefile.runtime-lift').read_text()
    lines = recipe[recipe.index('sw_gnm_driver.c:'):].splitlines()[1:3]
    for line in lines:
        command = line.strip().removeprefix('@')
        for key, value in {'$(ROOT)': str(root), '$(TOPDIR)': str(root/'runtime/switch'), '$<': source, '$@': output}.items():
            command = command.replace(key, shlex.quote(value))
        subprocess.run(['sh', '-c', command], check=True)
    raise SystemExit(0)
elif kind == 'dispatch':
    text = text.replace('    bl   me1_diag_block', '    bl   lift_diag_block\n    ldr  x0, [sp, #16]')
elif kind == 'guest_pointer':
    text = text.replace('extern uint8_t guest[];', 'extern uint8_t *guest;')
else:
    assert kind == 'normalize', kind
Path(output).write_text(text)
