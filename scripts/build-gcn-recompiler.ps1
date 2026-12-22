# Build the GCN shader recompiler and validate the GCN -> SPIR-V path.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-gcn-recompiler.ps1
#
# What it does:
#   1. configures and builds PS4Recomp's vendored gcn-recompiler (shadPS4's GCN frontend +
#      SPIR-V backend, ported to run without the x86-64 JIT) as a static library,
#   2. builds out/gcn_probe.exe (tools/gcn_probe.c), a C harness that compiles a GCN shader and
#      dumps SPIR-V,
#   3. runs it on the built-in compute shader and validates the module with spirv-val.
#
# This is the GPU shader half of the port: on Switch 2 the target API is Vulkan (OunceVK), so
# SPIR-V is exactly what we need.
param(
    [string]$GcnSrc = 'C:\src\PS4Recomp\3rdparty\gcn-recompiler'
)

$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$clang = 'C:\Program Files\LLVM\bin\clang.exe'
$cxx = 'C:\Program Files\LLVM\bin\clang++.exe'
$build = Join-Path $GcnSrc 'build-me1'
$out = Join-Path $root 'out'
New-Item -ItemType Directory -Force -Path $out | Out-Null

Write-Host '[1] compilar gcn-recompiler (SPIR-V, sin MSL ni tools ObjC++)'
if (-not (Test-Path (Join-Path $build 'gcn_recompiler.lib'))) {
    & cmake -S $GcnSrc -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release `
        -DGCN_BUILD_MSL=OFF -DGCN_BUILD_TOOLS=OFF `
        "-DCMAKE_C_COMPILER=$clang" "-DCMAKE_CXX_COMPILER=$cxx"
    & cmake --build $build
}

Write-Host '[2] compilar la sonda C'
& $clang -O2 -I (Join-Path $GcnSrc 'include') (Join-Path $root 'tools\gcn_probe.c') `
    (Join-Path $build 'gcn_recompiler.lib') -o (Join-Path $out 'gcn_probe.exe')

Write-Host '[3] GCN -> SPIR-V'
Push-Location $out
try {
    & .\gcn_probe.exe
    if ($LASTEXITCODE -ne 0) { throw 'gcn_probe failed' }
} finally {
    Pop-Location
}

Write-Host '[4] validar el SPIR-V'
$val = 'C:\VulkanSDK\1.4.363.0\Bin\spirv-val.exe'
if (Test-Path $val) {
    & $val --target-env vulkan1.3 (Join-Path $out 'out.spv')
    if ($LASTEXITCODE -ne 0) { throw 'spirv-val rejected the module' }
    Write-Host '    spirv-val: PASS' -ForegroundColor Green
} else {
    Write-Host '    spirv-val no encontrado (instala el Vulkan SDK para validar)'
}
exit 0
