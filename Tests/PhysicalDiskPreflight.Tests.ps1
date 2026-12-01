[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-PhysicalDiskPreflight-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'PhysicalDiskPreflight.Tests.cpp'
$header = Join-Path $repository 'NanaBox\PhysicalDiskPreflight.h'
if (-not (Test-Path -LiteralPath $source -PathType Leaf) -or -not (Test-Path -LiteralPath $header -PathType Leaf)) {
    throw 'Physical disk preflight test inputs are missing.'
}
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}
$exe = Join-Path $OutputDirectory 'PhysicalDiskPreflight.Tests.exe'
$obj = Join-Path $OutputDirectory 'PhysicalDiskPreflight.Tests.obj'
$pdb = Join-Path $OutputDirectory 'PhysicalDiskPreflight.Tests.pdb'
$include = Join-Path $repository 'NanaBox'
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$include" /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "Physical disk preflight test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj windowsapp.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Physical disk preflight test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Physical disk preflight tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-physical-disk-preflight-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$include" /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" windowsapp.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -Encoding Ascii -LiteralPath $batch
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Physical disk preflight test failed: $LASTEXITCODE" }
}
