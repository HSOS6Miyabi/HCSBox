[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory=Join-Path $env:TEMP ('NanaBox-ScsiTopology-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source=Join-Path $PSScriptRoot 'ScsiTopology.Tests.cpp'
$include=Join-Path $repository 'NanaBox'
[xml]$project=Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$packageVersion=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$packageRoot=if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$mileJsonInclude=Join-Path $packageRoot "mile.json\$packageVersion\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $mileJsonInclude 'Mile.Json.h') -PathType Leaf)) { throw "Mile.Json include directory not found: $mileJsonInclude" }
$exe=Join-Path $OutputDirectory 'ScsiTopology.Tests.exe'
$obj=Join-Path $OutputDirectory 'ScsiTopology.Tests.obj'
$pdb=Join-Path $OutputDirectory 'ScsiTopology.Tests.pdb'
$clCommand=Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars=$null
if (-not $clCommand) {
    $vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$include" "/I$mileJsonInclude" /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "SCSI topology test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "SCSI topology test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "SCSI topology tests failed: $LASTEXITCODE" }
} else {
    $batch=Join-Path $OutputDirectory 'build-scsi-topology-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$include" /I"$mileJsonInclude" /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding Ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "SCSI topology test compile, link or run failed: $LASTEXITCODE" }
}
Write-Output "SCSI topology synthetic tests passed. Output: $OutputDirectory"
