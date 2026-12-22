# ARM64 smoke test: build a bare-metal test and run it under QEMU (no console needed).
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File scripts/arm64-smoke.ps1
$ErrorActionPreference = 'Stop'

$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
if (-not (Test-Path $clang)) { throw "clang not found at $clang (winget install LLVM.LLVM)" }
if (-not (Test-Path $qemu)) { throw "qemu not found at $qemu (winget install SoftwareFreedomConservancy.QEMU)" }

$dir = Join-Path $PSScriptRoot '..\tests\arm64'
$elf = Join-Path $dir 'hello.elf'
$out = Join-Path $dir 'hello.out.txt'

& $clang --target=aarch64-none-elf -nostdlib -ffreestanding -O2 -fuse-ld=lld `
    '-Wl,-Ttext=0x40000000' '-Wl,-e,_start' -o $elf (Join-Path $dir 'hello.c')
if ($LASTEXITCODE -ne 0) { throw "compile failed" }

Remove-Item $out -ErrorAction SilentlyContinue
$p = Start-Process -FilePath $qemu `
    -ArgumentList '-M', 'virt', '-cpu', 'max', '-nographic', '-kernel', $elf `
    -RedirectStandardOutput $out -RedirectStandardError (Join-Path $dir 'hello.err.txt') `
    -PassThru -NoNewWindow
Start-Sleep -Seconds 4
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }

$text = Get-Content $out -Raw
Write-Host $text
if ($text -match 'ME1 ARM64 OK' -and $text -match '0x0000000000000024') {
    Write-Host "ARM64 smoke test: PASS"
    exit 0
}
Write-Host "ARM64 smoke test: FAIL"
exit 1
