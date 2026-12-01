[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsMigrationPeerBinding-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'Unsafe temporary MSVC batch path.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

[xml]$project = Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$helpersVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']").InnerText
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$nativeInclude = Join-Path $repository 'NanaBox'
$jsonInclude = Join-Path $packageRoot "mile.json\$jsonVersion\Source\Native"
$helpersInclude = Join-Path $packageRoot "mile.windows.helpers\$helpersVersion\Source\Native"
$source = Join-Path $PSScriptRoot 'HcsMigrationPeerBinding.Tests.cpp'
foreach ($input in @($source, (Join-Path $nativeInclude 'HcsMigrationPeerEnrollment.h'),
        (Join-Path $jsonInclude 'Mile.Json.h'), (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required migration parser test input not found: $input" }
}

$vsvars = 'C:\BuildTools\NanaBox2022\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'NanaBox v143 vcvars64.bat was not found.' }
$exe = Join-Path $OutputDirectory 'HcsMigrationPeerBinding.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsMigrationPeerBinding.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsMigrationPeerBinding.Tests.pdb'
$includes = "/I`"$nativeInclude`" /I`"$jsonInclude`" /I`"$helpersInclude`""
$batch = Join-Path $OutputDirectory 'build-hcs-migration-peer-binding-tests.cmd'
@"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE $includes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" ole32.lib oleaut32.lib runtimeobject.lib WindowsApp.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Migration PeerBinding pure test build or run failed: $LASTEXITCODE" }
Write-Output "HCS migration PeerBinding pure parser tests passed. Output: $OutputDirectory"
