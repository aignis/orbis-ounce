# Build the bare-metal ARM64 runtime + all lifted chunks and run it in QEMU.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-bare-runtime.ps1 [-SkipLink]
param(
    [switch]$SkipLink,
    [int]$Seconds = 12
)
$ErrorActionPreference = 'Stop'

$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$root = Join-Path $PSScriptRoot '..'
$objDir = Join-Path $root 'out\lift-elf'
$genDir = Join-Path $root 'out\lift-gen'
$runtime = Join-Path $root 'runtime\bare'
$elf = Join-Path $root 'out\me1_bare.elf'

$objs = Get-ChildItem $objDir -Filter *.o -ErrorAction SilentlyContinue
if ($objs.Count -lt $MinObjects) {
    throw "faltan objetos ($($objs.Count)); ejecuta antes scripts/assemble-lift.ps1"
}
Write-Host "objetos: $($objs.Count)"

if (-not $SkipLink) {
    $sources = @(
        (Join-Path $runtime 'runtime.c'),
        (Join-Path $runtime 'trampoline.S'),
        (Join-Path $genDir 'shims_gen.c')
    )
    $args = @(
        '--target=aarch64-none-elf', '-nostdlib', '-ffreestanding', '-O2', '-fuse-ld=lld',
        '-Wl,-Ttext=0x40000000', '-Wl,-e,_start',
        '-Wl,--unresolved-symbols=ignore-all',
        '-o', $elf
    ) + $sources + ($objs | ForEach-Object { $_.FullName })
    Write-Host "enlazando $($objs.Count) objetos..."
    $t0 = Get-Date
    & $clang @args 2>&1 | Select-Object -First 12
    if ($LASTEXITCODE -ne 0) { throw "link failed" }
    Write-Host ("enlazado en {0:N1} s: {1} MB" -f ((Get-Date) - $t0).TotalSeconds,
        [math]::Round((Get-Item $elf).Length / 1MB, 1))
}

$outLog = Join-Path $root 'out\me1_bare.out.txt'
Remove-Item $outLog -ErrorAction SilentlyContinue
$p = Start-Process -FilePath $qemu `
    -ArgumentList '-M', 'virt', '-cpu', 'max', '-m', '4096', '-nographic', '-kernel', $elf `
    -RedirectStandardOutput $outLog -RedirectStandardError (Join-Path $root 'out\me1_bare.err.txt') `
    -PassThru -NoNewWindow
Start-Sleep -Seconds $Seconds
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }

Write-Host "`n--- salida ---"
Get-Content $outLog -ErrorAction SilentlyContinue | Select-Object -First 80
"--- stderr ---"
Get-Content (Join-Path $root 'out\me1_bare.err.txt') -ErrorAction SilentlyContinue | Select-Object -First 5
