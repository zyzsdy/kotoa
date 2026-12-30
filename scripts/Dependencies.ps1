# SPDX-License-Identifier: AGPL-3.0-only
param([switch]$Driver)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $root '.deps'
New-Item -ItemType Directory -Force -Path $cache | Out-Null
function Test-KotoaNuGetPublisher {
    param([string]$Path)
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    $signature = Get-AuthenticodeSignature -LiteralPath $Path
    return ($signature.Status -eq 'Valid' -and
        $signature.SignerCertificate.Subject -match 'CN=Microsoft Corporation,')
}

$nuget = Join-Path $cache 'nuget.exe'
if (!(Test-KotoaNuGetPublisher $nuget)) {
    # Interrupted downloads must never be reused as the cached executable.
    $download = Join-Path $cache ("nuget-" + [guid]::NewGuid().ToString('N') + '.exe')
    $uri = 'https://dist.nuget.org/win-x86-commandline/latest/nuget.exe'
    $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
    try {
        Write-Host 'Downloading NuGet CLI and verifying the Microsoft publisher...'
        if (Test-Path -LiteralPath $curl) {
            & $curl --disable --fail --location --proto '=https' --silent --show-error --retry 3 --connect-timeout 15 --max-time 120 --output $download $uri
            if ($LASTEXITCODE) { throw "NuGet CLI download failed with exit code $LASTEXITCODE" }
        } else {
            Invoke-WebRequest -Uri $uri -OutFile $download -TimeoutSec 120 -MaximumRetryCount 2
        }
        if (!(Test-KotoaNuGetPublisher $download)) { throw 'Could not verify NuGet CLI publisher.' }
        [System.IO.File]::Move($download, $nuget, $true)
    } finally {
        if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download -Force }
    }
}

function Install-KotoaPackage {
    param([string]$Name,[string]$Version)
    $folder = Join-Path $cache $Name
    $package = Join-Path $folder "$Name.nupkg"
    if (Test-Path -LiteralPath $package) {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $archive = [System.IO.Compression.ZipFile]::OpenRead($package)
        try {
            $entry = $archive.Entries | Where-Object { $_.Name -like '*.nuspec' } | Select-Object -First 1
            $reader = [System.IO.StreamReader]::new($entry.Open())
            try { $metadata = [xml]$reader.ReadToEnd() } finally { $reader.Dispose() }
            if ($metadata.package.metadata.version -eq $Version) { return }
        } finally { $archive.Dispose() }
    }
    & $nuget install $Name -Version $Version -OutputDirectory $cache -ExcludeVersion -DirectDownload -NonInteractive -Source 'https://api.nuget.org/v3/index.json'
    if ($LASTEXITCODE) { throw "NuGet could not restore $Name" }
}

if ($Driver) {
    Install-KotoaPackage 'Microsoft.Windows.WDK.x64' '10.0.28000.3231'
} else {
    Install-KotoaPackage 'boost' '1.87.0'
    Install-KotoaPackage 'Microsoft.Web.WebView2' '1.0.4443.33'
}
