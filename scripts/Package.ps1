# SPDX-License-Identifier: AGPL-3.0-only
[CmdletBinding()]
param([switch]$Driver,[switch]$Check)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Environment.ps1')
Add-Type -AssemblyName System.IO.Compression.FileSystem
$build = Join-Path $Root 'build\desktop'
$out = Join-Path $Root 'out'
$version = (Get-Content -Raw -LiteralPath (Join-Path $build 'kotoa-version.txt')).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Missing desktop version.' }
if ((Get-Content -Raw -LiteralPath (Join-Path $Root 'web\package.json') | ConvertFrom-Json).version -ne $version) {
    throw 'UI and desktop versions must match.'
}
$app = Join-Path $out "Kotoa-$version"
New-Item -ItemType Directory -Force -Path $out | Out-Null

# Use explicit file sets, so stale Vite hashes, local profiles, build caches and
# any third-party plug-ins are never swept into the archive.
function Write-KotoaArchive {
    param([string]$FileName,[string]$Base,[string]$Prefix,[string[]]$Files)
    $archive = Join-Path $out $FileName
    $staging = Join-Path $out ('.kotoa-'+[guid]::NewGuid().ToString('N')+'.partial')
    $basePath = (Resolve-Path -LiteralPath $Base).Path.TrimEnd('\') + '\'
    $writer = [System.IO.Compression.ZipFile]::Open($staging, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entry in ($Files | Sort-Object -Unique)) {
            $full = (Resolve-Path -LiteralPath $entry).Path
            if (!$full.StartsWith($basePath,[System.StringComparison]::OrdinalIgnoreCase)) { throw "Outside package root $full" }
            $relative = $full.Substring($basePath.Length).Replace('\','/')
            $null = [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($writer,$full,"$Prefix/$relative",
                [System.IO.Compression.CompressionLevel]::Optimal)
        }
    } finally { $writer.Dispose() }
    Move-Item -LiteralPath $staging -Destination $archive -Force
    Write-Host "Created $archive"
    return $archive
}

Invoke-CheckedCommand 'cmake.exe' @('--install',$build,'--prefix',$app,'--component','KotoaDesktop')
$installed = Get-Content -LiteralPath (Join-Path $build 'install_manifest_KotoaDesktop.txt') -Encoding UTF8
if (!$installed -or ($installed -match '[/\\](include|lib|_deps)[/\\]') -or !($installed -match 'Kotoa.exe$')) {
    throw 'Unexpected desktop manifest. Check the CMake install component.'
}
# Keep the official donationware archive byte-for-byte separate. This script
# never installs a driver or changes the audio configuration on the build PC.
$cableName = 'VBCABLE_Driver_Pack46.zip'
$expected = 'BC44E8974191A5A2427D6C979E2DAB08DBB09925F3F435DFA2F0BA3E45B6EB90'
$cached = Join-Path $Root ('.deps\' + $cableName)
if (!(Test-Path -LiteralPath $cached -PathType Leaf)) {
    $part = "$cached.partial"
    Invoke-CheckedCommand 'curl.exe' @('--disable','--fail','--location','--proto','=https','--silent',
        '--show-error','--retry','3','--connect-timeout','15','--max-time','90','--output',$part,
        "https://download.vb-audio.com/Download_CABLE/$cableName")
    if ((Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash -ne $expected) { throw 'Unexpected VB-CABLE download' }
    Move-Item -LiteralPath $part -Destination $cached
}
if ((Get-FileHash -LiteralPath $cached -Algorithm SHA256).Hash -ne $expected) { throw 'VB-CABLE package verification failed' }
$cableDir = Join-Path $app 'VB-CABLE'
New-Item -ItemType Directory -Force -Path $cableDir | Out-Null
$installed += (Copy-Item -LiteralPath $cached -Destination $cableDir -PassThru -Force).FullName
if (!($installed -match 'kotoa-audio\.dll$')) { throw 'OBS module missing' }
Push-Location -LiteralPath (Join-Path $Root 'streamdeck')
try {
    Invoke-CheckedCommand 'npm.cmd' @('ci','--no-fund','--no-audit')
    if ($Check) { Invoke-CheckedCommand 'npm.cmd' @('test') }
    Invoke-CheckedCommand 'npm.cmd' @('run','pack','--','--force','--no-update-check')
} finally { Pop-Location }
if ($Check) {
    Invoke-CheckedCommand 'node.exe' @((Join-Path $Root 'tests\desktop-shortcuts.mjs'),$build,
        (Join-Path $Root 'streamdeck\com.zyzsdy.kotoa.sdPlugin'))
}
$installed += (Copy-Item -LiteralPath (Join-Path $Root 'build\com.zyzsdy.kotoa.streamDeckPlugin') -Destination $app -PassThru -Force).FullName
$desktop = Write-KotoaArchive "Kotoa-windows-x64-$version.zip" $app 'Kotoa' $installed
$setup = & (Join-Path $PSScriptRoot 'Installer.ps1') -Archive $desktop -Version $version
$sourceFiles = @('CMakeLists.txt','.gitattributes','.gitignore','.clang-format','README.md','AGENTS.md','THIRD_PARTY.md','LICENSE',
    'streamdeck\package.json','streamdeck\package-lock.json','streamdeck\test.mjs',
    'web\index.html','web\package.json','web\package-lock.json','web\tsconfig.json',
    'web\.prettierrc.json','web\playwright.config.ts','web\vite.config.ts') | ForEach-Object { Join-Path $Root $_ }
foreach ($folder in @('engine','native','driver','obs','tests','docs','scripts','web\src','web\tests','web\public','web\scripts')) {
    $path=Join-Path $Root $folder
    if (Test-Path -LiteralPath $path -PathType Container) {
        $sourceFiles += Get-ChildItem -LiteralPath $path -Recurse -File |
          Where-Object { $_.Extension -in '.md','.h','.cpp','.cmake','.rc','.ico','.ts','.tsx','.css','.ps1','.nsi','.inf','.mjs','.svg','.png' } |
          Select-Object -ExpandProperty FullName
    }
}
$sourceFiles += Get-ChildItem -LiteralPath (Join-Path $Root 'streamdeck\com.zyzsdy.kotoa.sdPlugin') -File |
    Where-Object { $_.Extension -in '.json','.html','.js','.svg','.png' } | Select-Object -ExpandProperty FullName
$archives = @($setup,$desktop)
$archives += Write-KotoaArchive "Kotoa-source-$version.zip" $Root "Kotoa-$version" $sourceFiles
if ($Driver) {
    $package = Join-Path $Root 'build\driver\package'
    $bundle = Join-Path $Root 'build\driver\bundle'
    $payload = Join-Path $bundle 'package'
    New-Item -ItemType Directory -Force -Path $payload | Out-Null
    $drivers = @('KotoaAudio.sys','KotoaAudio.inf','KotoaAudio.cat') | ForEach-Object {
        Copy-Item -LiteralPath (Join-Path $package $_) -Destination $payload -Force
        Join-Path $payload $_
    }
    $drivers += @((Join-Path $Root 'driver\README.md'),(Join-Path $Root 'LICENSE'),(Join-Path $build 'virtual_matrix.exe')) |
        ForEach-Object { (Copy-Item -LiteralPath $_ -Destination $bundle -Force -PassThru).FullName }
    $archives += Write-KotoaArchive "Kotoa-driver-UNSIGNED-x64-$version.zip" $bundle 'Kotoa-driver-UNSIGNED' $drivers
}
if ($Check) {
    $target = Join-Path $Root ('build\package check\'+[guid]::NewGuid().ToString('N'))
    [System.IO.Compression.ZipFile]::ExtractToDirectory($desktop,$target)
    if ((Get-FileHash -LiteralPath (Join-Path $target "Kotoa\VB-CABLE\$cableName") -Algorithm SHA256).Hash -ne $expected) {
        throw 'VB-CABLE archive changed during packaging'
    }
    $obsTest=Join-Path $build 'obs_tests.exe'
    $obsRuntime=Join-Path $env:ProgramFiles 'obs-studio\bin\64bit'
    if ((Test-Path -LiteralPath $obsTest) -and (Test-Path -LiteralPath (Join-Path $obsRuntime 'obs.dll'))) {
        $oldPath=$env:PATH
        try {
            $env:PATH="$obsRuntime;$oldPath"
            Invoke-CheckedCommand $obsTest @((Join-Path $target 'Kotoa\obs\kotoa-audio\bin\64bit\kotoa-audio.dll'))
        } finally { $env:PATH=$oldPath }
    }
    & (Join-Path $PSScriptRoot 'Smoke.ps1') -Directory (Join-Path $target 'Kotoa')
}
$archives | ForEach-Object {
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $_).Hash.ToLowerInvariant()
    "$hash  $(Split-Path -Leaf $_)"
} | Set-Content -LiteralPath (Join-Path $out 'SHA256SUMS.txt') -Encoding ascii
