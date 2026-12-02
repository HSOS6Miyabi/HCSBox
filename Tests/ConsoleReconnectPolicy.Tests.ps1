[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'ConsoleReconnectPolicy.Tests.cpp'
$include = Join-Path $repository 'NanaBox'
$header = Join-Path $include 'ConsoleReconnectPolicy.h'
foreach ($path in @($source, $header)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required console reconnect policy test input not found: $path"
    }
}

$exe = Join-Path $OutputDirectory 'ConsoleReconnectPolicy.Tests.exe'
$obj = Join-Path $OutputDirectory 'ConsoleReconnectPolicy.Tests.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$include" /c $source "/Fo$obj"
    if ($LASTEXITCODE -ne 0) { throw "Console reconnect policy compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Console reconnect policy link failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
        throw 'MSVC was not found on PATH and vswhere.exe is unavailable.'
    }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
        throw 'No Visual Studio x64 C++ toolchain was found.'
    }
    $batch = Join-Path $OutputDirectory 'build-console-reconnect-policy-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$include" /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Console reconnect policy tests failed: $LASTEXITCODE" }
}
if ($clCommand) {
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Console reconnect policy tests failed: $LASTEXITCODE" }
}
Write-Output "Console reconnect policy tests passed. Output: $OutputDirectory"
