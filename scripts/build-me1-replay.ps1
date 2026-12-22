param(
    [string]$Clang = 'C:\Program Files\LLVM\bin\clang++.exe',
    [string]$GcnRoot = '',
    [string]$GcnLib = '',
    [string]$VulkanSdk = 'C:\VulkanSDK\1.4.363.0'
)

# Native glslang/clang diagnostics are emitted on stderr even for successful
# builds. Keep explicit path/exit-code checks below as the failure gate.
$ErrorActionPreference = 'Continue'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$src = Join-Path $root 'renderer\replay\me1_replay.cpp'
$quadVert = Join-Path $root 'renderer\replay\me1_quad.vert'
$outDir = Join-Path $root 'out\me1-replay'
$exe = Join-Path $outDir 'me1_replay.exe'
$quadSpv = Join-Path $outDir 'me1_quad.vert.spv'
# Default to the vendored shadPS4 GCN recompiler source and its fixed library
# (the fix adds SpvCapabilityGroupNonUniformVote, required by the CS shaders).
# Override with -GcnRoot / -GcnLib for an external build.
if ($GcnRoot -eq '') { $GcnRoot = Join-Path $root 'third_party\shadps4_shader' }
$gcnInclude = Join-Path $GcnRoot 'include'
if ($GcnLib -eq '') { $GcnLib = Join-Path $root 'out\shadps4_shader-build\gcn_recompiler.lib' }
$gcnLibrary = $GcnLib
$vulkanInclude = Join-Path $VulkanSdk 'Include'
$vulkanLibrary = Join-Path $VulkanSdk 'Lib\vulkan-1.lib'
$windowsKitLib = 'C:\Program Files (x86)\Windows Kits\10\Lib\10.0.26100.0\um\x64'
$user32Library = Join-Path $windowsKitLib 'User32.Lib'
$gdi32Library = Join-Path $windowsKitLib 'Gdi32.Lib'

foreach ($path in @($Clang, $gcnInclude, $gcnLibrary, $vulkanInclude, $vulkanLibrary,
                    $user32Library, $gdi32Library)) {
    if (-not (Test-Path $path)) { throw "No se encuentra: $path" }
}
if (-not (Test-Path $quadVert)) { throw "No se encuentra: $quadVert" }
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
& (Join-Path $VulkanSdk 'Bin\glslangValidator.exe') -V $quadVert -o $quadSpv 2>&1 | Out-Host
if ($LASTEXITCODE -ne 0) { throw "compilación del VS host fallida ($LASTEXITCODE)" }
# shadPS4 GNM->Vulkan format tables (renderer/replay/shadps4/, copied from shadPS4, GPL-2.0-or-later) + their bridge.
$shadDir = Join-Path $root 'renderer/replay/shadps4'
$objDir = Join-Path $outDir 'obj'
New-Item -ItemType Directory -Force -Path $objDir | Out-Null
$shadObjs = @()
foreach ($unit in @(@('renderer/replay/shadps4_formats.cpp', 'shadps4_formats.obj'),
                    @('renderer/replay/shadps4/video_core/renderer_vulkan/liverpool_to_vk.cpp', 'liverpool_to_vk.obj'),
                    @('renderer/replay/shadps4/common/number_utils.cpp', 'number_utils.obj'),
                    @('renderer/replay/shadps4_tiling.cpp', 'shadps4_tiling.obj'),
                    @('renderer/replay/shadps4_rt.cpp', 'shadps4_rt.obj'),
                    @('renderer/replay/shadps4/video_core/amdgpu/tiling.cpp', 'amdgpu_tiling.obj'))) {
    $obj = Join-Path $objDir $unit[1]
    & $Clang -std=c++23 -c -O2 -fms-runtime-lib=dll -D_CRT_SECURE_NO_WARNINGS -DFMT_USE_NONTYPE_TEMPLATE_ARGS=0 -w `
        -I $shadDir -I (Join-Path $shadDir 'common') -I (Join-Path $GcnRoot 'src') -I (Join-Path $GcnRoot 'externals/magic_enum/include') `
        -I (Join-Path $GcnRoot 'externals/fmt/include') -I $vulkanInclude (Join-Path $root $unit[0]) -o $obj 2>&1 | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "compilacion de $($unit[0]) fallida ($LASTEXITCODE)" }
    $shadObjs += $obj
}
& $Clang -std=c++17 -O2 -Wall -Wextra -Wpedantic -fms-runtime-lib=dll -D_CRT_SECURE_NO_WARNINGS `
    -I $gcnInclude -I $vulkanInclude -I (Join-Path $root 'renderer/replay') $src $shadObjs $gcnLibrary $vulkanLibrary $user32Library $gdi32Library -o $exe 2>&1 | Out-Host
if ($LASTEXITCODE -ne 0) { throw "build de me1_replay fallido ($LASTEXITCODE)" }

Write-Host "listo: $exe"
