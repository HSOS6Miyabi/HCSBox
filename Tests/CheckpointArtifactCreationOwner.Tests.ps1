[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)

$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$projectPath=Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project=Get-Content -LiteralPath $projectPath -Raw
$jsonVersion=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersion -or [string]::IsNullOrWhiteSpace($jsonVersion.InnerText)) { throw 'Mile.Json package version was not found.' }
$nugetRoot=if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude=Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersion.InnerText 'Source\Native'))
$runtimeInclude=Join-Path $repository 'NanaBox'
$source=Join-Path $PSScriptRoot 'CheckpointArtifactCreationOwner.Tests.cpp'
$absolutePathSource=Join-Path $runtimeInclude 'AbsolutePath.cpp'
foreach ($path in @((Join-Path $jsonInclude 'Mile.Json.h'),$source,
        (Join-Path $runtimeInclude 'CheckpointArtifactCreationOwner.h'),
        (Join-Path $runtimeInclude 'CheckpointArtifactConfiguration.h'),
        (Join-Path $runtimeInclude 'CheckpointArtifactGraph.h'),$absolutePathSource)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required creation owner planner input not found: $path" }
}
$exe=Join-Path $OutputDirectory 'CheckpointArtifactCreationOwner.Tests.exe'
$obj=Join-Path $OutputDirectory 'CheckpointArtifactCreationOwner.Tests.obj'
$absoluteObj=Join-Path $OutputDirectory 'AbsolutePath.obj'
$includeArgs='/I"' + $runtimeInclude + '" /I"' + $jsonInclude + '"'
$helpersVersion=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $helpersVersion -or [string]::IsNullOrWhiteSpace($helpersVersion.InnerText)) { throw 'Mile.Windows.Helpers package version was not found.' }
$helpersInclude=Join-Path $nugetRoot (Join-Path 'mile.windows.helpers' (Join-Path $helpersVersion.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h') -PathType Leaf)) { throw "Mile.Windows.Helpers include directory not found: $helpersInclude" }
$includeArgs+=' /I"' + $helpersInclude + '"'
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$batch=Join-Path $OutputDirectory 'build-checkpoint-artifact-creation-owner-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 $includeArgs /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 $includeArgs /c "$absolutePathSource" /Fo"$absoluteObj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" "$absoluteObj" windowsapp.lib runtimeobject.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Checkpoint artifact creation owner planner tests failed: $LASTEXITCODE" }
Write-Output "Checkpoint artifact creation owner planner tests passed. Output: $OutputDirectory"
