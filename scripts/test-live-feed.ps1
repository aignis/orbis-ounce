param([switch]$Simulated)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$exe = Join-Path $root 'out\me1-replay\me1_replay.exe'
if (!(Test-Path -LiteralPath $exe)) { throw "Missing executable: $exe" }
$proc = $null
try {
    $proc = Start-Process -FilePath $exe -ArgumentList '--live', 'out/gnm/frame.me1cap' `
        -WorkingDirectory $root -PassThru
    Start-Sleep -Seconds 5
    $proc.Refresh()
    if ($proc.HasExited) { throw "me1_replay exited early: $($proc.ExitCode)" }
    Write-Host 'Live feed smoke test passed: process remained alive for 5 seconds.'
} finally {
    if ($proc) {
        $proc.Refresh()
        if (!$proc.HasExited) {
            Stop-Process -Id $proc.Id -Force
            $proc.WaitForExit()
        }
    }
}
