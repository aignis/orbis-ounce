# Build the headless query tool; no downloads, devices or windows are created here.
param(
    [string]$VulkanSdk = $env:VULKAN_SDK,
    [string]$Clang = 'C:\Program Files\LLVM\bin\clang.exe',
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $VulkanSdk) { throw 'Set VULKAN_SDK or pass -VulkanSdk with the installed SDK directory.' }
$header = Join-Path $VulkanSdk 'Include\vulkan\vulkan.h'
$library = Join-Path $VulkanSdk 'Lib\vulkan-1.lib'
foreach ($required in @($Clang, $header, $library)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "Required file not found: $required" }
}
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root 'out\codex-vulkan\build' }
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $out -Force | Out-Null
$exe = Join-Path $out 'me1_vulkan_probe.exe'
$argsForClang = @('-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-pedantic',
    '-I', (Join-Path $VulkanSdk 'Include'),
    (Join-Path $root 'renderer\probe\vulkan_probe.c'), $library, '-o', $exe)
& $Clang @argsForClang
if ($LASTEXITCODE -ne 0) { throw "Vulkan probe build failed (exit $LASTEXITCODE)" }
Write-Output $exe
