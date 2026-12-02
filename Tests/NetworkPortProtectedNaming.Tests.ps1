[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$project = [xml](Get-Content -LiteralPath (Join-Path $nativeInclude 'NanaBox.vcxproj') -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode) { throw 'Mile.Json package version was not found.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-ProtectedNaming-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'NetworkPortProtectedNaming.Tests.cpp'
$exe = Join-Path $OutputDirectory 'NetworkPortProtectedNaming.Tests.exe'
$obj = Join-Path $OutputDirectory 'NetworkPortProtectedNaming.Tests.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$nativeInclude" "/I$jsonInclude" $source "/Fo$obj" "/Fe$exe"
    if ($LASTEXITCODE -ne 0) { throw "Protected/naming production model tests build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Protected/naming production model tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-protected-naming-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" "$source" /Fo"$obj" /Fe"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Protected/naming production model tests failed: $LASTEXITCODE" }
}
Write-Output "Protected/naming production model and converter tests passed. Output: $OutputDirectory"
