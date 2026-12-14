param(
  [string]$ProjectRoot = 'D:\Work\Code\BIOS_wuziqi',
  # Interactive mode: SDL window + no auto script (manual play/visual check).
  [switch]$Interactive,
  # Empty -> ProjectRoot\firmware\OVMF_CODE.fd (vendored OVMF tracked in repo).
  [string]$OvmfCode = '',
  [int]$QmpPort = 4557,
  # qmp_drive script file (token protocol: see qmp_drive.py header); empty = wait for QEMU natural exit.
  [string]$Script = '',
  [int]$MaxShots = 12,
  # Long-window early exit: when this line appears in serial log, qmp_drive ends `t<N>` wait immediately.
  [string]$StopWhenSerial = '',
  # Controlled negative-case ERROR exemption (passes through to Check-Version -AllowErrors).
  [switch]$AllowErrors,
  [string]$ExpectSerial = '',
  # Additional QEMU arguments (debug/forensics; empty = command line unchanged).
  [string]$QemuExtra = ''
)
$ErrorActionPreference = 'Stop'
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$runLogs = Join-Path $ProjectRoot 'run_logs'
$snapshot = Join-Path $ProjectRoot 'snapshot'
New-Item -ItemType Directory -Force -Path $runLogs, $snapshot | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$serial = Join-Path $runLogs ($stamp + '_serial.log')
$stderrLog = Join-Path $runLogs ($stamp + '_stderr.log')
$stdoutLog = Join-Path $runLogs ($stamp + '_stdout.log')
$diskDir = Join-Path $ProjectRoot 'qemu_disk'
$diskImg = Join-Path $ProjectRoot 'qemu_disk.img'
if ($OvmfCode -eq '') { $OvmfCode = Join-Path $ProjectRoot 'firmware\OVMF_CODE.fd' }
# Fail-closed gate: the staged efi + expected must exist and be self-consistent.
$stagedEfi = Join-Path $diskDir 'wuziqi.efi'
$stagedExpected = Join-Path $diskDir 'expected_version.txt'
if (!(Test-Path $stagedEfi)) { throw "$stagedEfi not found; run tools/Build-WuziQi.ps1 first" }
if (!(Test-Path $stagedExpected)) { throw "$stagedExpected not found; run tools/Build-WuziQi.ps1 first" }
# Fresh temp copy per run: guest writes (OVMF NvVars) land on the copy.
$tempName = "wuziqi_disk_$stamp.img"
$tempImage = Join-Path $env:TEMP $tempName
# (Temp-image cleanup removed: the sandbox blocks Remove-Item on %TEMP%
# with a synthetic "missing path operand" throw, verified 2026-12-13.)
Copy-Item $diskImg $tempImage -Force
# cache=directsync: QEMU for Windows dies randomly mid-run with the default
# cache (gufile evidence). No -machine q35: this OVMF build does not boot on
# q35. No vars pflash: OVMF falls back to the internal UEFI Shell which runs
# startup.nsh from fs0:. -usb -device usb-mouse: boot-protocol USB mouse,
# bound by UsbMouseAbsolutePointerDxe in the vendored firmware/OVMF_CODE.fd
# (PS/2 path is dead because SioBusDxe never enumerates PNP0F13, and
# usb-tablet fails the driver's boot-subclass check - usb-mouse is the only
# working combo, verified).
# -display none only on the headless auto path; -Interactive keeps the SDL
# window visible so a human can play/watch. Note: with -display none the QEMU
# display surface is never updated, so QMP screendump returns all-black PPMs
# (verified 2026-12-13) - a real display backend is required for captures.
$displayArg = if ($Interactive) { "" } else { "-display none" }
$qemuArgs = "-m 4G -vga std -net none $QemuExtra $displayArg -usb -device usb-mouse -serial file:`"$serial`" -qmp tcp:127.0.0.1:$QmpPort,server,nowait -drive if=pflash,format=raw,readonly=on,file=`"$OvmfCode`" -drive format=raw,file=`"$tempImage`",cache=directsync"
$proc = $null
$py = Join-Path $ProjectRoot 'tools\qmp_drive.py'
try {
  $proc = Start-Process -FilePath $qemu -ArgumentList $qemuArgs -PassThru `
    -RedirectStandardError $stderrLog -RedirectStandardOutput $stdoutLog
  if ($Interactive) {
    # Manual play: no auto driver; wait until the user closes the QEMU window.
    $proc.WaitForExit()
  } else {
    $qmpArgs = @($py, '--port', $QmpPort, '--shot-dir', $snapshot, '--qemu-pid', $proc.Id, '--max-shots', $MaxShots)
    if ($Script) {
      # Script parameter is a file path; read its content as the token string.
      $scriptContent = Get-Content -Raw $Script
      $qmpArgs += @('--script', $scriptContent)
    }
    if ($StopWhenSerial) {
      $qmpArgs += @('--until-file', $serial, '--until-text', $StopWhenSerial)
    }
    # 原生命令 stderr 在 EAP=Stop 下会变 NativeCommandError。Continue 包裹 +
    # 显式 exit code 判定：真失败仍抛（带 exit code），stderr 文本照常留证。
    $prevEAP = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
      python @qmpArgs
      $pyExit = $LASTEXITCODE
    } finally { $ErrorActionPreference = $prevEAP }
    if ($pyExit -ne 0) { throw "qmp_drive failed (exit $pyExit)" }
  }
} finally {
  # Kill races with natural QEMU exit: swallow the InvalidOperationException.
  if ($proc -ne $null -and -not $proc.HasExited) {
    try { $proc.Kill(); $proc.WaitForExit() } catch {}
  }
}
# A QEMU abort lands on stderr; treat it as hard failure.
$err = if (Test-Path $stderrLog) { Get-Content -Raw $stderrLog } else { '' }
if ($err -match 'assertion|Assertion failed|ERROR:') {
  Write-Host 'QEMU STDERR:'
  Write-Host $err
  throw "QEMU reported failures (see $stderrLog)"
}
if ($Interactive) {
  # Manual session: the user closed the window; no serial/snapshot assertions.
  Write-Host "SERIAL: $serial"
  Write-Host "DISK: $tempImage (kept for host-side inspect)"
  exit 0
}
$checkArgs = @{
  ExpectedVersionFile = $stagedExpected
  SerialLog = $serial
  SnapshotDir = $snapshot
}
if ($ExpectSerial) { $checkArgs.ExpectSerial = $ExpectSerial }
if ($AllowErrors)  { $checkArgs.AllowErrors  = $true }
& (Join-Path $ProjectRoot 'tools\Check-Version.ps1') @checkArgs
Write-Host "SERIAL: $serial"
Write-Host "SNAPSHOT: $snapshot"
Write-Host "DISK: $tempImage (kept for host-side inspect)"