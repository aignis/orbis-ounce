# Host tests for: SubmitAndFlipCommandBuffers through VideoOut, the render-job ring, and the
# in-memory render-job path of the PC replay (frame_hash b44e7e0b76cbf449...).
#   powershell scripts/test-gnm-render.ps1            # Windows-native tests + replay job test
#   powershell scripts/test-gnm-render.ps1 -Qemu      # also the aarch64 builds under qemu-aarch64-static
# Needs: clang (C:\Program Files\LLVM), out/me1-replay/me1_replay.exe (scripts/build-me1-replay.ps1),
# out/gnm/frame.me1cap (+~3 GB free RAM). The -Qemu part waits for the single QEMU slot to be free.
param([switch]$Qemu)
$ErrorActionPreference = 'Continue'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
Set-Location $root
$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$test = Join-Path $root 'runtime\switch\test'
$src = Join-Path $root 'runtime\switch\source'
$out = Join-Path $root 'runtime\host\build-iotest'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$expected = 'b44e7e0b76cbf4493494ebbc9b7ea5226bfc90217df46c05c0cd7f139f71c86b'
$fail = 0
function Step($name, $ok) { if ($ok) { "PASS  $name" } else { "FAIL  $name"; $script:fail++ } }

Push-Location $test
& $clang -O1 -g -Wall -Wextra -Wno-unused-parameter -D_CRT_SECURE_NO_WARNINGS -DLIFT_VIDEOOUT_TEST -include win_compat.h `
    test_gnm_submit_flip.c "$src\lift_videoout.c" -o "$out\test_gnm_submit_flip.exe" 2>&1 | Out-Null
$r = & "$out\test_gnm_submit_flip.exe" 2>&1 | Out-String
Step 'SubmitAndFlipCommandBuffers via VideoOut' ($LASTEXITCODE -eq 0 -and $r -match 'PASS')
& $clang -O1 -g -Wall -Wextra "$src\lift_render_job.c" test_render_job.c -o "$out\test_render_job.exe" 2>&1 | Out-Null
$r = & "$out\test_render_job.exe" 2>&1 | Out-String
Step 'render-job ring (one job per flip)' ($LASTEXITCODE -eq 0 -and $r -match 'PASS')
Pop-Location

$exe = 'out\me1-replay\me1_replay.exe'
$r = & $exe --job-test --expect-hash $expected out\gnm\frame.me1cap 2>&1 | Out-String
($r -split "`n" | Where-Object { $_ -match 'JOB_TEST' }) -join "`n"
Step 'replay render job (in-memory guest + shader cache) frame_hash' ($LASTEXITCODE -eq 0 -and $r -match 'JOB_TEST PASS')

if ($Qemu) {
    $wslRoot = '/mnt/' + $root.Path.Substring(0, 1).ToLower() + $root.Path.Substring(2).Replace('\', '/')
    $r = wsl -e bash "$wslRoot/scripts/test-gnm-render-qemu.sh" 2>&1 | Out-String
    $r
    Step 'aarch64 under qemu-user (videoout regression, submit+flip, render job)' ($r -cnotmatch 'FAIL' -and $r -notmatch 'QEMU_BUSY' -and ([regex]::Matches($r, 'PASS')).Count -ge 3)
}
if ($fail -eq 0) { 'ALL PASS'; exit 0 }
"$fail FAILED"; exit 1
