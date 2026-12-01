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
$source = Join-Path $PSScriptRoot 'HcsGuestCrashManager.Tests.cpp'
foreach ($input in @($source,(Join-Path $includeDirs[0] 'HcsGuestCrashManager.h'),
        (Join-Path $includeDirs[0] 'HcsGuestCrashRequest.h'),(Join-Path $includeDirs[0] 'HcsOperationWorkflow.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required guest crash manager test input not found: $input" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe = Join-Path $OutputDirectory 'HcsGuestCrashManager.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsGuestCrashManager.Tests.obj'
$includeArgs = ($includeDirs | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$batch = Join-Path $OutputDirectory 'build-hcs-guest-crash-manager-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 $includeArgs /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe" runtimeobject.lib windowsapp.lib ole32.lib oleaut32.lib advapi32.lib bcrypt.lib uuid.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "HCS guest crash injected manager tests failed: $LASTEXITCODE" }
Write-Output "HCS guest crash production injected manager tests passed. Output: $OutputDirectory"
