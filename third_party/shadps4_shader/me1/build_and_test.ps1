# Build the vendored shadPS4 shader recompiler as a standalone static library and check
# that it translates real ME1 shaders to valid SPIR-V.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File third_party/shadps4_shader/me1/build_and_test.ps1
#       [-Capture out\gnm\frame.me1cap] [-SkipTest]
#
# 1. cmake + ninja (clang/clang++) -> out\shadps4_shader-build\gcn_recompiler.lib
#    (library only: -DGCN_BUILD_MSL=OFF -DGCN_BUILD_TOOLS=OFF)
# 2. links tools\framecap_gcn_probe.c (the existing capture adapter, unchanged) against it
# 3. runs the probe on a ME1FRAME capture: it rebuilds the register state of the captured
#    draws and compiles their VS/PS from the captured guest memory
# 4. validates every produced module with spirv-val (Vulkan SDK) for vulkan1.3
# Exit code 0 only if the build succeeds and every module validates.
param(
    [string]$Capture = 'out\gnm\frame.me1cap',
    [switch]$SkipTest
)

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$lib = Resolve-Path (Join-Path $here '..')
$root = Resolve-Path (Join-Path $here '..\..\..')
$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$cxx = 'C:\Program Files\LLVM\bin\clang++.exe'
$build = Join-Path $root 'out\shadps4_shader-build'

Write-Host '[1] build gcn_recompiler (shadPS4 shader recompiler, SPIR-V only)'
& cmake -S $lib -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DGCN_BUILD_MSL=OFF -DGCN_BUILD_TOOLS=OFF `
    '-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe' `
    '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe' `
    '-DCMAKE_RC_COMPILER=C:/Program Files/LLVM/bin/llvm-rc.exe' `
    '-DCMAKE_MT=C:/Program Files/LLVM/bin/llvm-mt.exe' | Out-Host
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed ($LASTEXITCODE)" }
& cmake --build $build | Out-Host
if ($LASTEXITCODE -ne 0) { throw "library build failed ($LASTEXITCODE)" }
$libFile = Join-Path $build 'gcn_recompiler.lib'
if (-not (Test-Path $libFile)) { throw "missing $libFile" }
Write-Host "    -> $libFile"
if ($SkipTest) { exit 0 }

Write-Host '[2] link the capture probe'
$probe = Join-Path $build 'framecap_gcn_probe.exe'
& $clang -O2 -D_CRT_SECURE_NO_WARNINGS -I (Join-Path $lib 'include') `
    (Join-Path $root 'tools\framecap_gcn_probe.c') $libFile -o $probe
if ($LASTEXITCODE -ne 0) { throw "probe link failed ($LASTEXITCODE)" }

Write-Host '[3] translate the captured shaders'
$capPath = if ([System.IO.Path]::IsPathRooted($Capture)) { $Capture } else { Join-Path $root $Capture }
if (-not (Test-Path $capPath)) { throw "capture not found: $capPath (generate one with the gnm full capture)" }
$spvDir = Join-Path $root 'out\gnm\frame20-shaders'    # fixed output dir of the probe
New-Item -ItemType Directory -Force -Path $spvDir | Out-Null
Get-ChildItem $spvDir -Filter 'captured_*.spv' -ErrorAction SilentlyContinue | Remove-Item
Push-Location $root
try { & $probe $capPath | Out-Host; $probeExit = $LASTEXITCODE } finally { Pop-Location }
if ($probeExit -ne 0) { throw "probe failed ($probeExit)" }

Write-Host '[4] spirv-val'
$val = Get-Command spirv-val -ErrorAction SilentlyContinue
if (-not $val) {
    $sdk = Get-ChildItem 'C:\VulkanSDK' -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
    if ($sdk) { $val = Get-Item (Join-Path $sdk.FullName 'Bin\spirv-val.exe') -ErrorAction SilentlyContinue }
}
if (-not $val) { throw 'spirv-val not found (install the Vulkan SDK)' }
$valExe = if ($val -is [System.Management.Automation.CommandInfo]) { $val.Source } else { $val.FullName }
$mods = @(Get-ChildItem $spvDir -Filter 'captured_*.spv')
if ($mods.Count -eq 0) { throw 'the probe produced no SPIR-V modules' }
$fail = 0
foreach ($m in $mods) {
    & $valExe --target-env vulkan1.3 $m.FullName
    if ($LASTEXITCODE -eq 0) { Write-Host "    PASS $($m.Name) ($($m.Length) bytes)" }
    else { Write-Host "    FAIL $($m.Name)"; $fail++ }
}
if ($fail) { Write-Host "shadps4_shader: FAIL ($fail of $($mods.Count) modules invalid)"; exit 1 }
Write-Host "shadps4_shader: PASS ($($mods.Count) real shaders -> valid SPIR-V)"
exit 0
