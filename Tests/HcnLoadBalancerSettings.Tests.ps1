#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'The HCN load balancer helper test requires Windows and MSVC.' }

$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeInclude 'NanaBox.vcxproj'
if (-not (Test-Path -LiteralPath $projectPath -PathType Leaf)) { throw 'NanaBox.vcxproj was not found.' }
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode -or [string]::IsNullOrWhiteSpace($jsonVersionNode.InnerText)) {
    throw 'Mile.Json package version was not found.'
}
$nugetRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
    $env:NUGET_PACKAGES
} else {
    Join-Path $env:USERPROFILE '.nuget\packages'
}
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
$source = Join-Path $PSScriptRoot 'HcnLoadBalancerSettings.Tests.cpp'
foreach ($requiredInput in @(
    (Join-Path $nativeInclude 'HcnLoadBalancerSettings.h'),
    (Join-Path $jsonInclude 'Mile.Json.h'),
    $source
)) {
    if (-not (Test-Path -LiteralPath $requiredInput -PathType Leaf)) { throw "Required HCN load balancer test input was not found: $requiredInput" }
}

$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }

# Keep compiler output private to the current user, without machine-specific paths or SIDs.
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$outputDirectory = Join-Path $tempRoot ('NanaBox-HcnLoadBalancerSettings-' + [guid]::NewGuid().ToString('N'))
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
# Validate every value embedded in the batch, including toolchain and NuGet
# paths. UTF-8 below supports localized Windows account/repository names.
foreach ($batchPath in @($outputDirectory, $nativeInclude, $jsonInclude, $source, $vcvars)) {
    if ($batchPath -match '[%!"' + "`r`n" + ']') {
        throw 'An MSVC test input path contains unsupported batch expansion characters.'
    }
}

$executable = Join-Path $outputDirectory 'HcnLoadBalancerSettings.Tests.exe'
$batch = Join-Path $outputDirectory 'build-and-run.cmd'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$nativeInclude" /I"$jsonInclude" "$source" /Fe"$executable"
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
# cmd needs its own outer command quoting even when a path has no spaces.
$startInfo.Arguments = '/d /s /c ""' + $batch + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) { throw 'The bounded HCN test process did not exit after termination.' }
        $timeoutLog = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $timeoutLog, [Text.UTF8Encoding]::new($false))
        throw "HCN load balancer helper test timed out after 120 seconds. Output: $outputDirectory"
    }
    $process.WaitForExit()
    $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $log, [Text.UTF8Encoding]::new($false))
    if ($process.ExitCode -ne 0) {
        throw "HCN load balancer helper test failed with exit code $($process.ExitCode). Output: $outputDirectory`n$log"
    }
    Write-Output $log.TrimEnd()
    Write-Output "HCN load balancer helper tests passed. Private output: $outputDirectory"
} finally {
    $process.Dispose()
}