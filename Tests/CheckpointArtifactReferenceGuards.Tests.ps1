[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$project = [xml](Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw)
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersion 'Source\Native'))
$runtimeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'CheckpointArtifactReferenceGuardsTests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'), $source,
        (Join-Path $runtimeInclude 'CheckpointArtifactGraph.h'),
        (Join-Path $runtimeInclude 'NativeCheckpointRequest.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required reference guard test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'CheckpointArtifactReferenceGuards.Tests.exe'
$obj = Join-Path $OutputDirectory 'CheckpointArtifactReferenceGuards.Tests.obj'
$includeArgs = @('/I"' + $runtimeInclude + '"', '/I"' + $jsonInclude + '"') -join ' '
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$batch = Join-Path $OutputDirectory 'build-checkpoint-artifact-reference-guards.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $includeArgs /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Checkpoint artifact reference guard tests failed: $LASTEXITCODE" }
Write-Output "Checkpoint artifact reference guard tests passed. Output: $OutputDirectory"
