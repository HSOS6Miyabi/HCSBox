[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-DynamicMemoryPolicyTests-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'DynamicMemoryPolicy.Tests.cpp'
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Required policy test input not found: $source" }
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'DynamicMemoryPolicy.Tests.exe'
if ($clCommand) {
    Push-Location $OutputDirectory
    try {
        & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 "/I$(Join-Path $repository 'NanaBox')" $source "/Fe$executable"
        if ($LASTEXITCODE -ne 0) { throw "Dynamic-memory policy test build failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "Dynamic-memory policy checks failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    $batch = Join-Path $OutputDirectory 'DynamicMemoryPolicy.Tests-build.cmd'
    $includeDirectory = Join-Path $repository 'NanaBox'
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
    if ($LASTEXITCODE -ne 0) { throw "Dynamic-memory policy build or checks failed: $LASTEXITCODE" }
}

Write-Output "Dynamic-memory policy tests passed. Output: $OutputDirectory"
