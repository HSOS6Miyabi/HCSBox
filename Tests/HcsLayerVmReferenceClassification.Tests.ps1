#requires -Version 7.0
[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-VmReferenceClassification-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for the temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersion -or [string]::IsNullOrWhiteSpace($jsonVersion.InnerText)) {
    throw 'Mile.Json version was not found in NanaBox.vcxproj.'
}
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$nativeInclude = Join-Path $repository 'NanaBox'
$jsonInclude = Join-Path $nugetRoot "mile.json\$($jsonVersion.InnerText)\Source\Native"
$source = Join-Path $PSScriptRoot 'HcsLayerVmReferenceClassification.Tests.cpp'
$header = Join-Path $nativeInclude 'HcsLayerVmReferenceClassification.h'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'), $source, $header)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required VM reference classification input not found: $input" }
}

$exe = Join-Path $OutputDirectory 'HcsLayerVmReferenceClassification.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsLayerVmReferenceClassification.Tests.obj'
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($cl) {
    & $cl.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 "/I$nativeInclude" "/I$jsonInclude" $source "/Fo$obj" "/Fe$exe"
    if ($LASTEXITCODE -ne 0) { throw "VM reference classification compile failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "VM reference classification fixture failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC and vswhere.exe are required.' }
    $vsvars = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'The x64 MSVC environment was not found.' }
    $batch = Join-Path $OutputDirectory 'build-vm-reference-classification-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$nativeInclude" /I"$jsonInclude" "$source" /Fo"$obj" /Fe:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding Ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "VM reference classification build or fixture failed: $LASTEXITCODE" }
}
Write-Output "VM reference classification fixture passed. Output: $OutputDirectory"
