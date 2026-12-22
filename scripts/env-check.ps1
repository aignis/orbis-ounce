# me1-sw2 - environment audit for Windows + Switch 2 toolchain
# Usage: pwsh -File scripts/env-check.ps1
# Read-only: reports what is installed and what each missing piece is needed for.

$ErrorActionPreference = 'SilentlyContinue'

function Probe($name, $cmd, $why) {
    $p = Get-Command $cmd -ErrorAction SilentlyContinue
    [pscustomobject]@{
        Item    = $name
        Command = $cmd
        Present = [bool]$p
        Path    = if ($p) { $p.Source } else { '' }
        Needed  = $why
    }
}

$rows = @(
    (Probe 'Python 3.11+'        'python'  'tools/ (SELF reader, canonical ELF rebuild)'),
    (Probe 'Git'                 'git'     'repos: shadPS4, PS4Recomp, ounce-devkit'),
    (Probe 'Ninja'               'ninja'   'lifter build driver + CMake builds'),
    (Probe 'CMake'               'cmake'   'lifter/renderer builds'),
    (Probe 'Go 1.27+'            'go'      'PS4Recomp lifter (x86-64 -> ARM64)'),
    (Probe 'Docker'              'docker'  'ounce-devkit image (reproducible NRO builds)'),
    (Probe 'MSVC (cl)'           'cl'      'shadPS4 + loader/renderer on Windows (E1)'),
    (Probe '7-Zip'               '7z'      'unpacking release archives'),
    (Probe 'WSL'                 'wsl'     'qemu-aarch64: run lifted ARM64 code off-console')
)

$rows | Format-Table -AutoSize

Write-Host "`nExternal SDKs (not on PATH, checked by location):"
$checks = @{
    'Vulkan SDK'      = @("$env:VULKAN_SDK", 'C:\VulkanSDK')
    'devkitPro'       = @("$env:DEVKITPRO", 'C:\devkitPro')
    'devkitPro msys'  = @('C:\devkitPro\msys2')
}
foreach ($k in $checks.Keys) {
    $found = $false
    foreach ($path in $checks[$k]) {
        if ($path -and (Test-Path $path)) { $found = $true; Write-Host ("  {0,-14} {1}" -f $k, $path) }
    }
    if (-not $found) { Write-Host ("  {0,-14} (missing)" -f $k) }
}

Write-Host "`nDisk:"
Get-PSDrive -PSProvider FileSystem | Where-Object { $_.Free } |
    Select-Object Name, @{n='FreeGB';e={[math]::Round($_.Free/1GB,1)}} | Format-Table -AutoSize

Write-Host "Next: run scripts/setup-windows.ps1 for the install commands (it does not execute them)."
