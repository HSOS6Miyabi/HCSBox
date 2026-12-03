#Requires -Version 7.0
[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeInclude 'NanaBox.vcxproj'
$source = Join-Path $PSScriptRoot 'HcsContainerTypedOptions.Tests.cpp'
foreach ($requiredInput in @($projectPath, (Join-Path $nativeInclude 'HcsContainerTypedOptions.h'),
        (Join-Path $nativeInclude 'HcsContainerEndpointLeases.h'),
        (Join-Path $nativeInclude 'HcnNetworkOwnership.h'), $source)) {
    if (-not (Test-Path -LiteralPath $requiredInput -PathType Leaf)) {
        throw "Required typed-options pure test input was not found: $requiredInput"
    }
}

[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) {
    throw 'Mile.Json package version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $jsonInclude 'Mile.Json.h') -PathType Leaf)) {
    throw 'The project-locked Mile.Json native headers are unavailable.'
}

# Production headers consume Windows SDK C++/WinRT. Always initialize MSVC;
# a generic g++ installation or a caller's unrelated developer shell is insufficient.
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC discovery tool was not found.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'MSVC x64 toolchain was not found.' }
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-HcsContainerTypedOptions-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
foreach ($path in @($OutputDirectory,$nativeInclude,$jsonInclude,$source,$vcvars)) {
    if ($path -match '[%!"' + "`r`n" + ']') { throw 'A test input path contains unsupported batch expansion characters.' }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$executable = Join-Path $OutputDirectory 'HcsContainerTypedOptions.Tests.exe'
$object = Join-Path $OutputDirectory 'HcsContainerTypedOptions.Tests.obj'
$batch = Join-Path $OutputDirectory 'build-and-run.cmd'
$stdoutPath = Join-Path $OutputDirectory 'stdout.log'
$stderrPath = Join-Path $OutputDirectory 'stderr.log'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
if not defined WindowsSdkDir exit /b 2
if not defined WindowsSDKVersion exit /b 2
if not exist "%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt\winrt\base.h" (
  echo The MSVC-selected Windows SDK C++/WinRT headers are unavailable. 1>&2
  exit /b 2
)
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DWINRT_NO_SOURCE_LOCATION /FIunknwn.h /I"$nativeInclude" /I"$jsonInclude" /I"%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt" "$source" /Fo"$object" /Fe"$executable" /link Ole32.lib OleAut32.lib RuntimeObject.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM
# Retain complete diagnostics on disk; read only bounded tails into memory.
function Write-LogTail([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return }
    $stream = [IO.File]::OpenRead($Path)
    try {
        [void]$stream.Seek([Math]::Max(0,$stream.Length - 65536),[IO.SeekOrigin]::Begin)
        $reader = [IO.StreamReader]::new($stream,[Text.Encoding]::UTF8,$true,4096,$true)
        try { Write-Output $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
$start = [Diagnostics.ProcessStartInfo]::new()
$start.FileName = $env:ComSpec
$start.WorkingDirectory = $OutputDirectory
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.Arguments = '/d /s /c ""' + $batch + '" >"' + $stdoutPath + '" 2>"' + $stderrPath + '""'
$process = [Diagnostics.Process]::Start($start)
try {
    $timedOut = -not $process.WaitForExit(120000)
    if ($timedOut) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) { throw "Typed-options compiler/test process did not exit after termination. Logs: $OutputDirectory" }
    }
    Write-LogTail $stdoutPath
    Write-LogTail $stderrPath
    if ($timedOut) { throw "Typed-options fixture timed out after 120 seconds. Logs: $OutputDirectory" }
    if ($process.ExitCode -ne 0) { throw "Typed-options fixture compile/run failed: $($process.ExitCode). Logs: $OutputDirectory" }
} finally { $process.Dispose() }
Write-Output "Typed-options production header fixture passed. Output: $OutputDirectory"
