param(
  [Parameter(Mandatory=$true)][string]$ProjectRoot,
  [Parameter(Mandatory=$true)][string]$OutputHeader,
  [switch]$NoBump
)
$ErrorActionPreference = 'Stop'
$versionFile = Join-Path $ProjectRoot 'VERSION.txt'
if (!(Test-Path $versionFile)) {
  Set-Content -Path $versionFile -Value "VERSION=0.1.0`nBUILD=0"
}
$lines = Get-Content $versionFile
$version = ($lines | Where-Object { $_ -match '^VERSION=' } | Select-Object -First 1).Substring(8)
$build = [int](($lines | Where-Object { $_ -match '^BUILD=' } | Select-Object -First 1).Substring(6))
if (-not $NoBump) {
  $build = $build + 1
  Set-Content -Path $versionFile -Value ("VERSION=$version`nBUILD=$build")
}
$parts = $version.Split('.')
if ($parts.Count -ne 3) { throw "VERSION must be major.minor.patch: $version" }
$timestamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
# Single-SKU version string: v<ver>.<build> (e.g. v0.1.0.3).
# This is the exact byte string APP_VERSION= must match in the serial log and
# what Check-Version.ps1 compares against expected_version.txt.
$versionString = "v$version.$build"
$template = Get-Content -Raw (Join-Path $PSScriptRoot 'Version.h.template')
$header = $template.Replace('@APP_VERSION_MAJOR@', $parts[0]).Replace('@APP_VERSION_MINOR@', $parts[1]).Replace('@APP_VERSION_PATCH@', $parts[2]).Replace('@APP_BUILD_NUMBER@', [string]$build).Replace('@APP_BUILD_TIMESTAMP@', $timestamp).Replace('@APP_VERSION_STRING@', $versionString)
Set-Content -Path $OutputHeader -Value $header
[pscustomobject]@{ Version = $version; Build = $build; Timestamp = $timestamp; VersionString = $versionString; Header = $OutputHeader }