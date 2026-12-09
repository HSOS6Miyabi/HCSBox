[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestMemoryTelemetryTests-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'GuestMemoryTelemetry.Tests.cpp'
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Required telemetry test input not found: $source" }
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'GuestMemoryTelemetry.Tests.exe'
$includeDirectory = Join-Path $repository 'GuestTool'
if ($clCommand) {
    Push-Location $OutputDirectory
    try {
        & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$includeDirectory" $source "/Fe$executable"
        if ($LASTEXITCODE -ne 0) { throw "Guest telemetry test build failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "Guest telemetry checks failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    $batch = Join-Path $OutputDirectory 'GuestMemoryTelemetry.Tests-build.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /I"$includeDirectory" "$source" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Guest telemetry build or checks failed: $LASTEXITCODE" }
}

Write-Output "Windows guest telemetry tests passed. Output: $OutputDirectory"
