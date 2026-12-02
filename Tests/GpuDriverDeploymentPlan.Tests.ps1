[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$jsonIncludePath = Join-Path $nativeInclude 'NanaBox.vcxproj'
$project = [xml](Get-Content -LiteralPath $jsonIncludePath -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode -or [string]::IsNullOrWhiteSpace($jsonVersionNode.InnerText)) { throw 'Mile.Json package version was not found.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'GpuDriverDeploymentPlan.Tests.cpp'
$exe = Join-Path $OutputDirectory 'GpuDriverDeploymentPlan.Tests.exe'
$obj = Join-Path $OutputDirectory 'GpuDriverDeploymentPlan.Tests.obj'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$batch = Join-Path $OutputDirectory 'build-gpu-driver-deployment-plan-tests.cmd'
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
if ($LASTEXITCODE -ne 0) { throw "GPU driver deployment production plan tests failed: $LASTEXITCODE" }
Write-Output "GPU driver deployment production plan tests passed. Output: $OutputDirectory"
