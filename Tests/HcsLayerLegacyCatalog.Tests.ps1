[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory=Join-Path $env:TEMP ('NanaBox-HcsLayerLegacyCatalog-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source=Join-Path $PSScriptRoot 'HcsLayerLegacyCatalog.Tests.cpp'
$include=Join-Path $repository 'NanaBox'
[xml]$project=Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$packageVersion=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$packageRoot=if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$mileJsonInclude=Join-Path $packageRoot "mile.json\$packageVersion\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $mileJsonInclude 'Mile.Json.h') -PathType Leaf)) { throw "Mile.Json include directory not found: $mileJsonInclude" }
[xml]$project=Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$helpersVersion=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']").InnerText
$helpersInclude=Join-Path $packageRoot "mile.windows.helpers\$helpersVersion\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h') -PathType Leaf)) { throw "Mile.Windows.Helpers include directory not found: $helpersInclude" }
$clCommand=Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars=$null
if (-not $clCommand) {
    $vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}
$exe=Join-Path $OutputDirectory 'HcsLayerLegacyCatalog.Tests.exe'
$obj=Join-Path $OutputDirectory 'HcsLayerLegacyCatalog.Tests.obj'
$pdb=Join-Path $OutputDirectory 'HcsLayerLegacyCatalog.Tests.pdb'
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE "/I$include" "/I$mileJsonInclude" "/I$helpersInclude" /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "Legacy catalog test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj windowsapp.lib runtimeobject.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Legacy catalog test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Legacy catalog tests failed: $LASTEXITCODE" }
} else {
    $batch=Join-Path $OutputDirectory 'build-hcs-layer-legacy-catalog-tests.cmd'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /I"$include" /I"$mileJsonInclude" /I"$helpersInclude" /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" windowsapp.lib runtimeobject.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding Ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Legacy catalog test failed: $LASTEXITCODE" }
}
Write-Output "Legacy catalog pure-helper tests passed. Output: $OutputDirectory"
