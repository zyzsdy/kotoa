# SPDX-License-Identifier: AGPL-3.0-only
[CmdletBinding()]
param(
    [switch]$Check,
    [switch]$Package,
    [switch]$Driver,
    [switch]$SkipRestore,
    [string]$SidechainPlugin,
    [ValidateRange(1,32)][int]$Jobs = 6
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Environment.ps1')
$build = Join-Path $Root 'build\desktop'
$web = Join-Path $Root 'web'
if (!$SkipRestore) { & (Join-Path $PSScriptRoot 'Dependencies.ps1') }

Push-Location -LiteralPath $web
try {
    if (!$SkipRestore) { Invoke-CheckedCommand 'npm.cmd' @('ci','--no-fund','--no-audit') }
    Invoke-CheckedCommand 'npm.cmd' @('run','build')
    if ($Check) {
        Invoke-CheckedCommand 'npm.cmd' @('test')
        Invoke-CheckedCommand 'npm.cmd' @('run','test:e2e')
    }
} finally { Pop-Location }

Invoke-CheckedCommand 'cmake.exe' @('-S',$Root,'-B',$build,'-G','Ninja',
    '-DCMAKE_BUILD_TYPE=Release','-DKOTOA_DESKTOP=ON','-DBUILD_TESTING=ON')
Invoke-CheckedCommand 'cmake.exe' @('--build',$build,'--parallel',"$Jobs")
if ($Check) {
    Invoke-CheckedCommand 'ctest.exe' @('--test-dir',$build,'--output-on-failure')
    # A successful link alone does not guarantee that Ninja parsed /showIncludes.
    $deps = & 'ninja.exe' -C $build -t deps 'CMakeFiles/desktop_tests.dir/tests/desktop.cpp.obj'
    if (!($deps -match 'Session\.h')) { throw 'Ninja did not record the desktop header dependencies.' }
    & (Join-Path $PSScriptRoot 'Smoke.ps1') -Directory $build
}
if ($SidechainPlugin) {
    $plugin = Get-Item -LiteralPath $SidechainPlugin
    if ($plugin.Extension -notin '.vst3','.dll') { throw 'Specify a local x64 VST2 or VST3 compressor for -SidechainPlugin.' }
    $result = Join-Path $build 'sidechain.result.json'
    $test = Start-Process -FilePath (Join-Path $build 'vst_tests.exe') -WindowStyle Hidden -PassThru -ArgumentList @(
        ('"' + $plugin.FullName + '"'),'--sidechain') -RedirectStandardOutput $result
    if (!$test.WaitForExit(45000)) { $test.Kill(); throw 'VST check timed out.' }
    $test.WaitForExit()
    Get-Content -LiteralPath $result -Encoding UTF8
    if ($test.ExitCode) { throw "VST check failed with exit code $($test.ExitCode)" }
}
if ($Driver) { & (Join-Path $PSScriptRoot 'Driver.ps1') -SkipRestore:$SkipRestore }
if ($Package) {
    & (Join-Path $PSScriptRoot 'Package.ps1') -Driver:$Driver -Check:$Check
}
Write-Host "Desktop ready at $build\Kotoa.exe"
