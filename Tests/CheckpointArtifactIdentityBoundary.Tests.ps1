[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$project = [xml](Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw)
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$helperVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']").InnerText
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$includeDirs = @(
    (Join-Path $repository 'NanaBox'),
    (Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersion 'Source\Native'))),
    (Join-Path $nugetRoot (Join-Path 'mile.windows.helpers' (Join-Path $helperVersion 'Source\Native')))
)
$source = Join-Path $PSScriptRoot 'CheckpointArtifactIdentityBoundaryTests.cpp'
foreach ($input in @($source,(Join-Path $includeDirs[0] 'pch.h'),(Join-Path $includeDirs[0] 'CheckpointArtifactIdentity.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required production helper test input not found: $input" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe = Join-Path $OutputDirectory 'CheckpointArtifactIdentityBoundary.Tests.exe'
$includeArgs = ($includeDirs | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$batch = Join-Path $OutputDirectory 'build-checkpoint-artifact-identity-boundary.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /Y- $includeArgs "$source" /Fe:"$exe" /link virtdisk.lib runtimeobject.lib windowsapp.lib advapi32.lib ole32.lib oleaut32.lib bcrypt.lib uuid.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
Push-Location -LiteralPath $OutputDirectory
try { & $env:ComSpec /d /c $batch }
finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw "Checkpoint artifact production helper boundary test failed: $LASTEXITCODE" }
Write-Output "Checkpoint artifact production helper boundary test passed. Output: $OutputDirectory"
