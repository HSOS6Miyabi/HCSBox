#requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
if($OutputDirectory -match '[%!"\r\n]'){throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.'}
New-Item -ItemType Directory -Path $OutputDirectory -Force|Out-Null
$project=Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$xml=Get-Content -LiteralPath $project -Raw
$version=$xml.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$packages=if($env:NUGET_PACKAGES){$env:NUGET_PACKAGES}else{Join-Path $env:USERPROFILE '.nuget\packages'}
$json=Join-Path $packages "mile.json\$version\Source\Native"
$native=Join-Path $repository 'NanaBox'
$source=Join-Path $PSScriptRoot 'GuestFilesystemNamespaceInputBounds.Tests.cpp'
foreach($path in @((Join-Path $json 'Mile.Json.h'),(Join-Path $json 'Mile.Json.Implementation\json.hpp'),
    (Join-Path $native 'GuestFilesystemInventoryCollection.h'),$source)){
    if(-not(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required test input is missing: $path"}
}
$cl=Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars=$null
if(-not $cl){
    $vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if(-not(Test-Path -LiteralPath $vswhere -PathType Leaf)){throw 'MSVC was not found on PATH and vswhere.exe is unavailable.'}
    $vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if(-not $vs){throw 'The x64 C++ toolchain was not found.'}
    $vsvars=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if(-not(Test-Path -LiteralPath $vsvars -PathType Leaf)){throw 'The x64 Visual Studio environment script was not found.'}
}
$exe=Join-Path $OutputDirectory 'GuestFilesystemNamespaceInputBounds.Tests.exe'
$obj=Join-Path $OutputDirectory 'GuestFilesystemNamespaceInputBounds.Tests.obj'
if($cl){
    & $cl.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$native" "/I$json" /c $source "/Fo$obj"
    if($LASTEXITCODE -ne 0){throw "Input bounds test compile failed: $LASTEXITCODE"}
    & link.exe /nologo $obj "/OUT:$exe" Ole32.lib Advapi32.lib User32.lib WindowsApp.lib
    if($LASTEXITCODE -ne 0){throw "Input bounds test link failed: $LASTEXITCODE"}
    & $exe
    if($LASTEXITCODE -ne 0){throw "Input bounds test failed: $LASTEXITCODE"}
}else{
    $batch=Join-Path $OutputDirectory 'build-input-bounds-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$native" /I"$json" /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe" Ole32.lib Advapi32.lib User32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@|Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if($LASTEXITCODE -ne 0){throw "Input bounds test build or execution failed: $LASTEXITCODE"}
}
Write-Output "Production helper input bounds tests passed. Output: $OutputDirectory"
