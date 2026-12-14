param(
  [string]$ProjectRoot = 'D:\Work\Code\BIOS_wuziqi',
  [string]$Edk2 = 'D:\Work\Code\edk2',
  [string]$Target = 'DEBUG'
)
$ErrorActionPreference = 'Stop'
$tools = Join-Path $ProjectRoot 'tools'
$versionHeader = Join-Path $ProjectRoot 'WuziQiPkg\Application\WuziQi\Version.h'
$expected = Join-Path $ProjectRoot 'qemu_disk\expected_version.txt'
# PACKAGES_PATH needs the project root first: WuziQiPkg lives under the project
# root; BaseTools searches WORKSPACE plus each PACKAGES_PATH entry.
# D:\Work\Code kept as second entry (edk2, ShellPkg etc. resolve from there).
# .\edksetup.bat: NoDefaultCurrentDirectoryInExePath=1 on this machine, so
# cmd.exe will not find a bare edksetup.bat without .\
$buildCmdPrefix = "set PACKAGES_PATH=$ProjectRoot;D:\Work\Code&& .\edksetup.bat&& build -p WuziQiPkg/WuziQiPkg.dsc -a X64 -t VS2019 -b $Target"
# Version.h changes every build; the incremental builder can miss it and
# relink nothing, silently shipping the previous version. Nuke the module
# output before each compile so every build recompiles against the fresh header.
$modOut = Join-Path $Edk2 "Build\WuziQiPkg\${Target}_VS2019\X64\WuziQiPkg\Application\WuziQi"
# qemu_disk/ is gitignored and regenerated deterministically here.
$disk = Join-Path $ProjectRoot 'qemu_disk'
if (Test-Path $disk) { Remove-Item $disk -Recurse -Force }
New-Item -ItemType Directory -Force -Path "$disk\EFI\BOOT" | Out-Null
$shellEfi = Join-Path $Edk2 'Build\EmulatorX64\DEBUG_VS2019\X64\Shell.efi'
if (!(Test-Path $shellEfi)) { throw "Shell.efi not found: $shellEfi (build EmulatorPkg first)" }
Copy-Item $shellEfi "$disk\EFI\BOOT\BOOTX64.EFI"
Set-Content -Path (Join-Path $disk 'startup.nsh') -Value "wuziqi.efi`n"
# Fail-closed barrier: wipe the staged efi + expected BEFORE the compile, so a
# failed build leaves no self-consistent stale pair behind - Run-WuziQiQemu.ps1
# then throws "not found; run Build first" instead of booting the previous build.
foreach ($staged in @((Join-Path $disk 'wuziqi.efi'), $expected)) {
  if (Test-Path $staged) { Remove-Item $staged -Force }
}
# Archive the full build output to run_logs/ (gitignored) while the console
# copy still comes from Out-Host inside Build-UefiApp.ps1 - failure output is
# teed before the throw, so the debug loop loses nothing either way.
$runLogs = Join-Path $ProjectRoot 'run_logs'
New-Item -ItemType Directory -Force -Path $runLogs | Out-Null

$efi = Join-Path $Edk2 "Build\WuziQiPkg\${Target}_VS2019\X64\WuziQi.efi"
if (Test-Path $modOut) { Remove-Item $modOut -Recurse -Force }
$buildLog = Join-Path $runLogs ((Get-Date -Format 'yyyyMMdd_HHmmss') + '_build.log')
$buaArgs = @{
  ProjectRoot         = $ProjectRoot
  Edk2Workspace       = $Edk2
  BuildCommand        = $buildCmdPrefix
  OutputHeader        = $versionHeader
  ExpectedVersionFile = $expected
  LogFile             = $buildLog
}
$v = & (Join-Path $tools 'Build-UefiApp.ps1') @buaArgs
if (!(Test-Path $efi)) { throw "built efi not found: $efi" }
Copy-Item $efi (Join-Path $disk 'wuziqi.efi') -Force
# expected_version.txt is already generated in qemu_disk/ by Build-UefiApp.ps1
# FAT32 raw disk image (no vvfat): qemu_disk/ -> qemu_disk.img for QEMU.
python (Join-Path $tools 'mkfatimg.py') create $disk (Join-Path $ProjectRoot 'qemu_disk.img')
if ($LASTEXITCODE -ne 0) { throw "mkfatimg create failed (exit $LASTEXITCODE)" }
Write-Host "BUILT: $($v.VersionString)"
Write-Host "DISK IMG: $ProjectRoot\qemu_disk.img"