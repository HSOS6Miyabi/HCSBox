#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'HostNatDhcpProtocol.Tests.cpp'
$project = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
if (-not (Test-Path -LiteralPath $source -PathType Leaf) -or -not (Test-Path -LiteralPath $project -PathType Leaf)) {
    throw 'Required Host NAT DHCP fixture inputs were not found.'
}
[xml]$projectXml = Get-Content -LiteralPath $project -Raw
$versionNode = $projectXml.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or -not $versionNode.InnerText) { throw 'Mile.Json version is missing from NanaBox.vcxproj.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot "mile.json\$($versionNode.InnerText)\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $jsonInclude 'Mile.Json.h') -PathType Leaf)) {
    throw "Mile.Json native headers were not restored under $jsonInclude"
}

$exe = Join-Path $OutputDirectory 'HostNatDhcpProtocol.Tests.exe'
$obj = Join-Path $OutputDirectory 'HostNatDhcpProtocol.Tests.obj'
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++20 /EHsc /W4 /utf-8 "/I$jsonInclude" $source "/Fo$obj" "/Fe$exe"
    if ($LASTEXITCODE -ne 0) { throw "Host NAT DHCP fixture build failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Host NAT DHCP fixture failed: $LASTEXITCODE" }
} else {
    $programFilesX86 = [Environment]::GetFolderPath([Environment+SpecialFolder]::ProgramFilesX86)
    $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vcvars = if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
        & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    }
    if ($vcvars -and (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
        $batch = Join-Path $OutputDirectory 'build-host-nat-dhcp-tests.cmd'
        @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /I"$jsonInclude" "$source" /Fo"$obj" /Fe"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
        & $env:ComSpec /d /c $batch
        if ($LASTEXITCODE -ne 0) { throw "Host NAT DHCP fixture build or test failed: $LASTEXITCODE" }
    } else {
        $cxx = Get-Command g++.exe, clang++.exe -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $cxx) { throw 'No MSVC, g++, or clang++ C++ compiler was found.' }
        & $cxx.Source '-std=c++20' '-Wall' '-Wextra' "/I$jsonInclude" $source '-o' $exe
        if ($LASTEXITCODE -ne 0) { throw "Host NAT DHCP fixture build failed: $LASTEXITCODE" }
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "Host NAT DHCP fixture failed: $LASTEXITCODE" }
    }
}
Write-Output "Host NAT DHCP typed settings and protocol helper tests passed. Output: $OutputDirectory"
