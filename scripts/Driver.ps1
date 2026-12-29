param([switch]$SkipRestore, [switch]$CompileOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Environment.ps1')
if (!$SkipRestore) { & (Join-Path $PSScriptRoot 'Dependencies.ps1') -Driver }
$wdk = Join-Path $Root '.deps\Microsoft.Windows.WDK.x64\c'
$version = '10.0.28000.0'
$km = Join-Path $wdk "Include\$version\km"
$shared = Join-Path $Root ".deps\Microsoft.Windows.SDK.CPP\c\Include\$version\shared"
$lib = Join-Path $wdk "Lib\$version\km\x64"
$src = Join-Path $Root 'driver'
$build = Join-Path $Root 'build\driver'
$package = Join-Path $build 'package'
New-Item -ItemType Directory -Force -Path $package | Out-Null

$flags = @('/nologo','/c','/std:c++20','/utf-8','/kernel','/Zl','/GR-','/GS','/guard:cf','/Zp8','/W4',
           '/D_AMD64_','/DAMD64','/D_WIN64','/D_WIN32_WINNT=0x0A00','/DNTDDI_VERSION=0x0A000008',
           '/DNDEBUG','/DUNICODE','/D_UNICODE','/DWIN32_LEAN_AND_MEAN','/O2','/Oi','/Zi','/Gy','/Zc:threadSafeInit-',
           '/X',"/I$km","/I$km\crt","/I$wdk\Include\$version\shared","/I$shared",
           "/I$env:VCToolsInstallDir\include","/Fd$build\KotoaDriver.pdb")
$objects = @()
foreach ($source in @('Adapter','Filters','Stream')) {
    $object = Join-Path $build "$source.obj"
    Invoke-CheckedCommand 'cl.exe' ($flags + @("/Fo$object","$src\$source.cpp"))
    $objects += $object
}
$arguments = @('/NOLOGO','/DRIVER:WDM','/SUBSYSTEM:NATIVE,10.00','/ENTRY:GsDriverEntry',
    '/MACHINE:X64','/NODEFAULTLIB','/INCREMENTAL:NO','/MANIFEST:NO','/RELEASE','/DEBUG:FULL',
    '/OPT:REF','/OPT:ICF','/DYNAMICBASE','/NXCOMPAT','/GUARD:CF','/INTEGRITYCHECK',
    "/OUT:$package\KotoaAudio.sys","/PDB:$build\KotoaAudio.pdb","/LIBPATH:$lib",
    'ntoskrnl.lib','hal.lib','portcls.lib','ks.lib','ksguid.lib','wdmsec.lib','wdmguid.lib',
    'BufferOverflowFastFailK.lib','libcntpr.lib')
Invoke-CheckedCommand 'link.exe' ($arguments + $objects)
if ($CompileOnly) { return }
Copy-Item -LiteralPath "$src\KotoaAudio.inf" -Destination $package -Force
Invoke-CheckedCommand "$wdk\tools\$version\x64\InfVerif.exe" @('/w',"$package\KotoaAudio.inf")
Invoke-CheckedCommand "$wdk\tools\$version\x64\InfVerif.exe" @('/h',"$package\KotoaAudio.inf")
Invoke-CheckedCommand "$wdk\bin\$version\x64\ApiValidator.exe" @("-BinaryPath:$package\KotoaAudio.sys","-SupportedApiXmlFiles:$wdk\build\$version\universalDDIs\x64\UniversalDDIs.xml")
Invoke-CheckedCommand "$wdk\bin\$version\x86\Inf2Cat.exe" @("/driver:$package",'/os:10_VB_X64,10_CO_X64,10_NI_X64,10_GE_X64','/uselocaltime')
Write-Host "Unsigned package built at $package. No installation or signing was performed."
