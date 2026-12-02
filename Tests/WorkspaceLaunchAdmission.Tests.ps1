#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'The workspace launch admission fixture requires Windows and MSVC.' }

$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'WorkspaceLaunchAdmission.Tests.cpp'
$header = Join-Path $nativeInclude 'WorkspaceLaunchAdmission.h'
foreach ($requiredInput in @($source, $header)) {
    if (-not (Test-Path -LiteralPath $requiredInput -PathType Leaf)) {
        throw "Required workspace launch admission input was not found: $requiredInput"
    }
}

$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
    throw 'No Visual Studio x64 C++ toolchain was found.'
}

$sdkIncludeRoot = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10\Include'
$cppWinRt = Get-ChildItem -LiteralPath $sdkIncludeRoot -Directory -ErrorAction SilentlyContinue |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'cppwinrt\winrt\base.h') } |
    Sort-Object { [version]$_.Name } -Descending |
    Select-Object -First 1
if (-not $cppWinRt) { throw 'A Windows SDK C++/WinRT include directory was not found.' }
$cppWinRtInclude = Join-Path $cppWinRt.FullName 'cppwinrt'

# Keep compiler output private to the current user, without machine-specific
# paths or SIDs in the repository.
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$outputDirectory = Join-Path $tempRoot ('NanaBox-WorkspaceLaunchAdmission-' + [guid]::NewGuid().ToString('N'))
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

# Every path is embedded in a cmd batch file. Reject expansion, quoting and
# line-break characters before writing it. UTF-8 supports localized paths.
foreach ($batchPath in @($outputDirectory, $nativeInclude, $cppWinRtInclude, $source, $vcvars)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') {
        throw 'An MSVC test input path contains unsupported batch expansion characters.'
    }
}

$executable = Join-Path $outputDirectory 'WorkspaceLaunchAdmission.Tests.exe'
$batch = Join-Path $outputDirectory 'build-and-run.cmd'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$nativeInclude" /I"$cppWinRtInclude" "$source" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM

$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $outputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.RedirectStandardOutput = $true
$startInfo.RedirectStandardError = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) { throw 'The bounded workspace admission test did not exit after termination.' }
        $timeoutLog = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $timeoutLog, [Text.UTF8Encoding]::new($false))
        throw "Workspace launch admission test timed out after 120 seconds. Output: $outputDirectory"
    }
    $process.WaitForExit()
    $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $log, [Text.UTF8Encoding]::new($false))
    if ($process.ExitCode -ne 0) {
        throw "Workspace launch admission test failed with exit code $($process.ExitCode). Output: $outputDirectory`n$log"
    }
    Write-Output $log.TrimEnd()
    Write-Output "Workspace launch admission tests passed. Private output: $outputDirectory"
} finally {
    $process.Dispose()
}
