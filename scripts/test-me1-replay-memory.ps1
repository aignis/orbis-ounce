# Host test: the in-memory guest source must give the same frame_hash as the file-backed Capture.
# Needs out/me1-replay/me1_replay.exe (scripts/build-me1-replay.ps1), out/gnm/frame.me1cap and ~3 GB free RAM.
$ErrorActionPreference = 'Continue'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
Set-Location $root
$exe = 'out\me1-replay\me1_replay.exe'
$cap = 'out\gnm\frame.me1cap'
$expected = 'b44e7e0b76cbf4493494ebbc9b7ea5226bfc90217df46c05c0cd7f139f71c86b'
function Get-FrameHash($extra) {
    $out = & $exe --headless @extra $cap 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { return "exit=$LASTEXITCODE" }
    if ($out -match 'frame_hash=([0-9a-f]{64})') { return $Matches[1] }
    return 'no-hash'
}
$file = Get-FrameHash @()
$mem = Get-FrameHash @('--from-memory')
"file   : $file"
"memory : $mem"
if ($file -eq $expected -and $mem -eq $expected) { 'PASS'; exit 0 }
'FAIL'; exit 1
