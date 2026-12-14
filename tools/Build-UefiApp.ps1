param(
  [Parameter(Mandatory=$true)][string]$ProjectRoot,
  [Parameter(Mandatory=$true)][string]$Edk2Workspace,
  [Parameter(Mandatory=$true)][string]$BuildCommand,
  [Parameter(Mandatory=$true)][string]$OutputHeader,
  [Parameter(Mandatory=$true)][string]$ExpectedVersionFile,
  [switch]$NoBump,
  [string]$LogFile = '',
  [string]$GateLine = ''
)
$ErrorActionPreference = 'Stop'
# Hashtable splat binds by NAME (array splat binds positionally).
$nvArgs = @{ ProjectRoot = $ProjectRoot; OutputHeader = $OutputHeader }
if ($NoBump) { $nvArgs.NoBump = $true }
$v = & (Join-Path $PSScriptRoot 'New-BuildVersion.ps1') @nvArgs
Push-Location $Edk2Workspace
try {
  # GBK 控制台下 EDK2 BaseTools 的 AutoGen 日志线程会抛 UnicodeEncodeError 刷满构建日志。
  # 只包住这次 build、跑完还原（本脚本以 & 调用 = 同进程，别把环境泄漏给调用方）。
  $prevPyUtf8 = $env:PYTHONUTF8
  $env:PYTHONUTF8 = '1'
  try {
    # `cmd /c` alone captures STDOUT only, so everything the toolchain writes to
    # stderr was missing from -LogFile. Fold stderr into stdout INSIDE the cmd
    # string; the redirection is performed by cmd.exe, so PowerShell never sees
    # the native stderr stream (PS 5.1 wraps native stderr into ErrorRecords
    # that fight $ErrorActionPreference='Stop').
    $buildOutput = cmd /c "$BuildCommand 2>&1"
  } finally {
    if ($null -eq $prevPyUtf8) { Remove-Item Env:PYTHONUTF8 -ErrorAction SilentlyContinue }
    else { $env:PYTHONUTF8 = $prevPyUtf8 }
  }
  if ($LogFile -ne '') {
    $buildOutput | Tee-Object -FilePath $LogFile | Out-Host
    if ($GateLine -ne '') {
      Add-Content -Path $LogFile -Value ("GATE: {0}" -f $GateLine)
    }
    Add-Content -Path $LogFile -Value ("BUILT: {0}" -f $v.VersionString)
  } else {
    $buildOutput | Out-Host
  }
  if ($LASTEXITCODE -ne 0) { throw "build failed with exit code $LASTEXITCODE" }
} finally {
  Pop-Location
}
Set-Content -Path $ExpectedVersionFile -Value $v.VersionString
$v