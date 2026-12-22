param(
    [string]$Clang = 'C:\Program Files\LLVM\bin\clang.exe',
    [string]$GcnRoot = 'C:\src\PS4Recomp\3rdparty\gcn-recompiler'
)

$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$include = Join-Path $GcnRoot 'include'
$library = Join-Path $GcnRoot 'build-me1\gcn_recompiler.lib'
$source = Join-Path $root 'tools\framecap_gcn_probe.c'
$exe = Join-Path $root 'out\framecap_gcn_probe.exe'

foreach ($path in @($Clang, $include, $library)) {
    if (-not (Test-Path $path)) { throw "No se encuentra: $path" }
}

New-Item -ItemType Directory -Force -Path (Split-Path $exe) | Out-Null
& $Clang -O2 -D_CRT_SECURE_NO_WARNINGS -I $include $source $library -o $exe
if ($LASTEXITCODE -ne 0) { throw "build de framecap_gcn_probe fallido ($LASTEXITCODE)" }

Write-Host "listo: $exe"
