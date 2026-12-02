#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory, [switch]$FirmwareRegressionOnly)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'GpuLinuxExportFilter.Tests.cpp'
$project = [xml](Get-Content -LiteralPath (Join-Path $nativeInclude 'NanaBox.vcxproj') -Raw)
function Get-PackageInclude([string]$Package) {
    $node = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='$Package']/*[local-name()='Version']")
    if (-not $node -or [string]::IsNullOrWhiteSpace($node.InnerText)) { throw "$Package version was not found." }
    $nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
    $include = Join-Path $nugetRoot (Join-Path $Package.ToLowerInvariant() (Join-Path $node.InnerText 'Source\Native'))
    if (-not (Test-Path -LiteralPath $include -PathType Container)) { throw "$Package native include directory was not found." }
    return $include
}
$jsonInclude = Get-PackageInclude 'Mile.Json'
$helpersInclude = Get-PackageInclude 'Mile.Windows.Helpers'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe = Join-Path $OutputDirectory 'GpuLinuxExportFilter.Tests.exe'
$obj = Join-Path $OutputDirectory 'GpuLinuxExportFilter.Tests.obj'
$batch = Join-Path $OutputDirectory 'build-gpu-linux-export-filter-tests.cmd'
$exeArguments = if ($FirmwareRegressionOnly) { ' --firmware-regression-only' } else { '' }
foreach ($batchPath in @($OutputDirectory, $nativeInclude, $jsonInclude, $helpersInclude, $source, $vcvars)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') { throw 'An MSVC test input path contains unsupported batch expansion characters.' }
}
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$nativeInclude" /I"$jsonInclude" /I"$helpersInclude" "$source" /Fo"$obj" /Fe"$exe" /link Ole32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"$exeArguments
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM
$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $OutputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $process.WaitForExit()
    $LASTEXITCODE = $process.ExitCode
} finally {
    $process.Dispose()
}
if ($LASTEXITCODE -ne 0) { throw "Linux export-filter fixture tests failed: $LASTEXITCODE" }
Write-Output "Linux export-filter fixture tests passed. Output: $OutputDirectory"
