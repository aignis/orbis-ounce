# Build shadPS4 core on Windows (E1 reference build).
# - installs LLVM if clang-cl is missing
# - inits submodules, configures with Ninja + clang-cl, builds
# - writes everything to C:\src\build-shadps4.log
$ErrorActionPreference = 'Continue'
$src = 'C:\src\shadPS4'
$build = Join-Path $src 'build'
$log = 'C:\src\build-shadps4.log'

function Log([string]$m) {
    $line = "[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -Path $log -Value $line
}

Set-Content -Path $log -Value "shadPS4 build started $(Get-Date -Format s)"

$clang = 'C:\Program Files\LLVM\bin\clang-cl.exe'
if (-not (Test-Path $clang)) {
    Log 'clang-cl not found, installing LLVM via winget'
    winget install --id LLVM.LLVM -e --accept-source-agreements --accept-package-agreements --silent --disable-interactivity
    Log "winget LLVM exit=$LASTEXITCODE"
}
if (-not (Test-Path $clang)) { Log 'ERROR: clang-cl still missing'; exit 2 }

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { Log "ERROR: vcvars64.bat not found at $vcvars"; exit 3 }

$vk = 'C:\VulkanSDK\1.4.363.0'
if (-not (Test-Path "$vk\Include\vulkan\vulkan.h")) {
    $vk = (Get-ChildItem 'C:\VulkanSDK' -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
}
Log "VULKAN_SDK=$vk"

Log 'git submodule update --init --recursive'
git -C $src submodule update --init --recursive 2>&1 | ForEach-Object { Log $_ }
Log "submodules exit=$LASTEXITCODE"

if (-not (Test-Path $build)) { New-Item -ItemType Directory -Path $build | Out-Null }

$configure = @(
    'cmake', '-S', "`"$src`"", '-B', "`"$build`"", '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_C_COMPILER=`"$clang`"",
    "-DCMAKE_CXX_COMPILER=`"$clang`"",
    '-DENABLE_DISCORD_RPC=OFF',
    '-DENABLE_UPDATER=OFF'
) -join ' '

$cmdline = "call `"$vcvars`" >nul 2>&1 && set VULKAN_SDK=$vk&& $configure && cmake --build `"$build`" --parallel"
Log "configure+build: $cmdline"
$out = cmd /c $cmdline 2>&1
$out | ForEach-Object { Log $_ }
$code = $LASTEXITCODE
Log "build exit=$code"

$exe = Get-ChildItem -Path $build -Recurse -Filter 'shadPS4.exe' -ErrorAction SilentlyContinue |
    Select-Object -First 1
if ($exe) { Log "OK: $($exe.FullName) ($([math]::Round($exe.Length / 1MB, 1)) MB)" }
else { Log 'WARN: shadPS4.exe not found after build' }
exit $code
