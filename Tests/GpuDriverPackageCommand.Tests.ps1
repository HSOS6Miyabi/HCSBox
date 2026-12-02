[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repository 'NanaBox'
$project = [xml](Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw)
$nuget = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$includes = @($native)
foreach ($package in @('Mile.Json', 'Mile.Windows.Helpers')) {
    $node = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='$package']/*[local-name()='Version']")
    if (-not $node) { throw "Missing package version: $package" }
    $include = Join-Path $nuget ($package.ToLowerInvariant() + '\' + $node.InnerText + '\Source\Native')
    if (-not (Test-Path -LiteralPath $include -PathType Container)) { throw "Missing installed dependency: $package" }
    $includes += $include
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$includeArgs = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$source = Join-Path $PSScriptRoot 'GpuDriverPackageCommand.Tests.cpp'
$obj = Join-Path $OutputDirectory 'GpuDriverPackageCommand.Tests.obj'
$exe = Join-Path $OutputDirectory 'GpuDriverPackageCommand.Tests.exe'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars) { throw 'Visual Studio x64 toolchain not found.' }
$batch = Join-Path $OutputDirectory 'build-gpu-driver-package-command-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /DWINRT_NO_SOURCE_LOCATION $includeArgs "$source" /Fo"$obj" /Fe"$exe" /link Ole32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "GPU driver package command parser tests failed: $LASTEXITCODE" }
Write-Output "GPU driver package command production parser tests passed. Output: $OutputDirectory"
