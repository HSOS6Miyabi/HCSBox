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
$helpersInclude = Join-Path $packageRoot 'mile.windows.helpers\1.0.1427\Source\Native'
$source = Join-Path $PSScriptRoot 'HcsOwnedMigrationManager.IncludeOnly.cpp'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
foreach ($input in @((Join-Path $nativeInclude 'HcsOwnedMigrationManager.h'),
        (Join-Path $jsonInclude 'Mile.Json.h'), (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required migration include-only input not found: $input" }
}
$obj = Join-Path $OutputDirectory 'HcsOwnedMigrationManager.IncludeOnly.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$nativeInclude" "/I$jsonInclude" "/I$helpersInclude" /c $source "/Fo$obj"
    if ($LASTEXITCODE -ne 0) { throw "HCS migration manager include-only compile failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-hcs-migration-manager-include-only.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" /I"$helpersInclude" /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
exit /b 0
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS migration manager include-only compile failed: $LASTEXITCODE" }
}
if (-not (Test-Path -LiteralPath $obj -PathType Leaf)) { throw 'MSVC reported success without producing the object file.' }
Write-Output "HCS migration manager include-only compilation passed. Object: $obj"
