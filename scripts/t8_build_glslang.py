from pathlib import Path
import subprocess,os,json
r=Path.home()/'e3-t8b-tlsfix-20261123';r.mkdir(exist_ok=True);u=Path.home()/'e3-t5-f952-20261123/upstream/externals/glslang';b=r/'glslang';b.mkdir(exist_ok=False)
env=os.environ.copy();env.update(DEVKITPRO='/opt/devkitpro',DEVKITA64='/opt/devkitpro/devkitA64',PORTLIBS_SWITCH2='/opt/devkitpro/portlibs/switch2')
cmd=['cmake','-S',str(u),'-B',str(b),'-G','Ninja','-DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/libounce/cmake/Switch2.cmake','-DCMAKE_BUILD_TYPE=Release','-DENABLE_GLSLANG_BINARIES=OFF','-DENABLE_OPT=OFF','-DENABLE_SPVREMAPPER=OFF','-DBUILD_TESTING=OFF','-DENABLE_CTEST=OFF','-DENABLE_HLSL=OFF','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON']
results=[]
for label,command in [('configure',cmd),('build',['cmake','--build',str(b),'-j3'])]:
 with (b/(label+'.log')).open('w') as log:p=subprocess.run(command,env=env,stdout=log,stderr=subprocess.STDOUT)
 results.append(dict(command=command,exit=p.returncode));(b/'results.json').write_text(json.dumps(results,indent=2));print(label,p.returncode,flush=True)
 if p.returncode:raise SystemExit(p.returncode)
 if label=='configure':
  commands=json.loads((b/'compile_commands.json').read_text())
  required=['-mtp=soft','-ftls-model=local-exec','-mcpu=cortex-a78c+crypto','-D__SWITCH__','-D__SWITCH2__']
  for item in commands:
   command=item['command'];assert all(flag in command for flag in required),(item['file'],command)
  (b/'abi-flags-audit.json').write_text(json.dumps(dict(command_count=len(commands),required=required,all_pass=True),indent=2))
