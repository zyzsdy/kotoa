# SPDX-License-Identifier: AGPL-3.0-only
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Archive, [Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$nsis = @(
    (Join-Path $root '.deps\nsis\makensis.exe')
    (Join-Path ${env:ProgramFiles(x86)} 'NSIS\makensis.exe')
    (Join-Path $env:ProgramFiles 'NSIS\makensis.exe')
    (Get-Command 'makensis.exe' -ErrorAction SilentlyContinue).Source
) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
if (!$nsis) { throw 'Install NSIS 3 (makensis.exe) or extract it to .deps\nsis.' }
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid setup version.' }

# Use the exact portable payload. Never recursively package the working directory.
$stage = Join-Path $root ('build\installer\' + [guid]::NewGuid().ToString('N'))
[IO.Compression.ZipFile]::ExtractToDirectory($Archive, $stage)
$app = Join-Path $stage 'Kotoa'
if ((Get-Item -LiteralPath (Join-Path $app 'Kotoa.exe')).VersionInfo.FileVersion -ne $Version) {
    throw 'Windows resource and desktop versions must match.'
}
$files = Get-ChildItem -LiteralPath $app -Recurse -File
$dirs = Get-ChildItem -LiteralPath $app -Recurse -Directory | Sort-Object FullName -Descending
$relativeFiles = @(
    foreach ($file in $files) {
        $relative = [IO.Path]::GetRelativePath($app, $file.FullName)
        if ($relative -match '[$"]') { throw "Unsupported NSIS filename $relative" }
        $relative
    }
)
$remove = @(
    # Check the whole previous payload before removing any part of it.
    foreach ($path in $relativeFiles) { '!insertmacro CheckWritable "{0}"' -f $path }
    'ClearErrors'
    foreach ($path in $relativeFiles) { 'Delete "$INSTDIR\{0}"' -f $path }
    'IfErrors DeleteFailed'
    foreach ($dir in $dirs) {
        'RMDir "$INSTDIR\{0}"' -f [IO.Path]::GetRelativePath($app, $dir.FullName)
    }
)
$remove | Set-Content -LiteralPath (Join-Path $stage 'remove.nsh') -Encoding utf8BOM
$size = [math]::Ceiling(($files | Measure-Object Length -Sum).Sum / 1KB)
$setup = Join-Path (Split-Path -Parent $Archive) "Kotoa-Setup-$Version-x64.exe"
& $nsis /V3 /WX /INPUTCHARSET UTF8 "/DVERSION=$Version" "/DPAYLOAD=$stage" "/DSIZE_KB=$size" "/DOUTPUT=$setup" (Join-Path $PSScriptRoot 'Kotoa.nsi') | Out-Host
if ($LASTEXITCODE -or !(Test-Path -LiteralPath $setup -PathType Leaf)) { throw "NSIS failed ($LASTEXITCODE)" }
return $setup
