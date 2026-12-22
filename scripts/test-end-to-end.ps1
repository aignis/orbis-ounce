param([switch]$Simulated)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$elf = Join-Path $root 'out\me1_arm64.elf'
$replay = Join-Path $root 'out\me1-replay\me1_replay.exe'
$seqPath = if ($Simulated) {
    Join-Path $root ('out\missing-seq-' + [guid]::NewGuid().ToString('N'))
} else { 'C:\Temp\me1_seq' }
$timeoutSeconds = if ($Simulated) { 2 } else { 180 }
$qemuProcess = $null
$replayProcess = $null

function Read-Sequence([string]$path) {
    try {
        $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
                                 [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
        try { return $stream.ReadByte() } finally { $stream.Dispose() }
    } catch [System.IO.IOException] { return -1 }
      catch [System.UnauthorizedAccessException] { return -1 }
}

try {
    # An existing sequence belongs to an earlier run: require a change after launch.
    $initial = Read-Sequence $seqPath
    if (!$Simulated) {
        foreach ($path in @($qemu, $elf, $replay)) {
            if (!(Test-Path -LiteralPath $path)) { throw "Missing executable or runtime: $path" }
        }
        $tag = [guid]::NewGuid().ToString('N')
        $argsQemu = @('-M', 'virt', '-cpu', 'max', '-m', '4096', '-nographic',
                      '-semihosting-config', 'enable=on,target=native', '-kernel', "`"$elf`"")
        $qemuProcess = Start-Process -FilePath $qemu -ArgumentList $argsQemu -WorkingDirectory $root `
            -RedirectStandardOutput (Join-Path $root "out\end-to-end-$tag.log") `
            -RedirectStandardError (Join-Path $root "out\end-to-end-$tag.err") `
            -WindowStyle Hidden -PassThru
    }
    $deadline = [DateTime]::UtcNow.AddSeconds($timeoutSeconds)
    $observedChange = $initial -lt 0
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($qemuProcess) {
            $qemuProcess.Refresh()
            if ($qemuProcess.HasExited) { throw "QEMU exited before frame: $($qemuProcess.ExitCode)" }
        }
        $value = Read-Sequence $seqPath
        if ($value -ge 0 -and $value -ne $initial) { $observedChange = $true }
        if ($observedChange -and $value -ge 3) { $ready = $true; break }
        Start-Sleep -Milliseconds 250
    }
    if (!$ready) { throw "Timed out waiting for a new sequence >= 3: $seqPath" }
    $replayProcess = Start-Process -FilePath $replay -ArgumentList '--live', 'out/gnm/frame.me1cap' `
        -WorkingDirectory $root -RedirectStandardOutput (Join-Path $root 'out\live-replay.log') `
        -RedirectStandardError (Join-Path $root 'out\live-replay.err') -PassThru
    Start-Sleep -Seconds 10
    $qemuProcess.Refresh()
    $replayProcess.Refresh()
    if ($qemuProcess.HasExited -or $replayProcess.HasExited) {
        throw "A process exited: QEMU=$($qemuProcess.HasExited), replay=$($replayProcess.HasExited)"
    }
    Write-Host "End-to-end smoke passed: sequence=$value; both processes alive after 10 seconds."
} catch {
    Write-Error -ErrorAction Continue $_
    exit 1
} finally {
    foreach ($process in @($replayProcess, $qemuProcess)) {
        if ($process) {
            $process.Refresh()
            if (!$process.HasExited) {
                Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
                $process.WaitForExit()
            }
        }
    }
}
