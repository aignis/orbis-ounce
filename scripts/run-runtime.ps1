# Run the built runtime in QEMU and show the HLE trace.
#
#   powershell -File scripts/run-runtime.ps1 [-Seconds 20] [-Int] [-Exec] [-Gdb 1234] [-LiveDir D:\me1live] [-Log out\run-a.txt]
#
#   -Int    dump CPU exceptions (ELR/FAR) to out/run-int.log
#   -Exec   sample the executed PCs to out/run-exec.log (large, short runs only)
#   -Gdb    expose a QEMU gdbstub on 127.0.0.1:<port> (tools/send_pad_input.py --port)
#   -LiveDir directory for the live PM4 feed (me1_frame.pm4 + me1_seq), default C:\Temp\.
#           Exported as ME1_LIVE_DIR and forwarded to the guest on the semihosting
#           command line (the bare-metal runtime cannot read the host environment).
#           Give each concurrent QEMU its own directory; no spaces in the path.
#   -Log    QEMU stdout log (default out\run.txt; stderr in out\run-err.txt). Any other
#           value writes stderr next to it as <name>-err.txt. One log per instance.
#
#   Environment: ME1_CONDLOG=1 logs scePthreadCondWait/Timedwait/Signal/Broadcast
#   ([cond] lines: condvar address, thread, wait/signal counters). Unset = off.
param(
    [int]$Seconds = 20,
    [switch]$Int,
    [switch]$Exec,
    [int]$Gdb = 0,
    [string]$LiveDir = 'C:\Temp\',
    [string]$Log = 'out\run.txt'
)

$ErrorActionPreference = 'Continue'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$qemu = 'C:\Program Files\qemu\qemu-system-aarch64.exe'
$elf = Join-Path $root 'out\me1_arm64.elf'
if (-not (Test-Path $elf)) { throw "no existe $elf; ejecuta antes scripts/build-runtime.ps1" }
# A failed build leaves the previous ELF in place; running it silently tests stale code.
$newest = Get-ChildItem (Join-Path $root 'runtime\bare') -File | Sort-Object LastWriteTime | Select-Object -Last 1
if ($newest.LastWriteTime -gt (Get-Item $elf).LastWriteTime) {
    throw "out/me1_arm64.elf es más antiguo que runtime/bare/$($newest.Name): la última build falló o no se ejecutó"
}

$outLog = if ([System.IO.Path]::IsPathRooted($Log)) { $Log } else { Join-Path $root $Log }
$errLog = if ($Log -eq 'out\run.txt') { Join-Path $root 'out\run-err.txt' } `
          else { Join-Path (Split-Path $outLog) ([System.IO.Path]::GetFileNameWithoutExtension($outLog) + '-err.txt') }
Remove-Item $outLog -ErrorAction SilentlyContinue
if ($LiveDir -match '\s') { throw "-LiveDir no puede contener espacios: $LiveDir" }
New-Item -ItemType Directory -Force -Path $LiveDir | Out-Null
$env:ME1_LIVE_DIR = $LiveDir
# QEMU option values escape ',' as ',,'; the guest accepts '/' or '\' separators.
$liveArg = 'ME1_LIVE_DIR=' + ($LiveDir -replace '\\', '/' -replace ',', ',,')
$semi = "enable=on,target=native,arg=me1,arg=$liveArg"
Write-Host "live feed: $LiveDir" -ForegroundColor Cyan
# Debug switches read by the guest from the semihosting command line (off when unset).
if ($env:ME1_CONDLOG -and $env:ME1_CONDLOG -notmatch '[\s,]') {
    $semi += ",arg=ME1_CONDLOG=$($env:ME1_CONDLOG)"
    Write-Host "condvar log: ME1_CONDLOG=$($env:ME1_CONDLOG)" -ForegroundColor Cyan
}
$qargs = @('-M', 'virt', '-cpu', 'max', '-m', '4096', '-nographic', '-semihosting-config', $semi, '-kernel', $elf)
if ($Gdb -gt 0) {
    $qargs += @('-gdb', "tcp:127.0.0.1:$Gdb")
    Write-Host "gdbstub: 127.0.0.1:$Gdb (tools/send_pad_input.py --port $Gdb)" -ForegroundColor Cyan
}
if ($Int) {
    $intLog = Join-Path $root 'out\run-int.log'
    Remove-Item $intLog -ErrorAction SilentlyContinue
    $qargs += @('-d', 'int', '-D', $intLog)
}
if ($Exec) {
    $execLog = Join-Path $root 'out\run-exec.log'
    Remove-Item $execLog -ErrorAction SilentlyContinue
    $qargs += @('-d', 'exec', '-D', $execLog)
}

# Run from the repository root: semihosting paths in the runtime (out/run.txt,
# out/gnm/*) are relative to QEMU's working directory.
$p = Start-Process -FilePath $qemu -ArgumentList $qargs -WorkingDirectory $root `
    -RedirectStandardOutput $outLog -RedirectStandardError $errLog `
    -PassThru -NoNewWindow
if (-not $p.WaitForExit($Seconds * 1000)) { Stop-Process -Id $p.Id -Force }

Write-Host "--- salida ($Seconds s) ---" -ForegroundColor Cyan
Get-Content $outLog -ErrorAction SilentlyContinue
if ($Int) {
    Write-Host "--- excepciones (primeras 6 líneas) ---" -ForegroundColor Cyan
    Get-Content (Join-Path $root 'out\run-int.log') -TotalCount 6 -ErrorAction SilentlyContinue
}
