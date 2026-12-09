[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-GuestCacheReclaimClientTests-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
        $env:NUGET_PACKAGES
    } else {
        Join-Path $env:USERPROFILE '.nuget\packages'
    }
    $MileJsonIncludeDirectory = Join-Path $packageRoot "mile.json\$packageVersion\Source\Native"
}
$mileJsonHeader = Join-Path $MileJsonIncludeDirectory 'Mile.Json.h'
if (-not (Test-Path -LiteralPath $mileJsonHeader -PathType Leaf)) { throw "Mile.Json header not found: $mileJsonHeader" }

$stubDirectory = Join-Path $OutputDirectory 'include\winrt'
New-Item -ItemType Directory -Path $stubDirectory -Force | Out-Null
@'
#pragma once
namespace winrt { struct guid {}; }
'@ | Set-Content -LiteralPath (Join-Path $stubDirectory 'base.h') -Encoding ascii

$source = Join-Path $PSScriptRoot 'GuestCacheReclaimClient.Tests.cpp'
$executable = Join-Path $OutputDirectory 'GuestCacheReclaimClient.Tests.exe'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
        if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { $vsvars = $null }
    }
}

$nativeIncludeDirectory = Join-Path $OutputDirectory 'include'
if ($clCommand) {
    Push-Location $OutputDirectory
    try {
        & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /utf-8 "/I$nativeIncludeDirectory" "/I$MileJsonIncludeDirectory" $source "/Fe$executable"
        if ($LASTEXITCODE -ne 0) { throw "GuestCacheReclaimClient fixture build failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "GuestCacheReclaimClient fixture failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
    Write-Output "GuestCacheReclaimClient fixture passed with MSVC. Output: $OutputDirectory"
    return
}

if ($vsvars) {
    $batch = Join-Path $OutputDirectory 'GuestCacheReclaimClient.Tests-build.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /I"$nativeIncludeDirectory" /I"$MileJsonIncludeDirectory" "$source" /Fe"$executable"
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "GuestCacheReclaimClient MSVC build or fixture failed: $LASTEXITCODE" }
    Write-Output "GuestCacheReclaimClient fixture passed with MSVC. Output: $OutputDirectory"
    return
}

$compiler = Get-Command g++.exe -ErrorAction SilentlyContinue
if (-not $compiler) { throw 'Neither MSVC (cl.exe or vswhere) nor g++.exe was found.' }
& $compiler.Source '-std=c++20' '-Wall' '-Wextra' '-Werror' '-I' $nativeIncludeDirectory '-I' $MileJsonIncludeDirectory $source '-o' $executable
if ($LASTEXITCODE -ne 0) { throw "GuestCacheReclaimClient fixture compile failed: $LASTEXITCODE" }
& $executable
if ($LASTEXITCODE -ne 0) { throw "GuestCacheReclaimClient fixture failed: $LASTEXITCODE" }
Write-Output "GuestCacheReclaimClient fixture passed with g++. Output: $OutputDirectory"
