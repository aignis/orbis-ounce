# me1-sw2 - Windows setup (prints the commands, runs nothing destructive)
# Usage: pwsh -File scripts/setup-windows.ps1
#
# Rationale: some of these installers are multi-GB and interact with the user
# (devkitPro pacman, Visual Studio). This script prints copy-paste commands and
# tells you what each one unblocks, instead of silently installing toolchains.

Write-Host @'
=== me1-sw2 :: Windows setup ===

Order matters: E0 (devkit + triangle) and E1 (shadPS4 reference) can run in parallel,
but E1 needs a C++ toolchain first.

--- 1) Base tooling (winget, user scope where possible) ---
'@ -ForegroundColor Cyan

$cmds = @(
    'winget install --id GoLang.Go -e',
    'winget install --id Kitware.CMake -e',
    'winget install --id Ninja-build.Ninja -e',
    'winget install --id Git.Git -e',
    'winget install --id 7zip.7zip -e'
)
$cmds | ForEach-Object { Write-Host "  $_" }

Write-Host @'

--- 2) C++ toolchain for shadPS4 (E1) ---
  winget install --id Microsoft.VisualStudio.2022.BuildTools -e `
      --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
  # then: "Developer PowerShell for VS 2022" so cl.exe is on PATH

--- 3) Vulkan SDK (shadPS4 build + runtime) ---
  https://vulkan.lunarg.com/sdk/home#windows   (installer, sets VULKAN_SDK)

--- 4) devkitPro + ounce-devkit (E0) ---
  # devkitPro pacman: https://devkitpro.org/wiki/devkitPro_pacman
  git clone https://github.com/ouncebrew/ounce-devkit C:\src\ounce-devkit
  cd C:\src\ounce-devkit ; sh install.sh                 # default pinned version
  # or a given version: sh install.sh 20261117
  # verify:
  #   source $DEVKITPRO/switch2vars.sh ; aarch64-none-elf-gcc --version

--- 5) Repos to clone ---
  git clone https://github.com/shadps4-emu/shadPS4            C:\src\shadPS4
  git clone https://github.com/wie-project/PS4Recomp          C:\src\PS4Recomp

--- 6) Optional but recommended: WSL2 + qemu-aarch64 ---
  wsl --install -d Ubuntu
  # inside WSL: sudo apt install qemu-user-static ; aarch64-linux-gnu-gcc

--- 7) Console side ---
  - kaiHEN release (ouncebrew/kaihen) on the SD card, entry point as documented upstream
  - hbmenu reachable (hold R while opening a native game)
  - a test SD card you do not mind wiping (kaiHEN gives fs/NAND access)

--- verify ---
  pwsh -File scripts/env-check.ps1
  python tools/extract_self.py <game>/ME1/LTCG-BioGame.elf out/ME1.canonical.elf
  python tools/ps4elf.py out/ME1.canonical.elf --nids | Select-Object -First 20
'@ -ForegroundColor Gray
