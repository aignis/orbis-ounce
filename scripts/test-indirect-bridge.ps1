param(
    [string]$Candidate = '',
    [string]$Observed = '',
    [double]$Seconds = 3,
    [string]$Clang = 'C:\Program Files\LLVM\bin\clang.exe',
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$runnerArgs = @((Join-Path $root 'tests\arm64\indirect\run.py'), '--out',
    (Join-Path $root 'out\codex-indirect'), '--seconds', $Seconds.ToString([Globalization.CultureInfo]::InvariantCulture), '--clang', $Clang, '--qemu', $Qemu)
if ($Observed) { $runnerArgs += @('--observed', [IO.Path]::GetFullPath($Observed)) }
if ($Candidate) { $runnerArgs += @('--candidate', [IO.Path]::GetFullPath($Candidate)) }
& python @runnerArgs
if ($LASTEXITCODE -ne 0) { throw "Indirect bridge regression failed (exit $LASTEXITCODE)" }
