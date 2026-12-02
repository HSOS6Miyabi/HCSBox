#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'The atomic rename client fixture requires Windows and MSVC.' }

$repository = Split-Path -Parent $PSScriptRoot
$guestTool = Join-Path $repository 'GuestTool'
$source = Join-Path $guestTool 'AtomicRenameClientFixture.cpp'
$header = Join-Path $guestTool 'Plan9Client.h'
foreach ($requiredInput in @($source, $header)) {
    if (-not (Test-Path -LiteralPath $requiredInput -PathType Leaf)) {
        throw "Required atomic rename fixture input was not found: $requiredInput"
    }
}

$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
    throw 'No Visual Studio x64 C++ toolchain was found.'
}

# This fixture speaks only to its in-process fake 9P server. Keep all compiler
# products and logs in a private per-run temp directory, outside the checkout.
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$outputDirectory = Join-Path $tempRoot ('NanaBox-AtomicRenameClientFixture-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $outputDirectory) { throw 'The private test output path already exists.' }
New-Item -ItemType Directory -Path $outputDirectory | Out-Null
$identity = [Security.Principal.WindowsIdentity]::GetCurrent().User
if ($null -eq $identity) { throw 'The current Windows identity could not be determined.' }
$security = [Security.AccessControl.DirectorySecurity]::new()
$security.SetOwner($identity)
$security.SetAccessRuleProtection($true, $false)
$inheritance = [Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit
$rule = [Security.AccessControl.FileSystemAccessRule]::new(
    $identity,
    [Security.AccessControl.FileSystemRights]::FullControl,
    $inheritance,
    [Security.AccessControl.PropagationFlags]::None,
    [Security.AccessControl.AccessControlType]::Allow)
$security.AddAccessRule($rule)
Set-Acl -LiteralPath $outputDirectory -AclObject $security

foreach ($batchPath in @($outputDirectory, $guestTool, $source, $vcvars)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') {
        throw 'An MSVC test input path contains unsupported cmd.exe expansion characters.'
    }
}

$executable = Join-Path $outputDirectory 'AtomicRenameClientFixture.exe'
$objectFile = Join-Path $outputDirectory 'AtomicRenameClientFixture.obj'
$batch = Join-Path $outputDirectory 'build-and-run.cmd'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$guestTool" "$source" /Fo"$objectFile" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM

$stdoutPath = Join-Path $outputDirectory 'stdout.log'
$stderrPath = Join-Path $outputDirectory 'stderr.log'
$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $outputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '" >"' + $stdoutPath + '" 2>"' + $stderrPath + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $timedOut = -not $process.WaitForExit(120000)
    if ($timedOut) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) {
            throw "The bounded atomic rename fixture did not exit after termination. Logs: $outputDirectory"
        }
    }
    $exitCode = $process.ExitCode
} finally {
    $process.Dispose()
}

function Write-LogTail([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return }
    $stream = [IO.File]::OpenRead($Path)
    try {
        [void]$stream.Seek([Math]::Max(0, $stream.Length - 65536), [IO.SeekOrigin]::Begin)
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true, 4096, $true)
        try { Write-Output $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

$stdout = Write-LogTail $stdoutPath
$stderr = Write-LogTail $stderrPath
if ($stdout) { Write-Output $stdout.TrimEnd() }
if ($stderr) { Write-Output $stderr.TrimEnd() }
if ($timedOut) { throw "Atomic rename fixture timed out after 120 seconds. Logs: $outputDirectory" }
if ($exitCode -ne 0) { throw "Atomic rename client fixture failed with exit code $exitCode. Logs: $outputDirectory" }
Write-Output "Atomic rename client fixture passed. Private output: $outputDirectory"
