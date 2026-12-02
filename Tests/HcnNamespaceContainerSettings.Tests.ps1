#Requires -Version 7.0
[CmdletBinding()]
param([string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path ([IO.Path]::GetTempPath()) ("HcnNamespaceContainerSettings-" + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$unsafeChars = [char[]](37,34,33,13,10); if ($OutputDirectory.IndexOfAny($unsafeChars) -ge 0) { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'HcnNamespaceContainerSettings.Tests.cpp'
$project = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$projectXml = Get-Content -LiteralPath $project -Raw
$versionNode = $projectXml.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or -not $versionNode.InnerText) { throw 'Mile.Json package version is missing from NanaBox.vcxproj.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot "mile.json\$($versionNode.InnerText)\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $jsonInclude 'Mile.Json.h') -PathType Leaf)) { throw "Mile.Json native headers were not restored under $jsonInclude" }
$exe = Join-Path $OutputDirectory 'HcnNamespaceContainerSettings.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcnNamespaceContainerSettings.Tests.obj'
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++20 /EHsc /W4 /utf-8 "/I$jsonInclude" "/I$(Join-Path $repository 'NanaBox')" $source "/Fo$obj" "/Fe$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCN namespace container fixture build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCN namespace container fixture failed: $LASTEXITCODE" }
} else {
    $programFilesX86 = [Environment]::GetFolderPath([Environment+SpecialFolder]::ProgramFilesX86)
    $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vcvars = if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    }
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'MSVC x64 tools were not found.' }
    $batch = Join-Path $OutputDirectory 'build-and-run.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /I"$jsonInclude" /I"$(Join-Path $repository 'NanaBox')" "$source" /Fo"$obj" /Fe"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCN namespace container fixture build or run failed: $LASTEXITCODE" }
}
Write-Output "HCN namespace container pure helper fixture passed. Output: $OutputDirectory"
