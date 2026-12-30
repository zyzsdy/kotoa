# SPDX-License-Identifier: AGPL-3.0-only
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Directory)
$ErrorActionPreference = 'Stop'
$folder = (Resolve-Path -LiteralPath $Directory).Path
$exe = Join-Path $folder 'Kotoa.exe'
$artifacts = Join-Path $folder 'validation'
$start = [DateTime]::UtcNow.AddSeconds(-1)
$proc = Start-Process -FilePath $exe -WorkingDirectory $folder -ArgumentList '--smoke-test' -WindowStyle Hidden -PassThru
if (!$proc.WaitForExit(45000)) { $proc.Kill(); throw 'Kotoa smoke test timed out.' }
$report = Get-Item -LiteralPath (Join-Path $artifacts 'status.txt')
$status = Get-Content -LiteralPath $report.FullName -Encoding UTF8 -Raw
if ($proc.ExitCode -or $report.LastWriteTimeUtc -lt $start -or $status -notmatch '^OK') {
    throw "Smoke test failed ($($proc.ExitCode)) $status"
}
foreach ($name in @('canvas','trace','live','mini','connections','settings','plugins','about','shortcuts')) {
    $shot = Get-Item -LiteralPath (Join-Path $artifacts "$name.png")
    if ($shot.LastWriteTimeUtc -lt $start -or $shot.Length -lt 2000) { throw "Missing or empty screenshot of $name" }
}
Write-Host "Native smoke test $status"
