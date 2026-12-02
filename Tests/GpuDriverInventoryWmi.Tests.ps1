#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repository 'NanaBox'
$project = [xml](Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw)
$nuget = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
$helperNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $jsonNode -or -not $helperNode) { throw 'Required NanaBox package versions were not found.' }
$includes = @($native,
    (Join-Path $nuget ('mile.json\' + $jsonNode.InnerText + '\Source\Native')),
    (Join-Path $nuget ('mile.windows.helpers\' + $helperNode.InnerText + '\Source\Native')))
foreach ($include in $includes) { if (-not (Test-Path -LiteralPath $include -PathType Container)) { throw "Missing test include path: $include" } }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$includeArgs = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$source = Join-Path $PSScriptRoot 'GpuDriverInventoryWmi.Tests.cpp'
$obj = Join-Path $OutputDirectory 'GpuDriverInventoryWmi.Tests.obj'
$exe = Join-Path $OutputDirectory 'GpuDriverInventoryWmi.Tests.exe'
$pdb = Join-Path $OutputDirectory 'GpuDriverInventoryWmi.Tests.pdb'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars) { throw 'Visual Studio x64 toolchain not found.' }
# Validate all paths interpolated into cmd.exe before writing the batch.
# UTF-8 preserves localized account and repository paths.
foreach ($batchPath in (@($OutputDirectory, $source, $vcvars) + $includes)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') {
        throw 'An MSVC test input path contains unsupported batch expansion characters.'
    }
}

$batch = Join-Path $OutputDirectory 'build-gpu-driver-inventory-wmi-tests.cmd'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /Od /Zi /W4 /WX /utf-8 /DUNICODE /D_UNICODE /DWINRT_NO_SOURCE_LOCATION $includeArgs "$source" /Fo"$obj" /Fd"$pdb" /Fe"$exe" /link /DEBUG Ole32.lib OleAut32.lib WindowsApp.lib Wbemuuid.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM
# cmd writes output directly to files, avoiding inherited-handle loss and
# unbounded in-memory stdout/stderr accumulation. Print only bounded tails.
$stdoutPath = Join-Path $OutputDirectory 'stdout.log'
$stderrPath = Join-Path $OutputDirectory 'stderr.log'
function Write-LogTail([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return }
    $stream = [IO.File]::OpenRead($Path)
    try {
        [void]$stream.Seek([Math]::Max(0, $stream.Length - 65536), [IO.SeekOrigin]::Begin)
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true, 4096, $true)
        try { Write-Output $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $OutputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '" >"' + $stdoutPath + '" 2>"' + $stderrPath + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $timedOut = -not $process.WaitForExit(120000)
    if ($timedOut) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) {
            throw "The bounded GPU test process did not exit after termination. Logs: $OutputDirectory"
        }
    }
    $LASTEXITCODE = $process.ExitCode
    Write-LogTail $stdoutPath
    Write-LogTail $stderrPath
    if ($timedOut) { throw "GPU helper test timed out after 120 seconds. Logs: $OutputDirectory" }
} finally {
    $process.Dispose()
}
if ($LASTEXITCODE -ne 0) { throw "GPU inventory WMI production helper tests failed: $LASTEXITCODE. Logs: $OutputDirectory" }
Write-Output "GPU inventory WMI production helper tests passed. Output: $OutputDirectory"
