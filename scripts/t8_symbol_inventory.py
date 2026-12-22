from pathlib import Path
import subprocess,json
root=Path.home()/'e3-t8-videocore-20261123';nm='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm';filt='/opt/devkitpro/devkitA64/bin/aarch64-none-elf-c++filt'
objects=list((root/'objects').glob('*.o'))+list((root/'adapter-build').glob('*.o'))+list((root/'glslang').rglob('*.a'))+list((root/'support').glob('*.o'))
defs=set();uses=set()
for obj in objects:
 r=subprocess.run([nm,'-g','-P',str(obj)],capture_output=True,text=True)
 for line in r.stdout.splitlines():
  tok=line.split()
  if len(tok)<2 or len(tok[1])!=1:continue
  (uses if tok[1]=='U' else defs).add(tok[0])
missing=sorted(uses-defs);demangled=subprocess.run([filt],input='\n'.join(missing),capture_output=True,text=True).stdout.splitlines()
rows=[dict(symbol=s,demangled=d) for s,d in zip(missing,demangled) if any(d.startswith(p) for p in ['Common::','Core::','Libraries::','VideoCore::','Vulkan::','Shader::','Serialization::','Storage::','fmt::','spdlog::'])]
(root/'unresolved-project-symbols.json').write_text(json.dumps(rows,indent=2));print('objects',len(objects),'unresolved project',len(rows));print('\n'.join(r['demangled'] for r in rows)[:10000])
