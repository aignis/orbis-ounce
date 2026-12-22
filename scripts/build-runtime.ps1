param(
    [switch]$Force,
    [string]$DataDir = '',
    [string]$BuildRoot = '',
    [string]$RuntimeDir = '',
    [switch]$NoPreempt
)

# Build the ARM64 runtime executable end to end, reproducibly.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-runtime.ps1
#   ... -Force        # redo the expensive steps (lift + assemble)
#   ... -DataDir D    # base directory for the blobs the runtime embeds with .incbin
#                     # (data/OrbisTOC.bin, data/oodle/core_blk0.bin,
#                     # out/codex-guest/verified/image.bin, out/pd3-gen/filelist.txt);
#                     # default: the repository root. The .S files name them relative
#                     # to it and the assembler finds them through -I.
#
# Inputs: P-C1 guest image (out/codex-guest/verified), P-C2 import map
# (out/codex-imports/final), the lifted corpus (out/lift) and the bare-metal runtime.
# Output: out/me1_arm64.elf

$ErrorActionPreference = 'Continue'  # native stderr (warnings) must not abort the build

$root = if ($BuildRoot) { (Resolve-Path $BuildRoot).Path } else { (Resolve-Path (Join-Path $PSScriptRoot '..')).Path }
$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$py = if ($env:PYTHON) { $env:PYTHON } else { 'python' }
$recomp = 'C:\src\PS4Recomp\ps4-recomp.exe'
$gen = Join-Path $root 'out\pd3-gen'
$lift = Join-Path $root 'out\lift'
$objDir = Join-Path $root 'out\lift-elf'
$pkg = Join-Path $root 'out\codex-guest\verified'
$imports = Join-Path $root 'out\codex-imports\final'
$runtime = if ($RuntimeDir) { (Resolve-Path $RuntimeDir).Path } else { Join-Path $root 'runtime\bare' }
$elf = Join-Path $root 'out\me1_arm64.elf'
$dataDir = if ($DataDir) { (Resolve-Path $DataDir).Path } else { $root }

Write-Host '[1] verificar entradas'
foreach ($p in @("$pkg\image.bin", "$pkg\manifest.json", "$imports\import_map.c", "$imports\dispatch_functions.c", $recomp)) {
    if (-not (Test-Path $p)) { throw "falta $p" }
}
Write-Host '    imagen P-C1 y mapa P-C2 presentes'

Write-Host '[2] levantar el juego a ARM64 (PS4Recomp)'
if ($Force -or -not (Test-Path "$lift\code_000.s")) {
    New-Item -ItemType Directory -Force -Path $lift | Out-Null
    & $recomp build (Join-Path $root 'out\ME1.canonical.elf') -o $lift -compile=false 2>&1 | Select-Object -Last 3
} else {
    Write-Host '    ya existe out/lift'
}

Write-Host '[3] convertir Mach-O -> ELF y ensamblar los chunks'
if ($Force -or -not (Test-Path $objDir)) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'assemble-lift.ps1')
} else {
    $n = (Get-ChildItem $objDir -Filter *.o | Measure-Object).Count
    Write-Host "    ya hay $n objetos"
}
# P-D37: route selected lifted functions to native replacements (idempotent), then
# reassemble only the chunks the patch touched.
$patchOut = & $py (Join-Path $root 'tools\patch_hle_fn.py') 2>&1
$patchOut | ForEach-Object { Write-Host "    $_" }
if ($LASTEXITCODE -ne 0) { throw 'patch_hle_fn failed' }
if (($patchOut | Select-Object -Last 1) -ne 'changed 0') {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'assemble-lift.ps1') | Select-Object -Last 2
}
# P-D38: an interrupted assembly left empty chunk objects (368 bytes) that only failed at link
# time as "undefined symbol _fn_...". Refuse to link with truncated chunks.
$tiny = Get-ChildItem $objDir -Filter 'code_*.o' | Where-Object { $_.Length -lt 1024 }
if ($tiny) {
    $tiny | ForEach-Object { Write-Host "    objeto truncado: $($_.Name) ($($_.Length) B)" }
    throw 'chunks truncados: borrarlos y ejecutar scripts/assemble-lift-parallel.sh'
}

Write-Host '[3b] ooz (decodificador Oodle nativo, P-D37)'
$oozObj = Join-Path $root 'out\ooz_aarch64.o'
$oozOpt = if ($env:OOZ_OPT) { $env:OOZ_OPT } else { '-O2' }
$oozArgs = @('--target=aarch64-none-elf', '-ffreestanding', '-nostdlib', '-fno-exceptions', '-fno-rtti',
    '-fno-threadsafe-statics') + $oozOpt.Split(' ') + @( '-fno-strict-aliasing', '-std=c++14',
    '-Wno-everything', '-c', "$runtime\ooz\ooz_glue.cpp", '-o', $oozObj)
$oozLog = & (Join-Path (Split-Path $clang) 'clang++.exe') @oozArgs 2>&1
if ($LASTEXITCODE -ne 0) { $oozLog | Select-Object -First 10; throw 'ooz build failed' }

Write-Host '[4] generar tablas (shims, imports, objetos, dispatch)'
New-Item -ItemType Directory -Force -Path $gen | Out-Null
& $py (Join-Path $root 'tools\gen_shims.py') $lift (Join-Path $root 'out\lift-gen') | Out-Null
& $py (Join-Path $root 'tools\gen_imports.py') "$pkg\manifest.json" (Join-Path $root 'data\aerolib.csv') $gen | Out-Null
& $py (Join-Path $root 'tools\gen_objects.py') "$imports\import_map.json" $gen | Out-Null
& $py (Join-Path $root 'tools\gen_dispatch_table.py') $lift $gen | Out-Null
# index of the game's files for the Fios directory listing (P-D35)
$gameRoot = 'V:\masseffect\UP0006-CUSA19500_00-METR000000000000-A0100-V0100\ME1'
& $py (Join-Path $root 'tools\gen_filelist.py') $gameRoot "$gen\filelist.txt"

Write-Host '[5] enlazar'
$src = @(
    "$runtime\pd3_entry.c", "$runtime\libc_shims.c", "$runtime\libm_shims.c", "$runtime\trampoline.S", "$runtime\bink_yield.S",
    "$runtime\dispatch_guest.S", "$runtime\exceptions.S", "$runtime\toc_blob.S", "$runtime\filelist_blob.S", "$runtime\probe.S", "$runtime\guest_call.S", "$runtime\oodle_hle.S", "$runtime\oodle_hle.c", "$runtime\gnm\gnm_driver.c", "$runtime\heapwatch.c", "$runtime\oodle_selftest.S", $oozObj,"$runtime\threads.S", "$runtime\threads.c", "$runtime\image_blob.S",
    (Join-Path $root 'out\lift-gen\shims_gen.c'),
    "$gen\imports_gen.c", "$gen\objects_gen.c", "$gen\dispatch_gen.c", "$gen\import_names.c", "$gen\import_ids.c",
    "$imports\import_map.c", "$imports\dispatch_functions.c",
    "$runtime\lift_begin.S"   # must stay last: marks the start of the lifted corpus
)
$objs = Get-ChildItem $objDir -Filter *.o | Where-Object { $_.Name -ne 'trampoline_arm64.o' }
# P-D39: Windows caps a process command line at ~32 KiB; 467 chunk objects overflow it
# when the tree lives under a long path (the driver reports "file name or extension too
# long"). Hand the object list to clang through a response file instead. Forward slashes
# are required: the GNU response-file parser treats a backslash as an escape character.
$rsp = Join-Path $root 'out\link-objects.rsp'
Set-Content -Path $rsp -Encoding ASCII -Value ($objs | ForEach-Object { '"' + ($_.FullName -replace '\\', '/') + '"' })
$rspArg = '@' + ($rsp -replace '\\', '/')
$clangArgs = @(
    '--target=aarch64-none-elf', '-nostdlib', '-ffreestanding', '-O2', '-g', '-std=c11',
    '-I', $imports, '-I', $dataDir, '-fuse-ld=lld', '-Wl,-Ttext=0x40000000', '-Wl,-e,_start',
    ('-Wl,-Map=' + (Join-Path $root 'out\me1_arm64.map')), '-o', $elf
) + $src + @($rspArg) + @("$runtime\lift_end.S")
if ($NoPreempt) { $clangArgs += '-DME1_DIAGNOSTIC_NO_PREEMPT=1' }
$t0 = Get-Date
$log = & $clang @clangArgs 2>&1
if ($LASTEXITCODE -ne 0) {
    $log | Select-Object -First 10
    throw 'link failed'
}

$mb = [math]::Round((Get-Item $elf).Length / 1MB, 1)
$secs = ((Get-Date) - $t0).TotalSeconds
Write-Host ''
Write-Host ("listo: {0} MB en {1:N1} s -> out/me1_arm64.elf" -f $mb, $secs)
Write-Host 'ejecutar: powershell -File scripts/run-runtime.ps1 -Seconds 30'
