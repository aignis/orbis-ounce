param(
    [string]$Clang = 'C:\Program Files\LLVM\bin\clang.exe',
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
& python (Join-Path $root 'tests\arm64\indirect\run_memory.py') --out (Join-Path $root 'out\codex-memory') --clang $Clang --qemu $Qemu
if ($LASTEXITCODE -ne 0) { throw "Memory attribute probe failed (exit $LASTEXITCODE)" }
