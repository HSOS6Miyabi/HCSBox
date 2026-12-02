#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'CheckpointArtifactAncestorAcl.Tests.cpp'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
    throw 'No Visual Studio x64 C++ toolchain was found.'
}

$exe = Join-Path $OutputDirectory 'CheckpointArtifactAncestorAcl.Tests.exe'
$obj = Join-Path $OutputDirectory 'CheckpointArtifactAncestorAcl.Tests.obj'
$batch = Join-Path $OutputDirectory 'build-checkpoint-artifact-ancestor-acl-tests.cmd'
foreach ($batchPath in @($OutputDirectory, $nativeInclude, $source, $vcvars)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') {
        throw 'An MSVC test input path contains unsupported batch expansion characters.'
    }
}

@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$nativeInclude" "$source" /Fo"$obj" /Fe"$exe" /link Advapi32.lib Ole32.lib WindowsApp.lib runtimeobject.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM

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
            throw "The bounded ACL fixture process did not exit after termination. Logs: $OutputDirectory"
        }
    }
    $LASTEXITCODE = $process.ExitCode
    Write-LogTail $stdoutPath
    Write-LogTail $stderrPath
    if ($timedOut) { throw "ACL fixture timed out after 120 seconds. Logs: $OutputDirectory" }
} finally {
    $process.Dispose()
}
if ($LASTEXITCODE -ne 0) { throw "Ancestor ACL fixture failed: $LASTEXITCODE. Logs: $OutputDirectory" }
Write-Output "Ancestor ACL fixture passed. Output: $OutputDirectory"
