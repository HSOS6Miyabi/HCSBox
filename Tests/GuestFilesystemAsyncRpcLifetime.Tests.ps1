[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'GuestFilesystemAsyncRpcLifetime.Tests.cpp'
$helper = Join-Path $repository 'GuestTool\GuestFilesystemAsyncRpc.h'
foreach ($input in @($source, $helper)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required async RPC lifetime test input not found: $input" }
}
$exe = Join-Path $OutputDirectory 'GuestFilesystemAsyncRpcLifetime.Tests.exe'
$obj = Join-Path $OutputDirectory 'GuestFilesystemAsyncRpcLifetime.Tests.obj'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $source "/Fo$obj" "/Fe$exe" /link Rpcrt4.lib Advapi32.lib
    if ($LASTEXITCODE -ne 0) { throw "Async RPC lifetime test build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Async RPC lifetime tests failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-async-rpc-lifetime-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "$source" /Fo"$obj" /Fe"$exe" /link Rpcrt4.lib Advapi32.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Async RPC lifetime tests failed: $LASTEXITCODE" }
}
Write-Output "Production async RPC lifetime tests passed. Output: $OutputDirectory"
