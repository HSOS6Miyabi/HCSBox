[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$project = [xml](Get-Content -LiteralPath (Join-Path $nativeInclude 'NanaBox.vcxproj') -Raw)
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) { throw 'Mile.Json package version was not found.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$source = Join-Path $PSScriptRoot 'HcsMigrationRequest.Tests.cpp'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
foreach ($input in @((Join-Path $nativeInclude 'HcsMigrationRequest.h'), (Join-Path $nativeInclude 'NativeCheckpointRequest.h'),
        (Join-Path $jsonInclude 'Mile.Json.h'), (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS migration parser test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'HcsMigrationRequest.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsMigrationRequest.Tests.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$nativeInclude" "/I$jsonInclude" $source "/Fo$obj" "/Fe$exe" /link Ole32.lib WindowsApp.lib
    if ($LASTEXITCODE -ne 0) { throw "HCS migration request test build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS migration request tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-hcs-migration-request-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" "$source" /Fo"$obj" /Fe"$exe" /link Ole32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS migration request tests failed: $LASTEXITCODE" }
}
Write-Output "HCS migration typed request tests passed. Output: $OutputDirectory"
