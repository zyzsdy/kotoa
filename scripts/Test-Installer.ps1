# SPDX-License-Identifier: AGPL-3.0-only
# Explicit, opt-in test of the real per-user registration. Use a clean profile.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Version, [string]$PreviousSetup)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$setup = Join-Path $root "out\Kotoa-Setup-$Version-x64.exe"
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Kotoa'
$link = Join-Path ([Environment]::GetFolderPath('Programs')) 'Kotoa.lnk'
$default = Join-Path $env:LOCALAPPDATA 'Programs\Kotoa'
$test = Join-Path $root ('build\setup tests\安装 ' + [guid]::NewGuid().ToString('N'))
foreach ($path in @($key,$link,$default,$test)) {
    if (Test-Path -LiteralPath $path) { throw "Existing installation or test conflict: $path" }
}
function Invoke-SetupTest([string]$Program,[string]$Options = '/S',[switch]$Reject) {
    $p = Start-Process -FilePath $Program -ArgumentList $Options -WindowStyle Hidden -Wait -PassThru
    if (($p.ExitCode -ne 0) -ne $Reject.IsPresent) { throw "$Program $Options returned $($p.ExitCode)" }
}
function Test-Installation([string]$Folder) {
    $registration = Get-ItemProperty -LiteralPath $key
    if ($registration.InstallLocation -ne $Folder -or $registration.DisplayVersion -ne $Version -or
        !(Test-Path -LiteralPath $link)) { throw 'Invalid installation registration' }
    $archive = [IO.Compression.ZipFile]::OpenRead((Join-Path $root "out\Kotoa-windows-x64-$Version.zip"))
    try {
        foreach ($entry in $archive.Entries) {
            $stream = $entry.Open()
            try { $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash }
            finally { $stream.Dispose() }
            $file = Join-Path $Folder $entry.FullName.Substring('Kotoa/'.Length)
            if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $hash) { throw "Mismatch: $file" }
        }
    } finally { $archive.Dispose() }
}
function Uninstall-TestCopy([string]$Folder) {
    $remover = Join-Path $Folder 'Uninstall.exe'
    Invoke-SetupTest $remover
    if ((Test-Path -LiteralPath $key) -or (Test-Path -LiteralPath $link) -or
        (Test-Path -LiteralPath $remover)) { throw 'Uninstall did not finish' }
}
Invoke-SetupTest $setup
Test-Installation $default
Uninstall-TestCopy $default
if (Test-Path -LiteralPath $default) { throw 'Default installation folder left behind' }
Write-Host 'Default location, payload hashes and uninstall OK'
Invoke-SetupTest $setup "/S /D=$test"
Test-Installation $test
$sentinel = Join-Path $test '用户文件.txt'
Set-Content -LiteralPath $sentinel -Value 'keep'
foreach ($target in @('Kotoa.exe','ui\index.html')) {
    $lock = [IO.File]::OpenRead((Join-Path $test $target))
    try { Invoke-SetupTest $setup -Reject } finally { $lock.Dispose() }
    Test-Installation $test
}
Set-ItemProperty -LiteralPath $key -Name 'DisplayVersion' -Value '99.0.0'
Invoke-SetupTest $setup -Reject
Set-ItemProperty -LiteralPath $key -Name 'DisplayVersion' -Value '0.1.0'
Set-Content -LiteralPath (Join-Path $test 'ui\index.html') -Value 'old'
Invoke-SetupTest $setup
Test-Installation $test
Uninstall-TestCopy $test
Invoke-SetupTest $setup "/S /D=$test" -Reject
if ((Get-Content -LiteralPath $sentinel) -ne 'keep' -or
    @(Get-ChildItem -Force -LiteralPath $test).Count -ne 1) { throw 'Unexpected files after uninstall' }
Remove-Item -LiteralPath $sentinel
Remove-Item -LiteralPath $test
Write-Host 'Custom location, locked app, downgrade protection, upgrade, file preservation and nonempty folder checks OK'
if ($PreviousSetup) {
    Invoke-SetupTest $PreviousSetup "/S /D=$test"
    $old = (Get-ItemProperty -LiteralPath $key).DisplayVersion
    if ([version]$old -ge [version]$Version) { throw 'Expected an older test installer' }
    Invoke-SetupTest $setup
    Test-Installation $test
    Uninstall-TestCopy $test
    if (Test-Path -LiteralPath $test) { throw 'Old payload left behind after upgrade and uninstall' }
    Write-Host "In-place upgrade from $old to $Version OK"
}
