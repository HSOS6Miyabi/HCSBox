[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$project = [xml](Get-Content -LiteralPath (Join-Path $nativeInclude 'NanaBox.vcxproj') -Raw)
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
$helpersVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $jsonVersion -or -not $helpersVersion) { throw 'Required native package versions were not found.' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersion.InnerText 'Source\Native'))
$helpersInclude = Join-Path $nugetRoot (Join-Path 'mile.windows.helpers' (Join-Path $helpersVersion.InnerText 'Source\Native'))
$source = Join-Path $PSScriptRoot 'CloneCrossVolumePublication.Tests.cpp'
$absolutePathSource = Join-Path $nativeInclude 'AbsolutePath.cpp'
foreach ($path in @((Join-Path $jsonInclude 'Mile.Json.h'), (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'), $source, $absolutePathSource)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required clone publication test input not found: $path" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$testObj = Join-Path $OutputDirectory 'CloneCrossVolumePublication.Tests.obj'
$pathObj = Join-Path $OutputDirectory 'AbsolutePath.obj'
$exe = Join-Path $OutputDirectory 'CloneCrossVolumePublication.Tests.exe'
$batch = Join-Path $OutputDirectory 'build-clone-cross-volume-publication-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" /I"$helpersInclude" /c "$source" /Fo"$testObj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" /I"$helpersInclude" /c "$absolutePathSource" /Fo"$pathObj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$testObj" "$pathObj" windowsapp.lib runtimeobject.lib ole32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Cross-volume clone publication helper tests failed: $LASTEXITCODE" }
Write-Output "Cross-volume clone publication helper tests passed. Output: $OutputDirectory"
