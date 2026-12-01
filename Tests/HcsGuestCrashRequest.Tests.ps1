[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$project = [xml](Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw)
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersion 'Source\Native'))
$runtimeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'HcsGuestCrashRequest.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),$source,
        (Join-Path $runtimeInclude 'HcsGuestCrashRequest.h'),
        (Join-Path $runtimeInclude 'NativeCheckpointRequest.h'))) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required guest crash parser test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'HcsGuestCrashRequest.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsGuestCrashRequest.Tests.obj'
$includeArgs = @('/I"' + $runtimeInclude + '"','/I"' + $jsonInclude + '"') -join ' '
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$batch = Join-Path $OutputDirectory 'build-hcs-guest-crash-parser-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 $includeArgs /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "HCS guest crash parser tests failed: $LASTEXITCODE" }
Write-Output "HCS guest crash production parser tests passed. Output: $OutputDirectory"
