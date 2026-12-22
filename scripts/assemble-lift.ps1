# Assemble every lifted chunk for aarch64-none-elf (ELF syntax) and report failures.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File scripts/assemble-lift.ps1
$ErrorActionPreference = 'Continue'

$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$py = if ($env:PYTHON) { $env:PYTHON } else { 'python' }
$tools = Join-Path $PSScriptRoot '..\tools'
$lift = Join-Path $PSScriptRoot '..\out\lift'
$out = Join-Path $PSScriptRoot '..\out\lift-elf'
New-Item -ItemType Directory -Force -Path $out | Out-Null

$files = Get-ChildItem $lift -Filter *.s | Sort-Object Name
Write-Host "convertir y ensamblar $($files.Count) chunks..."
$ok = 0; $fail = 0; $failed = @()

foreach ($f in $files) {
    $asm = Join-Path $out $f.Name
    if (-not (Test-Path $asm)) {
        & $py (Join-Path $tools 'macho_asm_to_elf.py') $f.FullName $asm | Out-Null
    }
    $obj = Join-Path $out ($f.BaseName + '.o')
    if (Test-Path $obj) { $ok++; continue }
    $clangArgs = @("--target=aarch64-none-elf", "-march=armv8.5-a", "-c", $asm, "-o", $obj)
    $err = & $clang $clangArgs 2>&1
    if ($LASTEXITCODE -eq 0 -and (Test-Path $obj)) { $ok++ } else { $fail++; $failed += $f.BaseName; $err | Select-Object -First 2 | ForEach-Object { Write-Host ("  [{0}] {1}" -f $f.BaseName, $_) } }
}

Write-Host "ensamblados OK: $ok   fallos: $fail"
if ($failed.Count -gt 0) {
    Write-Host "primeros fallos:"
    $failed | Select-Object -First 10 | ForEach-Object { Write-Host "  $_" }
}
Write-Host "objetos en $out"
