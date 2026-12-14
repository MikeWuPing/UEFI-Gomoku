param(
  [Parameter(Mandatory=$true)][string]$ExpectedVersionFile,
  [Parameter(Mandatory=$true)][string]$SerialLog,
  [string]$SnapshotDir = '',
  [string]$ExpectSerial = '',
  # Explicit exemption: only for controlled negative cases where the product
  # is expected to emit ERROR. The assertion must still verify error text +
  # line count - this switch only disables the "generalized red" check.
  [switch]$AllowErrors
)
$ErrorActionPreference = 'Stop'
$expected = (Get-Content -Raw $ExpectedVersionFile).Trim()
$content = Get-Content -Raw $SerialLog
$m = [regex]::Matches($content, 'APP_VERSION=([^\r\n]+)')
if ($m.Count -eq 0) { throw "APP_VERSION not found in $SerialLog; expected $expected; snapshot=$SnapshotDir" }
$last = $m[$m.Count - 1].Groups[1].Value.Trim()
if ($last -ne $expected) { throw "version mismatch: expected=$expected actual(last)=$last; log=$SerialLog; snapshot=$SnapshotDir" }
if (-not $AllowErrors -and [regex]::IsMatch($content, '\[WuziQi\] ERROR')) { throw "serial log contains [WuziQi] ERROR: $SerialLog" }
if ($ExpectSerial -and $content -notmatch [regex]::Escape($ExpectSerial)) { throw "expected serial line missing: '$ExpectSerial' in $SerialLog" }
$last